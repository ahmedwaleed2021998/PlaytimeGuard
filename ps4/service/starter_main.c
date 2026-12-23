/* Playtime Guard for PS4 - Lightweight GoldHEN AutoRun & LaunchPad starter ELF.
 * Starts elfldr via GoldHEN PayLoader (9090) if needed, then runs
 * /data/playtime-guard/playtime_guard.elf via elfldr (9021).
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define PGUARD_PORT 34288
#define ELFLDR_PORT 9021
#define GOLDHEN_PORT 9090
#define SERVICE_PATH "/data/playtime-guard/playtime_guard.elf"
#define ELFLDR_PATH "/data/playtime-guard/elfldr.elf"

extern int sceKernelSendNotificationRequest(int, const void *, size_t, int);

static void notify(const char *text) {
    static unsigned char buf[3120];
    memset(buf, 0, sizeof buf);
    snprintf((char *)buf + 45, sizeof buf - 45, "%s", text);
    sceKernelSendNotificationRequest(0, buf, sizeof buf, 0);
}

static void sleep_ms(int ms) {
    struct timespec ts = {.tv_sec = ms / 1000, .tv_nsec = (long)(ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) && errno == EINTR) {}
}

static int connect_loopback(int port, int timeout_sec) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = {.tv_sec = timeout_sec};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
#ifdef SO_NOSIGPIPE
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#endif
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons((uint16_t)port)};
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static bool port_open(int port) {
    int fd = connect_loopback(port, 3);
    if (fd < 0) return false;
    close(fd);
    return true;
}

static int stream_elf(int port, const char *path) {
    int file = open(path, O_RDONLY);
    if (file < 0) return -1;
    int fd = connect_loopback(port, 8);
    if (fd < 0) { close(file); return -1; }

    static unsigned char buf[32768];
    int rc = 0;
    for (;;) {
        ssize_t got = read(file, buf, sizeof buf);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0) { rc = -1; break; }
        if (got == 0) break;
        for (size_t off = 0; off < (size_t)got;) {
#ifdef MSG_NOSIGNAL
            ssize_t n = send(fd, buf + off, (size_t)got - off, MSG_NOSIGNAL);
#else
            ssize_t n = send(fd, buf + off, (size_t)got - off, 0);
#endif
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { rc = -1; break; }
            off += (size_t)n;
        }
        if (rc) break;
    }
    close(file);
    if (!rc) {
        shutdown(fd, SHUT_WR);
        char drain[128];
        while (recv(fd, drain, sizeof drain, 0) > 0) {}
    }
    close(fd);
    return rc;
}

static bool file_exists(const char *path) {
    struct stat st;
    return !stat(path, &st) && S_ISREG(st.st_mode) && st.st_size >= 64;
}

int main(void) {
    if (port_open(PGUARD_PORT)) return 0;
    if (!file_exists(SERVICE_PATH)) {
        notify("Playtime Guard saved service missing. Open Playtime Guard app once.");
        return 1;
    }

    if (!port_open(ELFLDR_PORT)) {
        if (!file_exists(ELFLDR_PATH)) {
            notify("Playtime Guard elfldr missing. Open Playtime Guard app once.");
            return 1;
        }
        /* Wait briefly at boot for GoldHEN PayLoader server on 9090 */
        bool goldhen_sent = false;
        for (int waited = 0; waited < 25000; waited += 500) {
            if (port_open(ELFLDR_PORT)) { goldhen_sent = true; break; }
            if (stream_elf(GOLDHEN_PORT, ELFLDR_PATH) == 0) {
                goldhen_sent = true;
                break;
            }
            sleep_ms(500);
        }
        if (!goldhen_sent) {
            notify("Playtime Guard: Enable GoldHEN PayLoader Server for auto-start.");
            return 1;
        }
        for (int waited = 0; waited < 15000 && !port_open(ELFLDR_PORT); waited += 250) {
            sleep_ms(250);
        }
        sleep_ms(300);
    }

    if (stream_elf(ELFLDR_PORT, SERVICE_PATH) != 0) {
        notify("Playtime Guard could not start background service.");
        return 1;
    }

    for (int waited = 0; waited < 15000; waited += 250) {
        if (port_open(PGUARD_PORT)) return 0;
        sleep_ms(250);
    }
    /* Retry once if newly started elfldr exited first launch early */
    if (stream_elf(ELFLDR_PORT, SERVICE_PATH) == 0) {
        for (int waited = 0; waited < 15000; waited += 250) {
            if (port_open(PGUARD_PORT)) return 0;
            sleep_ms(250);
        }
    }
    return 1;
}
