// Playtime Guard for PS4 - Native TV app UI state and rendering.
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "core/input.hpp"
#include "gfx/backdrop_spec.hpp"
#include "gfx/draw_list.hpp"
#include "guard/model.hpp"
#include "ui/feedback.hpp"
#include "ui/fonts.hpp"
#include "ui/theme.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <string>

namespace pguard
{

struct Frame
{
    hui::gfx::BackdropSpec backdrop;
    hui::gfx::DrawList scene;
    hui::gfx::DrawList overlay;
    std::uint32_t glass_texture = 0;
    bool glass = false;

    void reset()
    {
        scene.clear();
        overlay.clear();
        glass = false;
    }
};

struct AppContext
{
    AppContext(const hui::ui::Fonts &f, GuardModel &m) : fonts(f), model(m) {}
    const hui::ui::Fonts &fonts;
    GuardModel &model;
    std::string app_version = "1.1.0";
    std::function<void()> close_app{};
    bool swap_confirm = false;
};

class GuardApp
{
  public:
    explicit GuardApp(AppContext context);

    void update(const hui::InputFrame &input, float dt, hui::ui::Feedback &feedback);
    void draw(Frame &frame) const;

    // Exposed for scripted host previews and unit tests.
    int tab() const { return tab_; }
    int row() const { return row_; }
    int selected_minutes() const { return selected_minutes_; }
    const std::string &selected_mode() const { return selected_mode_; }
    const std::string &selected_scope() const { return selected_scope_; }
    bool pin_modal_open() const { return pin_modal_.open; }
    void set_tab(int tab);
    void apply_status_for_preview(const ModelView &view);
    void open_pin_modal_for_preview(bool setting_new_pin, std::string_view subtitle = "");

  private:
    enum class FocusMode : std::uint8_t
    {
        idle,
        active,
        offline,
        settings,
    };

    enum class PinModalKind : std::uint8_t
    {
        verify_unlock,
        set_new,
    };

    enum class PendingAction : std::uint8_t
    {
        none,
        start_limit,
        extend_limit,
        toggle_pause,
        cancel_limit,
        save_defaults,
    };

    struct PinModalState
    {
        bool open = false;
        PinModalKind kind = PinModalKind::verify_unlock;
        PendingAction pending = PendingAction::none;
        int pending_minutes = 0;
        std::string pending_mode;
        std::string pending_scope;
        std::string pending_power;
        bool pending_warn_extra = true;
        bool pending_close_game = true;
        bool pending_start_with_system = false;
        std::string title;
        std::string subtitle;
        std::array<int, 4> digits{0, 0, 0, 0};
        int cursor = 0;
        bool waiting = false;
        std::string error;
    };

    FocusMode current_focus_mode(const ModelView &view) const;
    void clamp_focus(FocusMode fm);
    void sync_defaults_once(const ModelView &view);
    void adjust_minutes(int delta, hui::ui::Feedback &feedback);
    bool needs_pin() const;
    void open_pin_modal(PinModalKind kind, PendingAction pending, std::string_view title,
                        std::string_view subtitle);
    void update_pin_modal(const hui::InputFrame &input, hui::ui::Feedback &feedback);
    void execute_pending_from_pin();
    void commit_settings(bool warn_extra, bool close_game, std::string_view power_action,
                         bool start_with_system);

    AppContext ctx_;
    hui::ui::Theme theme_;
    ModelView view_;
    bool defaults_synced_ = false;
    int selected_minutes_ = 60;
    std::string selected_mode_ = "in_game";
    std::string selected_scope_ = "session";
    int preset_index_ = 3; // 60 min default

    int tab_ = 0; // 0 = Playtime Limit, 1 = Settings & Alerts
    int row_ = 0;
    int parental_action_col_ = 0; // 0=Lock Now, 1=Change PIN, 2=Disable PIN
    int settings_btn_col_ = 0;    // 0=Test Alert, 1=Restart Service
    float time_ = 0.0f;
    float tab_anim_ = 0.0f;

    // Animated ring progress (0..1) and local toast fade
    float ring_progress_ = 1.0f;
    std::uint64_t seen_toast_seq_ = 0;
    std::uint64_t seen_pin_seq_ = 0;
    std::string banner_text_;
    bool banner_error_ = false;
    float banner_timer_ = 0.0f;

    PinModalState pin_modal_;
    std::array<float, 7> row_focus_{};
    std::array<float, 7> row_press_{};
    std::array<float, 4> toggle_anim_{1.0f, 1.0f, 0.0f, 0.0f};
    bool has_override_view_ = false;
};

std::string format_hms(int seconds);
std::string format_minutes_label(int minutes);

} // namespace pguard
