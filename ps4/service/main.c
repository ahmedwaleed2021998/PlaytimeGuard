/* Playtime Guard for PS4 - Background daemon entry point.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PGUARD_DESKTOP
#include "ps4_modules.h"
#include "remote.h"
#include <ps4/klog.h>
#endif

static FILE *g_log_file;
static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

void guard_trace(const char *fmt, ...) {
    pthread_mutex_lock(&g_log_lock);
    va_list args;
    va_start(args, fmt);
    char line[384];
    vsnprintf(line, sizeof line, fmt, args);
    va_end(args);
#ifndef PGUARD_DESKTOP
    klog_printf("[PGUARD] %s\n", line);
#endif
    if (g_log_file) {
        fprintf(g_log_file, "[PGUARD] %s\n", line);
        fflush(g_log_file);
    }
    fprintf(stderr, "[PGUARD] %s\n", line);
    pthread_mutex_unlock(&g_log_lock);
}

static int monotonic_ms(int64_t *out) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return -1;
    *out = (int64_t)ts.tv_sec * 1000LL + (int64_t)ts.tv_nsec / 1000000LL;
    return 0;
}

#ifdef PGUARD_DESKTOP
typedef struct {
    char state_dir[512];
} HostPlatformCtx;

static int host_probe_game(void *userdata, GuardGameProbe *out) {
    HostPlatformCtx *ctx = (HostPlatformCtx *)userdata;
    memset(out, 0, sizeof *out);
    char path[600];
    snprintf(path, sizeof path, "%s/mock_game.txt", ctx->state_dir);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[128] = {0};
    if (fgets(line, sizeof line, f)) {
        char state[32] = "active";
        int app_id = 0;
        char title[16] = {0};
        if (sscanf(line, "%15s %d %31s", title, &app_id, state) >= 2) {
            out->has_game = true;
            out->app_id = app_id;
            snprintf(out->title_id, sizeof out->title_id, "%s", title);
            out->active = strcmp(state, "suspended") != 0;
        }
    }
    fclose(f);
    return 0;
}

static int host_append_log(HostPlatformCtx *ctx, const char *filename, const char *line) {
    char path[600];
    snprintf(path, sizeof path, "%s/%s", ctx->state_dir, filename);
    FILE *f = fopen(path, "a");
    if (!f) return -1;
    fprintf(f, "%s\n", line);
    fclose(f);
    return 0;
}

static int host_notify(void *userdata, const char *message) {
    guard_trace("host notify: %s", message);
    return host_append_log((HostPlatformCtx *)userdata, "notifications.log", message);
}

static int host_kill_game(void *userdata, int32_t app_id) {
    HostPlatformCtx *ctx = (HostPlatformCtx *)userdata;
    char msg[64];
    snprintf(msg, sizeof msg, "kill:%d", app_id);
    guard_trace("host %s", msg);
    char path[600];
    snprintf(path, sizeof path, "%s/mock_game.txt", ctx->state_dir);
    unlink(path);
    return host_append_log(ctx, "actions.log", msg);
}

static int host_shutdown(void *userdata) {
    guard_trace("host shutdown");
    return host_append_log((HostPlatformCtx *)userdata, "actions.log", "shutdown");
}

static int host_rest_mode(void *userdata) {
    guard_trace("host rest_mode");
    return host_append_log((HostPlatformCtx *)userdata, "actions.log", "rest_mode");
}

static bool host_avail(void *userdata) {
    (void)userdata;
    return true;
}

static int host_today_date(void *userdata, char out[16]) {
    HostPlatformCtx *ctx = (HostPlatformCtx *)userdata;
    char path[600];
    snprintf(path, sizeof path, "%s/mock_date.txt", ctx->state_dir);
    FILE *f = fopen(path, "r");
    if (f) {
        char buf[32] = {0};
        if (fgets(buf, sizeof buf, f)) {
            buf[strcspn(buf, "\r\n")] = '\0';
            if (strlen(buf) == 10) {
                snprintf(out, 16, "%s", buf);
                fclose(f);
                return 0;
            }
        }
        fclose(f);
    }
    time_t now = time(NULL);
    struct tm lt = {0};
    if (localtime_r(&now, &lt)) {
        snprintf(out, 16, "%04d-%02d-%02d", lt.tm_year + 1900, lt.tm_mon + 1, lt.tm_mday);
        return 0;
    }
    return -1;
}
#endif

static void *ticker_thread(void *arg) {
    GuardEngine *engine = (GuardEngine *)arg;
    for (;;) {
        if (atomic_load(&engine->stopping)) break;

        int64_t now_ms = 0;
        if (monotonic_ms(&now_ms) == 0) {
            guard_engine_tick(engine, now_ms);
        }
        struct timespec pause = {.tv_sec = 0, .tv_nsec = 250000000L};
        nanosleep(&pause, NULL);
    }
    return NULL;
}

#ifndef PGUARD_DESKTOP
static void *remote_thread(void *arg) {
    /* The optional remote thread joins the same engine and never handles loopback API requests. */
    guard_remote_run((GuardEngine *)arg, monotonic_ms);
    return NULL;
}
#endif

static void detach_stdio(void) {
#ifndef PGUARD_DESKTOP
    /* Close loader-inherited pipes so elfldr finishes its wait cleanly. */
    int null_fd = open("/dev/null", O_RDWR);
    if (null_fd >= 0) {
        dup2(null_fd, STDIN_FILENO);
        dup2(null_fd, STDOUT_FILENO);
        dup2(null_fd, STDERR_FILENO);
        if (null_fd > STDERR_FILENO) close(null_fd);
    }
#endif
}

