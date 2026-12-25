/* Playtime Guard for PS4 - Shared types and interfaces for the background service.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PGUARD_GUARD_H
#define PGUARD_GUARD_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PGUARD_VERSION "1.1.0"
#define PGUARD_PORT 34288
#define PGUARD_TV_TITLE_ID "PTGD00001"
#define PGUARD_DEFAULT_STATE_DIR "/data/playtime-guard"
#define PGUARD_ELFLDR_PORT 9021
#define PGUARD_GOLDHEN_PORT 9090

typedef enum {
    GUARD_MODE_IN_GAME = 0,
    GUARD_MODE_SESSION = 1
} GuardMode;

typedef enum {
    GUARD_SCOPE_SESSION = 0,
    GUARD_SCOPE_DAILY = 1
} GuardScope;

typedef enum {
    GUARD_POWER_TURN_OFF = 0,
    GUARD_POWER_REST_MODE = 1,
    GUARD_POWER_NONE = 2
} GuardPowerAction;

typedef enum {
    GUARD_IDLE = 0,
    GUARD_ARMED = 1,
    GUARD_RUNNING = 2,
    GUARD_PAUSED = 3,
    GUARD_EXPIRING = 4
} GuardPhase;

typedef struct {
    bool has_game;
    bool active; /* false when suspended on the PS4 Home Screen */
    int32_t app_id;
    char title_id[16];
} GuardGameProbe;

typedef struct {
    int (*probe_game)(void *userdata, GuardGameProbe *out);
    int (*notify)(void *userdata, const char *message);
    int (*kill_game)(void *userdata, int32_t app_id);
    int (*shutdown)(void *userdata);
    int (*rest_mode)(void *userdata);
    bool (*shutdown_available)(void *userdata);
    bool (*rest_mode_available)(void *userdata);
    int (*today_date)(void *userdata, char out[16]);
    void *userdata;
} GuardPlatform;

typedef struct {
    int default_minutes;
    GuardMode default_mode;
    GuardScope default_scope;
    GuardPowerAction power_action;
    bool warn_extra;        /* 1-minute and 15-second save reminders */
    bool close_game;        /* Close active game when time expires */
    bool start_with_system; /* Auto-start with GoldHEN + auto-arm timer on boot */
    bool parental_enabled;
    char pin_salt[17];
    char pin_hash[65];
    char budget_date[16];
    int used_today_seconds;
} GuardDefaults;

typedef struct {
    GuardPhase phase;
    GuardMode mode;
    GuardScope scope;
    int limit_seconds;
    int remaining_seconds;
    int daily_remaining_seconds;
    int64_t last_tick_ms;
    int64_t accum_ms;
    int64_t last_persist_ms;
    bool warned_5m;
    bool warned_1m;
    bool warned_15s;
    bool expired_notified;
    bool shutdown_available;
    bool rest_available;
    bool autorun_available;
    bool autorun_enabled;
    GuardDefaults defaults;
    GuardGameProbe game;
    char last_error[192];
} GuardSnapshot;

typedef struct {
    pthread_mutex_t mutex;
    GuardPlatform platform;
    GuardSnapshot state;
    char state_dir[512];
    char system_root[512];
    atomic_bool stopping;
} GuardEngine;

const char *guard_mode_name(GuardMode mode);
bool guard_mode_parse(const char *s, GuardMode *out);
const char *guard_scope_name(GuardScope scope);
bool guard_scope_parse(const char *s, GuardScope *out);
const char *guard_power_name(GuardPowerAction action);
bool guard_power_parse(const char *s, GuardPowerAction *out);
const char *guard_phase_name(GuardPhase phase);
void guard_format_duration(int minutes, char *out, size_t cap);
void guard_unix_to_date(int64_t unix_sec, char out[16]);

void guard_engine_init(GuardEngine *engine, const GuardPlatform *platform, const char *state_dir,
                       const char *system_root, int64_t now_ms);
void guard_engine_destroy(GuardEngine *engine);

int guard_engine_start(GuardEngine *engine, int minutes, GuardMode mode, GuardScope scope,
                       const char *pin, int64_t now_ms, char *err, size_t err_cap);
int guard_engine_extend(GuardEngine *engine, int add_minutes, const char *pin, int64_t now_ms,
                        char *err, size_t err_cap);
int guard_engine_toggle_pause(GuardEngine *engine, const char *pin, int64_t now_ms, char *err,
                              size_t err_cap);
int guard_engine_cancel(GuardEngine *engine, const char *pin, char *err, size_t err_cap);
int guard_engine_close_game(GuardEngine *engine, char *err, size_t err_cap);
int guard_engine_set_defaults(GuardEngine *engine, const GuardDefaults *defaults, const char *pin,
                              int64_t now_ms, char *err, size_t err_cap);
int guard_engine_verify_pin(GuardEngine *engine, const char *pin, char *err, size_t err_cap);
int guard_engine_enable_parental(GuardEngine *engine, const char *current_pin, const char *new_pin,
                                 char *err, size_t err_cap);
int guard_engine_disable_parental(GuardEngine *engine, const char *pin, char *err, size_t err_cap);
int guard_engine_test_notify(GuardEngine *engine, char *err, size_t err_cap);

void guard_engine_tick(GuardEngine *engine, int64_t now_ms);
void guard_engine_snapshot(GuardEngine *engine, GuardSnapshot *out);

/* Persistence (service/state_io.c) */
int guard_state_load(const char *state_dir, GuardDefaults *defaults);
int guard_state_save(const char *state_dir, const GuardDefaults *defaults);

/* GoldHEN AutoRun & runtime sync (service/autoboot.c) */
void guard_autoboot_sync(const char *state_dir);
void guard_autorun_status(const char *system_root, bool *available, bool *enabled);
int guard_autorun_set(const char *system_root, const char *state_dir, bool enable, char *err,
                      size_t err_cap);
bool guard_goldhen_ini_has_entry(const char *ini, size_t len);
int guard_goldhen_ini_edit(const char *ini, size_t len, bool enable, char **out, size_t *out_len);

/* Loopback HTTP API (service/http_api.c) */
int guard_http_bind(uint16_t port);
int guard_http_serve(int srv, GuardEngine *engine, int (*monotonic_ms_fn)(int64_t *));
int guard_http_run(GuardEngine *engine, uint16_t port, int (*monotonic_ms_fn)(int64_t *));

/* Platform implementations */
void guard_ps4_platform(GuardPlatform *out);
void guard_trace(const char *fmt, ...);

#endif
