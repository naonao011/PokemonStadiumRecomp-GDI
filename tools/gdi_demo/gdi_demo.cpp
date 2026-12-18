// gdi_demo.cpp - checks the software renderer and GDI presentation without a ROM.
// Builds a small F3DEX2 display list (clear, spinning Gouraud + textured quad,
// translucent quad, texture rectangle) in a fake RDRAM and renders it.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>
#include "../../src/main/soft/soft_rdp.h"
#ifdef _WIN32
#include <windows.h>
#endif

namespace {
std::vector<uint8_t> ram(8 * 1024 * 1024);
void w16(uint32_t a, uint16_t v) { std::memcpy(&ram[a ^ 2], &v, 2); }
void w32(uint32_t a, uint32_t v) { std::memcpy(&ram[a], &v, 4); }
void w8(uint32_t a, uint8_t v) { ram[a ^ 3] = v; }

constexpr uint32_t DL = 0x1000, MTX_P = 0x20000, MTX_M = 0x20040, VP = 0x20080,
                   VTX = 0x21000, TEX = 0x30000, ZB = 0x100000, FB = 0x200000;
uint32_t pc;
void cmd(uint32_t a, uint32_t b) { w32(pc, a); w32(pc + 4, b); pc += 8; }

void matrix(uint32_t a, const float m[16]) {
    for (int i = 0; i < 16; i++) {
        const int32_t f = static_cast<int32_t>(m[i] * 65536.0f);
        w16(a + i * 2, static_cast<uint16_t>(f >> 16));
        w16(a + 32 + i * 2, static_cast<uint16_t>(f));
    }
}
void vertex(int i, int x, int y, int z, int s, int t, uint32_t rgba) {
    const uint32_t a = VTX + i * 16;
    w16(a, x); w16(a + 2, y); w16(a + 4, z); w16(a + 6, 0);
    w16(a + 8, s * 32); w16(a + 10, t * 32);
    for (int k = 0; k < 4; k++) w8(a + 12 + k, rgba >> (24 - 8 * k));
}
// combiner mux: (a-b)*c+d for colour and alpha, identical in both cycles
void combine(int a, int b, int c, int d, int aa, int ab, int ac, int ad) {
    cmd(0xFC000000u | (a << 20) | (c << 15) | (aa << 12) | (ac << 9) | (a << 5) | c,
        (uint32_t(b) << 28) | (b << 24) | (aa << 21) | (ac << 18) | (d << 15) | (ab << 12) |
        (ad << 9) | (d << 6) | (ab << 3) | ad);
}
void rect(uint32_t op, int x0, int y0, int x1, int y1) {
    cmd((op << 24) | ((x1 * 4) << 12) | (y1 * 4), ((x0 * 4) << 12) | (y0 * 4));
}

void build(float angle) {
    // 32x32 RGBA16 checker texture
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++)
            w16(TEX + (y * 32 + x) * 2, ((x / 8 + y / 8) & 1) ? 0xFFFF : 0xF801);

    const float proj[16] = { 1.5f,0,0,0, 0,2,0,0, 0,0,-1.02f,-1, 0,0,-20.2f,0 };
    const float c = std::cos(angle), s = std::sin(angle);
    const float model[16] = { c,0,-s,0, 0,1,0,0, s,0,c,0, 0,0,-260,1 };
    matrix(MTX_P, proj);
    matrix(MTX_M, model);
    const uint16_t vp[8] = { 640, 480, 511, 0, 640, 480, 511, 0 };
    for (int i = 0; i < 8; i++) w16(VP + i * 2, vp[i]);
    vertex(0, -80,  80, 0,  0,  0, 0xFFFFFFFF);
    vertex(1,  80,  80, 0, 64,  0, 0xFFFF40FF);
    vertex(2,  80, -80, 0, 64, 64, 0x40FFFFFF);
    vertex(3, -80, -80, 0,  0, 64, 0xFF40FFFF);

    pc = DL;
    cmd(0xED000000, (320 * 4 << 12) | 240 * 4);          // scissor
    cmd(0xE3000A01, 3u << 20);                           // cycle type: fill
    cmd(0xFF100000 | 319, ZB);                           // clear Z
    cmd(0xF7000000, 0xFFFCFFFC);
    rect(0xF6, 0, 0, 319, 239);
    cmd(0xFF100000 | 319, FB);                           // clear colour
    cmd(0xFE000000, ZB);
    cmd(0xF7000000, 0x21152115);
    rect(0xF6, 0, 0, 319, 239);

