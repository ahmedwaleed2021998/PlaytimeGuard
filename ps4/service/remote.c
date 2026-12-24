/* Playtime Guard for PS4 - Remote control client.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Config file: /data/playtime-guard/remote.json
 * {
 *   "server_url": "http://your-server.example:8080",
 *   "device_key": "ps4-1",
 *   "name": "PS4 1",
 *   "pin": "",
 *   "poll_interval": 3
 * }
 *
 * The transport is deliberately tiny (plain HTTP/1.1 + JSON over BSD sockets) so
 * it has no extra dependencies beyond libSceNet, which the daemon already links.
 */
#include "remote.h"
#include "cJSON.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#define REMOTE_CONFIG_FILE "remote.json"
#define REMOTE_HTTP_MAX 65536
#define REMOTE_CACHE_SIZE 24
#define REMOTE_CONNECT_TIMEOUT_MS 5000
#define REMOTE_IO_TIMEOUT_MS 6000

typedef struct {
    GuardEngine *engine;
    int (*monotonic_ms_fn)(int64_t *);
    bool configured;

    char server_url[256];
    char host[192];
    char base_path[128];
    int port;
    char device_key[129];
    char name[64];
    char pin[33];
    int poll_interval;

    char token[512];
    bool has_addr;
    struct sockaddr_in addr;

    struct {
        bool used;
        int id;
        bool ok;
        char err[160];
    } cache[REMOTE_CACHE_SIZE];
    int cache_next;
} GuardRemote;

typedef struct {
    bool ok;
    char err[160];
} RemoteCmdResult;

static const char *json_str(const cJSON *obj, const char *key) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) && item->valuestring ? item->valuestring : NULL;
}

static const cJSON *json_obj(const cJSON *obj, const char *key) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsObject(item) ? item : NULL;
}

static bool json_bool(const cJSON *obj, const char *key, bool *out) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsBool(item)) return false;
    *out = cJSON_IsTrue(item);
    return true;
}

static int json_int(const cJSON *obj, const char *key, int *out) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (!cJSON_IsNumber(item)) return -1;
    *out = item->valueint;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Config                                                                    */
/* ------------------------------------------------------------------------- */
/* True when a remote.json exists, even if it is currently invalid. */
bool guard_remote_config_exists(void) {
    return access(PGUARD_DEFAULT_STATE_DIR "/" REMOTE_CONFIG_FILE, R_OK) == 0;
}

static bool read_small_file(const char *path, char **out, size_t *out_len) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 16384) {
        close(fd);
        return false;
    }
    size_t size = (size_t)st.st_size;
    char *buf = (char *)malloc(size + 1);
    if (!buf) {
        close(fd);
        return false;
    }
    size_t pos = 0;
    while (pos < size) {
        ssize_t n = read(fd, buf + pos, size - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        pos += (size_t)n;
    }
    close(fd);
    if (pos != size) {
        free(buf);
        return false;
    }
    buf[size] = '\0';
    *out = buf;
    *out_len = size;
    return true;
}

static bool parse_http_url(GuardRemote *r, const char *url) {
    if (!url || strncmp(url, "http://", 7) != 0) return false;
    const char *p = url + 7;
    const char *slash = strchr(p, '/');
    const char *colon = strchr(p, ':');
    size_t host_len;
    if (colon && (!slash || colon < slash)) {
        host_len = (size_t)(colon - p);
        if (host_len == 0 || host_len >= sizeof r->host) return false;
        const char *port = colon + 1;
        const char *end = slash ? slash : port + strlen(port);
        if (end == port) return false;
        long value = 0;
        for (const char *q = port; q < end; q++) {
            if (*q < '0' || *q > '9') return false;
            value = value * 10 + (*q - '0');
            if (value > 65535) return false;
        }
        if (value < 1) return false;
        r->port = (int)value;
    } else {
        host_len = slash ? (size_t)(slash - p) : strlen(p);
        if (host_len == 0 || host_len >= sizeof r->host) return false;
        r->port = 80;
    }
    memcpy(r->host, p, host_len);
    r->host[host_len] = '\0';
    r->base_path[0] = '\0';
    if (slash) {
        size_t len = strlen(slash);
        while (len > 0 && slash[len - 1] == '/') len--;
        if (len >= sizeof r->base_path) return false;
        if (memchr(slash, '?', len) || memchr(slash, '#', len)) return false;
        memcpy(r->base_path, slash, len);
        r->base_path[len] = '\0';
    }
    return true;
}

