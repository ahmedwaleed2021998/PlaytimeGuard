// Playtime Guard for PS4 - Headless Mesa GLES2 preview screenshot generator.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/save_file.hpp"
#include "gfx/gl_headers.hpp"
#include "gfx/renderer.hpp"
#include "guard/client.hpp"
#include "guard/model.hpp"
#include "guard/ui.hpp"
#include "ui/fonts.hpp"

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace
{

class NullTransport final : public pguard::Transport
{
  public:
    pguard::HttpResponse request(std::string_view, std::string_view, std::string_view) override
    {
        return {};
    }
};

bool open_context()
{
    auto get_platform_display = reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(
        eglGetProcAddress("eglGetPlatformDisplayEXT"));
    EGLDisplay display =
        get_platform_display != nullptr
            ? get_platform_display(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr)
            : eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLint major = 0, minor = 0;
    if (display == EGL_NO_DISPLAY || !eglInitialize(display, &major, &minor) ||
        !eglBindAPI(EGL_OPENGL_ES_API))
        return false;
    const EGLint attrs[] = {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    EGLContext ctx = eglCreateContext(display, EGL_NO_CONFIG_KHR, EGL_NO_CONTEXT, attrs);
    return ctx != EGL_NO_CONTEXT && eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, ctx);
}

bool load_font(hui::gfx::Renderer &renderer, const std::string &path, hui::gfx::Font *font,
               hui::ui::FontRef *ref)
{
    std::string data;
    if (!hui::save::read_file(path, &data, hui::gfx::kFontFileLimit) || !font->load(data, false))
        return false;
    ref->font = font;
    ref->texture = renderer.batch().create_font_texture(*font);
    font->forget_atlas();
    return ref->texture != 0;
}

bool save_ppm(const std::string &path, int w, int h, const std::vector<unsigned char> &rgba)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f)
        return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w, h);
    // OpenGL glReadPixels origin is bottom-left; flip vertically when writing.
    std::vector<unsigned char> row(static_cast<std::size_t>(w) * 3);
    for (int y = h - 1; y >= 0; --y)
    {
        const unsigned char *src = &rgba[static_cast<std::size_t>(y) * static_cast<std::size_t>(w) * 4];
        for (int x = 0; x < w; ++x)
        {
            row[static_cast<std::size_t>(x) * 3 + 0] = src[x * 4 + 0];
            row[static_cast<std::size_t>(x) * 3 + 1] = src[x * 4 + 1];
            row[static_cast<std::size_t>(x) * 3 + 2] = src[x * 4 + 2];
        }
        std::fwrite(row.data(), 1, row.size(), f);
    }
    std::fclose(f);
    return true;
}