    cmd(0xE3000A01, 0);                                  // 1-cycle
    cmd(0xE3000C00 | 0x01, 2u << 12);                    // bilinear
    cmd(0xEF000000 | (2u << 12), 0x00502078 | 0x4000);   // bilerp, opaque Z surface
    cmd(0xDA380007, MTX_P);
    cmd(0xDA380003, MTX_M);
    cmd(0xDC080008, VP);
    cmd(0xD9000000, 0x00200005);                         // Z, shade, smooth
    cmd(0xD7000002, 0xFFFFFFFF);                         // texture on
    cmd(0xFD100000 | 31, TEX);
    cmd(0xF5100000, 7u << 24);
    cmd(0xF3000000, (7u << 24) | (1023u << 12) | 256);
    cmd(0xF5100000 | (8 << 9), (5u << 14) | (5u << 4));
    cmd(0xF2000000, (124u << 12) | 124);
    combine(1, 8, 4, 7, 1, 7, 4, 7);                     // TEXEL0 * SHADE
    cmd(0x01004008, VTX);
    cmd(0x06000406, 0x00000204);                         // two triangles

    // translucent quad (XLU blend) using the primitive colour
    combine(15, 15, 31, 3, 7, 7, 7, 3);
    cmd(0xFA000000, 0x2080FF80);
    cmd(0xEF000000, 0x00504240);
    cmd(0xD9000000, 0x00000001);
    rect(0xF6, 40, 40, 160, 120);

    // HUD-style texture rectangle
    combine(15, 15, 31, 1, 7, 7, 7, 1);
    cmd(0xEF000000, 0x00000000);
    cmd(0xE4000000 | (72 * 4 << 12) | 232 * 4, (8 * 4 << 12) | 168 * 4);
    cmd(0xE1000000, 0);
    cmd(0xF1000000, (512u << 16) | 512u);
    cmd(0xDF000000, 0);
}

soft::ViState vi_state() {
    soft::ViState vi;
    vi.status = 2; vi.origin = FB; vi.width = 320;
    vi.h_start = (108 << 16) | 748; vi.v_start = (35 << 16) | 515;
    vi.x_scale = 0x200; vi.y_scale = 0x400;
    return vi;
}

void frame(soft::Renderer& r, soft::Image& img, float angle) {
    build(angle);
    r.run_display_list(DL);
    soft::scanout(ram.data(), vi_state(), img);
}
} // namespace

#ifdef _WIN32
static soft::Image g_img;
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    return DefWindowProcA(h, m, w, l);
}
int main() {
    WNDCLASSA wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "gdi_demo";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    RegisterClassA(&wc);
    RECT rc{0, 0, 960, 720};
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA("gdi_demo", "GDI software renderer demo", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              0, 0, rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, wc.hInstance, nullptr);
    soft::Renderer r(ram.data());
    float angle = 0.6f;
    for (;;) {
        MSG msg;
        while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            DispatchMessageA(&msg);
        }
        frame(r, g_img, angle);
        angle += 0.02f;
        GetClientRect(hwnd, &rc);
        HDC dc = GetDC(hwnd);
        BITMAPINFO bmi{};
        bmi.bmiHeader = { sizeof(BITMAPINFOHEADER), g_img.width, -g_img.height, 1, 32, BI_RGB };
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, g_img.width, g_img.height,
                      g_img.pixels.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
        ReleaseDC(hwnd, dc);
        Sleep(16);
    }
}
#else
int main() { // headless: write one frame as PPM
    soft::Renderer r(ram.data());
    soft::Image img;
    frame(r, img, 0.6f);
    FILE* f = std::fopen("demo.ppm", "wb");
    std::fprintf(f, "P6\n%d %d\n255\n", img.width, img.height);
    for (uint32_t p : img.pixels) { std::fputc(p >> 16, f); std::fputc(p >> 8, f); std::fputc(p, f); }
    std::fclose(f);
}
#endif
