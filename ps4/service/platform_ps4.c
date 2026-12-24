/* Playtime Guard for PS4 - Console implementation (BigApp probe, notifications, kill, power off, rest mode).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "guard.h"
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#ifndef PGUARD_DESKTOP
#include "ps4_modules.h"
#include <sys/sysctl.h>
#include <sys/types.h>
#include <sys/user.h>

extern int sceKernelSendNotificationRequest(int, const void *, size_t, int);

typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    char title_id[14];
    char unknown2[0x3c];
} GuardKernelAppInfo;

typedef struct {
    int64_t time;
    int32_t offset;
    int32_t is_dst;
    int64_t reserved[2];
} GuardKernelTimesec;

extern int sceKernelGetAppInfo(pid_t pid, GuardKernelAppInfo *info);
extern int sceKernelConvertUtcToLocaltime(int64_t utc, int64_t *local,
                                          GuardKernelTimesec *timesec, int32_t *dst_sec);

static pthread_once_t sys_once = PTHREAD_ONCE_INIT;
static uint32_t sys_module;
static int (*fn_big_app_sys)(void);
static int (*fn_big_app_lnc)(void);
static int (*fn_title_of)(int, char *);
static int (*fn_kill_lnc)(int);
static int (*fn_kill_sys)(int, int, int, int);
static int (*fn_shell_shutdown)(int);
static int (*fn_state_turn_off)(void);
static int (*fn_state_standby)(int);

static long raw_syscall(long number, long a1, long a2, long a3) {
    unsigned char failed;
    __asm__ volatile("syscall\n\tsetc %1"
                     : "+a"(number), "=qm"(failed)
                     : "D"(a1), "S"(a2), "d"(a3)
                     : "rcx", "r11", "cc", "memory");
    return failed ? -number : number;
}

static void load_system_symbols(void) {
    sys_module = ps4_module_load("libSceSystemService.sprx");
    if (!sys_module) {
        guard_trace("failed to load libSceSystemService.sprx");
        return;
    }
    fn_big_app_sys = ps4_module_symbol(sys_module, "sceSystemServiceGetAppIdOfBigApp");
    fn_big_app_lnc = ps4_module_symbol(sys_module, "sceLncUtilGetAppIdOfBigApp");
    fn_title_of = ps4_module_symbol(sys_module, "sceLncUtilGetAppTitleId");
    fn_kill_lnc = ps4_module_symbol(sys_module, "sceLncUtilKillApp");
    fn_kill_sys = ps4_module_symbol(sys_module, "sceSystemServiceKillApp");
    fn_shell_shutdown = ps4_module_symbol(sys_module, "sceShellCoreUtilRequestShutdown");
    fn_state_turn_off = ps4_module_symbol(sys_module, "sceSystemStateMgrTurnOff");
    fn_state_standby = ps4_module_symbol(sys_module, "sceSystemStateMgrEnterStandby");
}

static void ensure_symbols(void) {
    pthread_once(&sys_once, load_system_symbols);
}

static int current_big_app_id(void) {
    ensure_symbols();
    if (fn_big_app_sys) {
        int id = fn_big_app_sys();
        if (id > 0) return id;
    }
    if (fn_big_app_lnc) {
        int id = fn_big_app_lnc();
        if (id > 0) return id;
    }
    return 0;
}

static bool ignored_title_id(const char *title) {
    if (!title || !*title) return true;
    if (!strcmp(title, PGUARD_TV_TITLE_ID)) return true;
    if (!strncmp(title, "NPXS", 4)) return true;
    return false;
}

static int check_app_active_via_sysctl(int32_t app_id, char *title_fallback, size_t title_cap) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0};
    size_t buf_size = 0;
    if (sysctl(mib, 4, NULL, &buf_size, NULL, 0) != 0 || buf_size == 0) return -1;
    void *buf = malloc(buf_size);
    if (!buf) return -1;
    if (sysctl(mib, 4, buf, &buf_size, NULL, 0) != 0) {
        free(buf);
        return -1;
    }

    bool saw_proc = false;
    bool any_active = false;
    /* Bounds-check the kernel-supplied record size before following the chain:
     * a mismatched struct layout must not walk past the sysctl buffer. */
    const char *end = (const char *)buf + buf_size;
    for (char *ptr = (char *)buf; end - ptr >= (ptrdiff_t)sizeof(struct kinfo_proc);) {
        struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
        if (ki->ki_structsize < (int)sizeof(struct kinfo_proc) ||
            (ptrdiff_t)ki->ki_structsize > end - ptr)
            break;
        ptr += ki->ki_structsize;

        GuardKernelAppInfo info;
        memset(&info, 0, sizeof info);
        if (sceKernelGetAppInfo(ki->ki_pid, &info) != 0) continue;
        if ((int32_t)info.app_id != app_id) continue;

        saw_proc = true;
        if (title_fallback && !title_fallback[0] && info.title_id[0]) {
            snprintf(title_fallback, title_cap, "%.*s", 13, info.title_id);
        }
        /* FreeBSD process states: SSTOP=4, SZOMB=5 */
        if (ki->ki_stat != 4 && ki->ki_stat != 5) {
            any_active = true;
        }
    }
    free(buf);
    if (!saw_proc) return -1;
    return any_active ? 1 : 0;
}