static bool load_remote_config(GuardRemote *r, char *why, size_t why_cap) {
    GuardEngine *engine = r->engine;
    int (*monotonic_ms_fn)(int64_t *) = r->monotonic_ms_fn;

    char path[600];
    snprintf(path, sizeof path, "%s/%s", PGUARD_DEFAULT_STATE_DIR, REMOTE_CONFIG_FILE);
    char *text = NULL;
    size_t len = 0;
    if (!read_small_file(path, &text, &len)) {
        snprintf(why, why_cap, "no readable %s", path);
        return false;
    }
    cJSON *root = cJSON_Parse(text);
    free(text);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        snprintf(why, why_cap, "%s is not a JSON object", path);
        return false;
    }

    memset(r, 0, sizeof *r);
    r->engine = engine;
    r->monotonic_ms_fn = monotonic_ms_fn;
    const char *url = json_str(root, "server_url");
    const char *key = json_str(root, "device_key");
    const char *name = json_str(root, "name");
    const char *pin = json_str(root, "pin");
    int interval = 0;
    (void)json_int(root, "poll_interval", &interval);

    bool ok = true;
    if (!url || !parse_http_url(r, url)) {
        snprintf(why, why_cap, "server_url must start with http:// and contain host[:port]");
        ok = false;
    } else if (!key || strlen(key) < 8 || strlen(key) > 128) {
        snprintf(why, why_cap, "device_key must be 8..128 characters");
        ok = false;
    } else {
        snprintf(r->server_url, sizeof r->server_url, "%s", url);
        snprintf(r->device_key, sizeof r->device_key, "%s", key);
        snprintf(r->name, sizeof r->name, "%s", (name && *name) ? name : "PS4");
        if (pin) snprintf(r->pin, sizeof r->pin, "%s", pin);
        r->poll_interval = (interval >= 2 && interval <= 30) ? interval : 3;
    }
    cJSON_Delete(root);
    return ok;
}

/* ------------------------------------------------------------------------- */
/* HTTP client                                                               */
/* ------------------------------------------------------------------------- */
static bool resolve_endpoint(GuardRemote *r) {
    if (r->has_addr) return true;
    struct addrinfo hints;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;
    char port[16];
    snprintf(port, sizeof port, "%d", r->port);
    struct addrinfo *res = NULL;
    int rc = getaddrinfo(r->host, port, &hints, &res);
    if (rc != 0 || !res) {
        guard_trace("remote: DNS failed for %s (%d)", r->host, rc);
        if (res) freeaddrinfo(res);
        return false;
    }
    bool found = false;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
        if (ai->ai_family == AF_INET && ai->ai_addrlen >= sizeof(struct sockaddr_in)) {
            memcpy(&r->addr, ai->ai_addr, sizeof r->addr);
            found = true;
            break;
        }
    }
    freeaddrinfo(res);
    if (!found) return false;
    r->has_addr = true;
    char ip[INET_ADDRSTRLEN] = "?";
    inet_ntop(AF_INET, &r->addr.sin_addr, ip, sizeof ip);
    guard_trace("remote: server %s -> %s:%d", r->host, ip, r->port);
    return true;
}

