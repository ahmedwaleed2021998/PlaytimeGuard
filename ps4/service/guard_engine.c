/* Playtime Guard for PS4 - Countdown state machine, daily budget, PIN lock, and warnings.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include "sha256.h"
#ifndef PGUARD_DESKTOP
#include "remote.h"
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void copy_str(char *dst, size_t cap, const char *src) {
    if (!dst || !cap) return;
    if (!src) { dst[0] = '\0'; return; }
    snprintf(dst, cap, "%s", src);
}

const char *guard_mode_name(GuardMode mode) {
    return mode == GUARD_MODE_SESSION ? "session" : "in_game";
}

bool guard_mode_parse(const char *s, GuardMode *out) {
    if (!s || !out) return false;
    if (!strcmp(s, "in_game")) { *out = GUARD_MODE_IN_GAME; return true; }
    if (!strcmp(s, "session")) { *out = GUARD_MODE_SESSION; return true; }
    return false;
}

const char *guard_scope_name(GuardScope scope) {
    return scope == GUARD_SCOPE_DAILY ? "daily" : "session";
}

bool guard_scope_parse(const char *s, GuardScope *out) {
    if (!s || !out) return false;
    if (!strcmp(s, "session")) { *out = GUARD_SCOPE_SESSION; return true; }
    if (!strcmp(s, "daily")) { *out = GUARD_SCOPE_DAILY; return true; }
    return false;
}

const char *guard_power_name(GuardPowerAction action) {
    switch (action) {
    case GUARD_POWER_REST_MODE: return "rest_mode";
    case GUARD_POWER_NONE: return "none";
    default: return "turn_off";
    }
}

bool guard_power_parse(const char *s, GuardPowerAction *out) {
    if (!s || !out) return false;
    if (!strcmp(s, "turn_off")) { *out = GUARD_POWER_TURN_OFF; return true; }
    if (!strcmp(s, "rest_mode")) { *out = GUARD_POWER_REST_MODE; return true; }
    if (!strcmp(s, "none")) { *out = GUARD_POWER_NONE; return true; }
    return false;
}

const char *guard_phase_name(GuardPhase phase) {
    switch (phase) {
    case GUARD_ARMED: return "armed";
    case GUARD_RUNNING: return "running";
    case GUARD_PAUSED: return "paused";
    case GUARD_EXPIRING: return "expiring";
    default: return "idle";
    }
}

void guard_format_duration(int minutes, char *out, size_t cap) {
    if (!out || !cap) return;
    int hours = minutes / 60;
    int mins = minutes % 60;
    if (hours > 0 && mins > 0) snprintf(out, cap, "%dh %dm", hours, mins);
    else if (hours > 0) snprintf(out, cap, "%dh", hours);
    else snprintf(out, cap, "%d min", mins);
}

static bool valid_defaults(const GuardDefaults *d) {
    return d && d->default_minutes >= 1 && d->default_minutes <= 720 &&
           (d->default_mode == GUARD_MODE_IN_GAME || d->default_mode == GUARD_MODE_SESSION) &&
           (d->default_scope == GUARD_SCOPE_SESSION || d->default_scope == GUARD_SCOPE_DAILY) &&
           (d->power_action == GUARD_POWER_TURN_OFF || d->power_action == GUARD_POWER_REST_MODE ||
            d->power_action == GUARD_POWER_NONE);
}

static void save_state_locked(const GuardEngine *e) {
    if (e->state_dir[0]) (void)guard_state_save(e->state_dir, &e->state.defaults);
}

static void send_notification(const GuardPlatform *plat, const char *msg) {
    if (plat && plat->notify && msg && *msg) (void)plat->notify(plat->userdata, msg);
}

static void probe_current_game(const GuardPlatform *plat, GuardGameProbe *out) {
    memset(out, 0, sizeof *out);
    if (plat && plat->probe_game) (void)plat->probe_game(plat->userdata, out);
}

void guard_unix_to_date(int64_t unix_sec, char out[16]) {
    if (!out) return;
    int64_t days = unix_sec >= 0 ? unix_sec / 86400LL : (unix_sec - 86399LL) / 86400LL;
    int64_t z = days + 719468LL;
    int64_t era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    int64_t doe = z - era * 146097LL;
    int64_t yoe = (doe - doe / 1460LL + doe / 36524LL - doe / 146096LL) / 365LL;
    int64_t doy = doe - (365LL * yoe + yoe / 4LL - yoe / 100LL);
    int64_t mp = (5LL * doy + 2LL) / 153LL;
    int64_t day = doy - (153LL * mp + 2LL) / 5LL + 1LL;
    int64_t month = mp < 10LL ? mp + 3LL : mp - 9LL;
    int64_t year = yoe + era * 400LL + (month <= 2LL ? 1LL : 0LL);
    snprintf(out, 16, "%04lld-%02lld-%02lld",
             (long long)year, (long long)month, (long long)day);
}

static void current_date_str(const GuardPlatform *plat, char out[16]) {
    if (plat && plat->today_date && plat->today_date(plat->userdata, out) == 0 && out[0]) return;
    guard_unix_to_date((int64_t)time(NULL), out);
}

static bool sync_daily_rollover_locked(GuardEngine *e, const char *today) {
    GuardDefaults *d = &e->state.defaults;
    if (strcmp(d->budget_date, today) != 0) {
        copy_str(d->budget_date, sizeof d->budget_date, today);
        d->used_today_seconds = 0;
        return true;
    }
    return false;
}

static int compute_daily_remaining_locked(const GuardEngine *e) {
    int limit = e->state.defaults.default_minutes * 60;
    int rem = limit - e->state.defaults.used_today_seconds;
    return rem > 0 ? rem : 0;
}

static bool pin_ok_locked(const GuardEngine *e, const char *pin) {
    const GuardDefaults *d = &e->state.defaults;
    if (!d->parental_enabled) return true;
    if (!pin || !*pin) return false;
    char computed[65];
    guard_pin_hash(d->pin_salt, pin, computed);
    return guard_constant_time_eq(computed, d->pin_hash);
}

static const char *power_action_phrase(GuardPowerAction action) {
    switch (action) {
    case GUARD_POWER_TURN_OFF: return "turning off PS4";
    case GUARD_POWER_REST_MODE: return "entering Rest Mode";
    default: return "closing game";
    }
}

/* Evaluates 5m, 1m, and 15s warning thresholds into pending_msgs[] under lock. */
static void check_warnings_locked(GuardEngine *e, char msgs[3][256], int *msg_count) {
    GuardSnapshot *s = &e->state;
    *msg_count = 0;
    if (s->remaining_seconds <= 0) return;

    if (!s->warned_5m && s->remaining_seconds <= 300) {
        s->warned_5m = true;
        if (s->remaining_seconds > 60) {
            int mins = (s->remaining_seconds + 59) / 60;
            if (s->remaining_seconds >= 270) {
                snprintf(msgs[(*msg_count)++], 256,
                         "Playtime Guard: 5 minutes left! Save your game.");
            } else {
                snprintf(msgs[(*msg_count)++], 256,
                         "Playtime Guard: %d minute%s left! Save your game.",
                         mins, mins == 1 ? "" : "s");
            }
        }
    }

    if (!s->warned_1m && s->remaining_seconds <= 60) {
        s->warned_1m = true;
        if (s->defaults.warn_extra && s->remaining_seconds > 15) {
            snprintf(msgs[(*msg_count)++], 256,
                     "Playtime Guard: 1 minute left! Save your progress now.");
        }
    }

    if (!s->warned_15s && s->remaining_seconds <= 15) {
        s->warned_15s = true;
        if (s->defaults.warn_extra) {
            if (s->defaults.power_action == GUARD_POWER_TURN_OFF) {
                snprintf(msgs[(*msg_count)++], 256,
                         "Playtime Guard: 15 seconds left! Closing game and turning off PS4.");
            } else if (s->defaults.power_action == GUARD_POWER_REST_MODE) {
                snprintf(msgs[(*msg_count)++], 256,
                         "Playtime Guard: 15 seconds left! Closing game and entering Rest Mode.");
            } else {
                snprintf(msgs[(*msg_count)++], 256,
                         "Playtime Guard: 15 seconds left! Closing game soon.");
            }
        }
    }
}