void render_scenario(hui::gfx::Renderer &renderer, GLuint fbo, int w, int h,
                     pguard::GuardApp &app, const pguard::ModelView &view, int tab,
                     const std::string &out_ppm)
{
    app.set_tab(tab);
    app.apply_status_for_preview(view);
    hui::ui::Feedback fb;
    for (int i = 0; i < 45; ++i)
        app.update({}, 1.0f / 60.0f, fb);

    pguard::Frame frame;
    frame.glass_texture = renderer.glass_texture();
    app.draw(frame);

    renderer.begin();
    renderer.backdrop(frame.backdrop);
    renderer.draw(frame.scene);
    if (frame.glass)
        renderer.glass();
    renderer.draw(frame.overlay);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    renderer.present(fbo, w, h);

    std::vector<unsigned char> rgba(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    save_ppm(out_ppm, w, h, rgba);
}

} // namespace

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    const std::string assets = argv[1];
    const std::string out_dir = argv[2];
    const int w = argc >= 5 ? std::atoi(argv[3]) : 1920;
    const int h = argc >= 5 ? std::atoi(argv[4]) : 1080;

    if (!open_context())
    {
        std::fprintf(stderr, "EGL surfaceless context failed\n");
        return 1;
    }

    hui::gfx::Renderer renderer;
    if (!renderer.init())
    {
        std::fprintf(stderr, "Renderer init failed (cwd shaders)\n");
        return 1;
    }

    hui::gfx::Font light, regular, medium, semibold;
    hui::ui::Fonts fonts;
    if (!load_font(renderer, assets + "/fonts/inter-display-light.huifont", &light, &fonts.display) ||
        !load_font(renderer, assets + "/fonts/inter-regular.huifont", &regular, &fonts.regular) ||
        !load_font(renderer, assets + "/fonts/inter-medium.huifont", &medium, &fonts.mono) ||
        !load_font(renderer, assets + "/fonts/inter-semibold.huifont", &semibold, &fonts.semibold))
    {
        std::fprintf(stderr, "Font load failed\n");
        return 1;
    }
    fonts.pixel = fonts.regular;
    fonts.hand = fonts.regular;

    GLuint color_tex = 0, fbo = 0;
    glGenTextures(1, &color_tex);
    glBindTexture(GL_TEXTURE_2D, color_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color_tex, 0);

    NullTransport transport;
    pguard::GuardModel model(transport, nullptr);
    pguard::AppContext ctx{fonts, model};
    pguard::GuardApp app(ctx);

    // 1. Idle setup screen (daily scope + boot autorun + parental unlocked)
    pguard::ModelView idle;
    idle.link = pguard::LinkState::online;
    idle.status.online = true;
    idle.status.version = "1.1.0";
    idle.status.state = "idle";
    idle.status.default_minutes = 60;
    idle.status.default_mode = "in_game";
    idle.status.default_scope = "daily";
    idle.status.daily_remaining_seconds = 2700;
    idle.status.used_today_seconds = 900;
    idle.status.power_action = "turn_off";
    idle.status.start_with_system = true;
    idle.status.parental_enabled = true;
    idle.status.shutdown_available = true;
    idle.status.rest_available = true;
    idle.status.autorun_available = true;
    idle.status.autorun_enabled = true;
    idle.pin_unlocked = true;
    render_scenario(renderer, fbo, w, h, app, idle, 0, out_dir + "/01_idle_setup.ppm");

    // 2. Active running in-game with 5-minute warning active (4m 42s remaining, Rest Mode configured)
    pguard::ModelView warn5;
    warn5.link = pguard::LinkState::online;
    warn5.status.online = true;
    warn5.status.version = "1.1.0";
    warn5.status.state = "running";
    warn5.status.mode = "in_game";
    warn5.status.scope = "daily";
    warn5.status.power_action = "rest_mode";
    warn5.status.limit_seconds = 3600;
    warn5.status.remaining_seconds = 282;
    warn5.status.daily_remaining_seconds = 282;
    warn5.status.warned_5m = true;
    warn5.status.game_running = true;
    warn5.status.game_active = true;
    warn5.status.game_title_id = "CUSA00419";
    warn5.status.shutdown_available = true;
    warn5.status.rest_available = true;
    warn5.status.parental_enabled = true;
    warn5.pin_unlocked = false;
    warn5.toast_message = "5 minutes left! Save your game notification sent.";
    warn5.toast_seq = 1;
    render_scenario(renderer, fbo, w, h, app, warn5, 0, out_dir + "/02_active_5min_warning.ppm");

    // 3. Settings tab (unlocked, showing Rest Mode + AutoRun + Parental options)
    pguard::ModelView settings = idle;
    settings.status.power_action = "rest_mode";
    render_scenario(renderer, fbo, w, h, app, settings, 1, out_dir + "/03_settings.ppm");

    // 4. Parental Control PIN Modal glass overlay
    settings.pin_unlocked = false;
    app.open_pin_modal_for_preview(true,
                                   "Choose a 4-digit PIN required to change limits or settings.");
    render_scenario(renderer, fbo, w, h, app, settings, 1, out_dir + "/05_parental_pin_modal.ppm");

    // 5. Offline / loader instructions screen
    app.set_tab(0);
    pguard::ModelView offline;
    offline.link = pguard::LinkState::offline;
    offline.starter_detail = "Enable GoldHEN -> Server Settings -> Enable PayLoader Server (9090).";
    pguard::GuardApp offline_app(ctx);
    render_scenario(renderer, fbo, w, h, offline_app, offline, 0,
                    out_dir + "/04_offline_loader.ppm");

    return 0;
}