static int wait_fd(int fd, short events, int timeout_ms) {
    struct pollfd pfd = {.fd = fd, .events = events};
    for (;;) {
        int rc = poll(&pfd, 1, timeout_ms);
        if (rc < 0 && errno == EINTR) continue;
        if (rc == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        if (rc < 0) return -1;
        if (pfd.revents & POLLNVAL) {
            errno = EBADF;
            return -1;
        }
        /* POLLHUP/POLLERR are left for send()/recv() to report precisely. */
        return 0;
    }
}

static int connect_endpoint(GuardRemote *r) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!resolve_endpoint(r)) return -1;
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        if (fd < 0) return -1;

        int flags = fcntl(fd, F_GETFL, 0);
        if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
            close(fd);
            return -1;
        }
        int rc = connect(fd, (struct sockaddr *)&r->addr, sizeof r->addr);
        if (rc != 0 && errno != EINPROGRESS && errno != EINTR) {
            close(fd);
            r->has_addr = false;
            continue;
        }
        if (rc != 0) {
            int so_error = 0;
            socklen_t slen = sizeof so_error;
            if (wait_fd(fd, POLLOUT, REMOTE_CONNECT_TIMEOUT_MS) != 0 ||
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &so_error, &slen) != 0 ||
                so_error != 0) {
                close(fd);
                r->has_addr = false; /* re-resolve on the next attempt/poll */
                continue;
            }
        }
        /* Keep the socket non-blocking; all I/O below is bounded by wait_fd(). */
        return fd;
    }
    return -1;
}

static int send_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#ifdef MSG_NOSIGNAL
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
#else
        ssize_t n = send(fd, data + sent, len - sent, 0);
#endif
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (wait_fd(fd, POLLOUT, REMOTE_IO_TIMEOUT_MS) != 0) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static ssize_t recv_some(int fd, char *buf, size_t cap) {
    for (;;) {
        ssize_t n = recv(fd, buf, cap, 0);
        if (n >= 0) return n;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (wait_fd(fd, POLLIN, REMOTE_IO_TIMEOUT_MS) != 0) return -1;
            continue;
        }
        return -1;
    }
}

