// Playtime Guard for PS4 - Starts the bundled background ELF via elfldr / GoldHEN.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/starter.hpp"

#include <arpa/inet.h>
#include <cerrno>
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

} // namespace

Outcome send_elf(const std::string &path, std::uint16_t port, int timeout_ms, std::string *error)
{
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

    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
    {
        close(file);
        if (error)
            *error = "Could not create loopback socket.";
        return Outcome::failed;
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
        close(file);
        if (error)
        {
            *error = refused ? "No ELF loader answered on port " + std::to_string(port) + "."
                             : "Connection failed to port " + std::to_string(port) + ".";
        }
        return refused ? Outcome::no_loader : Outcome::failed;
    }

    std::vector<char> buf(64u << 10);
    Outcome out = Outcome::sent;
    for (;;)
    {
        const ssize_t got = read(file, buf.data(), buf.size());
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
        {
            if (error)
                *error = "Read error while streaming payload.";
            out = Outcome::failed;
            break;
        }
        if (got == 0)
            break;
        std::size_t sent = 0;
        while (sent < static_cast<std::size_t>(got))
        {
#ifdef MSG_NOSIGNAL
            const ssize_t n = ::send(fd, buf.data() + sent, static_cast<std::size_t>(got) - sent, MSG_NOSIGNAL);
#else
            const ssize_t n = ::send(fd, buf.data() + sent, static_cast<std::size_t>(got) - sent, 0);
#endif
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
            {
                if (error)
                    *error = "Loader disconnected before receiving full payload.";
                out = Outcome::failed;
                break;
            }
            sent += static_cast<std::size_t>(n);
        }
        if (out != Outcome::sent)
            break;
    }
    close(file);

    if (out == Outcome::sent)
    {
        shutdown(fd, SHUT_WR);
        char drain[256];
        while (recv(fd, drain, sizeof(drain), 0) > 0)
        {
        }
    }
    close(fd);
    return out;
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
    res.outcome = send_elf(where_.bundled_elf, loader_port_, 8000, &err);
    if (res.outcome == Outcome::no_loader && goldhen_port_ != 0 && readable_elf(where_.bundled_elfldr))
    {
        if (log_)
            log_("starter: port 9021 closed; launching elfldr via GoldHEN 9090");
        std::string ldr_err;
        if (send_elf(where_.bundled_elfldr, goldhen_port_, 8000, &ldr_err) == Outcome::sent)
        {
            usleep(350000);
            res.outcome = Outcome::no_loader;
            for (int waited = 0; res.outcome == Outcome::no_loader && waited < elfldr_wait_ms_;
                 waited += 250)
            {
                res.outcome = send_elf(where_.bundled_elf, loader_port_, 8000, &err);
                if (res.outcome == Outcome::no_loader)
                    usleep(250000);
            }
            if (res.outcome == Outcome::no_loader)
            {
                err = "GoldHEN received elfldr, but port 9021 did not open yet. Press Retry.";
            }
        }
        else
        {
            err = "Enable GoldHEN -> Server Settings -> Enable PayLoader Server, then press Retry.";
        }
    }
    else if (res.outcome == Outcome::no_loader)
    {
        err = "Enable GoldHEN -> Server Settings -> Enable PayLoader Server, then press Retry.";
    }

    res.detail = res.outcome == Outcome::sent ? "Background service started." : err;
    if (log_)
        log_("starter: " + res.detail);
    return res;
}

} // namespace pguard::starter
