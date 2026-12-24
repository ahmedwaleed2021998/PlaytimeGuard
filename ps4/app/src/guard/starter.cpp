// Playtime Guard for PS4 - Starts the bundled background ELF via elfldr / GoldHEN.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/starter.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <vector>

namespace pguard::starter
{

namespace
{

constexpr long long kMaxPayload = 16ll << 20;
// GoldHEN answers a payload with a 4-byte int32: 0 = accepted, negative =
// rejected. kNoReply means the loader closed without answering (older builds
// or elfldr on 9021); the caller then verifies through the service probe.
constexpr std::int32_t kNoReply = 1;

enum class Framing
{
    raw,     // stream the ELF, then close the write side (elfldr and legacy GoldHEN)
    goldhen, // 4-byte little-endian length, then the ELF (current GoldHEN binloader)
};

bool readable_elf(const std::string &path)
{
    const int fd = open(path.c_str(), O_RDONLY);
    if (fd < 0)
        return false;
    struct stat info{};
    unsigned char head[20] = {};
    const bool ok = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size >= 64 &&
                    info.st_size <= kMaxPayload &&
                    read(fd, head, sizeof(head)) == static_cast<ssize_t>(sizeof(head)) &&
                    std::memcmp(head, "\177ELF\2\1", 6) == 0 && head[18] == 62 && head[19] == 0;
    close(fd);
    return ok;
}

// Established loopback connection with send/recv timeouts, or -1 with
// *outcome / *error describing why.
int connect_loopback(std::uint16_t port, int timeout_ms, Outcome *outcome, std::string *error)
{
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        if (error)
            *error = "Could not create loopback socket.";
        *outcome = Outcome::failed;
        return -1;
    }

    timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#ifdef SO_NOSIGPIPE
    const int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    sockaddr_in peer{};
    peer.sin_family = AF_INET;
    peer.sin_port = htons(port);
    peer.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, reinterpret_cast<const sockaddr *>(&peer), sizeof(peer)) != 0)
    {
        const bool refused = errno == ECONNREFUSED;
        close(fd);
        if (error)
        {
            *error = refused ? "No ELF loader answered on port " + std::to_string(port) + "."
                             : "Connection failed to port " + std::to_string(port) + ".";
        }
        *outcome = refused ? Outcome::no_loader : Outcome::failed;
        return -1;
    }
    *outcome = Outcome::sent;
    return fd;
}