static int start_internal(GuardEngine *engine, int minutes, GuardMode mode, GuardScope scope,
                          bool from_boot, int64_t now_ms, char *err, size_t err_cap) {
    if (!engine || minutes < 1 || minutes > 720 ||
        (mode != GUARD_MODE_IN_GAME && mode != GUARD_MODE_SESSION) ||
        (scope != GUARD_SCOPE_SESSION && scope != GUARD_SCOPE_DAILY)) {
        copy_str(err, err_cap, "Limit must be between 1 and 720 minutes.");
        return 400;
    }

    GuardGameProbe probe;
    probe_current_game(&engine->platform, &probe);
    char today[16];
    current_date_str(&engine->platform, today);

    char start_msg[256] = {0};
    char warn_msgs[3][256];
    int warn_count = 0;

    pthread_mutex_lock(&engine->mutex);
    if (engine->state.phase == GUARD_EXPIRING) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, "Playtime limit is already expiring.");
        return 409;
    }

    GuardSnapshot *s = &engine->state;
    (void)sync_daily_rollover_locked(engine, today);
    s->defaults.default_minutes = minutes;
    s->defaults.default_mode = mode;
    s->defaults.default_scope = scope;
    s->mode = mode;
    s->scope = scope;
    s->limit_seconds = minutes * 60;

    bool daily_exhausted = false;
    if (scope == GUARD_SCOPE_DAILY) {
        int avail = compute_daily_remaining_locked(engine);
        if (avail <= 0) {
            daily_exhausted = true;
            /* Brief grace window so a parent can open Settings before enforcement when in-game. */
            s->remaining_seconds = 15;
            s->warned_5m = true;
            s->warned_1m = true;
            s->warned_15s = true;
        } else {
            s->remaining_seconds = avail;
            s->warned_5m = false;
            s->warned_1m = false;
            s->warned_15s = false;
        }
        s->daily_remaining_seconds = avail;
    } else {
        s->remaining_seconds = minutes * 60;
        s->daily_remaining_seconds = compute_daily_remaining_locked(engine);
        s->warned_5m = false;
        s->warned_1m = false;
        s->warned_15s = false;
    }

    s->last_tick_ms = now_ms;
    s->accum_ms = 0;
    s->last_persist_ms = now_ms;
    s->expired_notified = false;
    s->last_error[0] = '\0';
    s->game = probe;

    bool counting = (mode == GUARD_MODE_SESSION && !daily_exhausted) || (probe.has_game && probe.active);
    if (from_boot && daily_exhausted && mode == GUARD_MODE_SESSION) {
        /* Give 60s on boot before session-mode daily enforcement so parent can adjust. */
        s->remaining_seconds = 60;
        counting = true;
    }
    s->phase = counting ? GUARD_RUNNING : GUARD_ARMED;

    char dur[32];
    guard_format_duration((s->remaining_seconds + 59) / 60, dur, sizeof dur);
    if (daily_exhausted) {
        snprintf(start_msg, sizeof start_msg,
                 "Playtime Guard: Daily limit already reached today! Closing in %ds.",
                 s->remaining_seconds);
    } else if (scope == GUARD_SCOPE_DAILY) {
        snprintf(start_msg, sizeof start_msg,
                 "Playtime Guard: %s remaining today (%s).",
                 dur, mode == GUARD_MODE_IN_GAME ? "In-Game" : "Session");
    } else {
        snprintf(start_msg, sizeof start_msg,
                 mode == GUARD_MODE_IN_GAME
                     ? "Playtime Guard: %s limit started (counts while in-game)."
                     : "Playtime Guard: %s session limit started.",
                 dur);
    }

    if (counting && s->remaining_seconds <= 300 && !daily_exhausted) {
        check_warnings_locked(engine, warn_msgs, &warn_count);
    }
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);

    send_notification(&engine->platform, start_msg);
    for (int i = 0; i < warn_count; i++) send_notification(&engine->platform, warn_msgs[i]);
    return 200;
}

