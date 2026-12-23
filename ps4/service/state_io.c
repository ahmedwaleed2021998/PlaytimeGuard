/* Playtime Guard for PS4 - Atomic JSON persistence for settings, daily usage, and PIN hash.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include "cJSON.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void copy_field(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

int guard_state_load(const char *state_dir, GuardDefaults *defaults) {
    if (!state_dir || !*state_dir || !defaults) return -1;
    char path[600];
    if (snprintf(path, sizeof path, "%s/state.json", state_dir) >= (int)sizeof path) return -1;

    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 16384) {
        close(fd);
        return -1;
    }
    char *buf = malloc((size_t)st.st_size + 1);
    if (!buf) { close(fd); return -1; }
    ssize_t n = read(fd, buf, (size_t)st.st_size);
    close(fd);
    if (n <= 0) { free(buf); return -1; }
    buf[n] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (!cJSON_IsObject(root)) { cJSON_Delete(root); return -1; }

    const cJSON *mins = cJSON_GetObjectItemCaseSensitive(root, "defaultMinutes");
    const cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "defaultMode");
    const cJSON *scope = cJSON_GetObjectItemCaseSensitive(root, "defaultScope");
    const cJSON *power = cJSON_GetObjectItemCaseSensitive(root, "powerAction");
    const cJSON *auto_shut = cJSON_GetObjectItemCaseSensitive(root, "autoShutdown");
    const cJSON *extra = cJSON_GetObjectItemCaseSensitive(root, "warnExtra");
    const cJSON *close_game = cJSON_GetObjectItemCaseSensitive(root, "closeGame");
    const cJSON *start_sys = cJSON_GetObjectItemCaseSensitive(root, "startWithSystem");
    const cJSON *parental = cJSON_GetObjectItemCaseSensitive(root, "parentalEnabled");
    const cJSON *salt = cJSON_GetObjectItemCaseSensitive(root, "pinSalt");
    const cJSON *hash = cJSON_GetObjectItemCaseSensitive(root, "pinHash");
    const cJSON *bdate = cJSON_GetObjectItemCaseSensitive(root, "budgetDate");
    const cJSON *used = cJSON_GetObjectItemCaseSensitive(root, "usedTodaySeconds");

    if (cJSON_IsNumber(mins) && mins->valueint >= 1 && mins->valueint <= 720)
        defaults->default_minutes = mins->valueint;
    if (cJSON_IsString(mode))
        (void)guard_mode_parse(mode->valuestring, &defaults->default_mode);
    if (cJSON_IsString(scope))
        (void)guard_scope_parse(scope->valuestring, &defaults->default_scope);
    if (cJSON_IsString(power))
        (void)guard_power_parse(power->valuestring, &defaults->power_action);
    else if (cJSON_IsBool(auto_shut))
        defaults->power_action = cJSON_IsTrue(auto_shut) ? GUARD_POWER_TURN_OFF : GUARD_POWER_NONE;
    if (cJSON_IsBool(extra))
        defaults->warn_extra = cJSON_IsTrue(extra);
    if (cJSON_IsBool(close_game))
        defaults->close_game = cJSON_IsTrue(close_game);
    if (cJSON_IsBool(start_sys))
        defaults->start_with_system = cJSON_IsTrue(start_sys);
    if (cJSON_IsBool(parental))
        defaults->parental_enabled = cJSON_IsTrue(parental);
    if (cJSON_IsString(salt) && strlen(salt->valuestring) < sizeof defaults->pin_salt)
        copy_field(defaults->pin_salt, sizeof defaults->pin_salt, salt->valuestring);
    if (cJSON_IsString(hash) && strlen(hash->valuestring) < sizeof defaults->pin_hash)
        copy_field(defaults->pin_hash, sizeof defaults->pin_hash, hash->valuestring);
    if (cJSON_IsString(bdate) && strlen(bdate->valuestring) < sizeof defaults->budget_date)
        copy_field(defaults->budget_date, sizeof defaults->budget_date, bdate->valuestring);
    if (cJSON_IsNumber(used) && used->valueint >= 0 && used->valueint <= 86400)
        defaults->used_today_seconds = used->valueint;

    /* Never stay locked without a valid PIN hash. */
    if (defaults->parental_enabled && strlen(defaults->pin_hash) != 64) {
        defaults->parental_enabled = false;
    }

    cJSON_Delete(root);
    return 0;
}

int guard_state_save(const char *state_dir, const GuardDefaults *defaults) {
    if (!state_dir || !*state_dir || !defaults) return -1;
    char tmp_path[600], final_path[600];
    if (snprintf(tmp_path, sizeof tmp_path, "%s/state.json.tmp", state_dir) >= (int)sizeof tmp_path ||
        snprintf(final_path, sizeof final_path, "%s/state.json", state_dir) >= (int)sizeof final_path) {
        return -1;
    }

    cJSON *root = cJSON_CreateObject();
    if (!root) return -1;
    cJSON_AddNumberToObject(root, "defaultMinutes", defaults->default_minutes);
    cJSON_AddStringToObject(root, "defaultMode", guard_mode_name(defaults->default_mode));
    cJSON_AddStringToObject(root, "defaultScope", guard_scope_name(defaults->default_scope));
    cJSON_AddStringToObject(root, "powerAction", guard_power_name(defaults->power_action));
    cJSON_AddBoolToObject(root, "warnExtra", defaults->warn_extra);
    cJSON_AddBoolToObject(root, "closeGame", defaults->close_game);
    cJSON_AddBoolToObject(root, "startWithSystem", defaults->start_with_system);
    cJSON_AddBoolToObject(root, "parentalEnabled", defaults->parental_enabled);
    cJSON_AddStringToObject(root, "pinSalt", defaults->pin_salt);
    cJSON_AddStringToObject(root, "pinHash", defaults->pin_hash);
    cJSON_AddStringToObject(root, "budgetDate", defaults->budget_date);
    cJSON_AddNumberToObject(root, "usedTodaySeconds", defaults->used_today_seconds);

    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!text) return -1;

    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
    if (fd < 0) { free(text); return -1; }
    size_t len = strlen(text);
    size_t off = 0;
    int rc = 0;
    while (off < len) {
        ssize_t w = write(fd, text + off, len - off);
        if (w <= 0) { rc = -1; break; }
        off += (size_t)w;
    }
    if (!rc && fsync(fd) != 0) rc = -1;
    if (close(fd) != 0) rc = -1;
    free(text);
    if (rc) { unlink(tmp_path); return -1; }
    if (rename(tmp_path, final_path) != 0) { unlink(tmp_path); return -1; }
    return 0;
}
