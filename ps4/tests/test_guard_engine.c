/* Playtime Guard for PS4 - Unit tests for countdown state machine and persistence.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    bool has_game;
    bool active;
    int32_t app_id;
    char title_id[16];
    bool shutdown_avail;
    bool rest_avail;
    char today[16];
    char notifications[16][256];
    int notify_count;
    int kill_calls;
    int32_t last_killed_app;
    int shutdown_calls;
    int rest_calls;
} MockPlat;

static int mock_probe(void *ud, GuardGameProbe *out) {
    MockPlat *m = (MockPlat *)ud;
    memset(out, 0, sizeof *out);
    out->has_game = m->has_game;
    out->active = m->active;
    out->app_id = m->app_id;
    snprintf(out->title_id, sizeof out->title_id, "%s", m->title_id);
    return 0;
}

static int mock_notify(void *ud, const char *msg) {
    MockPlat *m = (MockPlat *)ud;
    if (m->notify_count < 16) {
        snprintf(m->notifications[m->notify_count++], 256, "%s", msg);
    }
    return 0;
}

static int mock_kill(void *ud, int32_t app_id) {
    MockPlat *m = (MockPlat *)ud;
    m->kill_calls++;
    m->last_killed_app = app_id;
    m->has_game = false;
    m->active = false;
    return 0;
}

static int mock_shutdown(void *ud) {
    MockPlat *m = (MockPlat *)ud;
    m->shutdown_calls++;
    return 0;
}

static int mock_rest_mode(void *ud) {
    MockPlat *m = (MockPlat *)ud;
    m->rest_calls++;
    return 0;
}

static bool mock_shut_avail(void *ud) {
    return ((MockPlat *)ud)->shutdown_avail;
}

static bool mock_rest_avail(void *ud) {
    return ((MockPlat *)ud)->rest_avail;
}

static int mock_today(void *ud, char out[16]) {
    MockPlat *m = (MockPlat *)ud;
    snprintf(out, 16, "%s", m->today[0] ? m->today : "2026-12-04");
    return 0;
}

static GuardPlatform make_platform(MockPlat *m) {
    memset(m, 0, sizeof *m);
    m->shutdown_avail = true;
    m->rest_avail = true;
    snprintf(m->today, sizeof m->today, "2026-12-04");
    GuardPlatform p = {
        .probe_game = mock_probe,
        .notify = mock_notify,
        .kill_game = mock_kill,
        .shutdown = mock_shutdown,
        .rest_mode = mock_rest_mode,
        .shutdown_available = mock_shut_avail,
        .rest_mode_available = mock_rest_avail,
        .today_date = mock_today,
        .userdata = m
    };
    return p;
}

static void make_subdir(char *out, size_t cap, const char *base, const char *name) {
    snprintf(out, cap, "%s/%s", base, name);
    mkdir(out, 0755);
}

static void write_text_file(const char *path, const char *content) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(content, 1, strlen(content), f) == strlen(content));
    fclose(f);
}

static void step_seconds(GuardEngine *e, int64_t *now_ms, int seconds) {
    for (int i = 0; i < seconds; i++) {
        *now_ms += 1000;
        guard_engine_tick(e, *now_ms);
    }
}

static void test_in_game_full_lifecycle(const char *root) {
    char dir[256];
    make_subdir(dir, sizeof dir, root, "lifecycle");
    MockPlat m;
    GuardPlatform p = make_platform(&m);
    GuardEngine e;
    guard_engine_init(&e, &p, dir, root, 10000);

    int64_t t = 10000;
    char err[192] = {0};
    assert(guard_engine_start(&e, 10, GUARD_MODE_IN_GAME, GUARD_SCOPE_SESSION, NULL, t, err,
                              sizeof err) == 200);

    GuardSnapshot snap;
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_ARMED);
    assert(snap.remaining_seconds == 600);
    assert(m.notify_count == 1);
    assert(strstr(m.notifications[0], "10 min") != NULL);

    /* Sitting on PS4 Home Screen for 30s does not drain in-game timer. */
    step_seconds(&e, &t, 30);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_ARMED);
    assert(snap.remaining_seconds == 600);

    /* Launch a game, but suspend it immediately: timer still stays armed/paused. */
    m.has_game = true;
    m.active = false;
    m.app_id = 0x1001;
    snprintf(m.title_id, sizeof m.title_id, "CUSA00419");
    step_seconds(&e, &t, 15);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_ARMED);
    assert(snap.remaining_seconds == 600);

    /* Resume game: counts down for 299s -> 301s left, no 5-min warning yet. */
    m.active = true;
    step_seconds(&e, &t, 299);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_RUNNING);
    assert(snap.remaining_seconds == 301);
    assert(!snap.warned_5m);
    assert(m.notify_count == 1);

    /* One more second -> 300s left -> fires 5-minute warning! */
    step_seconds(&e, &t, 1);
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 300);
    assert(snap.warned_5m);
    assert(m.notify_count == 2);
    assert(strstr(m.notifications[1], "5 minutes left") != NULL);

    /* Advance 240s -> 60s left -> fires 1-minute warning! */
    step_seconds(&e, &t, 240);
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 60);
    assert(snap.warned_1m);
    assert(m.notify_count == 3);
    assert(strstr(m.notifications[2], "1 minute left") != NULL);

    /* Advance 45s -> 15s left -> fires 15-second warning! */
    step_seconds(&e, &t, 45);
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 15);
    assert(snap.warned_15s);
    assert(m.notify_count == 4);
    assert(strstr(m.notifications[3], "15 seconds left") != NULL);

    /* Advance final 15s -> 0s -> notifies, kills game, shuts down PS4, resets to IDLE! */
    step_seconds(&e, &t, 15);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_IDLE);
    assert(snap.remaining_seconds == 0);
    assert(m.notify_count == 5);
    assert(strstr(m.notifications[4], "Time's up") != NULL);
    assert(m.kill_calls == 1);
    assert(m.last_killed_app == 0x1001);
    assert(m.shutdown_calls == 1);

    guard_engine_destroy(&e);
}