void guard_engine_init(GuardEngine *engine, const GuardPlatform *platform, const char *state_dir,
                       const char *system_root, int64_t now_ms) {
    memset(engine, 0, sizeof *engine);
    pthread_mutex_init(&engine->mutex, NULL);
    if (platform) engine->platform = *platform;
    if (state_dir) copy_str(engine->state_dir, sizeof engine->state_dir, state_dir);
    if (system_root) copy_str(engine->system_root, sizeof engine->system_root, system_root);

    engine->state.defaults.default_minutes = 60;
    engine->state.defaults.default_mode = GUARD_MODE_IN_GAME;
    engine->state.defaults.default_scope = GUARD_SCOPE_SESSION;
    engine->state.defaults.power_action = GUARD_POWER_TURN_OFF;
    engine->state.defaults.warn_extra = true;
    engine->state.defaults.close_game = true;
    engine->state.defaults.start_with_system = false;

    if (engine->state_dir[0]) {
        GuardDefaults loaded = engine->state.defaults;
        if (guard_state_load(engine->state_dir, &loaded) == 0 && valid_defaults(&loaded)) {
            engine->state.defaults = loaded;
        }
    }

    char today[16];
    current_date_str(&engine->platform, today);
    if (sync_daily_rollover_locked(engine, today)) {
        save_state_locked(engine);
    }

    engine->state.mode = engine->state.defaults.default_mode;
    engine->state.scope = engine->state.defaults.default_scope;
    engine->state.daily_remaining_seconds = compute_daily_remaining_locked(engine);
    engine->state.shutdown_available =
        engine->platform.shutdown_available ? engine->platform.shutdown_available(engine->platform.userdata) : false;
    engine->state.rest_available =
        engine->platform.rest_mode_available ? engine->platform.rest_mode_available(engine->platform.userdata) : false;
    guard_autorun_status(engine->system_root, &engine->state.autorun_available,
                         &engine->state.autorun_enabled);
    probe_current_game(&engine->platform, &engine->state.game);

    /* When remote.json exists the admin server owns sessions.  Do not auto-arm a
       local timer at boot: the engine stays idle until the server sends "start". */
    bool auto_arm_on_boot = engine->state.defaults.start_with_system;
#ifndef PGUARD_DESKTOP
    if (auto_arm_on_boot && guard_remote_config_exists()) auto_arm_on_boot = false;
#endif
    if (auto_arm_on_boot) {
        char ignored[192] = {0};
        (void)start_internal(engine, engine->state.defaults.default_minutes,
                             engine->state.defaults.default_mode,
                             engine->state.defaults.default_scope, true, now_ms, ignored,
                             sizeof ignored);
    }
}

