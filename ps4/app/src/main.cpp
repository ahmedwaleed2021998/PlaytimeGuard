// Playtime Guard for PS4 - Console TV app entry point.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "audio/cues.hpp"
#include "audio/mixer.hpp"
#include "core/input.hpp"
#include "core/save_file.hpp"
#include "gfx/renderer.hpp"
#include "guard/client.hpp"
#include "guard/model.hpp"
#include "guard/starter.hpp"
#include "guard/ui.hpp"
#include "platform/ps4/audio_out.hpp"
#include "platform/ps4/display_egl.hpp"
#include "platform/ps4/pad.hpp"
#include "platform/ps4/system.hpp"
#include "ui/fonts.hpp"

#include "gfx/gl_headers.hpp"

#include <cstdint>
#include <span>
#include <string>

extern "C" int sceSystemServiceParamGetInt(int param_id, int *value);

namespace
{

constexpr const char *kAssets = "/app0/assets";
constexpr std::uint16_t kPort = 34288;

bool load_font(hui::gfx::Renderer &renderer, const char *name, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    const std::string path = std::string(kAssets) + "/fonts/" + name;
    if (!hui::save::read_file(path, &data, hui::gfx::kFontFileLimit) || !font->load(data, false))
    {
        hui::sys::log("[PGUARD] font %s failed: %s", name, font->error().c_str());
        return false;
    }
    ref->font = font;
    ref->texture = renderer.batch().create_font_texture(*font);
    font->forget_atlas();
    if (ref->texture == 0)
    {
        ref->font = nullptr;
        hui::sys::log("[PGUARD] font upload failed: %s", name);
        return false;
    }
    return true;
}

} // namespace

int main()
{
    using namespace hui;
#ifdef PGUARD_PS4
    sys::initialize_logging();
#endif
    sys::log("[PGUARD] entry");
#ifdef PGUARD_PS4
    if (!sys::initialize_platform())
    {
        sys::log("[PGUARD] required system module unavailable");
        sys::quit();
    }
#endif

    ps4::Display display;
    const bool modes = ps4::Display::supports_display_modes();
    if (!(modes && display.open(3840, 2160)) && !display.open(1920, 1080))
        sys::startup_failure("display open failed");
    sys::log("[PGUARD] display %dx%d", display.width(), display.height());

    gfx::Renderer renderer;
    gfx::Font light;
    gfx::Font regular;
    gfx::Font medium;
    gfx::Font semibold;
    ui::Fonts fonts;
    if (!renderer.init() ||
        !load_font(renderer, "inter-display-light.huifont", &light, &fonts.display) ||
        !load_font(renderer, "inter-regular.huifont", &regular, &fonts.regular) ||
        !load_font(renderer, "inter-medium.huifont", &medium, &fonts.mono) ||
        !load_font(renderer, "inter-semibold.huifont", &semibold, &fonts.semibold))
    {
        sys::startup_failure("renderer or required font initialization failed");
    }
    fonts.pixel = fonts.regular;
    fonts.hand = fonts.regular;

    ps4::Pad pad;
    pad.open();
    pad.set_light_bar(0x3b, 0x82, 0xf6);

    int enter_assign = 1;
    if (sceSystemServiceParamGetInt(1000, &enter_assign) != 0)
        enter_assign = 1;
    InputTracker tracker;
    InputSettings input_cfg = tracker.settings();
    input_cfg.swap_confirm = (enter_assign == 0);
    tracker.set_settings(input_cfg);

    audio::Mixer mixer;
    mixer.set_bus_gain(audio::Bus::ui, 0.7f);
    ps4::AudioOut audio_out;
    audio_out.start(mixer);
    audio::SoundBank sounds;
    sounds.load(std::string(kAssets) + "/audio/sfx");

    pguard::LoopbackTransport transport(kPort);
    pguard::starter::LoaderStarter starter({}, [](const std::string &line) {
        sys::log("[PGUARD] %s", line.c_str());
    });
    pguard::GuardModel model(transport, &starter);
    model.start();

    pguard::AppContext ctx{fonts, model};
    ctx.app_version = "1.1.0";
    ctx.swap_confirm = input_cfg.swap_confirm;
    ctx.close_app = [] { hui::sys::quit(); };

    pguard::GuardApp app(ctx);
    pguard::Frame frame;
    frame.glass_texture = renderer.glass_texture();

    std::int64_t last = sys::monotonic_us();
    std::uint64_t frames = 0;
    PadSample samples[64];
    ui::Feedback feedback;
    for (;;)
    {
        const std::int64_t now = sys::monotonic_us();
        float dt = frames == 0 ? 1.0f / 60.0f : static_cast<float>(now - last) / 1e6f;
        last = now;
        if (dt > 0.05f)
            dt = 0.05f;

        const std::size_t count = pad.read(samples);
        const InputFrame input = tracker.update(std::span<const PadSample>(samples, count),
                                                static_cast<std::uint64_t>(now));
        feedback.clear();
        app.update(input, dt, feedback);

        for (const audio::CueEvent &event : feedback.cues)
            sounds.play(mixer, audio::SoundSet::glass, event);
        if (feedback.rumble_strength > 0.0f)
            pad.rumble(feedback.rumble_strength, feedback.rumble_seconds);
        pad.tick(dt);

        frame.reset();
        app.draw(frame);

        renderer.begin();
        renderer.backdrop(frame.backdrop);
        renderer.draw(frame.scene);
        if (frame.glass)
            renderer.glass();
        renderer.draw(frame.overlay);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        renderer.present(0, display.width(), display.height());

        if (frames == 0)
        {
            if (!sys::hide_splash_screen())
                sys::startup_failure("could not release system splash screen");
        }
        if (!display.swap())
        {
            sys::log("[PGUARD] swap failed");
            // A parked process would keep the dead app as the foreground BigApp
            // forever: it can't be closed and the next game launch hangs. Exit.
            sys::quit();
        }
        ++frames;

        constexpr std::int64_t frame_budget_us = 1000000 / 60;
        const std::int64_t elapsed = sys::monotonic_us() - now;
        if (elapsed >= 0 && elapsed < frame_budget_us)
            sys::sleep_us(static_cast<std::uint32_t>(frame_budget_us - elapsed));
    }
}