/* POSTs `request` as JSON. On success returns 0 and stores the parsed response. */
static int http_post_json(GuardRemote *r, const char *path, cJSON *request, cJSON **response,
                          int *http_status) {
    *response = NULL;
    if (http_status) *http_status = 0;

    char *body = cJSON_PrintUnformatted(request);
    if (!body) return -1;
    size_t body_len = strlen(body);
    size_t req_cap = body_len + strlen(path) + strlen(r->host) + strlen(r->base_path) + 512;
    char *req = (char *)malloc(req_cap);
    if (!req) {
        free(body);
        return -1;
    }
    int hlen = snprintf(req, req_cap,
                        "POST %s%s HTTP/1.0\r\n"
                        "Host: %s:%d\r\n"
                        "Content-Type: application/json; charset=utf-8\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        r->base_path, path, r->host, r->port, body_len);
    if (hlen <= 0 || (size_t)hlen + body_len >= req_cap) {
        free(req);
        free(body);
        return -1;
    }
    memcpy(req + hlen, body, body_len);
    size_t req_len = (size_t)hlen + body_len;
    free(body);

    int fd = connect_endpoint(r);
    if (fd < 0) {
        guard_trace("remote: connect to %s:%d failed", r->host, r->port);
        free(req);
        return -1;
    }
    int rc = send_all(fd, req, req_len);
    free(req);
    if (rc != 0) {
        guard_trace("remote: send failed errno=%d", errno);
        close(fd);
        return -1;
    }

    char *buf = (char *)malloc(REMOTE_HTTP_MAX + 1);
    if (!buf) {
        close(fd);
        return -1;
    }
    size_t used = 0;
    int io_failed = 0;
    for (;;) {
        if (used >= REMOTE_HTTP_MAX) {
            guard_trace("remote: HTTP response too large");
            io_failed = 1;
            break;
        }
        ssize_t n = recv_some(fd, buf + used, REMOTE_HTTP_MAX - used);
        if (n < 0) {
            guard_trace("remote: recv failed errno=%d", errno);
            io_failed = 1;
            break;
        }
        if (n == 0) break;
        used += (size_t)n;
    }
    close(fd);
    buf[used] = '\0';
    if (io_failed) {
        free(buf);
        return -1;
    }

    int result = -1;
    char *line_end = strstr(buf, "\r\n");
    char *sep = strstr(buf, "\r\n\r\n");
    if (!line_end || !sep || line_end > sep) {
        guard_trace("remote: malformed HTTP response (%zu bytes)", used);
        free(buf);
        return -1;
    }
    int status = 0;
    if (strncmp(buf, "HTTP/1.", 7) == 0) {
        char *sp = strchr(buf, ' ');
        if (sp) status = atoi(sp + 1);
    }
    if (http_status) *http_status = status;

    char *body_start = sep + 4;
    cJSON *parsed = cJSON_Parse(body_start);
    if (parsed) {
        if (status >= 200 && status < 300) {
            *response = parsed;
            result = 0;
        } else {
            const char *msg = json_str(parsed, "error");
            guard_trace("remote: server HTTP %d: %s", status, msg ? msg : "request rejected");
            cJSON_Delete(parsed);
        }
    } else if (status < 200 || status >= 300) {
        guard_trace("remote: server HTTP %d (non-JSON response)", status);
    } else {
        guard_trace("remote: server returned invalid JSON");
    }
    free(buf);
    return result;
}

/* ------------------------------------------------------------------------- */
/* Protocol                                                                  */
/* ------------------------------------------------------------------------- */
static cJSON *status_to_json(const GuardSnapshot *s) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", guard_phase_name(s->phase));
    cJSON_AddStringToObject(o, "mode", guard_mode_name(s->mode));
    cJSON_AddStringToObject(o, "scope", guard_scope_name(s->scope));
    cJSON_AddNumberToObject(o, "remainingSeconds", s->remaining_seconds);
    cJSON_AddNumberToObject(o, "limitSeconds", s->limit_seconds);
    cJSON_AddNumberToObject(o, "dailyRemainingSeconds", s->daily_remaining_seconds);
    cJSON_AddNumberToObject(o, "usedTodaySeconds", s->defaults.used_today_seconds);
    cJSON_AddNumberToObject(o, "defaultMinutes", s->defaults.default_minutes);
    cJSON_AddBoolToObject(o, "gameRunning", s->game.has_game);
    cJSON_AddBoolToObject(o, "gameActive", s->game.active);
    cJSON_AddStringToObject(o, "gameTitleId", s->game.title_id);
    cJSON_AddBoolToObject(o, "autorunAvailable", s->autorun_available);
    cJSON_AddBoolToObject(o, "autorunEnabled", s->autorun_enabled);
    cJSON_AddStringToObject(o, "lastError", s->last_error);
    cJSON_AddStringToObject(o, "powerAction", guard_power_name(s->defaults.power_action));
    cJSON_AddBoolToObject(o, "closeGame", s->defaults.close_game);
    cJSON_AddBoolToObject(o, "startWithSystem", s->defaults.start_with_system);
    cJSON_AddBoolToObject(o, "parentalEnabled", s->defaults.parental_enabled);
    cJSON_AddStringToObject(o, "version", PGUARD_VERSION);
    cJSON_AddBoolToObject(o, "remoteAgent", true);
    return o;
}

static bool register_device(GuardRemote *r, int *poll_interval_out) {
    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "device_key", r->device_key);
    cJSON_AddStringToObject(req, "name", r->name);
    cJSON_AddStringToObject(req, "version", PGUARD_VERSION);
    cJSON *resp = NULL;
    int status = 0;
    int rc = http_post_json(r, "/api/ps/register", req, &resp, &status);
    cJSON_Delete(req);
    if (rc != 0 || !resp) {
        if (status == 0) guard_trace("remote: register failed (server unreachable)");
        return false;
    }
    const char *token = json_str(resp, "token");
    int did = 0;
    (void)json_int(resp, "device_id", &did);
    int interval = 0;
    (void)json_int(resp, "poll_interval", &interval);
    if (token && *token && strlen(token) < sizeof r->token) {
        snprintf(r->token, sizeof r->token, "%s", token);
        if (interval >= 2 && interval <= 30) *poll_interval_out = interval;
        guard_trace("remote: registered device_id=%d name=%s", did, r->name);
        cJSON_Delete(resp);
        return true;
    }
    guard_trace("remote: register response missing token");
    cJSON_Delete(resp);
    return false;
}