void guard_engine_destroy(GuardEngine *engine) {
    if (!engine) return;
    pthread_mutex_destroy(&engine->mutex);
}

int guard_engine_start(GuardEngine *engine, int minutes, GuardMode mode, GuardScope scope,
                       const char *pin, int64_t now_ms, char *err, size_t err_cap) {
    if (!engine) return 400;
    pthread_mutex_lock(&engine->mutex);
    bool allowed = pin_ok_locked(engine, pin);
    pthread_mutex_unlock(&engine->mutex);
    if (!allowed) {
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }
    return start_internal(engine, minutes, mode, scope, false, now_ms, err, err_cap);
}

int guard_engine_extend(GuardEngine *engine, int add_minutes, const char *pin, int64_t now_ms,
                        char *err, size_t err_cap) {
    if (!engine || add_minutes < 1 || add_minutes > 240) {
        copy_str(err, err_cap, "Extension must be between 1 and 240 minutes.");
        return 400;
    }

    char msg[256] = {0};
    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }

    GuardSnapshot *s = &engine->state;
    if (s->phase != GUARD_ARMED && s->phase != GUARD_RUNNING && s->phase != GUARD_PAUSED) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, "No active timer to extend.");
        return 409;
    }

    int added = add_minutes * 60;
    int max_sec = 720 * 60;
    if (s->remaining_seconds + added > max_sec) s->remaining_seconds = max_sec;
    else s->remaining_seconds += added;
    if (s->remaining_seconds > s->limit_seconds) s->limit_seconds = s->remaining_seconds;
    if (s->scope == GUARD_SCOPE_DAILY) {
        /* Refund used_today_seconds so extra time granted by parent stays valid across reboots. */
        if (s->defaults.used_today_seconds > added) s->defaults.used_today_seconds -= added;
        else s->defaults.used_today_seconds = 0;
        s->daily_remaining_seconds = compute_daily_remaining_locked(engine);
        save_state_locked(engine);
    }
    s->last_tick_ms = now_ms;

    if (s->remaining_seconds > 300) s->warned_5m = false;
    if (s->remaining_seconds > 60) s->warned_1m = false;
    if (s->remaining_seconds > 15) s->warned_15s = false;

    snprintf(msg, sizeof msg, "Playtime Guard: Added %d minutes (%d min left).",
             add_minutes, (s->remaining_seconds + 59) / 60);
    pthread_mutex_unlock(&engine->mutex);

    send_notification(&engine->platform, msg);
    return 200;
}

