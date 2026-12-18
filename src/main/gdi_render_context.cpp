// gdi_render_context.cpp - RendererContext that draws on the CPU (soft/soft_rdp)
// and presents with GDI StretchDIBits. Replaces rt64_render_context.cpp when
// PSR_RENDERER_GDI is ON. Both send_dl() and update_screen() are called on
// ultramodern's gfx thread, so no locking is needed.
// SPDX-License-Identifier: GPL-3.0-or-later
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <memory>

#include "ultramodern/ultramodern.hpp"
#include "ultramodern/config.hpp"

#include "pokestadium_render.h"
#include "debug_server.h"
#include "soft/soft_rdp.h"

extern "C" void pkmnstadium_gdl_submit_snapshot(uint8_t* rdram, uint32_t dl_vaddr,
                                                uint64_t submit_seq);

namespace {

class GdiContext final : public ultramodern::renderer::RendererContext {
public:
    GdiContext(uint8_t* rdram, ultramodern::renderer::WindowHandle handle)
        : rdram_(rdram), renderer_(rdram) {
        setup_result = ultramodern::renderer::SetupResult::Success;
        chosen_api = ultramodern::renderer::GraphicsApi::Auto;
#ifdef _WIN32
        window_ = handle.window;
        smooth_ = std::getenv("PSR_GDI_SMOOTH") != nullptr;
#else
        (void)handle;
#endif
        std::fprintf(stderr, "[gdi] software renderer ready\n");
    }

    bool valid() override { return true; }

    bool update_config(const ultramodern::renderer::GraphicsConfig& old_config,
                       const ultramodern::renderer::GraphicsConfig& new_config) override {
        return !(old_config == new_config);
    }

    void enable_instant_present() override {}

    void send_dl(const OSTask* task) override {
        pkmnstadium::dbg::g_send_dl_count.fetch_add(1);
        if (task->t.type != M_GFXTASK) {
            pkmnstadium::dbg::g_send_dl_other_count.fetch_add(1);
            return;
        }
        const uint64_t seq = pkmnstadium::dbg::g_send_dl_gfx_count.fetch_add(1) + 1;
        const uint32_t list = static_cast<uint32_t>(task->t.data_ptr) & 0x3FFFFFF;
        pkmnstadium_gdl_submit_snapshot(rdram_, list, seq);
        const auto t0 = std::chrono::steady_clock::now();
        renderer_.run_display_list(list);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        frame_ms_ += ms;
        tasks_++;
        if (ms > 100.0 || renderer_.last_aborted()) {
            std::fprintf(stderr, "[gdi] slow display list #%llu: %.0f ms, %u commands, %llu pixels%s\n",
                         static_cast<unsigned long long>(seq), ms, renderer_.last_commands(),
                         static_cast<unsigned long long>(renderer_.last_pixels()),
                         renderer_.last_aborted() ? " (aborted)" : "");
        }
    }

    void update_screen() override {
        pkmnstadium::dbg::g_update_screen_count.fetch_add(1);
        const auto* regs = ultramodern::renderer::get_vi_regs();
        soft::ViState vi;
        vi.status = regs->VI_STATUS_REG;
        vi.origin = regs->VI_ORIGIN_REG;
        vi.width = regs->VI_WIDTH_REG;
        vi.h_start = regs->VI_H_START_REG;
        vi.v_start = regs->VI_V_START_REG;
        vi.x_scale = regs->VI_X_SCALE_REG;
        vi.y_scale = regs->VI_Y_SCALE_REG;
        const bool visible = soft::scanout(rdram_, vi, frame_);
        present(visible);
        if (stats_) {
            const auto now = std::chrono::steady_clock::now();
            frames_++;
            if (now - stats_time_ >= std::chrono::seconds(2)) {
                const double secs = std::chrono::duration<double>(now - stats_time_).count();
                std::fprintf(stderr, "[gdi] %.1f fps, render %.1f ms/frame, %u display lists\n",
                             frames_ / secs, tasks_ ? frame_ms_ / frames_ : 0.0, tasks_);
                stats_time_ = now; frames_ = 0; tasks_ = 0; frame_ms_ = 0;
            }
        }
    }

    void shutdown() override {}
    uint32_t get_display_framerate() const override { return 60; }
    float get_resolution_scale() const override { return 1.0f; }

private:
    void present(bool visible) {
#ifdef _WIN32
        RECT rc;
        if (!GetClientRect(window_, &rc) || rc.right <= 0 || rc.bottom <= 0) return;
        HDC dc = GetDC(window_);
        if (!dc) return;

        // Largest 4:3 rectangle, centred.
        int w = rc.right, h = rc.right * 3 / 4;
        if (h > rc.bottom) { h = rc.bottom; w = rc.bottom * 4 / 3; }
        const int x = (rc.right - w) / 2, y = (rc.bottom - h) / 2;

        if (!visible) {
            PatBlt(dc, 0, 0, rc.right, rc.bottom, BLACKNESS);
        } else {
            // Paint only the borders so the picture does not flicker.
            if (x > 0) {
                PatBlt(dc, 0, 0, x, rc.bottom, BLACKNESS);
                PatBlt(dc, x + w, 0, rc.right - x - w, rc.bottom, BLACKNESS);
            }
            if (y > 0) {
                PatBlt(dc, 0, 0, rc.right, y, BLACKNESS);
                PatBlt(dc, 0, y + h, rc.right, rc.bottom - y - h, BLACKNESS);
            }
            BITMAPINFO bmi{};
            bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
            bmi.bmiHeader.biWidth = frame_.width;
            bmi.bmiHeader.biHeight = -frame_.height;   // top-down
            bmi.bmiHeader.biPlanes = 1;
            bmi.bmiHeader.biBitCount = 32;
            bmi.bmiHeader.biCompression = BI_RGB;
            SetStretchBltMode(dc, smooth_ ? HALFTONE : COLORONCOLOR);
            SetBrushOrgEx(dc, 0, 0, nullptr);
            StretchDIBits(dc, x, y, w, h, 0, 0, frame_.width, frame_.height,
                          frame_.pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        }
        ReleaseDC(window_, dc);
#else
        (void)visible;
#endif
    }

    uint8_t* rdram_;
    soft::Renderer renderer_;
    soft::Image frame_;
    bool stats_ = std::getenv("PSR_GDI_STATS") != nullptr;
    std::chrono::steady_clock::time_point stats_time_ = std::chrono::steady_clock::now();
    uint32_t frames_ = 0, tasks_ = 0;
    double frame_ms_ = 0;
#ifdef _WIN32
    HWND window_ = nullptr;
    bool smooth_ = false;
#endif
};

} // namespace

std::unique_ptr<ultramodern::renderer::RendererContext>
pokestadium::renderer::create_render_context(uint8_t* rdram,
                                             ultramodern::renderer::WindowHandle window_handle,
                                             bool /*developer_mode*/) {
    return std::make_unique<GdiContext>(rdram, window_handle);
}