static int ps4_probe_game(void *userdata, GuardGameProbe *out) {
    (void)userdata;
    memset(out, 0, sizeof *out);
    int app_id = current_big_app_id();
    if (app_id <= 0) return 0;

    char title[16] = {0};
    if (fn_title_of) {
        (void)fn_title_of(app_id, title);
    }
    int active_state = check_app_active_via_sysctl(app_id, title, sizeof title);
    if (ignored_title_id(title)) return 0;

    out->has_game = true;
    out->app_id = app_id;
    snprintf(out->title_id, sizeof out->title_id, "%s", title);
    out->active = (active_state != 0);
    return 0;
}

static int ps4_notify(void *userdata, const char *message) {
    (void)userdata;
    if (!message || !*message) return -1;
    unsigned char notification[3120] = {0};
    snprintf((char *)notification + 45, sizeof notification - 45, "%s", message);
    int rc = sceKernelSendNotificationRequest(0, notification, sizeof notification, 0);
    guard_trace("notify rc=0x%08x msg=%s", (unsigned)rc, message);
    return rc;
}

static int ps4_kill_game(void *userdata, int32_t app_id) {
    (void)userdata;
    ensure_symbols();
    if (app_id <= 0) return 0;

    int rc = fn_kill_lnc ? fn_kill_lnc(app_id)
           : fn_kill_sys ? fn_kill_sys(app_id, -1, 0, 0)
                         : -1;
    guard_trace("kill app=0x%08x rc=0x%08x", (unsigned)app_id, (unsigned)rc);
    if (rc < 0) return rc;

    for (unsigned waited = 0; waited < 8000; waited += 250) {
        if (current_big_app_id() != app_id) break;
        struct timespec pause = {.tv_sec = 0, .tv_nsec = 250000000L};
        nanosleep(&pause, NULL);
    }
    struct timespec settle = {.tv_sec = 1, .tv_nsec = 500000000L};
    nanosleep(&settle, NULL);
    return 0;
}

/* Full Turn Off PS4:
 * 1) Classic SceSysCoreReboot evf 0x4000 (RB_POWEROFF) + kill(1, SIGUSR1)
 * 2) Fallback: sceSystemStateMgrTurnOff() */
static int ps4_shutdown(void *userdata) {
    (void)userdata;
    ensure_symbols();
    long evf = raw_syscall(540, (long)"SceSysCoreReboot", 0, 0);
    if (evf >= 0) {
        long cancel_rc = raw_syscall(546, evf, 0x4000, 0);
        raw_syscall(541, evf, 0, 0);
        long kill_rc = raw_syscall(37, 1, 30, 0);
        guard_trace("poweroff SceSysCoreReboot evf=%ld cancel=%ld kill=%ld", evf, cancel_rc, kill_rc);
        if (kill_rc >= 0) return 0;
    }
    if (fn_state_turn_off) {
        int rc = fn_state_turn_off();
        guard_trace("poweroff sceSystemStateMgrTurnOff rc=0x%08x", (unsigned)rc);
        if (rc >= 0) return rc;
    }
    return -1;
}

/* Rest Mode (verified on console with sceShellCoreUtilRequestShutdown(2)). */
static int ps4_rest_mode(void *userdata) {
    (void)userdata;
    ensure_symbols();
    if (fn_shell_shutdown) {
        int rc = fn_shell_shutdown(2);
        guard_trace("rest sceShellCoreUtilRequestShutdown(2) rc=0x%08x", (unsigned)rc);
        if (rc >= 0) return rc;
    }
    if (fn_state_standby) {
        int rc = fn_state_standby(0);
        guard_trace("rest sceSystemStateMgrEnterStandby(0) rc=0x%08x", (unsigned)rc);
        return rc;
    }
    return -1;
}

static bool ps4_shutdown_available(void *userdata) {
    (void)userdata;
    ensure_symbols();
    return true;
}

static bool ps4_rest_available(void *userdata) {
    (void)userdata;
    ensure_symbols();
    return fn_shell_shutdown != NULL || fn_state_standby != NULL;
}

static int ps4_today_date(void *userdata, char out[16]) {
    (void)userdata;
    int64_t utc = (int64_t)time(NULL);
    int64_t local = utc;
    GuardKernelTimesec ts;
    memset(&ts, 0, sizeof ts);
    int32_t dst_sec = 0;
    if (sceKernelConvertUtcToLocaltime(utc, &local, &ts, &dst_sec) != 0) {
        local = utc;
    }
    guard_unix_to_date(local, out);
    return 0;
}

void guard_ps4_platform(GuardPlatform *out) {
    memset(out, 0, sizeof *out);
    out->probe_game = ps4_probe_game;
    out->notify = ps4_notify;
    out->kill_game = ps4_kill_game;
    out->shutdown = ps4_shutdown;
    out->rest_mode = ps4_rest_mode;
    out->shutdown_available = ps4_shutdown_available;
    out->rest_mode_available = ps4_rest_available;
    out->today_date = ps4_today_date;
}
#endif