int guard_engine_toggle_pause(GuardEngine *engine, const char *pin, int64_t now_ms, char *err,
                              size_t err_cap) {
    if (!engine) return 400;
    GuardGameProbe probe;
    probe_current_game(&engine->platform, &probe);

    char msg[256] = {0};
    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }

    GuardSnapshot *s = &engine->state;
    if (s->phase == GUARD_IDLE || s->phase == GUARD_EXPIRING) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, "No active timer to pause or resume.");
        return 409;
    }
    s->game = probe;
    s->last_tick_ms = now_ms;
    s->accum_ms = 0;
    if (s->phase == GUARD_PAUSED) {
        bool counting = (s->mode == GUARD_MODE_SESSION) || (probe.has_game && probe.active);
        s->phase = counting ? GUARD_RUNNING : GUARD_ARMED;
        copy_str(msg, sizeof msg, "Playtime Guard: Timer resumed.");
    } else {
        s->phase = GUARD_PAUSED;
        copy_str(msg, sizeof msg, "Playtime Guard: Timer paused.");
    }
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);

    send_notification(&engine->platform, msg);
    return 200;
}

int guard_engine_cancel(GuardEngine *engine, const char *pin, char *err, size_t err_cap) {
    if (!engine) return 400;
    bool was_active = false;

    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }

    GuardSnapshot *s = &engine->state;
    if (s->phase == GUARD_EXPIRING) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, "Shutdown is already in progress.");
        return 409;
    }
    was_active = (s->phase != GUARD_IDLE);
    s->phase = GUARD_IDLE;
    s->limit_seconds = 0;
    s->remaining_seconds = 0;
    s->accum_ms = 0;
    s->warned_5m = false;
    s->warned_1m = false;
    s->warned_15s = false;
    s->expired_notified = false;
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);

    if (was_active) send_notification(&engine->platform, "Playtime Guard: Playtime limit cancelled.");
    return 200;
}

