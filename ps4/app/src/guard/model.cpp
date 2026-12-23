// Playtime Guard for PS4 - Background worker state and action queue.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/model.hpp"

#include <chrono>
#include <unistd.h>

namespace pguard
{

GuardModel::GuardModel(Transport &transport, starter::Starter *starter, int boot_poll_us)
    : client_(transport), starter_(starter), boot_poll_us_(boot_poll_us)
{
}

GuardModel::~GuardModel()
{
    stop();
}

void GuardModel::start()
{
    thread_.start([this] { worker(); });
}

void GuardModel::stop()
{
    {
        Lock lock(mutex_);
        stopping_ = true;
    }
    signal_.notify();
    thread_.join();
}

ModelView GuardModel::snapshot() const
{
    Lock lock(mutex_);
    return view_;
}

void GuardModel::push_command(Command cmd)
{
    {
        Lock lock(mutex_);
        queue_.push_back(std::move(cmd));
        view_.busy = true;
    }
    signal_.notify();
}

void GuardModel::push_kind(CmdKind kind)
{
    Command cmd;
    cmd.kind = kind;
    push_command(std::move(cmd));
}

void GuardModel::start_limit(int minutes, std::string_view mode, std::string_view scope)
{
    Command cmd;
    cmd.kind = CmdKind::start;
    cmd.minutes = minutes;
    cmd.mode = std::string(mode);
    cmd.scope = std::string(scope);
    push_command(std::move(cmd));
}

void GuardModel::extend_limit(int minutes)
{
    Command cmd;
    cmd.kind = CmdKind::extend;
    cmd.minutes = minutes;
    push_command(std::move(cmd));
}

void GuardModel::toggle_pause()
{
    push_kind(CmdKind::pause);
}

void GuardModel::cancel_limit()
{
    push_kind(CmdKind::cancel);
}

void GuardModel::save_defaults(int default_minutes, std::string_view default_mode,
                               std::string_view default_scope, std::string_view power_action,
                               bool warn_extra, bool close_game, bool start_with_system)
{
    Command cmd;
    cmd.kind = CmdKind::defaults;
    cmd.minutes = default_minutes;
    cmd.mode = std::string(default_mode);
    cmd.scope = std::string(default_scope);
    cmd.power_action = std::string(power_action);
    cmd.warn_extra = warn_extra;
    cmd.close_game = close_game;
    cmd.start_with_system = start_with_system;
    push_command(std::move(cmd));
}

void GuardModel::verify_parental_pin(std::string_view pin)
{
    Command cmd;
    cmd.kind = CmdKind::verify_pin;
    cmd.pin = std::string(pin);
    push_command(std::move(cmd));
}

void GuardModel::enable_parental(std::string_view new_pin)
{
    Command cmd;
    cmd.kind = CmdKind::enable_parental;
    cmd.pin = std::string(new_pin);
    push_command(std::move(cmd));
}

void GuardModel::disable_parental(std::string_view pin)
{
    Command cmd;
    cmd.kind = CmdKind::disable_parental;
    cmd.pin = std::string(pin);
    push_command(std::move(cmd));
}

void GuardModel::lock_parental()
{
    Lock lock(mutex_);
    session_pin_.clear();
    view_.pin_unlocked = false;
    view_.toast_message = "Parental controls locked.";
    view_.toast_is_error = false;
    view_.toast_seq++;
}

void GuardModel::test_notify()
{
    push_kind(CmdKind::test_notify);
}

void GuardModel::retry_service()
{
    push_kind(CmdKind::retry);
}

void GuardModel::apply_result(const ClientResult &res, std::string_view success_msg)
{
    Lock lock(mutex_);
    if (res.ok)
    {
        view_.link = LinkState::online;
        view_.status = res.status;
        if (!res.status.parental_enabled)
        {
            session_pin_.clear();
            view_.pin_unlocked = false;
        }
        if (!success_msg.empty())
        {
            view_.toast_message = std::string(success_msg);
            view_.toast_is_error = false;
            view_.toast_seq++;
        }
    }
    else
    {
        if (res.http_status == 403)
        {
            session_pin_.clear();
            view_.pin_unlocked = false;
        }
        if (!res.error.empty())
        {
            view_.toast_message = res.error;
            view_.toast_is_error = true;
            view_.toast_seq++;
        }
        if (res.error.find("not running") != std::string::npos ||
            res.error.find("offline") != std::string::npos)
        {
            view_.link = LinkState::offline;
            view_.status.online = false;
        }
    }
    view_.busy = !queue_.empty();
}

void GuardModel::worker()
{
    for (;;)
    {
        Command cmd;
        std::string cur_pin;
        bool has_cmd = false;
        bool need_autostart = false;
        {
            Lock lock(mutex_);
            if (stopping_)
                return;
            cur_pin = session_pin_;
            if (!queue_.empty())
            {
                cmd = std::move(queue_.front());
                queue_.pop_front();
                has_cmd = true;
            }
            else if (view_.link == LinkState::connecting && !attempted_autostart_)
            {
                need_autostart = true;
            }
        }

        if (has_cmd)
        {
            switch (cmd.kind)
            {
            case CmdKind::start:
                apply_result(client_.start(cmd.minutes, cmd.mode, cmd.scope, cur_pin),
                             "Playtime limit started.");
                break;
            case CmdKind::extend:
                apply_result(client_.extend(cmd.minutes, cur_pin),
                             "Added +" + std::to_string(cmd.minutes) + " min.");
                break;
            case CmdKind::pause:
                apply_result(client_.toggle_pause(cur_pin), "Timer pause state updated.");
                break;
            case CmdKind::cancel:
                apply_result(client_.cancel(cur_pin), "Playtime limit cancelled.");
                break;
            case CmdKind::defaults:
                apply_result(client_.set_defaults(cmd.minutes, cmd.mode, cmd.scope,
                                                  cmd.power_action, cmd.warn_extra, cmd.close_game,
                                                  cmd.start_with_system, cur_pin),
                             "Settings saved.");
                break;
            case CmdKind::verify_pin:
                {
                    const ClientResult res = client_.verify_pin(cmd.pin);
                    apply_result(res, "Parental PIN unlocked.");
                    Lock lock(mutex_);
                    view_.pin_seq++;
                    view_.pin_ok = res.ok;
                    view_.pin_error = res.ok ? std::string() : res.error;
                    if (res.ok)
                    {
                        view_.pin_unlocked = true;
                        session_pin_ = cmd.pin;
                    }
                }
                break;
            case CmdKind::enable_parental:
                {
                    const ClientResult res = client_.enable_parental(cur_pin, cmd.pin);
                    apply_result(res, "Parental Control PIN enabled.");
                    Lock lock(mutex_);
                    view_.pin_seq++;
                    view_.pin_ok = res.ok;
                    view_.pin_error = res.ok ? std::string() : res.error;
                    if (res.ok)
                    {
                        view_.pin_unlocked = true;
                        session_pin_ = cmd.pin;
                    }
                }
                break;
            case CmdKind::disable_parental:
                {
                    const std::string &use_pin = cmd.pin.empty() ? cur_pin : cmd.pin;
                    const ClientResult res = client_.disable_parental(use_pin);
                    apply_result(res, "Parental Control PIN disabled.");
                    Lock lock(mutex_);
                    view_.pin_seq++;
                    view_.pin_ok = res.ok;
                    view_.pin_error = res.ok ? std::string() : res.error;
                    if (res.ok)
                    {
                        view_.pin_unlocked = false;
                        session_pin_.clear();
                    }
                }
                break;
            case CmdKind::test_notify:
                apply_result(client_.test_notify(), "Test notification sent to PS4.");
                break;
            case CmdKind::retry:
                {
                    Lock lock(mutex_);
                    attempted_autostart_ = false;
                    view_.link = LinkState::connecting;
                }
                need_autostart = true;
                break;
            }
            if (!need_autostart)
                continue;
        }

        if (need_autostart)
        {
            ClientResult probe = client_.get_status();
            if (probe.ok)
            {
                Lock lock(mutex_);
                attempted_autostart_ = true;
                view_.link = LinkState::online;
                view_.status = probe.status;
                view_.starter_detail = "Background service already active.";
                view_.busy = !queue_.empty();
                continue;
            }

            if (starter_ != nullptr)
            {
                {
                    Lock lock(mutex_);
                    view_.link = LinkState::starting_service;
                    view_.starter_detail = "Starting background guard service...";
                }
                starter::Result started{};
                bool ready = false;
                for (int attempt = 0; attempt < 2 && !ready; ++attempt)
                {
                    if (attempt > 0)
                    {
                        Lock lock(mutex_);
                        view_.starter_detail = "Retrying background guard launch...";
                    }
                    started = starter_->start();
                    if (started.outcome != starter::Outcome::sent)
                        break;
                    const auto deadline =
                        std::chrono::steady_clock::now() + std::chrono::seconds(12);
                    for (int i = 0; i < 60 && std::chrono::steady_clock::now() < deadline; ++i)
                    {
                        {
                            Lock lock(mutex_);
                            if (stopping_)
                                return;
                        }
                        if (boot_poll_us_ > 0)
                            usleep(static_cast<useconds_t>(boot_poll_us_));
                        probe = client_.get_status();
                        if (probe.ok)
                        {
                            ready = true;
                            break;
                        }
                    }
                }
                if (started.outcome == starter::Outcome::sent)
                {
                    Lock lock(mutex_);
                    attempted_autostart_ = true;
                    if (ready)
                    {
                        view_.link = LinkState::online;
                        view_.status = probe.status;
                        view_.starter_detail = started.detail;
                        view_.toast_message = "Background service started.";
                        view_.toast_is_error = false;
                        view_.toast_seq++;
                    }
                    else
                    {
                        view_.link = LinkState::offline;
                        view_.starter_detail =
                            "Payload sent, but service did not open port 34288. Check /data/playtime-guard/guard.log or press Retry.";
                    }
                    view_.busy = !queue_.empty();
                    continue;
                }
                else
                {
                    Lock lock(mutex_);
                    attempted_autostart_ = true;
                    view_.link = LinkState::offline;
                    view_.starter_detail = started.detail;
                    view_.busy = !queue_.empty();
                    continue;
                }
            }
            else
            {
                Lock lock(mutex_);
                attempted_autostart_ = true;
                view_.link = LinkState::offline;
                view_.starter_detail = probe.error;
                view_.busy = !queue_.empty();
            }
        }

        const ClientResult poll = client_.get_status();
        {
            Lock lock(mutex_);
            if (poll.ok)
            {
                view_.link = LinkState::online;
                view_.status = poll.status;
                if (!poll.status.parental_enabled)
                {
                    session_pin_.clear();
                    view_.pin_unlocked = false;
                }
            }
            else if (view_.link == LinkState::online)
            {
                view_.link = LinkState::offline;
                view_.status.online = false;
                view_.starter_detail = poll.error;
            }
            view_.busy = !queue_.empty();
            if (!queue_.empty() || stopping_)
                continue;
            signal_.wait(mutex_, 0.9);
        }
    }
}

} // namespace pguard