static void cache_store(GuardRemote *r, int id, bool ok, const char *err) {
    int slot = r->cache_next;
    r->cache_next = (r->cache_next + 1) % REMOTE_CACHE_SIZE;
    r->cache[slot].used = true;
    r->cache[slot].id = id;
    r->cache[slot].ok = ok;
    snprintf(r->cache[slot].err, sizeof r->cache[slot].err, "%s", err ? err : "");
}

static bool cache_lookup(const GuardRemote *r, int id, RemoteCmdResult *out) {
    for (int i = 0; i < REMOTE_CACHE_SIZE; i++) {
        if (r->cache[i].used && r->cache[i].id == id) {
            out->ok = r->cache[i].ok;
            snprintf(out->err, sizeof out->err, "%s", r->cache[i].err);
            return true;
        }
    }
    return false;
}

static void execute_command(GuardRemote *r, const cJSON *cmd, int64_t now_ms,
                            RemoteCmdResult *res) {
    memset(res, 0, sizeof *res);
    const char *type = json_str(cmd, "type");
    if (!type) {
        snprintf(res->err, sizeof res->err, "missing command type");
        return;
    }
    char err[192] = {0};

    if (strcmp(type, "start") == 0) {
        int minutes = 0;
        if (json_int(cmd, "minutes", &minutes) != 0) {
            snprintf(res->err, sizeof res->err, "missing minutes");
            return;
        }
        /* Remote sessions are paid fixed-time blocks: count down continuously. */
        int rc = guard_engine_start(r->engine, minutes, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION,
                                    r->pin, now_ms, err, sizeof err);
        res->ok = (rc == 200);
        if (!res->ok) snprintf(res->err, sizeof res->err, "%s", err[0] ? err : "start failed");
        guard_trace("remote: start %d min rc=%d %s", minutes, rc, res->ok ? "ok" : res->err);
    } else if (strcmp(type, "extend") == 0) {
        int minutes = 0;
        if (json_int(cmd, "minutes", &minutes) != 0) {
            snprintf(res->err, sizeof res->err, "missing minutes");
            return;
        }
        int rc = guard_engine_extend(r->engine, minutes, r->pin, now_ms, err, sizeof err);
        res->ok = (rc == 200);
        if (!res->ok) snprintf(res->err, sizeof res->err, "%s", err[0] ? err : "extend failed");
        guard_trace("remote: extend %d min rc=%d %s", minutes, rc, res->ok ? "ok" : res->err);
    } else if (strcmp(type, "cancel") == 0) {
        int rc = guard_engine_cancel(r->engine, r->pin, err, sizeof err);
        res->ok = (rc == 200);
        if (!res->ok) snprintf(res->err, sizeof res->err, "%s", err[0] ? err : "cancel failed");
        guard_trace("remote: cancel rc=%d %s", rc, res->ok ? "ok" : res->err);
    } else if (strcmp(type, "close_game") == 0) {
        int rc = guard_engine_close_game(r->engine, err, sizeof err);
        res->ok = (rc == 200);
        if (!res->ok) snprintf(res->err, sizeof res->err, "%s", err[0] ? err : "close game failed");
        guard_trace("remote: close_game rc=%d %s", rc, res->ok ? "ok" : res->err);
    } else if (strcmp(type, "message") == 0) {
        const char *text = json_str(cmd, "text");
        if (!text || !*text) {
            snprintf(res->err, sizeof res->err, "missing message text");
        } else if (!r->engine->platform.notify) {
            snprintf(res->err, sizeof res->err, "notification unavailable");
        } else {
            int rc = r->engine->platform.notify(r->engine->platform.userdata, text);
            res->ok = (rc >= 0);
            if (!res->ok) snprintf(res->err, sizeof res->err, "notification failed");
        }
    } else if (strcmp(type, "action") == 0) {
        const char *action = json_str(cmd, "action");
        if (!action) {
            snprintf(res->err, sizeof res->err, "missing action");
        } else if (strcmp(action, "none") == 0) {
            res->ok = true;
        } else if (strcmp(action, "turn_off") == 0) {
            if (!r->engine->platform.shutdown ||
                r->engine->platform.shutdown(r->engine->platform.userdata) < 0) {
                snprintf(res->err, sizeof res->err, "turn off failed");
            } else {
                res->ok = true;
            }
            guard_trace("remote: action turn_off %s", res->ok ? "ok" : "failed");
        } else if (strcmp(action, "rest_mode") == 0) {
            if (!r->engine->platform.rest_mode ||
                r->engine->platform.rest_mode(r->engine->platform.userdata) < 0) {
                snprintf(res->err, sizeof res->err, "rest mode failed");
            } else {
                res->ok = true;
            }
            guard_trace("remote: action rest_mode %s", res->ok ? "ok" : "failed");
        } else {
            snprintf(res->err, sizeof res->err, "unknown action");
        }
    } else {
        snprintf(res->err, sizeof res->err, "unknown command %.32s", type);
    }
}