int guard_engine_close_game(GuardEngine *engine, char *err, size_t err_cap) {
    if (!engine) return 400;
    GuardGameProbe probe;
    memset(&probe, 0, sizeof probe);
    probe_current_game(&engine->platform, &probe);
    if (!probe.has_game || probe.app_id <= 0) {
        copy_str(err, err_cap, "No running game to close.");
        return 404;
    }
    if (!engine->platform.kill_game) {
        copy_str(err, err_cap, "Close game unavailable.");
        return 501;
    }
    int rc = engine->platform.kill_game(engine->platform.userdata, probe.app_id);
    if (rc < 0) {
        copy_str(err, err_cap, "Could not close the running game.");
        return 500;
    }
    return 200;
}

int guard_engine_set_defaults(GuardEngine *engine, const GuardDefaults *defaults, const char *pin,
                              int64_t now_ms, char *err, size_t err_cap) {
    if (!engine || !valid_defaults(defaults)) {
        copy_str(err, err_cap, "Invalid settings values.");
        return 400;
    }

    char today[16];
    current_date_str(&engine->platform, today);

    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }

    bool prev_start_sys = engine->state.defaults.start_with_system;
    bool want_start_sys = defaults->start_with_system;
    char sys_root[512], state_dir[512];
    copy_str(sys_root, sizeof sys_root, engine->system_root);
    copy_str(state_dir, sizeof state_dir, engine->state_dir);
    pthread_mutex_unlock(&engine->mutex);

    if (want_start_sys != prev_start_sys && sys_root[0] != '\0') {
        /* Test sandbox with explicit system_root */
        char ar_err[192] = {0};
        int arc = guard_autorun_set(sys_root, state_dir, want_start_sys, ar_err, sizeof ar_err);
        if (arc != 0) {
            copy_str(err, err_cap, ar_err);
            return arc;
        }
    } else if (want_start_sys != prev_start_sys) {
        bool ar_avail = false, ar_en = false;
        guard_autorun_status(sys_root, &ar_avail, &ar_en);
        if (ar_avail) {
            char ar_err[192] = {0};
            int arc = guard_autorun_set(sys_root, state_dir, want_start_sys, ar_err, sizeof ar_err);
            if (arc != 0) {
                copy_str(err, err_cap, ar_err);
                return arc;
            }
        } else if (want_start_sys) {
            /* Keep start_with_system flag enabled in state.json even if /data/GoldHEN isn't present. */
        }
    }

    pthread_mutex_lock(&engine->mutex);
    GuardDefaults merged = engine->state.defaults;
    merged.default_minutes = defaults->default_minutes;
    merged.default_mode = defaults->default_mode;
    merged.default_scope = defaults->default_scope;
    merged.power_action = defaults->power_action;
    merged.warn_extra = defaults->warn_extra;
    merged.close_game = defaults->close_game;
    merged.start_with_system = defaults->start_with_system;
    engine->state.defaults = merged;
    (void)sync_daily_rollover_locked(engine, today);
    engine->state.daily_remaining_seconds = compute_daily_remaining_locked(engine);
    engine->state.last_persist_ms = now_ms;
    guard_autorun_status(engine->system_root, &engine->state.autorun_available,
                         &engine->state.autorun_enabled);
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);
    return 200;
}

int guard_engine_verify_pin(GuardEngine *engine, const char *pin, char *err, size_t err_cap) {
    if (!engine) return 400;
    pthread_mutex_lock(&engine->mutex);
    bool ok = pin_ok_locked(engine, pin);
    pthread_mutex_unlock(&engine->mutex);
    if (!ok) {
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }
    return 200;
}

int guard_engine_enable_parental(GuardEngine *engine, const char *current_pin, const char *new_pin,
                                 char *err, size_t err_cap) {
    if (!engine || !guard_valid_pin_format(new_pin)) {
        copy_str(err, err_cap, "PIN must be 4 to 8 digits.");
        return 400;
    }

    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, current_pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap,
                 (current_pin && *current_pin) ? "Incorrect current PIN." : "Current PIN required.");
        return 403;
    }

    guard_generate_salt(engine->state.defaults.pin_salt);
    guard_pin_hash(engine->state.defaults.pin_salt, new_pin, engine->state.defaults.pin_hash);
    engine->state.defaults.parental_enabled = true;
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);
    return 200;
}

