// Playtime Guard for PS4 - Host unit tests for client, model and UI state.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "guard/client.hpp"
#include "guard/model.hpp"
#include "guard/ui.hpp"
#include "ui/fonts.hpp"

#include <gtest/gtest.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace
{

class MockTransport final : public pguard::Transport
{
  public:
    struct Call
    {
        std::string method;
        std::string path;
        std::string body;
    };
    std::vector<Call> calls;
    pguard::HttpResponse next{
        200,
        R"({"version":"1.1.0","state":"idle","mode":"in_game","scope":"session","limitSeconds":0,"remainingSeconds":0,"dailyRemainingSeconds":3600,"usedTodaySeconds":0,"budgetDate":"2026-12-04","defaultMinutes":60,"defaultMode":"in_game","defaultScope":"session","powerAction":"turn_off","warnExtra":true,"closeGame":true,"startWithSystem":false,"parentalEnabled":false,"warned5m":false,"warned1m":false,"warned15s":false,"gameRunning":false,"gameActive":false,"gameTitleId":"","shutdownAvailable":true,"restAvailable":true,"autorunAvailable":true,"autorunEnabled":false,"lastError":""})",
        ""};

    pguard::HttpResponse request(std::string_view method, std::string_view path,
                                 std::string_view body) override
    {
        calls.push_back({std::string(method), std::string(path), std::string(body)});
        return next;
    }
};

TEST(GuardClientTest, ParsesStatusAndSendsStartAndParentalPayloads)
{
    MockTransport transport;
    pguard::GuardClient client(transport);

    auto res = client.get_status();
    ASSERT_TRUE(res.ok);
    EXPECT_TRUE(res.status.online);
    EXPECT_EQ(res.status.default_minutes, 60);
    EXPECT_EQ(res.status.default_scope, "session");
    EXPECT_EQ(res.status.power_action, "turn_off");
    EXPECT_EQ(res.status.state, "idle");
    EXPECT_TRUE(res.status.shutdown_available);
    EXPECT_TRUE(res.status.rest_available);
    EXPECT_TRUE(res.status.autorun_available);

    transport.next.body =
        R"({"version":"1.1.0","state":"running","mode":"session","scope":"daily","limitSeconds":1800,"remainingSeconds":1800,"dailyRemainingSeconds":1800,"usedTodaySeconds":0,"budgetDate":"2026-12-04","defaultMinutes":30,"defaultMode":"session","defaultScope":"daily","powerAction":"rest_mode","warnExtra":true,"closeGame":true,"startWithSystem":true,"parentalEnabled":true,"warned5m":false,"warned1m":false,"warned15s":false,"gameRunning":false,"gameActive":false,"gameTitleId":"","shutdownAvailable":true,"restAvailable":true,"autorunAvailable":true,"autorunEnabled":true,"lastError":""})";

    auto started = client.start(30, "session", "daily", "2468");
    ASSERT_TRUE(started.ok);
    EXPECT_EQ(started.status.state, "running");
    EXPECT_EQ(started.status.scope, "daily");
    EXPECT_EQ(started.status.power_action, "rest_mode");
    EXPECT_TRUE(started.status.start_with_system);
    EXPECT_TRUE(started.status.parental_enabled);
    EXPECT_EQ(started.status.remaining_seconds, 1800);
    ASSERT_EQ(transport.calls.size(), 2u);
    EXPECT_EQ(transport.calls[1].path, "/api/start");
    EXPECT_NE(transport.calls[1].body.find("30"), std::string::npos);
    EXPECT_NE(transport.calls[1].body.find("daily"), std::string::npos);
    EXPECT_NE(transport.calls[1].body.find("2468"), std::string::npos);

    auto def = client.set_defaults(45, "in_game", "daily", "rest_mode", true, true, true, "2468");
    ASSERT_TRUE(def.ok);
    EXPECT_EQ(transport.calls[2].path, "/api/defaults");
    EXPECT_NE(transport.calls[2].body.find("rest_mode"), std::string::npos);
    EXPECT_NE(transport.calls[2].body.find("startWithSystem"), std::string::npos);
}

TEST(GuardAppTest, FormatsTimesNavigatesScopeModeAndParentalPinModal)
{
    EXPECT_EQ(pguard::format_hms(3661), "1:01:01");
    EXPECT_EQ(pguard::format_hms(282), "04:42");
    EXPECT_EQ(pguard::format_minutes_label(90), "1h 30m");
    EXPECT_EQ(pguard::format_minutes_label(45), "45 min");

    MockTransport transport;
    pguard::GuardModel model(transport, nullptr);
    hui::ui::Fonts fonts;
    pguard::AppContext ctx{fonts, model};
    pguard::GuardApp app(ctx);

    pguard::ModelView mv;
    mv.link = pguard::LinkState::online;
    mv.status.online = true;
    mv.status.default_minutes = 60;
    mv.status.default_mode = "in_game";
    mv.status.default_scope = "session";
    mv.status.power_action = "turn_off";
    mv.status.parental_enabled = true;
    mv.pin_unlocked = false;
    app.apply_status_for_preview(mv);

    hui::ui::Feedback fb;
    hui::InputFrame in;
    // Row 0 preset: move right from 1h (idx 3) to 1h 30m (idx 4)
    in.nav = hui::Direction::right;
    app.update(in, 0.016f, fb);
    EXPECT_EQ(app.selected_minutes(), 90);

    // Row 1 stepper: L2 adjusts by -1m -> 89m
    in = {};
    in.nav = hui::Direction::down;
    app.update(in, 0.016f, fb);
    in = {};
    in.pressed = hui::action_bit(hui::Action::jump_prev);
    app.update(in, 0.016f, fb);
    EXPECT_EQ(app.selected_minutes(), 89);

    // Row 2 scope: toggle session -> daily
    in = {};
    in.nav = hui::Direction::down;
    app.update(in, 0.016f, fb);
    in = {};
    in.pressed = hui::action_bit(hui::Action::confirm);
    app.update(in, 0.016f, fb);
    EXPECT_EQ(app.selected_scope(), "daily");

    // Row 3 mode: toggle in_game -> session
    in = {};
    in.nav = hui::Direction::down;
    app.update(in, 0.016f, fb);
    in = {};
    in.pressed = hui::action_bit(hui::Action::confirm);
    app.update(in, 0.016f, fb);
    EXPECT_EQ(app.selected_mode(), "session");

    // Row 4 Start button while parental is locked: opens PIN entry modal!
    in = {};
    in.nav = hui::Direction::down;
    app.update(in, 0.016f, fb);
    in = {};
    in.pressed = hui::action_bit(hui::Action::confirm);
    app.update(in, 0.016f, fb);
    EXPECT_TRUE(app.pin_modal_open());

    // Cancel PIN modal via Back
    in = {};
    in.pressed = hui::action_bit(hui::Action::back);
    app.update(in, 0.016f, fb);
    EXPECT_FALSE(app.pin_modal_open());

    // Switch tab via R1
    in = {};
    in.pressed = hui::action_bit(hui::Action::page_next);
    app.update(in, 0.016f, fb);
    EXPECT_EQ(app.tab(), 1);
}

class RetryTransport final : public pguard::Transport
{
  public:
    bool online = false;
    pguard::HttpResponse request(std::string_view, std::string_view, std::string_view) override
    {
        if (!online)
            return {0, "", "Background service is not running."};
        return {200,
                R"({"version":"1.1.0","state":"idle","mode":"in_game","scope":"session","limitSeconds":0,"remainingSeconds":0,"dailyRemainingSeconds":3600,"usedTodaySeconds":0,"budgetDate":"2026-12-04","defaultMinutes":60,"defaultMode":"in_game","defaultScope":"session","powerAction":"turn_off","warnExtra":true,"closeGame":true,"startWithSystem":false,"parentalEnabled":false,"warned5m":false,"warned1m":false,"warned15s":false,"gameRunning":false,"gameActive":false,"gameTitleId":"","shutdownAvailable":true,"restAvailable":true,"autorunAvailable":false,"autorunEnabled":false,"lastError":""})",
                ""};
    }
};

class RetryStarter final : public pguard::starter::Starter
{
  public:
    explicit RetryStarter(RetryTransport &t) : transport(t) {}
    RetryTransport &transport;
    int calls = 0;
    pguard::starter::Result start() override
    {
        calls++;
        if (calls >= 2)
            transport.online = true;
        return {pguard::starter::Outcome::sent, "Background service started."};
    }
};

TEST(GuardModelTest, RetriesStarterOnceIfFirstElfLaunchExitsEarly)
{
    RetryTransport transport;
    RetryStarter starter(transport);
    pguard::GuardModel model(transport, &starter, 100);
    model.start();
    pguard::ModelView snap;
    for (int i = 0; i < 200; ++i)
    {
        snap = model.snapshot();
        if (snap.link == pguard::LinkState::online)
            break;
        usleep(1000);
    }
    model.stop();
    EXPECT_EQ(starter.calls, 2);
    EXPECT_EQ(snap.link, pguard::LinkState::online);
}

} // namespace