static void apply_server_config(GuardRemote *r, const cJSON *config) {
    if (!config) return;
    GuardSnapshot snap;
    guard_engine_snapshot(r->engine, &snap);

    const char *power_str = json_str(config, "power_action");
    bool close_game = snap.defaults.close_game;
    bool start_sys = snap.defaults.start_with_system;
    bool has_close = json_bool(config, "close_game", &close_game);
    bool has_start = json_bool(config, "start_with_system", &start_sys);
    (void)has_close;
    (void)has_start;
    GuardPowerAction power = snap.defaults.power_action;
    if (power_str) {
        GuardPowerAction parsed;
        if (guard_power_parse(power_str, &parsed)) power = parsed;
    }
    /* Without /data/GoldHEN there is nothing to register in payloads.ini. */
    bool want_start = start_sys && snap.autorun_available;

    if (power == snap.defaults.power_action && close_game == snap.defaults.close_game &&
        want_start == snap.defaults.start_with_system) {
        return;
    }

    int64_t now_ms = 0;
    r->monotonic_ms_fn(&now_ms);
    char err[192] = {0};
    GuardDefaults d = snap.defaults;
    d.power_action = power;
    d.close_game = close_game;
    d.start_with_system = want_start;
    int rc = guard_engine_set_defaults(r->engine, &d, r->pin, now_ms, err, sizeof err);
    if (rc != 200 && want_start != snap.defaults.start_with_system) {
        /* Keep the timer/power config usable even if payloads.ini cannot be edited. */
        guard_trace("remote: autorun setting rejected: %s", err[0] ? err : "error");
        d.start_with_system = snap.defaults.start_with_system;
        err[0] = '\0';
        rc = guard_engine_set_defaults(r->engine, &d, r->pin, now_ms, err, sizeof err);
    }
    if (rc == 200) {
        guard_trace("remote: applied server config power=%s close_game=%d autorun=%d",
                    guard_power_name(power), close_game ? 1 : 0, want_start ? 1 : 0);
    } else {
        guard_trace("remote: config rejected rc=%d: %s", rc, err[0] ? err : "error");
    }
}