static void test_extend_pause_and_short_limit(const char *root) {
    char dir[256];
    make_subdir(dir, sizeof dir, root, "extend");
    MockPlat m;
    GuardPlatform p = make_platform(&m);
    m.has_game = true;
    m.active = true;
    m.app_id = 0x2002;
    snprintf(m.title_id, sizeof m.title_id, "CUSA12345");

    GuardEngine e;
    guard_engine_init(&e, &p, dir, root, 50000);

    int64_t t = 50000;
    char err[192] = {0};
    /* Start 3-minute limit: immediately notifies 3 minutes left when game is running. */
    assert(guard_engine_start(&e, 3, GUARD_MODE_IN_GAME, GUARD_SCOPE_SESSION, NULL, t, err,
                              sizeof err) == 200);
    GuardSnapshot snap;
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_RUNNING);
    assert(snap.warned_5m);
    assert(m.notify_count == 2);
    assert(strstr(m.notifications[1], "3 minutes left") != NULL);

    /* Extend by 10 minutes -> 780s -> resets warned_5m! */
    assert(guard_engine_extend(&e, 10, NULL, t, err, sizeof err) == 200);
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 780);
    assert(!snap.warned_5m);

    /* Manual pause holds countdown even while game is active. */
    assert(guard_engine_toggle_pause(&e, NULL, t, err, sizeof err) == 200);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_PAUSED);
    step_seconds(&e, &t, 20);
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 780);

    /* Cancel clears back to IDLE. */
    assert(guard_engine_cancel(&e, NULL, err, sizeof err) == 200);
    guard_engine_snapshot(&e, &snap);
    assert(snap.phase == GUARD_IDLE);
    assert(m.kill_calls == 0);
    assert(m.shutdown_calls == 0);
    assert(m.rest_calls == 0);

    guard_engine_destroy(&e);
}

