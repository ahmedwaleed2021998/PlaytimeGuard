// Playtime Guard for PS4 - Starts the bundled background ELF via elfldr / GoldHEN.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace pguard::starter
{

enum class Outcome : std::uint8_t
{
    sent,
    no_loader,
    no_payload,
    failed,
};

struct Locations
{
    std::string bundled_elf = "/app0/guard/playtime_guard.elf";
    std::string bundled_elfldr = "/app0/guard/elfldr.elf";
};

struct Result
{
    Outcome outcome = Outcome::failed;
    std::string detail;
};

class Starter
{
  public:
    virtual ~Starter() = default;
    virtual Result start() = 0;
};

Outcome send_elf(const std::string &path, std::uint16_t port, int timeout_ms, std::string *error);

class LoaderStarter final : public Starter
{
  public:
    static constexpr std::uint16_t kLoaderPort = 9021;
    static constexpr std::uint16_t kGoldhenPort = 9090;
    static constexpr int kElfldrWaitMs = 15000;

    explicit LoaderStarter(Locations where = {},
                           std::function<void(const std::string &)> log = {},
                           std::uint16_t loader_port = kLoaderPort,
                           std::uint16_t goldhen_port = kGoldhenPort,
                           int elfldr_wait_ms = kElfldrWaitMs);

    Result start() override;

  private:
    Locations where_;
    std::function<void(const std::string &)> log_;
    std::uint16_t loader_port_;
    std::uint16_t goldhen_port_;
    int elfldr_wait_ms_;
};

} // namespace pguard::starter
