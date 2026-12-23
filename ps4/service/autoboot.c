/* Playtime Guard for PS4 - GoldHEN LaunchPad & AutoRun setup.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef PGUARD_EMBED_IMAGES
extern const unsigned char pguard_runtime_image[], pguard_runtime_image_end[];
extern const unsigned char pguard_elfldr_image[], pguard_elfldr_image_end[];
extern const unsigned char pguard_starter_image[], pguard_starter_image_end[];
#endif

static bool is_dir(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISDIR(st.st_mode);
}

#ifndef PGUARD_EMBED_IMAGES
static bool is_file(const char *path) {
    struct stat st;
    return !lstat(path, &st) && S_ISREG(st.st_mode);
}
#endif

static int ensure_dir(const char *path) {
    if (mkdir(path, 0755) && errno != EEXIST) return -1;
    return is_dir(path) ? 0 : -1;
}

static int read_file_bytes(const char *path, size_t max_bytes, unsigned char **out, size_t *len) {
    *out = NULL;
    *len = 0;
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > max_bytes) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    size_t size = (size_t)st.st_size;
    unsigned char *buf = malloc(size + 1);
    if (!buf) { close(fd); return -1; }
    size_t pos = 0;
    while (pos < size) {
        ssize_t n = read(fd, buf + pos, size - pos);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) { free(buf); close(fd); errno = EIO; return -1; }
        pos += (size_t)n;
    }
    close(fd);
    buf[size] = '\0';
    *out = buf;
    *len = size;
    return 0;
}

static int write_atomic(const char *path, const unsigned char *data, size_t len, mode_t mode) {
    unsigned char *existing = NULL;
    size_t existing_len = 0;
    if (read_file_bytes(path, 16 * 1024 * 1024, &existing, &existing_len) == 0) {
        bool same = (existing_len == len && (len == 0 || memcmp(existing, data, len) == 0));
        free(existing);
        if (same) return 0;
    }

    char tmp[1100];
    if (snprintf(tmp, sizeof tmp, "%s.tmp", path) >= (int)sizeof tmp) return -1;
    unlink(tmp);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
    if (fd < 0) return -1;
    size_t pos = 0;
    int rc = 0;
    while (pos < len) {
        size_t chunk = len - pos;
        if (chunk > 65536) chunk = 65536;
        ssize_t w = write(fd, data + pos, chunk);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { rc = -1; break; }
        pos += (size_t)w;
    }
    if (!rc && fsync(fd) != 0) rc = -1;
    if (close(fd) != 0) rc = -1;
    if (rc || rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}

static bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r'; }

static bool span_eq(const char *s, size_t n, const char *lit) {
    return strlen(lit) == n && memcmp(s, lit, n) == 0;
}

static int parse_ini_line(const char *s, size_t n, bool *in_autorun, bool *enabled) {
    while (n && is_space(*s)) { s++; n--; }
    while (n && is_space(s[n - 1])) n--;
    if (n && *s == '[') {
        const char *end = memchr(s, ']', n);
        if (end) {
            *in_autorun = span_eq(s + 1, (size_t)(end - s - 1), "AutoRun");
            return 1;
        }
    }
    if (!*in_autorun || !n || *s == ';' || *s == '#') return 0;
    const char *eq = memchr(s, '=', n);
    if (!eq) return 0;
    size_t key_len = (size_t)(eq - s);
    while (key_len && is_space(s[key_len - 1])) key_len--;
    if (!span_eq(s, key_len, "/user/data/payloads/playtime_guard.elf") &&
        !span_eq(s, key_len, "/data/payloads/playtime_guard.elf")) {
        return 0;
    }
    const char *val = eq + 1;
    const char *end = s + n;
    while (val < end && is_space(*val)) val++;
    *enabled = (val < end && *val++ == '1');
    while (val < end && is_space(*val)) val++;
    if (val < end && *val != ';' && *val != '#') *enabled = false;
    return 2;
}

bool guard_goldhen_ini_has_entry(const char *ini, size_t len) {
    if (!ini || memchr(ini, 0, len)) return false;
    bool section = false, enabled = false;
    for (size_t i = 0; i < len;) {
        const char *nl = memchr(ini + i, '\n', len - i);
        size_t n = nl ? (size_t)(nl - ini - i) : len - i;
        parse_ini_line(ini + i, n, &section, &enabled);
        i += n + (nl != NULL);
    }
    return enabled;
}

int guard_goldhen_ini_edit(const char *ini, size_t len, bool enable, char **out, size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    if (!ini || len > 1024 * 1024 || memchr(ini, 0, len)) return -1;
    char *buf = malloc(len + 128);
    if (!buf) return -1;
    size_t used = 0;
    bool section = false, enabled = false, inserted = false;
    const char *entry = "/user/data/payloads/playtime_guard.elf = 1\n";

    for (size_t i = 0; i < len;) {
        const char *nl = memchr(ini + i, '\n', len - i);
        size_t n = nl ? (size_t)(nl - ini - i) : len - i;
        bool was_section = section;
        int kind = parse_ini_line(ini + i, n, &section, &enabled);
        if (enable && !inserted && was_section && kind == 1) {
            memcpy(buf + used, entry, strlen(entry));
            used += strlen(entry);
            inserted = true;
        }
        size_t bytes = n + (nl != NULL);
        if (kind != 2) {
            memcpy(buf + used, ini + i, bytes);
            used += bytes;
        }
        i += bytes;
    }
    if (enable && !inserted) {
        if (used && buf[used - 1] != '\n') buf[used++] = '\n';
        if (!section) {
            memcpy(buf + used, "[AutoRun]\n", 10);
            used += 10;
        }
        memcpy(buf + used, entry, strlen(entry));
        used += strlen(entry);
    }
    buf[used] = '\0';
    *out = buf;
    *out_len = used;
    return 0;
}

void guard_autoboot_sync(const char *state_dir) {
#ifdef PGUARD_EMBED_IMAGES
    if (!state_dir || !*state_dir) return;
    (void)ensure_dir(state_dir);
    char path[600];
    if (snprintf(path, sizeof path, "%s/playtime_guard.elf", state_dir) < (int)sizeof path)
        (void)write_atomic(path, pguard_runtime_image,
                           (size_t)(pguard_runtime_image_end - pguard_runtime_image), 0755);
    if (snprintf(path, sizeof path, "%s/elfldr.elf", state_dir) < (int)sizeof path)
        (void)write_atomic(path, pguard_elfldr_image,
                           (size_t)(pguard_elfldr_image_end - pguard_elfldr_image), 0755);
    if (snprintf(path, sizeof path, "%s/playtime_guard_starter.elf", state_dir) < (int)sizeof path)
        (void)write_atomic(path, pguard_starter_image,
                           (size_t)(pguard_starter_image_end - pguard_starter_image), 0755);
#else
    (void)state_dir;
#endif
}

static void at_root(char *out, size_t cap, const char *root, const char *rel) {
    snprintf(out, cap, "%s%s", root ? root : "", rel);
}

void guard_autorun_status(const char *system_root, bool *available, bool *enabled) {
    *available = false;
    *enabled = false;
    char dir[600], ini_path[600];
    at_root(dir, sizeof dir, system_root, "/data/GoldHEN");
    if (!is_dir(dir)) return;
    *available = true;

    at_root(ini_path, sizeof ini_path, system_root, "/data/GoldHEN/payloads.ini");
    unsigned char *ini = NULL;
    size_t len = 0;
    if (read_file_bytes(ini_path, 1024 * 1024, &ini, &len) == 0) {
        *enabled = guard_goldhen_ini_has_entry((const char *)ini, len);
        free(ini);
    }
}

int guard_autorun_set(const char *system_root, const char *state_dir, bool enable, char *err,
                      size_t err_cap) {
    char gh_dir[600], payloads_dir[600], starter_dst[600], ini_path[600];
    at_root(gh_dir, sizeof gh_dir, system_root, "/data/GoldHEN");
    if (!is_dir(gh_dir)) {
        snprintf(err, err_cap, "GoldHEN folder not found (/data/GoldHEN).");
        return 409;
    }

    if (enable) {
        at_root(payloads_dir, sizeof payloads_dir, system_root, "/data/payloads");
        if (ensure_dir(payloads_dir) != 0) {
            snprintf(err, err_cap, "Could not create /data/payloads.");
            return 503;
        }
        at_root(starter_dst, sizeof starter_dst, system_root, "/data/payloads/playtime_guard.elf");

#ifdef PGUARD_EMBED_IMAGES
        (void)state_dir;
        size_t embed_len = (size_t)(pguard_starter_image_end - pguard_starter_image);
        if (write_atomic(starter_dst, pguard_starter_image, embed_len, 0755) != 0) {
            snprintf(err, err_cap, "Could not write /data/payloads/playtime_guard.elf.");
            return 503;
        }
#else
        unsigned char *starter_bytes = NULL;
        size_t starter_len = 0;
        char starter_src[600];
        snprintf(starter_src, sizeof starter_src, "%s/playtime_guard_starter.elf", state_dir);
        if (is_file(starter_src) &&
            read_file_bytes(starter_src, 4 * 1024 * 1024, &starter_bytes, &starter_len) == 0) {
            int wrc = write_atomic(starter_dst, starter_bytes, starter_len, 0755);
            free(starter_bytes);
            if (wrc != 0) {
                snprintf(err, err_cap, "Could not write /data/payloads/playtime_guard.elf.");
                return 503;
            }
        }
#endif
    }

    at_root(ini_path, sizeof ini_path, system_root, "/data/GoldHEN/payloads.ini");
    unsigned char *ini = NULL;
    size_t ini_len = 0;
    int rrc = read_file_bytes(ini_path, 1024 * 1024, &ini, &ini_len);
    if (rrc != 0 && errno != ENOENT) {
        snprintf(err, err_cap, "Could not read /data/GoldHEN/payloads.ini.");
        return 503;
    }

    char *updated = NULL;
    size_t updated_len = 0;
    int erc = guard_goldhen_ini_edit(ini ? (const char *)ini : "", ini_len, enable, &updated,
                                     &updated_len);
    free(ini);
    if (erc != 0) {
        snprintf(err, err_cap, "Could not format GoldHEN payloads.ini.");
        return 500;
    }
    int wrc = write_atomic(ini_path, (const unsigned char *)updated, updated_len, 0644);
    free(updated);
    if (wrc != 0) {
        snprintf(err, err_cap, "Could not save /data/GoldHEN/payloads.ini.");
        return 503;
    }
    return 0;
}
