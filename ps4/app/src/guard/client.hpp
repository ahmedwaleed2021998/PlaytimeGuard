// Playtime Guard for PS4 - Loopback HTTP/JSON client for the background service.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace pguard
{

struct GuardStatus
{
    bool online = false;
    std::string version;
    std::string state = "idle"; // idle | armed | running | paused | expiring
    std::string mode = "in_game";
    std::string scope = "session";
    int limit_seconds = 0;
    int remaining_seconds = 0;
    int daily_remaining_seconds = 3600;
    int used_today_seconds = 0;
    std::string budget_date;
    int default_minutes = 60;
    std::string default_mode = "in_game";
    std::string default_scope = "session";
    std::string power_action = "turn_off"; // turn_off | rest_mode | none
    bool warn_extra = true;
    bool close_game = true;
    bool start_with_system = false;
    bool parental_enabled = false;
    bool warned_5m = false;
    bool warned_1m = false;
    bool warned_15s = false;
    bool game_running = false;
    bool game_active = false;
    std::string game_title_id;
    bool shutdown_available = false;
    bool rest_available = false;
    bool autorun_available = false;
    bool autorun_enabled = false;
    std::string last_error;
};

struct HttpResponse
{
    int status = 0;
    std::string body;
    std::string error;
};

class Transport
{
  public:
    virtual ~Transport() = default;
    virtual HttpResponse request(std::string_view method, std::string_view path,
                                 std::string_view body) = 0;
};

class LoopbackTransport final : public Transport
{
  public:
    explicit LoopbackTransport(std::uint16_t port = 34288, int timeout_ms = 2000);
    HttpResponse request(std::string_view method, std::string_view path,
                         std::string_view body) override;

  private:
    std::uint16_t port_;
    int timeout_ms_;
};

struct ClientResult
{
    bool ok = false;
    int http_status = 0;
    GuardStatus status;
    std::string error;
};

class GuardClient
{
  public:
    explicit GuardClient(Transport &transport) : transport_(transport) {}

    ClientResult get_status();
    ClientResult start(int minutes, std::string_view mode, std::string_view scope = "session",
                       std::string_view pin = "");
    ClientResult extend(int minutes, std::string_view pin = "");
    ClientResult toggle_pause(std::string_view pin = "");
    ClientResult cancel(std::string_view pin = "");
    ClientResult set_defaults(int default_minutes, std::string_view default_mode,
                              std::string_view default_scope, std::string_view power_action,
                              bool warn_extra, bool close_game, bool start_with_system,
                              std::string_view pin = "");
    ClientResult verify_pin(std::string_view pin);
    ClientResult enable_parental(std::string_view current_pin, std::string_view new_pin);
    ClientResult disable_parental(std::string_view pin);
    ClientResult test_notify();

  private:
    ClientResult post_json(std::string_view path, void *cjson_obj);
    ClientResult parse_reply(const HttpResponse &res);
    Transport &transport_;
};

} // namespace pguard