bool send_all(int fd, const void *data, std::size_t len, std::string *error)
{
    const char *bytes = static_cast<const char *>(data);
    std::size_t sent = 0;
    while (sent < len)
    {
#ifdef MSG_NOSIGNAL
        const ssize_t n = ::send(fd, bytes + sent, len - sent, MSG_NOSIGNAL);
#else
        const ssize_t n = ::send(fd, bytes + sent, len - sent, 0);
#endif
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
        {
            if (error)
                *error = "Loader disconnected before receiving full payload.";
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

// Streams the open file over an established socket.
bool stream_file(int fd, int file, std::string *error)
{
    std::vector<char> buf(64u << 10);
    for (;;)
    {
        const ssize_t got = read(file, buf.data(), buf.size());
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
        {
            if (error)
                *error = "Read error while streaming payload.";
            return false;
        }
        if (got == 0)
            return true;
        if (!send_all(fd, buf.data(), static_cast<std::size_t>(got), error))
            return false;
    }
}

// Reads GoldHEN's 4-byte int32 acknowledgement (kNoReply when absent).
std::int32_t read_reply(int fd)
{
    unsigned char raw[4] = {};
    std::size_t got = 0;
    while (got < sizeof(raw))
    {
        const ssize_t n = recv(fd, raw + got, sizeof(raw) - got, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        got += static_cast<std::size_t>(n);
    }
    if (got != sizeof(raw))
        return kNoReply;
    std::int32_t reply = 0;
    std::memcpy(&reply, raw, sizeof(reply)); // PS4 is little-endian
    return reply;
}

// Sends one ELF to a loader port. Returns sent only when the loader accepted
// it (or never answered, leaving the service probe as the verifier).
Outcome send_elf_to(const std::string &path, std::uint16_t port, int timeout_ms,
                    Framing framing, std::string *error, std::int32_t *reply_out)
{
    if (reply_out)
        *reply_out = kNoReply;

    if (!readable_elf(path))
    {
        if (error)
            *error = "Missing or invalid PS4 background service ELF: " + path;
        return Outcome::no_payload;
    }

    const int file = open(path.c_str(), O_RDONLY);
    if (file < 0)
    {
        if (error)
            *error = "Could not open " + path;
        return Outcome::no_payload;
    }

    Outcome conn = Outcome::failed;
    const int fd = connect_loopback(port, timeout_ms, &conn, error);
    if (fd < 0)
    {
        close(file);
        return conn;
    }

    bool ok = true;
    if (framing == Framing::goldhen)
    {
        struct stat info{};
        if (fstat(file, &info) != 0 || info.st_size <= 0 ||
            static_cast<unsigned long long>(info.st_size) > 0xFFFFFFFFull)
        {
            if (error)
                *error = "Could not determine payload size for GoldHEN.";
            ok = false;
        }
        else
        {
            const std::uint32_t len = static_cast<std::uint32_t>(info.st_size);
            unsigned char head[4] = {static_cast<unsigned char>(len & 0xffu),
                                     static_cast<unsigned char>((len >> 8) & 0xffu),
                                     static_cast<unsigned char>((len >> 16) & 0xffu),
                                     static_cast<unsigned char>((len >> 24) & 0xffu)};
            ok = send_all(fd, head, sizeof(head), error);
        }
    }
    if (ok)
        ok = stream_file(fd, file, error);
    close(file);

    if (!ok)
    {
        close(fd);
        return Outcome::failed;
    }

    shutdown(fd, SHUT_WR);
    const std::int32_t reply = read_reply(fd);
    close(fd);
    if (reply_out)
        *reply_out = reply;
    if (reply == 0)
        return Outcome::sent;
    if (reply < 0)
    {
        if (error)
            *error = "GoldHEN rejected the payload (code " + std::to_string(reply) + ").";
        return Outcome::failed;
    }
    // No acknowledgement: assume acceptance; the caller probes port 34288.
    return Outcome::sent;
}

} // namespace

Outcome send_elf(const std::string &path, std::uint16_t port, int timeout_ms, std::string *error)
{
    std::int32_t reply = kNoReply;
    return send_elf_to(path, port, timeout_ms, Framing::raw, error, &reply);
}

LoaderStarter::LoaderStarter(Locations where, std::function<void(const std::string &)> log,
                             std::uint16_t loader_port, std::uint16_t goldhen_port,
                             int elfldr_wait_ms)
    : where_(std::move(where)), log_(std::move(log)), loader_port_(loader_port),
      goldhen_port_(goldhen_port), elfldr_wait_ms_(elfldr_wait_ms)
{
}

Result LoaderStarter::start()
{
    Result res;
    std::string err;

    // 1) elfldr may already be listening on 9021 from earlier this boot.
    res.outcome = send_elf(where_.bundled_elf, loader_port_, 8000, &err);
    if (res.outcome == Outcome::sent)
    {
        res.detail = "Background service started.";
        if (log_)
            log_("starter: " + res.detail);
        return res;
    }

    if (res.outcome == Outcome::no_loader && goldhen_port_ != 0)
    {
        // 2) GoldHEN's BinLoader (9090) is the way in. Try the SERVICE payload
        // directly first (one hop, no elfldr), then fall back to launching
        // elfldr and delivering the service over 9021.
        const std::string candidates[] = {where_.bundled_elf, where_.bundled_elfldr};
        // Length-prefixed FIRST: current GoldHEN reads a 4-byte little-endian
        // size before the ELF, so a raw stream starts with 0x7f 'E' 'L' 'F'
        // interpreted as a ~1.1 GB length -> "invalid payload format" and the
        // BinLoader stops accepting for this boot. Raw+EOF is only a fallback
        // for GoldHEN builds that expect the classic nc-style stream.
        const Framing framings[] = {Framing::goldhen, Framing::raw};
        bool attempted = false;
        bool refused = false;
        bool refused_first = false;
        std::string last_err;

        for (const std::string &candidate : candidates)
        {
            if (refused || !readable_elf(candidate))
                continue;
            const bool is_service = (candidate == where_.bundled_elf);
            for (const Framing framing : framings)
            {
                if (refused)
                    break;
                const bool first_9090 = !attempted;
                attempted = true;
                if (log_)
                {
                    log_("starter: port 9021 closed; sending " +
                         std::string(is_service ? "service" : "elfldr") + " to GoldHEN " +
                         std::to_string(goldhen_port_) + " (" +
                         (framing == Framing::raw ? "raw" : "length-prefixed") + ")");
                }
                std::string gerr;
                const Outcome g =
                    send_elf_to(candidate, goldhen_port_, 8000, framing, &gerr, nullptr);
                if (g == Outcome::no_loader)
                {
                    refused = true;
                    refused_first = first_9090;
                    break;
                }
                if (g != Outcome::sent)
                {
                    last_err = gerr;
                    continue; // rejected: try the other wire format, then the next file
                }

                if (is_service)
                {
                    res.outcome = Outcome::sent;
                    res.detail = "GoldHEN accepted the background service.";
                    if (log_)
                        log_("starter: " + res.detail);
                    return res;
                }

                // elfldr was accepted: wait for its 9021 port, then deliver the service.
                usleep(350000);
                res.outcome = Outcome::no_loader;
                for (int waited = 0; res.outcome == Outcome::no_loader && waited < elfldr_wait_ms_;
                     waited += 250)
                {
                    res.outcome = send_elf(where_.bundled_elf, loader_port_, 8000, &err);
                    if (res.outcome == Outcome::no_loader)
                        usleep(250000);
                }
                if (res.outcome == Outcome::sent)
                {
                    res.detail = "Background service started.";
                    if (log_)
                        log_("starter: " + res.detail);
                    return res;
                }
                last_err = "GoldHEN accepted elfldr, but port 9021 did not open yet. Press Retry.";
                err = last_err;
                break; // elfldr is in; retrying the send cannot help this boot
            }
        }

        if (refused && refused_first)
            err = "Enable GoldHEN -> Settings -> BinLoader Server (9090), then press Retry.";
        else if (refused)
            err = "GoldHEN BinLoader stopped accepting payloads. Reboot the PS4, then press Retry.";
        else if (!last_err.empty())
            err = last_err +
                  " If GoldHEN showed 'invalid payload format', reboot the PS4 and retry - its "
                  "BinLoader stops after a rejected payload.";
        else
            err = "Enable GoldHEN -> Settings -> BinLoader Server (9090), then press Retry.";
    }
    else if (res.outcome == Outcome::no_loader)
    {
        err = "Enable GoldHEN -> Settings -> BinLoader Server (9090), then press Retry.";
    }

    if (res.outcome != Outcome::sent)
        res.outcome = Outcome::failed;
    res.detail = res.outcome == Outcome::sent ? "Background service started." : err;
    if (log_)
        log_("starter: " + res.detail);
    return res;
}

} // namespace pguard::starter
