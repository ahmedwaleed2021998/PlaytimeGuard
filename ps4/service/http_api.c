/* Playtime Guard for PS4 - Minimal loopback HTTP/1.1 JSON control API.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include "cJSON.h"
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

static int send_all(int fd, const char *data, size_t len) {
    size_t sent = 0;
    while (sent < len) {
#ifdef MSG_NOSIGNAL
        ssize_t n = send(fd, data + sent, len - sent, MSG_NOSIGNAL);
#else
        ssize_t n = send(fd, data + sent, len - sent, 0);
#endif
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

static void send_json(int fd, int status, const char *reason, cJSON *obj) {
    char *allocated = cJSON_PrintUnformatted(obj);
    cJSON_Delete(obj);
    const char *body = allocated ? allocated : "{}";
    size_t body_len = strlen(body);
    char header[256];
    int hlen = snprintf(header, sizeof header,
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: application/json\r\n"
                        "Content-Length: %zu\r\n"
                        "Connection: close\r\n\r\n",
                        status, reason, body_len);
    if (hlen > 0) {
        (void)send_all(fd, header, (size_t)hlen);
        (void)send_all(fd, body, body_len);
    }
    free(allocated);
}

static void send_error(int fd, int status, const char *msg) {
    const char *reason = status == 400 ? "Bad Request"
                       : status == 403 ? "Forbidden"
                       : status == 404 ? "Not Found"
                       : status == 409 ? "Conflict"
                       : status == 503 ? "Service Unavailable"
                                       : "Internal Server Error";
    cJSON *obj = cJSON_CreateObject();
    cJSON_AddStringToObject(obj, "error", msg ? msg : "Request failed.");
    send_json(fd, status, reason, obj);
}

static cJSON *status_to_json(const GuardSnapshot *s) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", PGUARD_VERSION);
    cJSON_AddStringToObject(o, "state", guard_phase_name(s->phase));
    cJSON_AddStringToObject(o, "mode", guard_mode_name(s->mode));
    cJSON_AddStringToObject(o, "scope", guard_scope_name(s->scope));
    cJSON_AddNumberToObject(o, "limitSeconds", s->limit_seconds);
    cJSON_AddNumberToObject(o, "remainingSeconds", s->remaining_seconds);
    cJSON_AddNumberToObject(o, "dailyRemainingSeconds", s->daily_remaining_seconds);
    cJSON_AddNumberToObject(o, "usedTodaySeconds", s->defaults.used_today_seconds);
    cJSON_AddStringToObject(o, "budgetDate", s->defaults.budget_date);
    cJSON_AddNumberToObject(o, "defaultMinutes", s->defaults.default_minutes);
    cJSON_AddStringToObject(o, "defaultMode", guard_mode_name(s->defaults.default_mode));
    cJSON_AddStringToObject(o, "defaultScope", guard_scope_name(s->defaults.default_scope));
    cJSON_AddStringToObject(o, "powerAction", guard_power_name(s->defaults.power_action));
    cJSON_AddBoolToObject(o, "warnExtra", s->defaults.warn_extra);
    cJSON_AddBoolToObject(o, "closeGame", s->defaults.close_game);
    cJSON_AddBoolToObject(o, "startWithSystem", s->defaults.start_with_system);
    cJSON_AddBoolToObject(o, "parentalEnabled", s->defaults.parental_enabled);
    cJSON_AddBoolToObject(o, "warned5m", s->warned_5m);
    cJSON_AddBoolToObject(o, "warned1m", s->warned_1m);
    cJSON_AddBoolToObject(o, "warned15s", s->warned_15s);
    cJSON_AddBoolToObject(o, "gameRunning", s->game.has_game);
    cJSON_AddBoolToObject(o, "gameActive", s->game.active);
    cJSON_AddStringToObject(o, "gameTitleId", s->game.title_id);
    cJSON_AddBoolToObject(o, "shutdownAvailable", s->shutdown_available);
    cJSON_AddBoolToObject(o, "restAvailable", s->rest_available);
    cJSON_AddBoolToObject(o, "autorunAvailable", s->autorun_available);
    cJSON_AddBoolToObject(o, "autorunEnabled", s->autorun_enabled);
    cJSON_AddStringToObject(o, "lastError", s->last_error);
    return o;
}

static void send_status(int fd, GuardEngine *engine) {
    GuardSnapshot snap;
    guard_engine_snapshot(engine, &snap);
    send_json(fd, 200, "OK", status_to_json(&snap));
}

static int read_http_request(int fd, char *method, size_t mcap, char *path, size_t pcap,
                             char *body, size_t bcap) {
    char buf[8192];
    size_t used = 0;
    size_t hdr_end = 0;
    long content_length = 0;

    while (used < sizeof buf - 1) {
        ssize_t n = recv(fd, buf + used, sizeof buf - 1 - used, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
        buf[used] = '\0';
        char *sep = strstr(buf, "\r\n\r\n");
        if (sep) {
            hdr_end = (size_t)(sep - buf) + 4;
            break;
        }
    }
    if (!hdr_end) return -1;

    char *eol = strstr(buf, "\r\n");
    if (!eol) return -1;
    *eol = '\0';
    char *sp1 = strchr(buf, ' ');
    if (!sp1) return -1;
    *sp1 = '\0';
    char *sp2 = strchr(sp1 + 1, ' ');
    if (sp2) *sp2 = '\0';
    snprintf(method, mcap, "%s", buf);
    snprintf(path, pcap, "%s", sp1 + 1);

    for (const char *p = eol + 2; p < buf + hdr_end;) {
        const char *next = strstr(p, "\r\n");
        if (!next || next == p) break;
        if ((size_t)(next - p) > 15 && !strncasecmp(p, "Content-Length:", 15)) {
            content_length = strtol(p + 15, NULL, 10);
            if (content_length < 0 || content_length > (long)bcap - 1) return -1;
        }
        p = next + 2;
    }

    size_t have_body = used - hdr_end;
    while (have_body < (size_t)content_length && used < sizeof buf - 1) {
        ssize_t n = recv(fd, buf + used, sizeof buf - 1 - used, 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        used += (size_t)n;
        have_body = used - hdr_end;
    }
    if (have_body < (size_t)content_length) return -1;
    if (content_length > 0) memcpy(body, buf + hdr_end, (size_t)content_length);
    body[content_length] = '\0';
    return 0;
}

static const char *json_opt_str(const cJSON *obj, const char *key) {
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

static void handle_client(int fd, GuardEngine *engine, int (*monotonic_ms_fn)(int64_t *)) {
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    char method[16] = {0}, path[128] = {0}, body[4096] = {0};
    if (read_http_request(fd, method, sizeof method, path, sizeof path, body, sizeof body) != 0) {
        send_error(fd, 400, "Malformed HTTP request.");
        return;
    }

    int64_t now_ms = 0;
    (void)monotonic_ms_fn(&now_ms);

    if (!strcmp(method, "GET") && !strcmp(path, "/api/status")) {
        send_status(fd, engine);
        return;
    }
    if (strcmp(method, "POST") != 0) {
        send_error(fd, 404, "Endpoint not found.");
        return;
    }

    cJSON *json = *body ? cJSON_Parse(body) : cJSON_CreateObject();
    if (!cJSON_IsObject(json)) {
        cJSON_Delete(json);
        send_error(fd, 400, "Expected JSON object.");
        return;
    }

    const char *pin = json_opt_str(json, "pin");
    char err[192] = {0};
    int rc = 404;

    if (!strcmp(path, "/api/start")) {
        GuardSnapshot snap;
        guard_engine_snapshot(engine, &snap);
        const cJSON *mins = cJSON_GetObjectItemCaseSensitive(json, "minutes");
        const char *mode_str = json_opt_str(json, "mode");
        const char *scope_str = json_opt_str(json, "scope");
        int minutes = cJSON_IsNumber(mins) ? mins->valueint : snap.defaults.default_minutes;
        GuardMode mode = snap.defaults.default_mode;
        GuardScope scope = snap.defaults.default_scope;
        if (mode_str && !guard_mode_parse(mode_str, &mode)) {
            rc = 400;
            snprintf(err, sizeof err, "Invalid mode.");
        } else if (scope_str && !guard_scope_parse(scope_str, &scope)) {
            rc = 400;
            snprintf(err, sizeof err, "Invalid scope.");
        } else {
            rc = guard_engine_start(engine, minutes, mode, scope, pin, now_ms, err, sizeof err);
        }
    } else if (!strcmp(path, "/api/extend")) {
        const cJSON *mins = cJSON_GetObjectItemCaseSensitive(json, "minutes");
        int add = cJSON_IsNumber(mins) ? mins->valueint : 15;
        rc = guard_engine_extend(engine, add, pin, now_ms, err, sizeof err);
    } else if (!strcmp(path, "/api/pause")) {
        rc = guard_engine_toggle_pause(engine, pin, now_ms, err, sizeof err);
    } else if (!strcmp(path, "/api/cancel")) {
        rc = guard_engine_cancel(engine, pin, err, sizeof err);
    } else if (!strcmp(path, "/api/defaults")) {
        GuardSnapshot snap;
        guard_engine_snapshot(engine, &snap);
        GuardDefaults d = snap.defaults;
        const cJSON *mins = cJSON_GetObjectItemCaseSensitive(json, "defaultMinutes");
        const char *mode_str = json_opt_str(json, "defaultMode");
        const char *scope_str = json_opt_str(json, "defaultScope");
        const char *power_str = json_opt_str(json, "powerAction");
        const cJSON *extra = cJSON_GetObjectItemCaseSensitive(json, "warnExtra");
        const cJSON *close_g = cJSON_GetObjectItemCaseSensitive(json, "closeGame");
        const cJSON *start_sys = cJSON_GetObjectItemCaseSensitive(json, "startWithSystem");
        if (cJSON_IsNumber(mins)) d.default_minutes = mins->valueint;
        if (mode_str && !guard_mode_parse(mode_str, &d.default_mode)) {
            rc = 400;
            snprintf(err, sizeof err, "Invalid defaultMode.");
        } else if (scope_str && !guard_scope_parse(scope_str, &d.default_scope)) {
            rc = 400;
            snprintf(err, sizeof err, "Invalid defaultScope.");
        } else if (power_str && !guard_power_parse(power_str, &d.power_action)) {
            rc = 400;
            snprintf(err, sizeof err, "Invalid powerAction.");
        } else {
            if (cJSON_IsBool(extra)) d.warn_extra = cJSON_IsTrue(extra);
            if (cJSON_IsBool(close_g)) d.close_game = cJSON_IsTrue(close_g);
            if (cJSON_IsBool(start_sys)) d.start_with_system = cJSON_IsTrue(start_sys);
            rc = guard_engine_set_defaults(engine, &d, pin, now_ms, err, sizeof err);
        }
    } else if (!strcmp(path, "/api/parental/verify")) {
        rc = guard_engine_verify_pin(engine, pin, err, sizeof err);
    } else if (!strcmp(path, "/api/parental/enable")) {
        const char *new_pin = json_opt_str(json, "newPin");
        rc = guard_engine_enable_parental(engine, pin, new_pin, err, sizeof err);
    } else if (!strcmp(path, "/api/parental/disable")) {
        rc = guard_engine_disable_parental(engine, pin, err, sizeof err);
    } else if (!strcmp(path, "/api/test-notify")) {
        rc = guard_engine_test_notify(engine, err, sizeof err);
    } else if (!strcmp(path, "/api/stop")) {
        atomic_store(&engine->stopping, true);
        cJSON_Delete(json);
        send_status(fd, engine);
        return;
    } else {
        snprintf(err, sizeof err, "Endpoint not found.");
    }
    cJSON_Delete(json);

    if (rc >= 300) {
        send_error(fd, rc, err);
    } else {
        send_status(fd, engine);
    }
}

int guard_http_bind(uint16_t port) {
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return -1;
    int yes = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#ifdef SO_NOSIGPIPE
    setsockopt(srv, SOL_SOCKET, SO_NOSIGPIPE, &yes, sizeof yes);
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(srv, (struct sockaddr *)&addr, sizeof addr) != 0 || listen(srv, 16) != 0) {
        close(srv);
        return -1;
    }
    return srv;
}

int guard_http_serve(int srv, GuardEngine *engine, int (*monotonic_ms_fn)(int64_t *)) {
    if (srv < 0 || !engine) return -1;
    for (;;) {
        if (atomic_load(&engine->stopping)) break;

        struct pollfd pfd = {.fd = srv, .events = POLLIN};
        int ready = poll(&pfd, 1, 250);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) continue;

        int client = accept(srv, NULL, NULL);
        if (client < 0) continue;
        handle_client(client, engine, monotonic_ms_fn);
        close(client);
    }
    close(srv);
    return 0;
}

int guard_http_run(GuardEngine *engine, uint16_t port, int (*monotonic_ms_fn)(int64_t *)) {
    int srv = guard_http_bind(port);
    if (srv < 0) return -1;
    return guard_http_serve(srv, engine, monotonic_ms_fn);
}
