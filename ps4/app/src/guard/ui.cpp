// Playtime Guard for PS4 - Native TV app UI state and rendering.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/ui.hpp"

#include "ui/glyphs.hpp"
#include "ui/widgets.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pguard
{

namespace
{

using hui::Action;
using hui::Direction;
using hui::audio::Cue;
using hui::gfx::BackdropMode;
using hui::gfx::Color;
using hui::gfx::Rect;
using hui::ui::Button;
using hui::ui::ButtonKind;
using hui::ui::GlyphStyle;
using hui::ui::Hint;
using hui::ui::HintLayout;
using hui::ui::Look;
using hui::ui::Painter;
using hui::ui::SurfaceStyle;
using hui::ui::Theme;

constexpr int kPresets[] = {15, 30, 45, 60, 90, 120, 180};
constexpr const char *kPresetLabels[] = {"15m", "30m", "45m", "1h", "1h 30m", "2h", "3h"};
constexpr int kPresetCount = static_cast<int>(sizeof(kPresets) / sizeof(kPresets[0]));

constexpr float kPi = 3.14159265f;

Theme make_guard_theme()
{
    Theme t{};
    t.id = "playtime-guard";
    t.name = "Playtime Guard";
    t.family = "Console Glass";
    t.summary = "Midnight console glass";

    t.backdrop.mode = BackdropMode::aurora;
    t.backdrop.colors[0] = Color::rgb(0x070b14);
    t.backdrop.colors[1] = Color::rgb(0x0d1526);
    t.backdrop.colors[2] = Color::rgb(0x1b3b75);
    t.backdrop.colors[3] = Color::rgb(0x0f4d5c);

    t.page = Color::rgb(0x090e1a);
    t.page_text = Color::rgb(0xf4f7ff);
    t.page_text_muted = Color::rgb(0x93a4c3);

    t.surface = Color::rgb(0x131c31, 0.86f);
    t.surface_high = Color::rgb(0x1d2945, 0.92f);
    t.text = Color::rgb(0xf4f7ff);
    t.text_muted = Color::rgb(0x95a5c4);
    t.primary = Color::rgb(0x3b82f6);
    t.on_primary = Color::rgb(0xffffff);
    t.secondary = Color::rgb(0x1b2742);
    t.on_secondary = Color::rgb(0xeaf0ff);
    t.accent = Color::rgb(0x4ca6ff);
    t.outline = Color::rgb(0xffffff, 0.14f);
    t.focus = Color::rgb(0x7cc4ff, 0.92f);
    t.shadow = Color::rgb(0x02040a, 0.52f);
    t.light = Color::rgb(0xffffff, 0.18f);

    t.danger = Color::rgb(0xef4444);
    t.success = Color::rgb(0x22c55e);
    t.warning = Color::rgb(0xf59e0b);

    t.style = SurfaceStyle::glass;
    t.radius = 14.0f;
    t.radius_card = 24.0f;
    t.border = 1.5f;
    t.focus_width = 3.0f;
    t.focus_gap = 5.0f;
    t.omega = 18.0f;
    t.dark = true;
    return t;
}

float approach(float current, float target, float dt, float speed = 14.0f)
{
    const float k = 1.0f - std::exp(-speed * dt);
    return current + (target - current) * k;
}

bool is_active_state(const std::string &state)
{
    return state == "armed" || state == "running" || state == "paused" || state == "expiring";
}

int find_preset(int minutes)
{
    for (int i = 0; i < kPresetCount; ++i)
    {
        if (kPresets[i] == minutes)
            return i;
    }
    return -1;
}

void draw_emblem(hui::gfx::DrawList &list, float cx, float cy, float r)
{
    list.circle(cx, cy, r, Color::rgb(0x162442, 0.95f));
    list.ring(cx, cy, r, 3.0f, Color::rgb(0x4ca6ff, 0.45f));
    list.arc(cx, cy, r - 5.0f, 4.5f, 0.0f, kPi * 1.48f, Color::rgb(0x4ca6ff), true);
    list.arc(cx, cy, r - 5.0f, 4.5f, kPi * 1.48f, kPi * 0.36f, Color::rgb(0xf59e0b), true);
    list.line(cx, cy, cx, cy - r * 0.46f, 3.0f, Color::rgb(0xf4f7ff));
    list.line(cx, cy, cx + r * 0.34f, cy + r * 0.20f, 2.8f, Color::rgb(0x4ca6ff));
    list.circle(cx, cy, 3.2f, Color::rgb(0xf4f7ff));
}

void draw_pill(Painter &paint, float x, float cy, float h, std::string_view label, Color dot,
               Color bg, Color fg, bool center_x = false)
{
    const float w = paint.label_width(label, 18.5f) + 54.0f;
    const float rx = center_x ? (x - w * 0.5f) : x;
    const Rect r{rx, cy - h * 0.5f, w, h};
    paint.fill(r, 100.0f, bg);
    paint.stroke(r, 100.0f, 1.2f, dot.with_alpha(0.45f));
    const Rect dot_rect{r.x + 16.0f, r.cy() - 5.0f, 10.0f, 10.0f};
    paint.fill(dot_rect, 100.0f, dot);
    paint.label(label, r.x + 36.0f, r.cy() + 6.5f, 18.5f, fg);
}

void draw_wrapped_body(Painter &paint, const hui::ui::Fonts &fonts, std::string_view text, float x,
                       float y, float max_w, float size, float line_h, Color color,
                       int max_lines = 3)
{
    if (text.empty())
        return;
    const std::vector<std::string> lines =
        fonts.regular.font != nullptr ? fonts.regular.font->wrap(text, size, max_w)
                                      : std::vector<std::string>{std::string(text)};
    const int count = std::min(static_cast<int>(lines.size()), max_lines);
    for (int i = 0; i < count; ++i)
        paint.body(lines[static_cast<std::size_t>(i)], x, y + i * line_h, size, color);
}

std::string format_pin(const std::array<int, 4> &digits)
{
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%d%d%d%d", digits[0], digits[1], digits[2], digits[3]);
    return buf;
}

std::string power_chip_sub(std::string_view action, bool close_game)
{
    if (action == "rest_mode")
        return close_game ? "Close & Rest" : "Rest Mode";
    if (action == "none")
        return close_game ? "Close Game" : "Alert Only";
    return close_game ? "Close & Off" : "Turn Off";
}

std::string power_note_phrase(std::string_view action, bool close_game)
{
    if (action == "rest_mode")
        return close_game ? "closes the game, and puts PS4 into Rest Mode"
                          : "puts PS4 into Rest Mode";
    if (action == "none")
        return close_game ? "closes your game automatically" : "shows a time-up notification";
    return close_game ? "closes the game, and turns off PS4" : "turns off your PS4";
}

const char *cycle_power_action(std::string_view current, int step)
{
    constexpr const char *kActions[] = {"turn_off", "rest_mode", "none"};
    int idx = 0;
    if (current == "rest_mode")
        idx = 1;
    else if (current == "none")
        idx = 2;
    idx = (idx + step + 3) % 3;
    return kActions[idx];
}

void draw_milestone_chip(Painter &paint, const Rect &r, std::string_view title,
                         std::string_view sub, bool fired, Color accent)
{
    const Color bg = fired ? accent.with_alpha(0.20f) : Color::rgb(0x18233c, 0.85f);
    const Color border = fired ? accent.with_alpha(0.75f) : Color::rgb(0xffffff, 0.10f);
    paint.fill(r, 12.0f, bg);
    paint.stroke(r, 12.0f, 1.2f, border);
    paint.label(title, r.cx(), r.y + 30.0f, 20.0f, fired ? accent : Color::rgb(0xeef3ff),
                hui::gfx::Align::center);
    paint.body(sub, r.cx(), r.y + 56.0f, 17.0f,
               fired ? Color::rgb(0xf4f7ff) : Color::rgb(0x8e9fbd), hui::gfx::Align::center);
}

} // namespace

std::string format_hms(int seconds)
{
    if (seconds < 0)
        seconds = 0;
    const int h = seconds / 3600;
    const int m = (seconds % 3600) / 60;
    const int s = seconds % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    else
        std::snprintf(buf, sizeof(buf), "%02d:%02d", m, s);
    return buf;
}

std::string format_minutes_label(int minutes)
{
    const int h = minutes / 60;
    const int m = minutes % 60;
    char buf[32];
    if (h > 0 && m > 0)
        std::snprintf(buf, sizeof(buf), "%dh %dm", h, m);
    else if (h > 0)
        std::snprintf(buf, sizeof(buf), "%dh", h);
    else
        std::snprintf(buf, sizeof(buf), "%d min", m);
    return buf;
}

GuardApp::GuardApp(AppContext context)
    : ctx_(std::move(context)), theme_(make_guard_theme())
{
    row_focus_[0] = 1.0f;
}

void GuardApp::set_tab(int tab)
{
    tab_ = std::clamp(tab, 0, 1);
    row_ = 0;
}

void GuardApp::apply_status_for_preview(const ModelView &view)
{
    view_ = view;
    has_override_view_ = true;
    sync_defaults_once(view_);
    if (!view_.toast_message.empty() && view_.toast_seq != seen_toast_seq_)
    {
        seen_toast_seq_ = view_.toast_seq;
        banner_text_ = view_.toast_message;
        banner_error_ = view_.toast_is_error;
        banner_timer_ = 4.0f;
    }
    clamp_focus(current_focus_mode(view_));
}

void GuardApp::open_pin_modal_for_preview(bool setting_new_pin, std::string_view subtitle)
{
    const std::string_view fallback =
        setting_new_pin ? "Choose a 4-digit PIN required to change limits or settings."
                        : "Enter the 4-digit Parental PIN to unlock changes.";
    open_pin_modal(setting_new_pin ? PinModalKind::set_new : PinModalKind::verify_unlock,
                   PendingAction::none,
                   setting_new_pin ? "Set Parental Control PIN" : "Enter Parental PIN",
                   subtitle.empty() ? fallback : subtitle);
    if (setting_new_pin)
        pin_modal_.digits = {2, 4, 6, 8};
    else
        pin_modal_.digits = {4, 0, 0, 0};
}

GuardApp::FocusMode GuardApp::current_focus_mode(const ModelView &view) const
{
    if (tab_ == 1)
        return FocusMode::settings;
    if (view.link != LinkState::online)
        return FocusMode::offline;
    if (is_active_state(view.status.state))
        return FocusMode::active;
    return FocusMode::idle;
}

void GuardApp::clamp_focus(FocusMode fm)
{
    int max_row = 0;
    switch (fm)
    {
    case FocusMode::idle:
        max_row = 5;
        break;
    case FocusMode::active:
        max_row = 4;
        break;
    case FocusMode::offline:
        max_row = 1;
        break;
    case FocusMode::settings:
        max_row = 6;
        break;
    }
    row_ = std::clamp(row_, 0, max_row);
}

void GuardApp::sync_defaults_once(const ModelView &view)
{
    if (!defaults_synced_ && view.link == LinkState::online)
    {
        defaults_synced_ = true;
        selected_minutes_ = std::clamp(view.status.default_minutes, 1, 720);
        selected_mode_ = view.status.default_mode == "session" ? "session" : "in_game";
        selected_scope_ = view.status.default_scope == "daily" ? "daily" : "session";
        const int idx = find_preset(selected_minutes_);
        if (idx >= 0)
            preset_index_ = idx;
    }
}

bool GuardApp::needs_pin() const
{
    return view_.status.online && view_.status.parental_enabled && !view_.pin_unlocked;
}

void GuardApp::open_pin_modal(PinModalKind kind, PendingAction pending, std::string_view title,
                              std::string_view subtitle)
{
    pin_modal_.open = true;
    pin_modal_.kind = kind;
    pin_modal_.pending = pending;
    pin_modal_.title = std::string(title);
    pin_modal_.subtitle = std::string(subtitle);
    pin_modal_.digits = {0, 0, 0, 0};
    pin_modal_.cursor = 0;
    pin_modal_.waiting = false;
    pin_modal_.error.clear();
}

void GuardApp::execute_pending_from_pin()
{
    switch (pin_modal_.pending)
    {
    case PendingAction::start_limit:
        ctx_.model.start_limit(pin_modal_.pending_minutes, pin_modal_.pending_mode,
                               pin_modal_.pending_scope);
        break;
    case PendingAction::extend_limit:
        ctx_.model.extend_limit(pin_modal_.pending_minutes);
        break;
    case PendingAction::toggle_pause:
        ctx_.model.toggle_pause();
        break;
    case PendingAction::cancel_limit:
        ctx_.model.cancel_limit();
        break;
    case PendingAction::save_defaults:
        view_.status.warn_extra = pin_modal_.pending_warn_extra;
        view_.status.close_game = pin_modal_.pending_close_game;
        view_.status.power_action = pin_modal_.pending_power;
        view_.status.start_with_system = pin_modal_.pending_start_with_system;
        ctx_.model.save_defaults(selected_minutes_, selected_mode_, selected_scope_,
                                 pin_modal_.pending_power, pin_modal_.pending_warn_extra,
                                 pin_modal_.pending_close_game,
                                 pin_modal_.pending_start_with_system);
        break;
    case PendingAction::none:
        break;
    }
    pin_modal_.pending = PendingAction::none;
}

void GuardApp::commit_settings(bool warn_extra, bool close_game, std::string_view power_action,
                               bool start_with_system)
{
    if (needs_pin())
    {
        open_pin_modal(PinModalKind::verify_unlock, PendingAction::save_defaults,
                       "Enter Parental PIN",
                       "Parental Control is ON. Enter PIN to save settings.");
        pin_modal_.pending_warn_extra = warn_extra;
        pin_modal_.pending_close_game = close_game;
        pin_modal_.pending_power = std::string(power_action);
        pin_modal_.pending_start_with_system = start_with_system;
        return;
    }
    view_.status.warn_extra = warn_extra;
    view_.status.close_game = close_game;
    view_.status.power_action = std::string(power_action);
    view_.status.start_with_system = start_with_system;
    ctx_.model.save_defaults(selected_minutes_, selected_mode_, selected_scope_, power_action,
                             warn_extra, close_game, start_with_system);
}

void GuardApp::update_pin_modal(const hui::InputFrame &input, hui::ui::Feedback &feedback)
{
    if (input.is_pressed(Action::back))
    {
        pin_modal_.open = false;
        pin_modal_.waiting = false;
        pin_modal_.pending = PendingAction::none;
        pin_modal_.error.clear();
        feedback.play(Cue::back);
        return;
    }
    if (pin_modal_.waiting)
        return;

    if (input.nav == Direction::left)
    {
        if (pin_modal_.cursor > 0)
        {
            pin_modal_.cursor--;
            feedback.play(Cue::focus);
        }
        else if (!input.nav_repeat)
        {
            feedback.play(Cue::error);
        }
    }
    else if (input.nav == Direction::right)
    {
        if (pin_modal_.cursor < 3)
        {
            pin_modal_.cursor++;
            feedback.play(Cue::focus);
        }
        else if (!input.nav_repeat)
        {
            feedback.play(Cue::error);
        }
    }
    else if (input.nav == Direction::up)
    {
        int &d = pin_modal_.digits[static_cast<std::size_t>(pin_modal_.cursor)];
        d = (d + 1) % 10;
        pin_modal_.error.clear();
        feedback.play(Cue::slider);
    }
    else if (input.nav == Direction::down)
    {
        int &d = pin_modal_.digits[static_cast<std::size_t>(pin_modal_.cursor)];
        d = (d + 9) % 10;
        pin_modal_.error.clear();
        feedback.play(Cue::slider);
    }
    else if (input.is_pressed(Action::confirm))
    {
        pin_modal_.waiting = true;
        pin_modal_.error.clear();
        const std::string pin = format_pin(pin_modal_.digits);
        if (pin_modal_.kind == PinModalKind::set_new)
            ctx_.model.enable_parental(pin);
        else
            ctx_.model.verify_parental_pin(pin);
        feedback.play(Cue::select);
    }
}

void GuardApp::adjust_minutes(int delta, hui::ui::Feedback &feedback)
{
    const int next = std::clamp(selected_minutes_ + delta, 1, 720);
    if (next == selected_minutes_)
    {
        feedback.play(Cue::error);
        return;
    }
    selected_minutes_ = next;
    const int idx = find_preset(selected_minutes_);
    if (idx >= 0)
        preset_index_ = idx;
    feedback.play(Cue::slider);
}

void GuardApp::update(const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback)
{
    time_ += dt;
    if (!has_override_view_)
        view_ = ctx_.model.snapshot();

    sync_defaults_once(view_);

    if (view_.pin_seq != seen_pin_seq_)
    {
        seen_pin_seq_ = view_.pin_seq;
        if (pin_modal_.open && pin_modal_.waiting)
        {
            pin_modal_.waiting = false;
            if (view_.pin_ok)
            {
                view_.pin_unlocked = true;
                pin_modal_.open = false;
                execute_pending_from_pin();
            }
            else
            {
                pin_modal_.error =
                    view_.pin_error.empty() ? "Incorrect Parental PIN." : view_.pin_error;
            }
        }
    }

    if (view_.toast_seq != seen_toast_seq_)
    {
        seen_toast_seq_ = view_.toast_seq;
        banner_text_ = view_.toast_message;
        banner_error_ = view_.toast_is_error;
        banner_timer_ = 4.5f;
        feedback.play(banner_error_ ? Cue::error : Cue::notify);
    }
    if (banner_timer_ > 0.0f)
        banner_timer_ = std::max(0.0f, banner_timer_ - dt);

    if (pin_modal_.open)
    {
        update_pin_modal(input, feedback);
        tab_anim_ = approach(tab_anim_, static_cast<float>(tab_), dt, 16.0f);
        toggle_anim_[0] = approach(toggle_anim_[0], view_.status.warn_extra ? 1.0f : 0.0f, dt, 16.0f);
        toggle_anim_[1] = approach(toggle_anim_[1], view_.status.close_game ? 1.0f : 0.0f, dt, 16.0f);
        toggle_anim_[2] =
            approach(toggle_anim_[2], view_.status.start_with_system ? 1.0f : 0.0f, dt, 16.0f);
        toggle_anim_[3] =
            approach(toggle_anim_[3], view_.status.parental_enabled ? 1.0f : 0.0f, dt, 16.0f);
        return;
    }

    const FocusMode fm = current_focus_mode(view_);
    clamp_focus(fm);

    // Tab switching with L1 / R1
    if (input.is_pressed(Action::page_prev) || input.is_pressed(Action::page_next))
    {
        tab_ = input.is_pressed(Action::page_prev) ? 0 : 1;
        row_ = 0;
        feedback.play(Cue::tab);
    }

    // Quick Test Notification shortcut with Square
    if (input.is_pressed(Action::west) && view_.link == LinkState::online)
    {
        ctx_.model.test_notify();
        feedback.play(Cue::select);
    }

    // Back / Circle
    if (input.is_pressed(Action::back))
    {
        if (tab_ != 0)
        {
            tab_ = 0;
            row_ = 0;
            feedback.play(Cue::back);
        }
        else if (ctx_.close_app)
        {
            feedback.play(Cue::back);
            ctx_.close_app();
        }
    }

    // Up/Down row navigation
    const FocusMode active_fm = current_focus_mode(view_);
    clamp_focus(active_fm);
    if (input.nav == Direction::up)
    {
        if (row_ > 0)
        {
            row_--;
            feedback.play(Cue::focus);
        }
        else if (!input.nav_repeat)
        {
            feedback.play(Cue::error);
        }
    }
    else if (input.nav == Direction::down)
    {
        const int prev = row_;
        row_++;
        clamp_focus(active_fm);
        feedback.play(row_ != prev ? Cue::focus : Cue::error);
    }

    // Left / Right and Confirm interactions per state
    if (active_fm == FocusMode::idle)
    {
        if (row_ == 0)
        {
            if (input.nav == Direction::left && preset_index_ > 0)
            {
                preset_index_--;
                selected_minutes_ = kPresets[preset_index_];
                feedback.play(Cue::focus);
            }
            else if (input.nav == Direction::right && preset_index_ + 1 < kPresetCount)
            {
                preset_index_++;
                selected_minutes_ = kPresets[preset_index_];
                feedback.play(Cue::focus);
            }
            else if (input.is_pressed(Action::confirm))
            {
                selected_minutes_ = kPresets[preset_index_];
                feedback.play(Cue::select);
            }
        }
        else if (row_ == 1)
        {
            if (input.nav == Direction::left)
                adjust_minutes(-5, feedback);
            else if (input.nav == Direction::right || input.is_pressed(Action::confirm))
                adjust_minutes(5, feedback);
        }
        else if (row_ == 2)
        {
            if (input.nav == Direction::left || input.nav == Direction::right ||
                input.is_pressed(Action::confirm))
            {
                selected_scope_ = (selected_scope_ == "daily") ? "session" : "daily";
                feedback.play(Cue::toggle);
            }
        }
        else if (row_ == 3)
        {
            if (input.nav == Direction::left || input.nav == Direction::right ||
                input.is_pressed(Action::confirm))
            {
                selected_mode_ = (selected_mode_ == "in_game") ? "session" : "in_game";
                feedback.play(Cue::toggle);
            }
        }
        else if (row_ == 4 && input.is_pressed(Action::confirm))
        {
            row_press_[4] = 1.0f;
            if (needs_pin())
            {
                open_pin_modal(PinModalKind::verify_unlock, PendingAction::start_limit,
                               "Enter Parental PIN",
                               "Parental Control is ON. Enter PIN to start limit.");
                pin_modal_.pending_minutes = selected_minutes_;
                pin_modal_.pending_mode = selected_mode_;
                pin_modal_.pending_scope = selected_scope_;
                feedback.play(Cue::select);
            }
            else
            {
                ctx_.model.start_limit(selected_minutes_, selected_mode_, selected_scope_);
                feedback.play(Cue::launch);
                feedback.rumble(0.35f, 0.08f);
            }
        }
        else if (row_ == 5 && input.is_pressed(Action::confirm))
        {
            row_press_[5] = 1.0f;
            ctx_.model.test_notify();
            feedback.play(Cue::select);
        }

        if (input.is_pressed(Action::jump_prev))
            adjust_minutes(-1, feedback);
        if (input.is_pressed(Action::jump_next))
            adjust_minutes(1, feedback);
    }
    else if (active_fm == FocusMode::active)
    {
        if (input.is_pressed(Action::confirm))
        {
            row_press_[row_] = 1.0f;
            if (row_ <= 3 && needs_pin())
            {
                PendingAction pa = PendingAction::extend_limit;
                int mins = 0;
                if (row_ == 0)
                    mins = 15;
                else if (row_ == 1)
                    mins = 5;
                else if (row_ == 2)
                    pa = PendingAction::toggle_pause;
                else
                    pa = PendingAction::cancel_limit;
                open_pin_modal(PinModalKind::verify_unlock, pa, "Enter Parental PIN",
                               "Parental Control is ON. Enter PIN to adjust active timer.");
                pin_modal_.pending_minutes = mins;
                feedback.play(Cue::select);
            }
            else if (row_ == 0)
            {
                ctx_.model.extend_limit(15);
                feedback.play(Cue::select);
            }
            else if (row_ == 1)
            {
                ctx_.model.extend_limit(5);
                feedback.play(Cue::select);
            }
            else if (row_ == 2)
            {
                ctx_.model.toggle_pause();
                feedback.play(Cue::toggle);
            }
            else if (row_ == 3)
            {
                ctx_.model.cancel_limit();
                feedback.play(Cue::back);
            }
            else if (row_ == 4)
            {
                ctx_.model.test_notify();
                feedback.play(Cue::select);
            }
        }
    }
    else if (active_fm == FocusMode::offline)
    {
        if (input.is_pressed(Action::confirm))
        {
            row_press_[row_] = 1.0f;
            if (row_ == 0)
            {
                ctx_.model.retry_service();
                feedback.play(Cue::select);
            }
            else if (row_ == 1)
            {
                tab_ = 1;
                row_ = 0;
                feedback.play(Cue::tab);
            }
        }
    }
    else if (active_fm == FocusMode::settings)
    {
        if (row_ == 5 && view_.status.parental_enabled && view_.pin_unlocked)
        {
            if (input.nav == Direction::left && parental_action_col_ > 0)
            {
                parental_action_col_--;
                feedback.play(Cue::focus);
            }
            else if (input.nav == Direction::right && parental_action_col_ < 2)
            {
                parental_action_col_++;
                feedback.play(Cue::focus);
            }
        }
        else if (row_ == 6)
        {
            if (input.nav == Direction::left && settings_btn_col_ > 0)
            {
                settings_btn_col_--;
                feedback.play(Cue::focus);
            }
            else if (input.nav == Direction::right && settings_btn_col_ < 1)
            {
                settings_btn_col_++;
                feedback.play(Cue::focus);
            }
        }

        if (input.is_pressed(Action::confirm) ||
            (row_ >= 1 && row_ <= 4 &&
             (input.nav == Direction::left || input.nav == Direction::right)))
        {
            row_press_[row_] = 1.0f;
            if (row_ == 0)
            {
                feedback.play(Cue::error);
            }
            else if (row_ >= 1 && row_ <= 4)
            {
                bool warn_extra = view_.status.warn_extra;
                bool close_game = view_.status.close_game;
                std::string power_action = view_.status.power_action;
                bool start_sys = view_.status.start_with_system;
                if (row_ == 1)
                    warn_extra = !warn_extra;
                else if (row_ == 2)
                    close_game = !close_game;
                else if (row_ == 3)
                {
                    const int step = (input.nav == Direction::left) ? -1 : 1;
                    power_action = cycle_power_action(power_action, step);
                }
                else if (row_ == 4)
                    start_sys = !start_sys;

                commit_settings(warn_extra, close_game, power_action, start_sys);
                feedback.play(Cue::toggle);
            }
            else if (row_ == 5)
            {
                if (!view_.status.parental_enabled)
                {
                    open_pin_modal(PinModalKind::set_new, PendingAction::none,
                                   "Set Parental Control PIN",
                                   "Choose a 4-digit PIN required to change limits or settings.");
                    feedback.play(Cue::select);
                }
                else if (!view_.pin_unlocked)
                {
                    open_pin_modal(PinModalKind::verify_unlock, PendingAction::none,
                                   "Unlock Parental Controls",
                                   "Enter your 4-digit Parental PIN to unlock this session.");
                    feedback.play(Cue::select);
                }
                else if (parental_action_col_ == 0)
                {
                    ctx_.model.lock_parental();
                    feedback.play(Cue::back);
                }
                else if (parental_action_col_ == 1)
                {
                    open_pin_modal(PinModalKind::set_new, PendingAction::none,
                                   "Change Parental PIN",
                                   "Choose a new 4-digit PIN for Parental Control.");
                    feedback.play(Cue::select);
                }
                else
                {
                    ctx_.model.disable_parental();
                    feedback.play(Cue::toggle);
                }
            }
            else if (row_ == 6)
            {
                if (settings_btn_col_ == 0)
                    ctx_.model.test_notify();
                else
                    ctx_.model.retry_service();
                feedback.play(Cue::select);
            }
        }
    }

    // Smooth UI animations
    tab_anim_ = approach(tab_anim_, static_cast<float>(tab_), dt, 16.0f);
    for (int i = 0; i < 7; ++i)
    {
        const float target_focus = (i == row_) ? 1.0f : 0.0f;
        row_focus_[i] = approach(row_focus_[i], target_focus, dt, 18.0f);
        row_press_[i] = approach(row_press_[i], 0.0f, dt, 14.0f);
    }
    toggle_anim_[0] = approach(toggle_anim_[0], view_.status.warn_extra ? 1.0f : 0.0f, dt, 16.0f);
    toggle_anim_[1] = approach(toggle_anim_[1], view_.status.close_game ? 1.0f : 0.0f, dt, 16.0f);
    toggle_anim_[2] =
        approach(toggle_anim_[2], view_.status.start_with_system ? 1.0f : 0.0f, dt, 16.0f);
    toggle_anim_[3] =
        approach(toggle_anim_[3], view_.status.parental_enabled ? 1.0f : 0.0f, dt, 16.0f);

    float target_ring = 1.0f;
    if (view_.link == LinkState::online && is_active_state(view_.status.state) &&
        view_.status.limit_seconds > 0)
    {
        target_ring = std::clamp(static_cast<float>(view_.status.remaining_seconds) /
                                     static_cast<float>(view_.status.limit_seconds),
                                 0.0f, 1.0f);
    }
    ring_progress_ = approach(ring_progress_, target_ring, dt, 10.0f);
}

void GuardApp::draw(Frame &frame) const
{
    frame.backdrop = theme_.backdrop;
    frame.backdrop.time = time_;

    Painter paint(frame.scene, ctx_.fonts, theme_, frame.glass_texture);
    const FocusMode fm = current_focus_mode(view_);
    const bool online = view_.link == LinkState::online;
    const bool active = online && is_active_state(view_.status.state);

    // ---- Header ----
    draw_emblem(frame.scene, 128.0f, 92.0f, 30.0f);
    paint.heading("Playtime Guard", 176.0f, 95.0f, 38.0f);
    paint.body("PS4 Playtime Limiter, Daily Budget & Power Controls", 176.0f, 124.0f, 19.5f,
               theme_.text_muted);

    // Top-center Tab Switcher
    const char *tab_labels[] = {"Playtime Limit", "Settings & Alerts"};
    const Rect tabs_rect{760.0f, 64.0f, 440.0f, 56.0f};
    Look tabs_look{};
    paint.tabs(tabs_rect, tab_labels, tab_anim_, tabs_look);

    // Top-right Service & Parental Lock Status Pills
    const Color svc_color = online ? theme_.success
                          : view_.link == LinkState::starting_service ? theme_.warning
                                                                      : theme_.danger;
    const char *svc_label = online ? "SERVICE ACTIVE"
                          : view_.link == LinkState::starting_service ? "STARTING SERVICE"
                                                                      : "SERVICE OFFLINE";
    const float svc_w = paint.label_width(svc_label, 18.5f) + 54.0f;
    const float svc_x = 1720.0f - svc_w;
    draw_pill(paint, svc_x, 91.0f, 44.0f, svc_label, svc_color, Color::rgb(0x131d34, 0.90f),
              theme_.text);

    if (online && view_.status.parental_enabled)
    {
        const bool unlocked = view_.pin_unlocked;
        const char *pin_label = unlocked ? "PIN UNLOCKED" : "PIN LOCKED";
        const Color pin_color = unlocked ? theme_.accent : theme_.warning;
        const float pin_w = paint.label_width(pin_label, 18.5f) + 54.0f;
        draw_pill(paint, svc_x - pin_w - 14.0f, 91.0f, 44.0f, pin_label, pin_color,
                  Color::rgb(0x131d34, 0.90f), theme_.text);
    }
    paint.body("v" + ctx_.app_version, 1744.0f, 99.0f, 20.0f, theme_.text_muted);

    if (tab_ == 0)
    {
        // ---- Left Hero Card: Countdown Ring & Alert Timeline ----
        const Rect left_card{96.0f, 160.0f, 680.0f, 770.0f};
        paint.panel(left_card);

        const float cx = left_card.cx();
        const float cy = 398.0f;
        const float radius = 172.0f;

        Color arc_color = theme_.accent;
        std::string badge_text = "READY TO START";
        Color badge_color = theme_.accent;
        std::string big_readout = format_hms(selected_minutes_ * 60);
        std::string sub_readout =
            std::string(selected_scope_ == "daily" ? "Daily Budget · " : "Per Session · ") +
            (selected_mode_ == "in_game" ? "In-Game Only" : "Total Session");
        std::string third_readout;

        if (!online)
        {
            arc_color = view_.link == LinkState::starting_service ? theme_.warning : theme_.danger;
            badge_color = arc_color;
            if (view_.link == LinkState::starting_service)
                badge_text = "CONNECTING";
            else if (view_.starter_detail.find("34288") != std::string::npos)
                badge_text = "NO RESPONSE";
            else
                badge_text = "NEEDS LOADER";
            big_readout = "--:--";
            sub_readout = view_.link == LinkState::starting_service ? "Starting background guard"
                                                                    : "Guard service offline";
        }
        else if (active)
        {
            const int rem = view_.status.remaining_seconds;
            big_readout = format_hms(rem);
            if (rem <= 60)
                arc_color = theme_.danger;
            else if (rem <= 300)
                arc_color = theme_.warning;
            else
                arc_color = theme_.success;

            if (view_.status.state == "running")
            {
                badge_text = view_.status.game_running ? "COUNTING IN-GAME" : "SESSION RUNNING";
                badge_color = rem <= 300 ? arc_color : theme_.success;
            }
            else if (view_.status.state == "armed")
            {
                badge_text = view_.status.game_running ? "GAME SUSPENDED" : "WAITING FOR GAME";
                badge_color = theme_.warning;
            }
            else if (view_.status.state == "paused")
            {
                badge_text = "PAUSED";
                badge_color = theme_.warning;
            }
            else if (view_.status.state == "expiring")
            {
                badge_text = view_.status.power_action == "rest_mode" ? "ENTERING REST MODE"
                           : view_.status.power_action == "none"      ? "CLOSING GAME"
                                                                      : "TURNING OFF PS4";
                badge_color = theme_.danger;
            }

            if (view_.status.game_running && !view_.status.game_title_id.empty())
            {
                sub_readout = "Game: " + view_.status.game_title_id +
                              (view_.status.game_active ? " (Active)" : " (Suspended)");
            }
            else
            {
                sub_readout = view_.status.mode == "in_game"
                                  ? "Launch a game to begin countdown"
                                  : "Counting down total console time";
            }
            if (view_.status.scope == "daily")
                third_readout = "Daily budget · resets at midnight";
        }
        else if (selected_scope_ == "daily")
        {
            third_readout = "Today left: " + format_hms(view_.status.daily_remaining_seconds);
        }

        // Ring background + active arc
        frame.scene.circle(cx, cy, radius - 22.0f, Color::rgb(0x0c1324, 0.72f));
        frame.scene.ring(cx, cy, radius, 18.0f, Color::rgb(0x223254, 0.85f));
        if (ring_progress_ > 0.005f)
        {
            frame.scene.arc(cx, cy, radius, 18.0f, 0.0f, 2.0f * kPi * ring_progress_, arc_color,
                            true);
        }

        // Status pill above readout inside ring
        draw_pill(paint, cx, cy - 68.0f, 34.0f, badge_text, badge_color,
                  Color::rgb(0x16223c, 0.95f), theme_.text, true);
        paint.heading(big_readout, cx, cy + 20.0f, 64.0f, theme_.text, hui::gfx::Align::center);
        paint.body(sub_readout, cx, cy + 66.0f, 18.5f, theme_.text_muted, hui::gfx::Align::center);
        if (!third_readout.empty())
            paint.body(third_readout, cx, cy + 94.0f, 17.5f, theme_.accent, hui::gfx::Align::center);

        // Milestone timeline strip inside left card
        paint.label("WHEN TIME RUNS DOWN", left_card.x + 36.0f, 622.0f, 18.0f, theme_.text_muted);
        const float tile_w = 144.0f;
        const float tile_gap = 12.0f;
        const float tile_x = left_card.x + 36.0f;
        const float tile_y = 640.0f;

        draw_milestone_chip(paint, {tile_x, tile_y, tile_w, 76.0f}, "5 MIN LEFT", "PS4 Warning",
                            active && view_.status.warned_5m, theme_.warning);
        draw_milestone_chip(paint, {tile_x + (tile_w + tile_gap), tile_y, tile_w, 76.0f},
                            "1 MIN LEFT", view_.status.warn_extra ? "Save Alert" : "Skipped",
                            active && view_.status.warned_1m, theme_.warning);
        draw_milestone_chip(paint, {tile_x + 2.0f * (tile_w + tile_gap), tile_y, tile_w, 76.0f},
                            "15 SEC LEFT", view_.status.warn_extra ? "Final Alert" : "Skipped",
                            active && view_.status.warned_15s, theme_.danger);
        draw_milestone_chip(
            paint, {tile_x + 3.0f * (tile_w + tile_gap), tile_y, tile_w, 76.0f}, "TIME UP",
            power_chip_sub(view_.status.power_action, view_.status.close_game),
            active && view_.status.state == "expiring", theme_.danger);

        // Helpful status explanation box at bottom of left card
        const Rect note_box{left_card.x + 36.0f, 742.0f, left_card.w - 72.0f, 156.0f};
        paint.well(note_box, 16.0f, Color::rgb(0x0b1120, 0.72f));
        const float note_w = note_box.w - 44.0f;
        if (!online)
        {
            paint.heading("Background Service Needed", note_box.x + 22.0f, note_box.y + 40.0f,
                          24.0f, theme_.warning);
            const std::string detail =
                view_.starter_detail.empty()
                    ? "Enable GoldHEN -> Settings -> BinLoader Server (9090), then press Retry. If GoldHEN rejected a payload earlier, reboot the PS4 first."
                    : view_.starter_detail;
            draw_wrapped_body(paint, ctx_.fonts, detail, note_box.x + 22.0f, note_box.y + 78.0f,
                              note_w, 19.0f, 28.0f, theme_.text_muted, 3);
        }
        else if (active)
        {
            paint.heading("Safe to Launch Any Game", note_box.x + 22.0f, note_box.y + 40.0f, 24.0f,
                          theme_.success);
            const std::string active_desc =
                "Exit anytime — background guard warns at 5:00 left, then " +
                power_note_phrase(view_.status.power_action, view_.status.close_game) + ".";
            draw_wrapped_body(paint, ctx_.fonts, active_desc, note_box.x + 22.0f,
                              note_box.y + 78.0f, note_w, 19.0f, 28.0f, theme_.text_muted, 3);
        }
        else
        {
            paint.heading("How It Works", note_box.x + 22.0f, note_box.y + 40.0f, 24.0f);
            const std::string idle_desc =
                view_.status.start_with_system
                    ? "Auto-start on boot is ON. Timer arms with GoldHEN on startup, warns at 5:00, and " +
                          power_note_phrase(view_.status.power_action, view_.status.close_game) + "."
                    : "Pick duration, scope (session or daily), and mode, then start. PS4 notifications pop over games before it " +
                          power_note_phrase(view_.status.power_action, view_.status.close_game) + ".";
            draw_wrapped_body(paint, ctx_.fonts, idle_desc, note_box.x + 22.0f, note_box.y + 78.0f,
                              note_w, 18.5f, 27.0f, theme_.text_muted, 3);
        }

        // ---- Right Panel: Controls ----
        const Rect right_card{812.0f, 160.0f, 1012.0f, 770.0f};
        paint.panel(right_card);

        const float rx = right_card.x + 42.0f;
        const float rw = right_card.w - 84.0f;

        if (fm == FocusMode::offline)
        {
            paint.heading("Start Background Guard", rx, 232.0f, 32.0f);
            paint.body("The PS4 background guard watches your game timer even after you exit this app.",
                       rx, 272.0f, 22.0f, theme_.text_muted);

            Look l0{row_focus_[0], row_press_[0], false};
            paint.button({rx, 336.0f, rw, 76.0f}, "Retry Background Service", ButtonKind::primary, l0);

            Look l1{row_focus_[1], row_press_[1], false};
            paint.button({rx, 434.0f, rw, 72.0f}, "Open Settings & Alerts", ButtonKind::secondary,
                         l1);
        }
        else if (fm == FocusMode::active)
        {
            paint.heading("Active Playtime Controls", rx, 232.0f, 32.0f);
            paint.body("Adjust or cancel the running limit below, or return to the PS4 Home Screen to play.",
                       rx, 270.0f, 21.0f, theme_.text_muted);

            Look l0{row_focus_[0], row_press_[0], false};
            paint.button({rx, 322.0f, rw, 74.0f}, "Add +15 Minutes", ButtonKind::primary, l0);

            Look l1{row_focus_[1], row_press_[1], false};
            paint.button({rx, 416.0f, rw, 70.0f}, "Add +5 Minutes", ButtonKind::secondary, l1);

            Look l2{row_focus_[2], row_press_[2], false};
            const char *pause_label =
                view_.status.state == "paused" ? "Resume Playtime Timer" : "Pause Playtime Timer";
            paint.button({rx, 506.0f, rw, 70.0f}, pause_label, ButtonKind::secondary, l2);

            const Rect cancel_r{rx, 596.0f, rw, 70.0f};
            const Color c_bg = Color::rgb(0x471720, 0.90f);
            const Color c_edge = row_ == 3 ? theme_.danger : theme_.danger.with_alpha(0.45f);
            paint.surface(cancel_r, theme_.radius, c_bg, c_edge, 1.0f - row_press_[3], 2.0f);
            if (row_focus_[3] > 0.02f)
                paint.focus_ring(cancel_r, theme_.radius, row_focus_[3]);
            paint.heading("Cancel Playtime Limit", cancel_r.cx(), cancel_r.cy() + 9.0f, 24.0f,
                          Color::rgb(0xffb4b4), hui::gfx::Align::center);

            Look l4{row_focus_[4], row_press_[4], false};
            paint.button({rx, 696.0f, rw, 66.0f}, "Send Test Notification", ButtonKind::ghost, l4);
        }
        else // idle setup
        {
            paint.heading("Set Playtime Limit", rx, 218.0f, 30.0f);

            // Row 0: Quick Presets
            paint.label("QUICK PRESETS (LEFT / RIGHT)", rx, 260.0f, 17.5f, theme_.text_muted);
            const float chip_gap = 12.0f;
            const float chip_w = (rw - chip_gap * (kPresetCount - 1)) / kPresetCount;
            for (int i = 0; i < kPresetCount; ++i)
            {
                const Rect cr{rx + i * (chip_w + chip_gap), 278.0f, chip_w, 54.0f};
                const bool is_sel = (selected_minutes_ == kPresets[i]);
                const bool is_foc = (row_ == 0 && preset_index_ == i);
                Look cl{is_foc ? row_focus_[0] : 0.0f, 0.0f, false};
                paint.chip(cr, kPresetLabels[i], is_sel ? 1.0f : 0.0f, cl);
            }

            // Row 1: Custom Fine Stepper
            paint.label("CUSTOM DURATION (LEFT / RIGHT +/-5M · L2 / R2 +/-1M)", rx, 362.0f, 17.5f,
                        theme_.text_muted);
            const Rect step_r{rx, 378.0f, rw, 66.0f};
            paint.surface(step_r, 14.0f, Color::rgb(0x162038, 0.88f),
                          row_ == 1 ? theme_.accent : theme_.outline, 1.0f,
                          row_ == 1 ? 1.8f : 1.2f);
            if (row_focus_[1] > 0.02f)
                paint.focus_ring(step_r, 14.0f, row_focus_[1]);
            paint.heading("Playtime Limit", step_r.x + 24.0f, step_r.cy() + 8.0f, 22.0f);
            paint.fill({step_r.x + step_r.w - 360.0f, step_r.cy() - 20.0f, 76.0f, 40.0f}, 10.0f,
                       Color::rgb(0x223052, 0.95f));
            paint.label("- 5m", step_r.x + step_r.w - 322.0f, step_r.cy() + 7.0f, 18.5f,
                        theme_.text, hui::gfx::Align::center);
            paint.heading(format_minutes_label(selected_minutes_) + " (" +
                              std::to_string(selected_minutes_) + " min)",
                          step_r.x + step_r.w - 196.0f, step_r.cy() + 8.0f, 22.0f, theme_.accent,
                          hui::gfx::Align::center);
            paint.fill({step_r.x + step_r.w - 100.0f, step_r.cy() - 20.0f, 76.0f, 40.0f}, 10.0f,
                       Color::rgb(0x223052, 0.95f));
            paint.label("+ 5m", step_r.x + step_r.w - 62.0f, step_r.cy() + 7.0f, 18.5f,
                        theme_.text, hui::gfx::Align::center);

            const float half_w = (rw - 16.0f) * 0.5f;
            const auto draw_pair_card = [&](int row_idx, float y, std::string_view title,
                                            std::string_view desc, bool left_side, bool selected)
            {
                const Rect r{left_side ? rx : (rx + half_w + 16.0f), y, half_w, 74.0f};
                const Color fill = selected ? Color::rgb(0x1b3768, 0.92f)
                                            : Color::rgb(0x162038, 0.85f);
                const Color edge = selected ? theme_.accent : theme_.outline;
                paint.surface(r, 14.0f, fill, edge, 1.0f, selected ? 2.0f : 1.2f);
                if (selected && row_focus_[row_idx] > 0.02f)
                    paint.focus_ring(r, 14.0f, row_focus_[row_idx]);
                paint.heading(title, r.x + 20.0f, r.y + 30.0f, 21.5f,
                              selected ? Color::rgb(0xffffff) : theme_.text);
                paint.body(desc, r.x + 20.0f, r.y + 58.0f, 17.0f,
                           selected ? Color::rgb(0xcbdcff) : theme_.text_muted);
            };

            // Row 2: Timer Scope (Per Session vs Per Day)
            paint.label("LIMIT SCOPE (LEFT / RIGHT TO SWITCH)", rx, 472.0f, 17.5f,
                        theme_.text_muted);
            draw_pair_card(2, 488.0f, "Per Session", "Fresh countdown each time you start", true,
                           selected_scope_ == "session");
            draw_pair_card(2, 488.0f, "Per Day (Daily Budget)",
                           "Saved today · resets at midnight", false, selected_scope_ == "daily");

            // Row 3: Counting Mode
            paint.label("TIMER COUNTING MODE (LEFT / RIGHT TO SWITCH)", rx, 590.0f, 17.5f,
                        theme_.text_muted);
            draw_pair_card(3, 606.0f, "In-Game Only (Recommended)",
                           "Pauses automatically on PS4 Home", true, selected_mode_ == "in_game");
            draw_pair_card(3, 606.0f, "Total Session Countdown", "Counts down nonstop from start",
                           false, selected_mode_ == "session");

            // Row 4: Primary Start Button
            Look l4{row_focus_[4], row_press_[4], false};
            paint.button({rx, 706.0f, rw, 76.0f},
                         "Start " + format_minutes_label(selected_minutes_) +
                             (selected_scope_ == "daily" ? " Daily Limit" : " Playtime Limit"),
                         ButtonKind::primary, l4);

            // Row 5: Test Alert Button
            Look l5{row_focus_[5], row_press_[5], false};
            paint.button({rx, 800.0f, rw, 62.0f}, "Send Test PS4 Warning Notification",
                         ButtonKind::secondary, l5);
        }
    }
    else
    {
        // ---- Tab 1: Settings & Alerts ----
        const Rect card{96.0f, 160.0f, 1728.0f, 770.0f};
        paint.panel(card);
        const float sx = card.x + 48.0f;
        const float sw = card.w - 96.0f;

        paint.heading("System, Power & Parental Settings", sx, 212.0f, 30.0f);
        paint.body("Configure boot startup, warnings, power-off mode, and Parental Control PIN.", sx,
                   244.0f, 19.5f, theme_.text_muted);

        // Row 0: 5-min warning (always enabled)
        const Rect r0{sx, 266.0f, sw, 68.0f};
        paint.surface(r0, 14.0f, Color::rgb(0x162038, 0.85f),
                      row_ == 0 ? theme_.accent : theme_.outline, 1.0f,
                      row_ == 0 ? 1.8f : 1.2f);
        if (row_focus_[0] > 0.02f)
            paint.focus_ring(r0, 14.0f, row_focus_[0]);
        paint.heading("5-Minute Early Warning Notification", r0.x + 24.0f, r0.y + 30.0f, 22.0f);
        paint.body("Always enabled — pops up over your game when 5:00 remain", r0.x + 24.0f,
                   r0.y + 56.0f, 17.5f, theme_.text_muted);
        const float always_w = paint.label_width("ALWAYS ON", 18.0f) + 52.0f;
        draw_pill(paint, r0.x + r0.w - always_w - 24.0f, r0.cy(), 34.0f, "ALWAYS ON",
                  theme_.success, Color::rgb(0x122b25, 0.9f), theme_.text);

        // Toggle row helper
        const auto draw_toggle_row = [&](int idx, float y, float h, std::string_view title,
                                         std::string_view desc, float anim)
        {
            const Rect r{sx, y, sw, h};
            const bool focused = (row_ == idx);
            paint.surface(r, 14.0f, Color::rgb(0x162038, 0.85f),
                          focused ? theme_.accent : theme_.outline, 1.0f,
                          focused ? 1.8f : 1.2f);
            if (row_focus_[idx] > 0.02f)
                paint.focus_ring(r, 14.0f, row_focus_[idx]);
            paint.heading(title, r.x + 24.0f, r.y + 31.0f, 22.0f);
            paint.body(desc, r.x + 24.0f, r.y + 57.0f, 17.5f, theme_.text_muted);
            const Rect tr{r.x + r.w - 104.0f, r.cy() - 20.0f, 78.0f, 40.0f};
            Look lk{0.0f, row_press_[idx], false};
            paint.toggle(tr, anim, lk);
        };

        draw_toggle_row(1, 346.0f, 70.0f, "Final 1-Minute & 15-Second Save Reminders",
                        "Sends two quick follow-up notifications right before closing",
                        toggle_anim_[0]);
        draw_toggle_row(2, 428.0f, 70.0f, "Close Running Game When Time Is Up",
                        "Cleanly closes the active PS4 game before power action runs",
                        toggle_anim_[1]);

        // Row 3: Power Action 3-way selector
        {
            const Rect r3{sx, 510.0f, sw, 74.0f};
            const bool focused = (row_ == 3);
            paint.surface(r3, 14.0f, Color::rgb(0x162038, 0.85f),
                          focused ? theme_.accent : theme_.outline, 1.0f,
                          focused ? 1.8f : 1.2f);
            if (row_focus_[3] > 0.02f)
                paint.focus_ring(r3, 14.0f, row_focus_[3]);
            paint.heading("When Time Is Up (Power Mode)", r3.x + 24.0f, r3.y + 32.0f, 22.0f);
            paint.body("Left / Right switches between full Turn Off, Rest Mode, or Close Game Only",
                       r3.x + 24.0f, r3.y + 58.0f, 17.5f, theme_.text_muted);

            struct PowerOption
            {
                const char *id;
                const char *label;
            };
            const PowerOption opts[3] = {
                {"turn_off", "Turn Off PS4"},
                {"rest_mode", "Rest Mode"},
                {"none", "Close Game Only"},
            };
            const float cw = 196.0f;
            const float cgap = 12.0f;
            const float start_x = r3.x + r3.w - (3.0f * cw + 2.0f * cgap) - 24.0f;
            for (int i = 0; i < 3; ++i)
            {
                const Rect cr{start_x + i * (cw + cgap), r3.cy() - 22.0f, cw, 44.0f};
                const bool sel = (view_.status.power_action == opts[i].id);
                Look cl{focused && sel ? 1.0f : 0.0f, sel ? row_press_[3] : 0.0f, false};
                paint.chip(cr, opts[i].label, sel ? 1.0f : 0.0f, cl);
            }
        }

        // Row 4: Start With System (GoldHEN AutoRun + boot auto-arm)
        const std::string boot_desc =
            view_.status.autorun_available
                ? (view_.status.autorun_enabled
                       ? "GoldHEN AutoRun active — launches on boot & starts your saved limit automatically"
                       : "Register in GoldHEN AutoRun so timer starts automatically when PS4 boots")
                : "Auto-arms saved limit when guard service starts (GoldHEN AutoRun folder not detected)";
        draw_toggle_row(4, 596.0f, 74.0f, "Start Automatically With System", boot_desc,
                        toggle_anim_[2]);

        // Row 5: Parental Control PIN Lock
        {
            const Rect r5{sx, 682.0f, sw, 74.0f};
            const bool focused = (row_ == 5);
            const bool enabled = view_.status.parental_enabled;
            const bool unlocked = view_.pin_unlocked;
            paint.surface(r5, 14.0f, Color::rgb(0x162038, 0.85f),
                          focused ? theme_.accent : theme_.outline, 1.0f,
                          focused ? 1.8f : 1.2f);
            if (row_focus_[5] > 0.02f)
                paint.focus_ring(r5, 14.0f, row_focus_[5]);
            paint.heading("Parental Control PIN Lock", r5.x + 24.0f, r5.y + 32.0f, 22.0f);
            const char *pin_desc =
                !enabled   ? "Require a 4-digit PIN before changing limits, cancelling timers, or editing settings"
                : unlocked ? "Unlocked for this session — use Left / Right to Lock, Change PIN, or Disable"
                           : "Locked — 4-digit PIN required to modify limits, power mode, or boot settings";
            paint.body(pin_desc, r5.x + 24.0f, r5.y + 58.0f, 17.5f, theme_.text_muted);

            if (!enabled)
            {
                const Rect br{r5.x + r5.w - 256.0f, r5.cy() - 22.0f, 232.0f, 44.0f};
                Look cl{focused ? 1.0f : 0.0f, row_press_[5], false};
                paint.chip(br, "Set Up 4-Digit PIN", 0.0f, cl);
            }
            else if (!unlocked)
            {
                const Rect br{r5.x + r5.w - 246.0f, r5.cy() - 22.0f, 222.0f, 44.0f};
                paint.fill(br, 12.0f, Color::rgb(0x3a2612, 0.90f));
                paint.stroke(br, 12.0f, 1.5f, focused ? theme_.accent : theme_.warning);
                paint.label("Unlock with PIN", br.cx(), br.cy() + 6.5f, 18.5f, theme_.text,
                            hui::gfx::Align::center);
            }
            else
            {
                const char *acts[3] = {"Lock Now", "Change PIN", "Disable PIN"};
                const float aw = 152.0f;
                const float agap = 12.0f;
                const float ax = r5.x + r5.w - (3.0f * aw + 2.0f * agap) - 24.0f;
                for (int i = 0; i < 3; ++i)
                {
                    const Rect ar{ax + i * (aw + agap), r5.cy() - 22.0f, aw, 44.0f};
                    const bool is_col = (parental_action_col_ == i);
                    Look cl{(focused && is_col) ? 1.0f : 0.0f, is_col ? row_press_[5] : 0.0f, false};
                    paint.chip(ar, acts[i], 0.0f, cl);
                }
            }
        }

        // Row 6: Action Buttons (Left/Right selects between them)
        Look s6_left{(row_ == 6 && settings_btn_col_ == 0) ? row_focus_[6] : 0.0f,
                     settings_btn_col_ == 0 ? row_press_[6] : 0.0f, !online};
        paint.button({sx, 774.0f, (sw - 20.0f) * 0.5f, 64.0f}, "Send Test PS4 Notification",
                     ButtonKind::primary, s6_left);

        Look s6_right{(row_ == 6 && settings_btn_col_ == 1) ? row_focus_[6] : 0.0f,
                      settings_btn_col_ == 1 ? row_press_[6] : 0.0f, false};
        paint.button({sx + (sw + 20.0f) * 0.5f, 774.0f, (sw - 20.0f) * 0.5f, 64.0f},
                     "Restart / Retry Background Service", ButtonKind::secondary, s6_right);

        const std::string foot =
            online ? "Service: 127.0.0.1:34288  ·  v" + view_.status.version +
                         "  ·  Turn Off: " +
                         (view_.status.shutdown_available ? "Ready" : "Unavailable") +
                         "  ·  Rest Mode: " + (view_.status.rest_available ? "Ready" : "Unavailable") +
                         "  ·  GoldHEN AutoRun: " +
                         (!view_.status.autorun_available ? "Not Detected"
                          : view_.status.autorun_enabled  ? "Enabled"
                                                          : "Off")
                   : "Service offline — enable GoldHEN BinLoader Server (9090) or elfldr (9021), then press Retry (reboot the PS4 if GoldHEN rejected a payload).";
        paint.body(foot, sx, 874.0f, 19.0f, theme_.text_muted);
        if (!view_.status.last_error.empty())
            paint.body("Last error: " + view_.status.last_error, sx, 904.0f, 19.0f, theme_.danger);
    }

    // ---- PIN Entry Modal Glass Overlay ----
    if (pin_modal_.open)
    {
        frame.glass = true;
        Painter ov(frame.overlay, ctx_.fonts, theme_, frame.glass_texture);
        ov.fill({0.0f, 0.0f, 1920.0f, 1080.0f}, 0.0f, Color::rgb(0x040710, 0.80f));
        const Rect modal{540.0f, 250.0f, 840.0f, 560.0f};
        ov.panel(modal);

        draw_pill(ov, modal.cx(), modal.y + 52.0f, 36.0f, "PARENTAL CONTROL",
                  pin_modal_.kind == PinModalKind::set_new ? theme_.accent : theme_.warning,
                  Color::rgb(0x16223c, 0.95f), theme_.text, true);
        ov.heading(pin_modal_.title, modal.cx(), modal.y + 114.0f, 34.0f, theme_.text,
                   hui::gfx::Align::center);
        ov.body(pin_modal_.subtitle, modal.cx(), modal.y + 158.0f, 20.0f, theme_.text_muted,
                hui::gfx::Align::center);

        const float slot_w = 112.0f;
        const float slot_h = 132.0f;
        const float slot_gap = 24.0f;
        const float total_w = 4.0f * slot_w + 3.0f * slot_gap;
        const float sx0 = modal.cx() - total_w * 0.5f;
        const float sy0 = modal.y + 226.0f;

        for (int i = 0; i < 4; ++i)
        {
            const Rect sr{sx0 + i * (slot_w + slot_gap), sy0, slot_w, slot_h};
            const bool focused = (pin_modal_.cursor == i);
            ov.surface(sr, 18.0f,
                       focused ? Color::rgb(0x1b3768, 0.95f) : Color::rgb(0x121c33, 0.92f),
                       focused ? theme_.accent : theme_.outline, 1.0f, focused ? 2.2f : 1.4f);
            if (focused)
                ov.focus_ring(sr, 18.0f, 1.0f);

            const bool reveal = (pin_modal_.kind == PinModalKind::set_new) || focused;
            const std::string glyph =
                reveal ? std::to_string(pin_modal_.digits[static_cast<std::size_t>(i)]) : "*";
            ov.heading(glyph, sr.cx(), sr.cy() + 18.0f, 54.0f,
                       focused ? Color::rgb(0xffffff) : theme_.text, hui::gfx::Align::center);
            if (focused)
            {
                ov.label("+", sr.cx(), sr.y + 26.0f, 18.0f, theme_.accent,
                         hui::gfx::Align::center);
                ov.label("-", sr.cx(), sr.y + sr.h - 12.0f, 18.0f, theme_.accent,
                         hui::gfx::Align::center);
            }
        }

        if (pin_modal_.waiting)
        {
            ov.body("Checking PIN with background service...", modal.cx(), sy0 + slot_h + 44.0f,
                    20.0f, theme_.accent, hui::gfx::Align::center);
        }
        else if (!pin_modal_.error.empty())
        {
            ov.body(pin_modal_.error, modal.cx(), sy0 + slot_h + 44.0f, 20.0f, theme_.danger,
                    hui::gfx::Align::center);
        }
        else
        {
            ov.body("Use D-Pad Left / Right for digit slot, Up / Down for 0-9", modal.cx(),
                    sy0 + slot_h + 44.0f, 19.5f, theme_.text_muted, hui::gfx::Align::center);
        }

        const Button confirm_btn = ctx_.swap_confirm ? Button::circle : Button::cross;
        const Button back_btn = ctx_.swap_confirm ? Button::cross : Button::circle;
        const Hint modal_hints[] = {
            {Button::dpad, "Digit 0-9"},
            {confirm_btn, pin_modal_.kind == PinModalKind::set_new ? "Save PIN" : "Unlock"},
            {back_btn, "Cancel"},
        };
        HintLayout ml;
        ml.cy = modal.y + modal.h - 52.0f;
        ml.size = 32.0f;
        ml.text_size = 21.0f;
        ml.item_gap = 36.0f;
        ml.font = &ctx_.fonts.semibold;
        hui::ui::draw_hints(frame.overlay, ctx_.fonts, GlyphStyle::dark(), modal_hints, 3,
                            modal.cx() + 245.0f, true, ml);
    }

    // ---- Footer: Toast Banner & DualShock Hints ----
    if (banner_timer_ > 0.0f && !banner_text_.empty())
    {
        const Color bc = banner_error_ ? theme_.danger : theme_.success;
        const Rect br{96.0f, 976.0f, 760.0f, 54.0f};
        paint.fill(br, 14.0f, Color::rgb(0x111a2e, 0.94f));
        paint.stroke(br, 14.0f, 1.5f, bc.with_alpha(0.7f));
        paint.fill({br.x + 14.0f, br.cy() - 5.0f, 10.0f, 10.0f}, 100.0f, bc);
        paint.body(banner_text_, br.x + 36.0f, br.cy() + 7.0f, 21.0f, theme_.text);
    }

    const Button confirm_btn = ctx_.swap_confirm ? Button::circle : Button::cross;
    const Button back_btn = ctx_.swap_confirm ? Button::cross : Button::circle;
    const Hint hints[] = {
        {Button::dpad, "Navigate"},
        {confirm_btn, "Select"},
        {Button::l1, "Switch Tab", Button::r1},
        {Button::square, "Test Alert"},
        {back_btn, tab_ == 0 ? "Exit App" : "Back"},
    };
    HintLayout hl;
    hl.cy = 1004.0f;
    hl.size = 34.0f;
    hl.text_size = 22.0f;
    hl.item_gap = 34.0f;
    hl.font = &ctx_.fonts.semibold;
    hui::ui::draw_hints(frame.scene, ctx_.fonts, GlyphStyle::dark(), hints, 5, 1824.0f, true, hl);
}

} // namespace pguard