static int poll_once(GuardRemote *r, int64_t *now_ms_out) {
    int64_t now_ms = 0;
    if (r->monotonic_ms_fn(&now_ms) != 0) now_ms = 0;
    *now_ms_out = now_ms;

    cJSON *req = cJSON_CreateObject();
    cJSON_AddStringToObject(req, "token", r->token);
    cJSON *acks = cJSON_CreateArray();
    cJSON *results = cJSON_CreateArray();
    cJSON_AddItemToObject(req, "acks", acks);
    cJSON_AddItemToObject(req, "results", results);

    GuardSnapshot before;
    guard_engine_snapshot(r->engine, &before);
    cJSON_AddItemToObject(req, "status", status_to_json(&before));

    cJSON *resp = NULL;
    int status = 0;
    int rc = http_post_json(r, "/api/ps/poll", req, &resp, &status);
    cJSON_Delete(req);
    if (rc != 0 || !resp) {
        return status == 401 ? 401 : -1;
    }

    const cJSON *commands = cJSON_GetObjectItemCaseSensitive(resp, "commands");
    if (cJSON_IsArray(commands)) {
        const cJSON *cmd = NULL;
        cJSON_ArrayForEach(cmd, commands) {
            if (!cJSON_IsObject(cmd)) continue;
            int id = 0;
            if (json_int(cmd, "id", &id) != 0) continue;
            RemoteCmdResult result;
            if (!cache_lookup(r, id, &result)) {
                /* Use the time the command is actually executed, not the poll start time. */
                int64_t cmd_now_ms = now_ms;
                if (r->monotonic_ms_fn(&cmd_now_ms) != 0) cmd_now_ms = now_ms;
                execute_command(r, cmd, cmd_now_ms, &result);
                cache_store(r, id, result.ok, result.err);
                *now_ms_out = cmd_now_ms;
            }
            cJSON_AddItemToArray(acks, cJSON_CreateNumber(id));
            cJSON *res = cJSON_CreateObject();
            cJSON_AddNumberToObject(res, "id", id);
            cJSON_AddBoolToObject(res, "ok", result.ok);
            if (!result.ok) cJSON_AddStringToObject(res, "error", result.err);
            cJSON_AddItemToArray(results, res);
        }
    }

    apply_server_config(r, json_obj(resp, "config"));
    cJSON_Delete(resp);
    return 0;
}

static void sleep_interruptible(GuardEngine *engine, int ms) {
    int left = ms;
    while (left > 0 && !atomic_load(&engine->stopping)) {
        int step = left > 100 ? 100 : left;
        struct timespec ts = {.tv_sec = step / 1000, .tv_nsec = (long)(step % 1000) * 1000000L};
        nanosleep(&ts, NULL);
        left -= step;
    }
}

void guard_remote_run(GuardEngine *engine, int (*monotonic_ms_fn)(int64_t *)) {
    if (!engine || !monotonic_ms_fn) return;
    static GuardRemote remote;
    memset(&remote, 0, sizeof remote);
    remote.engine = engine;
    remote.monotonic_ms_fn = monotonic_ms_fn;

    bool config_warned = false;
    bool registered = false;
    int poll_interval = 3;
    int64_t last_register_try = 0;

    while (!atomic_load(&engine->stopping)) {
        if (!remote.configured) {
            char why[192] = {0};
            if (!load_remote_config(&remote, why, sizeof why)) {
                if (!config_warned) {
                    guard_trace("remote: idle (%s)", why);
                    config_warned = true;
                }
                sleep_interruptible(engine, 1000);
                continue;
            }
            remote.configured = true;
            poll_interval = remote.poll_interval;
            guard_trace("remote: config loaded url=%s key=%s", remote.server_url, remote.device_key);
        }

        int64_t mono = 0;
        monotonic_ms_fn(&mono);
        if (!registered) {
            if (last_register_try != 0 && mono - last_register_try < 5000) {
                sleep_interruptible(engine, 250);
                continue;
            }
            last_register_try = mono;
            if (!register_device(&remote, &poll_interval)) {
                sleep_interruptible(engine, 5000);
                continue;
            }
            registered = true;
        }

        int rc = poll_once(&remote, &mono);
        if (rc == 0) {
            sleep_interruptible(engine, poll_interval * 1000);
            continue;
        }
        if (rc == 401) {
            /* Token was rejected (database reset, etc.): register again. */
            guard_trace("remote: token rejected, registering again");
            registered = false;
            remote.token[0] = '\0';
            last_register_try = 0;
            sleep_interruptible(engine, 1000);
            continue;
        }
        sleep_interruptible(engine, poll_interval * 1000);
    }
}