static void test_session_mode_rest_mode_and_persistence(const char *root) {
    char dir[256];
    make_subdir(dir, sizeof dir, root, "session_rest");
    MockPlat m;
    GuardPlatform p = make_platform(&m);
    GuardEngine e;
    guard_engine_init(&e, &p, dir, root, 1000);

    GuardDefaults d = {
        .default_minutes = 45,
        .default_mode = GUARD_MODE_SESSION,
        .default_scope = GUARD_SCOPE_SESSION,
        .power_action = GUARD_POWER_REST_MODE,
        .warn_extra = false,
        .close_game = true,
        .start_with_system = false
    };
    char err[192] = {0};
    assert(guard_engine_set_defaults(&e, &d, NULL, 1000, err, sizeof err) == 200);
    guard_engine_destroy(&e);

    /* Re-initialize from same state directory and confirm defaults persisted. */
    GuardEngine e2;
    guard_engine_init(&e2, &p, dir, root, 2000);
    GuardSnapshot snap;
    guard_engine_snapshot(&e2, &snap);
    assert(snap.defaults.default_minutes == 45);
    assert(snap.defaults.default_mode == GUARD_MODE_SESSION);
    assert(snap.defaults.default_scope == GUARD_SCOPE_SESSION);
    assert(snap.defaults.power_action == GUARD_POWER_REST_MODE);
    assert(!snap.defaults.warn_extra);

    /* Start 2-minute session timer with no game running: still counts down! */
    int64_t t = 2000;
    assert(guard_engine_start(&e2, 2, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION, NULL, t, err,
                              sizeof err) == 200);
    step_seconds(&e2, &t, 60);
    guard_engine_snapshot(&e2, &snap);
    assert(snap.phase == GUARD_RUNNING);
    assert(snap.remaining_seconds == 60);
    /* warn_extra=false suppresses 1m and 15s warnings, keeping only 5m + expire. */
    assert(m.notify_count == 2); /* start + 2-minute warning */

    step_seconds(&e2, &t, 60);
    guard_engine_snapshot(&e2, &snap);
    assert(snap.phase == GUARD_IDLE);
    assert(m.kill_calls == 0); /* no game was running */
    assert(m.shutdown_calls == 0);
    assert(m.rest_calls == 1);

    guard_engine_destroy(&e2);
}

static void test_daily_budget_autoboot_and_rollover(const char *root) {
    char state_dir[256], sys_root[256], gh_dir[320], data_dir[320], ini_path[384], starter_src[320];
    make_subdir(state_dir, sizeof state_dir, root, "daily_state");
    make_subdir(sys_root, sizeof sys_root, root, "daily_sys");
    make_subdir(data_dir, sizeof data_dir, sys_root, "data");
    make_subdir(gh_dir, sizeof gh_dir, data_dir, "GoldHEN");
    snprintf(ini_path, sizeof ini_path, "%s/payloads.ini", gh_dir);
    write_text_file(ini_path, "[AutoRun]\n/user/data/payloads/other.elf = 1\n");
    snprintf(starter_src, sizeof starter_src, "%s/playtime_guard_starter.elf", state_dir);
    write_text_file(starter_src, "ELF_DUMMY");

    MockPlat m;
    GuardPlatform p = make_platform(&m);
    GuardEngine e;
    guard_engine_init(&e, &p, state_dir, sys_root, 1000);

    GuardDefaults d = {
        .default_minutes = 10,
        .default_mode = GUARD_MODE_IN_GAME,
        .default_scope = GUARD_SCOPE_DAILY,
        .power_action = GUARD_POWER_NONE,
        .warn_extra = true,
        .close_game = true,
        .start_with_system = true
    };
    char err[192] = {0};
    assert(guard_engine_set_defaults(&e, &d, NULL, 1000, err, sizeof err) == 200);

    int64_t t = 1000;
    assert(guard_engine_start(&e, 10, GUARD_MODE_IN_GAME, GUARD_SCOPE_DAILY, NULL, t, err,
                              sizeof err) == 200);
    m.has_game = true;
    m.active = true;
    m.app_id = 0x3003;
    snprintf(m.title_id, sizeof m.title_id, "CUSA55555");
    step_seconds(&e, &t, 240);

    GuardSnapshot snap;
    guard_engine_snapshot(&e, &snap);
    assert(snap.remaining_seconds == 360);
    assert(snap.daily_remaining_seconds == 360);
    assert(snap.defaults.used_today_seconds == 240);
    assert(snap.autorun_available && snap.autorun_enabled);
    guard_engine_destroy(&e);

    /* Reboot on same day: start_with_system auto-arms timer with remaining daily budget! */
    MockPlat m2;
    GuardPlatform p2 = make_platform(&m2);
    GuardEngine e2;
    guard_engine_init(&e2, &p2, state_dir, sys_root, 5000);
    guard_engine_snapshot(&e2, &snap);
    assert(snap.phase == GUARD_ARMED);
    assert(snap.scope == GUARD_SCOPE_DAILY);
    assert(snap.remaining_seconds == 360);
    assert(snap.defaults.used_today_seconds == 240);

    /* Launch game and exhaust the rest of today's budget. */
    m2.has_game = true;
    m2.active = true;
    m2.app_id = 0x3004;
    int64_t t2 = 5000;
    step_seconds(&e2, &t2, 360);
    guard_engine_snapshot(&e2, &snap);
    assert(snap.phase == GUARD_IDLE);
    assert(snap.daily_remaining_seconds == 0);
    assert(snap.defaults.used_today_seconds == 600);
    assert(m2.kill_calls == 1);
    assert(m2.shutdown_calls == 0);
    assert(m2.rest_calls == 0);

    /* Date rolls over to next day -> daily budget refills cleanly! */
    snprintf(m2.today, sizeof m2.today, "2026-12-05");
    step_seconds(&e2, &t2, 1);
    guard_engine_snapshot(&e2, &snap);
    assert(strcmp(snap.defaults.budget_date, "2026-12-05") == 0);
    assert(snap.defaults.used_today_seconds == 0);
    assert(snap.daily_remaining_seconds == 600);
    guard_engine_destroy(&e2);
}

