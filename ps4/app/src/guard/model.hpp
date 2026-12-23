// Playtime Guard for PS4 - Background worker state and action queue.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "guard/client.hpp"
#include "guard/starter.hpp"
#include "guard/thread.hpp"

#include <deque>
#include <string>

namespace pguard
{

enum class LinkState : std::uint8_t
{
    connecting,
    starting_service,
    online,
    offline,
};

struct ModelView
{
    LinkState link = LinkState::connecting;
    GuardStatus status;
    std::string starter_detail;
    std::string toast_message;
    bool toast_is_error = false;
    std::uint64_t toast_seq = 0;
    bool busy = false;
    bool pin_unlocked = false;
    std::uint64_t pin_seq = 0;
    bool pin_ok = false;
    std::string pin_error;
};

class GuardModel
{
  public:
    GuardModel(Transport &transport, starter::Starter *starter = nullptr,
               int boot_poll_us = 100000);
    ~GuardModel();

    void start();
    void stop();

    ModelView snapshot() const;

    void start_limit(int minutes, std::string_view mode, std::string_view scope = "session");
    void extend_limit(int minutes);
    void toggle_pause();
    void cancel_limit();
    void save_defaults(int default_minutes, std::string_view default_mode,
                       std::string_view default_scope, std::string_view power_action,
                       bool warn_extra, bool close_game, bool start_with_system);
    void verify_parental_pin(std::string_view pin);
    void enable_parental(std::string_view new_pin);
    void disable_parental(std::string_view pin = "");
    void lock_parental();
    void test_notify();
    void retry_service();

  private:
    enum class CmdKind : std::uint8_t
    {
        start,
        extend,
        pause,
        cancel,
        defaults,
        verify_pin,
        enable_parental,
        disable_parental,
        test_notify,
        retry,
    };

    struct Command
    {
        CmdKind kind = CmdKind::start;
        int minutes = 0;
        std::string mode;
        std::string scope;
        std::string power_action;
        std::string pin;
        bool warn_extra = true;
        bool close_game = true;
        bool start_with_system = false;
    };

    void worker();
    void push_command(Command cmd);
    void push_kind(CmdKind kind);
    void apply_result(const ClientResult &res, std::string_view success_msg);

    GuardClient client_;
    starter::Starter *starter_;
    int boot_poll_us_;
    mutable Mutex mutex_;
    Signal signal_;
    Thread thread_;
    bool stopping_ = false;
    bool attempted_autostart_ = false;
    ModelView view_;
    std::string session_pin_;
    std::deque<Command> queue_;
};

} // namespace pguard