int guard_engine_disable_parental(GuardEngine *engine, const char *pin, char *err, size_t err_cap) {
    if (!engine) return 400;
    pthread_mutex_lock(&engine->mutex);
    if (!pin_ok_locked(engine, pin)) {
        pthread_mutex_unlock(&engine->mutex);
        copy_str(err, err_cap, (pin && *pin) ? "Incorrect Parental PIN." : "Parental PIN required.");
        return 403;
    }
    engine->state.defaults.parental_enabled = false;
    engine->state.defaults.pin_salt[0] = '\0';
    engine->state.defaults.pin_hash[0] = '\0';
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);
    return 200;
}

int guard_engine_test_notify(GuardEngine *engine, char *err, size_t err_cap) {
    if (!engine || !engine->platform.notify) {
        copy_str(err, err_cap, "Notification service unavailable.");
        return 503;
    }
    int rc = engine->platform.notify(engine->platform.userdata,
                                     "Playtime Guard: Test alert — warnings are working!");
    if (rc < 0) {
        copy_str(err, err_cap, "Failed to send PS4 notification.");
        return 500;
    }
    return 200;
}

void guard_engine_tick(GuardEngine *engine, int64_t now_ms) {
    if (!engine) return;

    GuardGameProbe probe;
    probe_current_game(&engine->platform, &probe);
    bool shut_avail =
        engine->platform.shutdown_available ? engine->platform.shutdown_available(engine->platform.userdata) : false;
    bool rest_avail =
        engine->platform.rest_mode_available ? engine->platform.rest_mode_available(engine->platform.userdata) : false;
    char today[16];
    current_date_str(&engine->platform, today);

    char warn_msgs[3][256];
    int warn_count = 0;
    char expire_msg[256] = {0};
    bool do_expire = false;
    bool do_close = false;
    GuardPowerAction power_action = GUARD_POWER_NONE;
    int32_t kill_app_id = 0;

    pthread_mutex_lock(&engine->mutex);
    GuardSnapshot *s = &engine->state;
    s->game = probe;
    s->shutdown_available = shut_avail;
    s->rest_available = rest_avail;

    if (sync_daily_rollover_locked(engine, today)) {
        if ((s->phase == GUARD_ARMED || s->phase == GUARD_RUNNING || s->phase == GUARD_PAUSED) &&
            s->scope == GUARD_SCOPE_DAILY) {
            s->limit_seconds = s->defaults.default_minutes * 60;
            s->remaining_seconds = s->limit_seconds;
            s->warned_5m = false;
            s->warned_1m = false;
            s->warned_15s = false;
        }
        save_state_locked(engine);
    }

    if (s->phase == GUARD_ARMED || s->phase == GUARD_RUNNING) {
        bool was_counting = (s->phase == GUARD_RUNNING);
        bool counting = (s->mode == GUARD_MODE_SESSION) || (probe.has_game && probe.active);
        s->phase = counting ? GUARD_RUNNING : GUARD_ARMED;

        int64_t delta_ms = now_ms - s->last_tick_ms;
        if (delta_ms < 0) delta_ms = 0;
        if (delta_ms > 10000) delta_ms = 10000;
        s->last_tick_ms = now_ms;

        if (counting && s->remaining_seconds > 0) {
            s->accum_ms += delta_ms;
            int elapsed_secs = 0;
            while (s->accum_ms >= 1000 && s->remaining_seconds > 0) {
                s->accum_ms -= 1000;
                s->remaining_seconds--;
                elapsed_secs++;
                if (s->scope == GUARD_SCOPE_DAILY) {
                    s->defaults.used_today_seconds++;
                }
            }
            if (elapsed_secs > 0 && s->scope == GUARD_SCOPE_DAILY &&
                now_ms - s->last_persist_ms >= 15000) {
                s->last_persist_ms = now_ms;
                save_state_locked(engine);
            }
            check_warnings_locked(engine, warn_msgs, &warn_count);
        } else if (!counting) {
            s->accum_ms = 0;
            if (was_counting && s->scope == GUARD_SCOPE_DAILY) {
                s->last_persist_ms = now_ms;
                save_state_locked(engine);
            }
        }

        if (s->remaining_seconds <= 0) {
            s->remaining_seconds = 0;
            s->phase = GUARD_EXPIRING;
            if (!s->expired_notified) {
                s->expired_notified = true;
                do_expire = true;
                do_close = s->defaults.close_game;
                power_action = s->defaults.power_action;
                kill_app_id = probe.has_game ? probe.app_id : 0;
                if (do_close && power_action != GUARD_POWER_NONE) {
                    snprintf(expire_msg, sizeof expire_msg,
                             "Playtime Guard: Time's up! Closing game and %s.",
                             power_action_phrase(power_action));
                } else if (power_action == GUARD_POWER_TURN_OFF) {
                    copy_str(expire_msg, sizeof expire_msg,
                             "Playtime Guard: Time's up! Turning off PS4.");
                } else if (power_action == GUARD_POWER_REST_MODE) {
                    copy_str(expire_msg, sizeof expire_msg,
                             "Playtime Guard: Time's up! Entering Rest Mode.");
                } else if (do_close) {
                    copy_str(expire_msg, sizeof expire_msg,
                             "Playtime Guard: Time's up! Closing game.");
                } else {
                    copy_str(expire_msg, sizeof expire_msg, "Playtime Guard: Time's up!");
                }
            }
            save_state_locked(engine);
        }
    }
    s->daily_remaining_seconds = compute_daily_remaining_locked(engine);
    pthread_mutex_unlock(&engine->mutex);

    for (int i = 0; i < warn_count; i++) send_notification(&engine->platform, warn_msgs[i]);

    if (!do_expire) return;

    send_notification(&engine->platform, expire_msg);

    char action_error[192] = {0};
    if (do_close) {
        GuardGameProbe latest;
        probe_current_game(&engine->platform, &latest);
        int32_t target = latest.has_game ? latest.app_id : kill_app_id;
        if (target > 0 && engine->platform.kill_game) {
            if (engine->platform.kill_game(engine->platform.userdata, target) < 0) {
                copy_str(action_error, sizeof action_error, "Could not close the running game.");
            }
        }
    }

    if (power_action == GUARD_POWER_TURN_OFF) {
        if (!engine->platform.shutdown || engine->platform.shutdown(engine->platform.userdata) < 0) {
            copy_str(action_error, sizeof action_error, "PS4 Turn Off failed.");
            send_notification(&engine->platform,
                              "Playtime Guard: Could not turn off PS4 automatically.");
        }
    } else if (power_action == GUARD_POWER_REST_MODE) {
        if (!engine->platform.rest_mode || engine->platform.rest_mode(engine->platform.userdata) < 0) {
            copy_str(action_error, sizeof action_error, "PS4 Rest Mode failed.");
            send_notification(&engine->platform,
                              "Playtime Guard: Could not enter Rest Mode automatically.");
        }
    }

    pthread_mutex_lock(&engine->mutex);
    GuardSnapshot *end = &engine->state;
    end->phase = GUARD_IDLE;
    end->limit_seconds = 0;
    end->remaining_seconds = 0;
    end->accum_ms = 0;
    end->warned_5m = false;
    end->warned_1m = false;
    end->warned_15s = false;
    end->expired_notified = false;
    end->daily_remaining_seconds = compute_daily_remaining_locked(engine);
    if (action_error[0]) copy_str(end->last_error, sizeof end->last_error, action_error);
    save_state_locked(engine);
    pthread_mutex_unlock(&engine->mutex);
}

void guard_engine_snapshot(GuardEngine *engine, GuardSnapshot *out) {
    if (!engine || !out) return;
    pthread_mutex_lock(&engine->mutex);
    *out = engine->state;
    pthread_mutex_unlock(&engine->mutex);
}