static void test_parental_pin_and_ini_editor(const char *root) {
    /* First verify INI editor preserves other AutoRun entries cleanly. */
    const char *orig = "[Other]\nfoo = 1\n[AutoRun]\n/user/data/payloads/ftpsrv.elf = 1\n";
    char *added = NULL;
    size_t added_len = 0;
    assert(guard_goldhen_ini_edit(orig, strlen(orig), true, &added, &added_len) == 0);
    assert(guard_goldhen_ini_has_entry(added, added_len));
    assert(strstr(added, "/user/data/payloads/ftpsrv.elf = 1") != NULL);

    char *removed = NULL;
    size_t removed_len = 0;
    assert(guard_goldhen_ini_edit(added, added_len, false, &removed, &removed_len) == 0);
    assert(!guard_goldhen_ini_has_entry(removed, removed_len));
    assert(strstr(removed, "/user/data/payloads/ftpsrv.elf = 1") != NULL);
    free(added);
    free(removed);

    char state_dir[256];
    make_subdir(state_dir, sizeof state_dir, root, "parental_state");
    MockPlat m;
    GuardPlatform p = make_platform(&m);
    GuardEngine e;
    guard_engine_init(&e, &p, state_dir, root, 1000);

    char err[192] = {0};
    assert(guard_engine_enable_parental(&e, NULL, "12", err, sizeof err) == 400);
    assert(guard_engine_enable_parental(&e, NULL, "2468", err, sizeof err) == 200);
    assert(guard_engine_verify_pin(&e, "0000", err, sizeof err) == 403);
    assert(guard_engine_verify_pin(&e, "2468", err, sizeof err) == 200);

    /* Protected actions require correct PIN. */
    assert(guard_engine_start(&e, 30, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION, NULL, 1000, err,
                              sizeof err) == 403);
    assert(guard_engine_start(&e, 30, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION, "9999", 1000, err,
                              sizeof err) == 403);
    assert(guard_engine_start(&e, 30, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION, "2468", 1000, err,
                              sizeof err) == 200);
    assert(guard_engine_extend(&e, 10, NULL, 1000, err, sizeof err) == 403);
    assert(guard_engine_toggle_pause(&e, "1111", 1000, err, sizeof err) == 403);
    assert(guard_engine_cancel(&e, NULL, err, sizeof err) == 403);
    assert(guard_engine_cancel(&e, "2468", err, sizeof err) == 200);

    /* Change PIN and confirm persistence after reload. */
    assert(guard_engine_enable_parental(&e, "2468", "1357", err, sizeof err) == 200);
    guard_engine_destroy(&e);

    GuardEngine e2;
    guard_engine_init(&e2, &p, state_dir, root, 2000);
    assert(guard_engine_verify_pin(&e2, "2468", err, sizeof err) == 403);
    assert(guard_engine_verify_pin(&e2, "1357", err, sizeof err) == 200);
    assert(guard_engine_disable_parental(&e2, "0000", err, sizeof err) == 403);
    assert(guard_engine_disable_parental(&e2, "1357", err, sizeof err) == 200);
    assert(guard_engine_start(&e2, 20, GUARD_MODE_SESSION, GUARD_SCOPE_SESSION, NULL, 2000, err,
                              sizeof err) == 200);
    guard_engine_destroy(&e2);
}

int main(void) {
    char tmp[] = "/tmp/pguard_unit_XXXXXX";
    assert(mkdtemp(tmp) != NULL);

    test_in_game_full_lifecycle(tmp);
    test_extend_pause_and_short_limit(tmp);
    test_session_mode_rest_mode_and_persistence(tmp);
    test_daily_budget_autoboot_and_rollover(tmp);
    test_parental_pin_and_ini_editor(tmp);

    char cmd[128];
    snprintf(cmd, sizeof cmd, "rm -rf %s", tmp);
    (void)system(cmd);
    puts("test_guard_engine: ALL PASSED");
    return 0;
}