static GuardEngine *g_signal_engine;
static void on_signal(int sig) {
    (void)sig;
    if (g_signal_engine) {
        atomic_store(&g_signal_engine->stopping, true);
    }
}

int main(int argc, char **argv) {
#ifndef PGUARD_DESKTOP
    if (ps4_modules_initialize()) {
        klog_printf("[PGUARD] ps4_modules_initialize failed\n");
        return 1;
    }
#endif
    signal(SIGPIPE, SIG_IGN);

    const char *state_dir = PGUARD_DEFAULT_STATE_DIR;
    const char *system_root = "";
    uint16_t port = PGUARD_PORT;
#ifdef PGUARD_DESKTOP
    state_dir = ".state-guard";
    for (int i = 1; i < argc; i++) {
        if (i + 1 < argc && !strcmp(argv[i], "--state")) state_dir = argv[++i];
        else if (i + 1 < argc && !strcmp(argv[i], "--port")) port = (uint16_t)atoi(argv[++i]);
        else if (i + 1 < argc && !strcmp(argv[i], "--system-root")) system_root = argv[++i];
    }
#else
    (void)argc;
    (void)argv;
#endif

    if (mkdir(state_dir, 0700) != 0 && access(state_dir, F_OK) != 0) {
        guard_trace("state dir failed (%s): errno=%d", state_dir, errno);
        return 1;
    }

    char lock_path[600];
    snprintf(lock_path, sizeof lock_path, "%s/instance.lock", state_dir);
    int lock_fd = open(lock_path, O_WRONLY | O_CREAT | O_NOFOLLOW, 0600);
    if (lock_fd < 0) {
        guard_trace("open lock failed (%s): errno=%d", lock_path, errno);
        return 1;
    }
    if (flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
        guard_trace("already running (flock errno=%d)", errno);
        close(lock_fd);
        detach_stdio();
#ifndef PGUARD_DESKTOP
        GuardPlatform plat;
        guard_ps4_platform(&plat);
        if (plat.notify) plat.notify(plat.userdata, "Playtime Guard service is already running.");
#endif
        return 0;
    }

    char log_path[600];
    snprintf(log_path, sizeof log_path, "%s/guard.log", state_dir);
    struct stat lst;
    int lflags = O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW;
    if (!stat(log_path, &lst) && lst.st_size > 64 * 1024) lflags |= O_TRUNC;
    int lfd = open(log_path, lflags, 0600);
    if (lfd >= 0) g_log_file = fdopen(lfd, "a");

    detach_stdio();
    guard_trace("boot v%s port=%u state=%s", PGUARD_VERSION, (unsigned)port, state_dir);

    GuardPlatform plat;
#ifdef PGUARD_DESKTOP
    HostPlatformCtx host_ctx;
    snprintf(host_ctx.state_dir, sizeof host_ctx.state_dir, "%s", state_dir);
    memset(&plat, 0, sizeof plat);
    plat.probe_game = host_probe_game;
    plat.notify = host_notify;
    plat.kill_game = host_kill_game;
    plat.shutdown = host_shutdown;
    plat.rest_mode = host_rest_mode;
    plat.shutdown_available = host_avail;
    plat.rest_mode_available = host_avail;
    plat.today_date = host_today_date;
    plat.userdata = &host_ctx;
#else
    guard_ps4_platform(&plat);
#endif

    int64_t now_ms = 0;
    (void)monotonic_ms(&now_ms);

    GuardEngine engine;
    guard_engine_init(&engine, &plat, state_dir, system_root, now_ms);
    guard_trace("engine ready");
    g_signal_engine = &engine;
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);

    pthread_t ticker;
    if (pthread_create(&ticker, NULL, ticker_thread, &engine) != 0) {
        guard_trace("ticker pthread_create failed errno=%d", errno);
        guard_engine_destroy(&engine);
        if (g_log_file) fclose(g_log_file);
        close(lock_fd);
        return 1;
    }

    guard_autoboot_sync(state_dir);

    /* Open HTTP only after engine and autoboot sync complete so 34288 never accepts before serving. */
    int http_srv = guard_http_bind(port);
    if (http_srv < 0) {
        guard_trace("http bind failed port=%u errno=%d", (unsigned)port, errno);
        atomic_store(&engine.stopping, true);
        pthread_join(ticker, NULL);
        guard_engine_destroy(&engine);
        if (g_log_file) fclose(g_log_file);
        close(lock_fd);
        return 1;
    }

    guard_trace("service ready v%s port=%u", PGUARD_VERSION, (unsigned)port);

#ifndef PGUARD_DESKTOP
    pthread_t rthread;
    bool remote_started = (pthread_create(&rthread, NULL, remote_thread, &engine) == 0);
    if (!remote_started) guard_trace("remote thread failed errno=%d", errno);
#endif

    int http_rc = guard_http_serve(http_srv, &engine, monotonic_ms);

    atomic_store(&engine.stopping, true);
    pthread_join(ticker, NULL);
#ifndef PGUARD_DESKTOP
    if (remote_started) pthread_join(rthread, NULL);
#endif

    guard_engine_destroy(&engine);
    if (g_log_file) fclose(g_log_file);
    close(lock_fd);
    return http_rc == 0 ? 0 : 1;
}
