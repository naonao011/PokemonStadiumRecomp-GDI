// soft_rdp.cpp - see soft_rdp.h.
// Accuracy notes: no coverage-based anti-aliasing, no mipmap LOD, bilinear
// instead of the N64 3-point filter, linear 16-bit depth.
// SPDX-License-Identifier: GPL-3.0-or-later
#include "soft_rdp.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace soft {
namespace {

// combiner sources
enum { COMB, T0, T1, PRIM, SHADE, ENV, ONE, NOISE, ZERO, COMB_A, T0_A, T1_A,
       PRIM_A, SHADE_A, ENV_A, LODF, PRIMLOD, K4, K5, KEYC, KEYS };

inline int sx16(uint32_t v) { return static_cast<int16_t>(v & 0xFFFF); }
inline int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
inline void set4(int* d, int r, int g, int b, int a) { d[0] = r; d[1] = g; d[2] = b; d[3] = a; }
inline void unpack32(uint32_t v, int* d) { set4(d, v >> 24, (v >> 16) & 255, (v >> 8) & 255, v & 255); }
inline void rgba16(uint16_t v, int* d) {
    int r = v >> 11, g = (v >> 6) & 31, b = (v >> 1) & 31;
    set4(d, (r << 3) | (r >> 2), (g << 3) | (g >> 2), (b << 3) | (b >> 2), (v & 1) ? 255 : 0);
}

void mat_mul(float out[4][4], const float a[4][4], const float b[4][4]) {
    float r[4][4];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j] + a[i][3] * b[3][j];
    std::memcpy(out, r, sizeof(r));
}

void normalize(float v[3]) {
    float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (l > 0) { v[0] /= l; v[1] /= l; v[2] /= l; }
}

} // namespace

// ---------------------------------------------------------------- VI scanout

bool scanout(const uint8_t* rdram, const ViState& vi, Image& out) {
    const int type = vi.status & 3;
    if (type < 2 || vi.width == 0 || vi.width > 1024) return false;
    const int hs = (vi.h_start >> 16) & 0x3FF, he = vi.h_start & 0x3FF;
    const int vs = (vi.v_start >> 16) & 0x3FF, ve = vi.v_start & 0x3FF;
    int w = ((he - hs) * static_cast<int>(vi.x_scale & 0xFFF)) >> 10;
    int h = (((ve - vs) >> 1) * static_cast<int>(vi.y_scale & 0xFFF)) >> 10;
    w = std::min(w, static_cast<int>(vi.width));
    if (w <= 0 || h <= 0 || h > 600) return false;

    out.width = w;
    out.height = h;
    out.pixels.resize(static_cast<size_t>(w) * h);
    const uint32_t origin = vi.origin & 0xFFFFFF;
    for (int y = 0; y < h; y++) {
        uint32_t* dst = &out.pixels[static_cast<size_t>(y) * w];
        for (int x = 0; x < w; x++) {
            const uint32_t index = static_cast<uint32_t>(y) * vi.width + x;
            if (type == 2) {
                const uint32_t a = (origin + index * 2) & 0xFFFFFF;
                int c[4];
                rgba16(*reinterpret_cast<const uint16_t*>(rdram + (a ^ 2)), c);
                dst[x] = (c[0] << 16) | (c[1] << 8) | c[2];
            } else {
                const uint32_t a = (origin + index * 4) & 0xFFFFFC;
                dst[x] = *reinterpret_cast<const uint32_t*>(rdram + a) >> 8;
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------- display list

void Renderer::set_other_mode(uint32_t& mode, uint32_t w0, uint32_t w1) {
    const int len = (w0 & 0xFF) + 1;
    const int shift = 32 - static_cast<int>((w0 >> 8) & 0xFF) - len;
    if (shift < 0 || len > 32) return;
    const uint32_t mask = static_cast<uint32_t>(((uint64_t(1) << len) - 1) << shift);
    mode = (mode & ~mask) | (w1 & mask);
}

void Renderer::run_display_list(uint32_t address) {
    uint32_t stack[32];
    int depth = 0;
    uint32_t pc = address & kMask;
    uint32_t half1 = 0;

    // Per-task state, as after a fresh microcode load.
    std::memset(segment_, 0, sizeof(segment_));
    mv_top_ = 0;
    geometry_mode_ = 0;
    num_lights_ = 0;
    commands_ = 0;
    pixels_ = 0;
    aborted_ = false;

    // Hard limit so that a corrupt list cannot hang the graphics thread.
    for (int budget = 2000000; budget > 0; budget--) {
        const uint32_t w0 = r32(pc), w1 = r32(pc + 4);
        pc += 8;
        commands_++;
        if (aborted_) return;
        switch (w0 >> 24) {
        case 0x01: { // G_VTX
            const int n = (w0 >> 12) & 0xFF, end = (w0 >> 1) & 0x7F;
            load_vertices(seg(w1), end - n, n);
            break;
        }
        case 0x02: modify_vertex((w0 >> 16) & 0xFF, (w0 & 0xFFFF) / 2, w1); break;
        case 0x03: // G_CULLDL
            if (culled((w0 & 0xFFFF) / 2, (w1 & 0xFFFF) / 2)) {
                if (depth == 0) return;
                pc = stack[--depth];
            }
            break;
        case 0x04: pc = seg(half1); break; // G_BRANCH_Z: always take the detailed branch
        case 0x05: // G_TRI1
            triangle(((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2, (w0 & 0xFF) / 2);
            break;
        case 0x06: // G_TRI2
        case 0x07: // G_QUAD
            triangle(((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2, (w0 & 0xFF) / 2);
            triangle(((w1 >> 16) & 0xFF) / 2, ((w1 >> 8) & 0xFF) / 2, (w1 & 0xFF) / 2);
            break;
        case 0x08: line(((w0 >> 16) & 0xFF) / 2, ((w0 >> 8) & 0xFF) / 2); break;
        case 0xD7: // G_TEXTURE
            tex_tile_ = (w0 >> 8) & 7;
            tex_sc_ = static_cast<float>(w1 >> 16);
            tex_tc_ = static_cast<float>(w1 & 0xFFFF);
            break;
        case 0xD8: mv_top_ = std::max(0, mv_top_ - static_cast<int>(w1 / 64));
                   mat_mul(mvp_, modelview_[mv_top_], projection_); break;
        case 0xD9: geometry_mode_ = (geometry_mode_ & (w0 & 0xFFFFFF)) | w1; break;
        case 0xDA: load_matrix(seg(w1), (w0 & 0xFF) ^ 1); break;
        case 0xDB: moveword(w0, w1); break;
        case 0xDC: movemem(w0, w1); break;
        case 0xDE: // G_DL
            if (((w0 >> 16) & 0xFF) == 0) {
                if (depth == 32) return;
                stack[depth++] = pc;
            }
            pc = seg(w1);
            break;
        case 0xDF: // G_ENDDL
            if (depth == 0) return;
            pc = stack[--depth];
            break;
        case 0xE1: half1 = w1; break;
        case 0xE2: set_other_mode(other_l_, w0, w1); break;
        case 0xE3: set_other_mode(other_h_, w0, w1); break;
        case 0xE4: // G_TEXRECT, followed by two RDPHALF words
        case 0xE5:
            tex_rect(w0, w1, r32(pc + 4), r32(pc + 12), (w0 >> 24) == 0xE5);
            pc += 16;
            break;
        case 0xEC:
            set4(src_[K4], (w1 >> 9) & 255, (w1 >> 9) & 255, (w1 >> 9) & 255, 0);
            set4(src_[K5], w1 & 255, w1 & 255, w1 & 255, 0);
            break;
        case 0xED:
            scissor_[0] = ((w0 >> 12) & 0xFFF) >> 2;
            scissor_[1] = (w0 & 0xFFF) >> 2;
            scissor_[2] = ((w1 >> 12) & 0xFFF) >> 2;
            scissor_[3] = (w1 & 0xFFF) >> 2;
            break;
        case 0xEE: prim_z_ = (w1 >> 16) & 0x7FFF; break;
        case 0xEF: other_h_ = w0 & 0xFFFFFF; other_l_ = w1; break;
        case 0xF0: load_tlut(w0, w1); break;
        case 0xF2: {
            Tile& t = tiles_[(w1 >> 24) & 7];
            t.uls = (w0 >> 12) & 0xFFF; t.ult = w0 & 0xFFF;
            t.lrs = (w1 >> 12) & 0xFFF; t.lrt = w1 & 0xFFF;
            break;
        }
        case 0xF3: load_block(w0, w1); break;
        case 0xF4: load_tile(w0, w1); break;
        case 0xF5: {
            Tile& t = tiles_[(w1 >> 24) & 7];
            t.fmt = (w0 >> 21) & 7; t.siz = (w0 >> 19) & 3;
            t.line = (w0 >> 9) & 0x1FF; t.tmem = w0 & 0x1FF;
            t.palette = (w1 >> 20) & 15;
            t.cmt = (w1 >> 18) & 3; t.maskt = (w1 >> 14) & 15; t.shiftt = (w1 >> 10) & 15;
            t.cms = (w1 >> 8) & 3;  t.masks = (w1 >> 4) & 15;  t.shifts = w1 & 15;
            break;
        }
        case 0xF6: fill_rect(w0, w1); break;
        case 0xF7: fill_color_ = w1; break;
        case 0xF8: unpack32(w1, fog_); break;
        case 0xF9: unpack32(w1, blend_); break;
        case 0xFA: prim_lod_ = w0 & 255; unpack32(w1, prim_); break;
        case 0xFB: unpack32(w1, env_); break;
        case 0xFC: combine0_ = w0 & 0xFFFFFF; combine1_ = w1; break;
        case 0xFD:
            timg_siz_ = (w0 >> 19) & 3;
            timg_width_ = (w0 & 0xFFF) + 1;
            timg_ = seg(w1);
            break;
        case 0xFE: zimg_ = seg(w1); break;
        case 0xFF:
            cimg_siz_ = (w0 >> 19) & 3;
            cimg_width_ = (w0 & 0xFFF) + 1;
            cimg_ = seg(w1);
            break;
        case 0x00: case 0xE0: case 0xE6: case 0xE7: case 0xE8: case 0xE9:
        case 0xEA: case 0xEB: case 0xDD:
            break; // syncs, no-ops, colour keys and microcode switching need no work
        default: {
            const int op = w0 >> 24;
            if (!seen_unknown_[op]) {
                seen_unknown_[op] = true;
                std::fprintf(stderr, "[soft-rdp] unhandled opcode 0x%02X (w0=%08X w1=%08X)\n", op, w0, w1);
            }
            break;
        }
        }
    }
    aborted_ = true;
    std::fprintf(stderr, "[soft-rdp] display list exceeded the command budget\n");
}

// ---------------------------------------------------------------- geometry

void Renderer::load_matrix(uint32_t addr, uint32_t params) {
    float m[4][4];
    for (int i = 0; i < 16; i++) {
        const int32_t fixed = static_cast<int32_t>(
            (static_cast<uint32_t>(r16(addr + i * 2)) << 16) | r16(addr + 32 + i * 2));
        m[i / 4][i % 4] = fixed / 65536.0f;
    }
    const bool push = params & 1, load = params & 2, proj = params & 4;
    if (proj) {
        if (load) std::memcpy(projection_, m, sizeof(m));
        else mat_mul(projection_, m, projection_);
    } else {
        if (push && mv_top_ < 31) {
            std::memcpy(modelview_[mv_top_ + 1], modelview_[mv_top_], sizeof(m));
            mv_top_++;
        }
        if (load) std::memcpy(modelview_[mv_top_], m, sizeof(m));
        else mat_mul(modelview_[mv_top_], m, modelview_[mv_top_]);
    }
    mat_mul(mvp_, modelview_[mv_top_], projection_);
}

void Renderer::load_vertices(uint32_t addr, int first, int count) {
    if (first < 0 || count < 0 || first + count > 64) return;
    const bool lighting = geometry_mode_ & 0x20000;
    for (int i = 0; i < count; i++, addr += 16) {
        Vertex& v = vtx_[first + i];
        const float x = static_cast<float>(sx16(r16(addr)));
        const float y = static_cast<float>(sx16(r16(addr + 2)));
        const float z = static_cast<float>(sx16(r16(addr + 4)));
        v.x = x * mvp_[0][0] + y * mvp_[1][0] + z * mvp_[2][0] + mvp_[3][0];
        v.y = x * mvp_[0][1] + y * mvp_[1][1] + z * mvp_[2][1] + mvp_[3][1];
        v.z = x * mvp_[0][2] + y * mvp_[1][2] + z * mvp_[2][2] + mvp_[3][2];
        v.w = x * mvp_[0][3] + y * mvp_[1][3] + z * mvp_[2][3] + mvp_[3][3];
        v.screen = false;

        int s = sx16(r16(addr + 8)), t = sx16(r16(addr + 10));
        v.s = s * tex_sc_ / 65536.0f / 32.0f;
        v.t = t * tex_tc_ / 65536.0f / 32.0f;
        v.a = r8(addr + 15);

        if (!lighting) {
            v.r = r8(addr + 12); v.g = r8(addr + 13); v.b = r8(addr + 14);
        } else {
            const float n[3] = { static_cast<float>(static_cast<int8_t>(r8(addr + 12))),
                                 static_cast<float>(static_cast<int8_t>(r8(addr + 13))),
                                 static_cast<float>(static_cast<int8_t>(r8(addr + 14))) };
            float e[3];
            const auto& mv = modelview_[mv_top_];
            for (int j = 0; j < 3; j++) e[j] = n[0] * mv[0][j] + n[1] * mv[1][j] + n[2] * mv[2][j];
            normalize(e);
            const Light& amb = lights_[num_lights_];
            float c[3] = { amb.col[0], amb.col[1], amb.col[2] };
            for (int l = 0; l < num_lights_; l++) {
                const Light& L = lights_[l];
                float d = e[0] * L.dir[0] + e[1] * L.dir[1] + e[2] * L.dir[2];
                if (d <= 0) continue;
                for (int j = 0; j < 3; j++) c[j] += d * L.col[j];
            }
            v.r = std::min(c[0], 255.0f); v.g = std::min(c[1], 255.0f); v.b = std::min(c[2], 255.0f);

            if (geometry_mode_ & 0x40000) { // G_TEXTURE_GEN
                auto dot = [&](const Light& L) {
                    return std::clamp(e[0] * L.dir[0] + e[1] * L.dir[1] + e[2] * L.dir[2], -1.0f, 1.0f);
                };
                float u = dot(lookat_[0]), w = dot(lookat_[1]);
                if (geometry_mode_ & 0x80000) { // linear
                    u = std::acos(-u) * (32768.0f / 3.14159265f);
                    w = std::acos(-w) * (32768.0f / 3.14159265f);
                } else {
                    u = (u + 1.0f) * 16384.0f;
                    w = (w + 1.0f) * 16384.0f;
                }
                v.s = u * tex_sc_ / 65536.0f / 32.0f;
                v.t = w * tex_tc_ / 65536.0f / 32.0f;
            }
        }
        if (geometry_mode_ & 0x10000) { // G_FOG: fog factor travels in shade alpha
            const float zn = v.w > 0.001f ? std::clamp(v.z / v.w, -1.0f, 1.0f) : -1.0f;
            v.a = std::clamp(zn * fog_mul_ + fog_off_, 0.0f, 255.0f);
        }
    }
}

void Renderer::modify_vertex(int where, int index, uint32_t value) {
    if (index < 0 || index >= 64) return;
    Vertex& v = vtx_[index];
    switch (where) {
    case 0x10:
        v.r = static_cast<float>(value >> 24); v.g = static_cast<float>((value >> 16) & 255);
        v.b = static_cast<float>((value >> 8) & 255); v.a = static_cast<float>(value & 255);
        break;
    case 0x14: v.s = sx16(value >> 16) / 32.0f; v.t = sx16(value) / 32.0f; break;
    case 0x18:
        if (!v.screen) {
            const float iw = v.w != 0 ? 1.0f / v.w : 1.0f;
            v.sz = v.z * iw * vp_scale_[2] + vp_trans_[2];
        }
        v.screen = true;
        v.sx = sx16(value >> 16) / 4.0f; v.sy = sx16(value) / 4.0f;
        break;
    case 0x1C: v.sz = static_cast<float>(value >> 16); break;
    }
}

bool Renderer::culled(int first, int last) const {
    if (first < 0 || last >= 64 || last < first) return false;
    int all = 0x3F;
    for (int i = first; i <= last; i++) {
        const Vertex& v = vtx_[i];
        int code = 0;
        if (v.x < -v.w) code |= 1;
        if (v.x >  v.w) code |= 2;
        if (v.y < -v.w) code |= 4;
        if (v.y >  v.w) code |= 8;
        if (v.z < -v.w) code |= 16;
        if (v.z >  v.w) code |= 32;
        all &= code;
    }
    return all != 0;
}

void Renderer::movemem(uint32_t w0, uint32_t w1) {
    const int index = w0 & 0xFF;
    const int offset = ((w0 >> 8) & 0xFF) * 8;
    const uint32_t a = seg(w1);
    if (index == 8) { // viewport
        vp_scale_[0] = sx16(r16(a)) / 4.0f;
        vp_scale_[1] = sx16(r16(a + 2)) / 4.0f;
        vp_scale_[2] = static_cast<float>(sx16(r16(a + 4)));
        vp_trans_[0] = sx16(r16(a + 8)) / 4.0f;
        vp_trans_[1] = sx16(r16(a + 10)) / 4.0f;
        vp_trans_[2] = static_cast<float>(sx16(r16(a + 12)));
    } else if (index == 10) { // lights and look-at vectors
        const int n = offset / 24;
        if (n >= 12) return;
        Light& L = n < 2 ? lookat_[n] : lights_[n - 2];
        for (int j = 0; j < 3; j++) {
            L.col[j] = r8(a + j);
            L.dir[j] = static_cast<float>(static_cast<int8_t>(r8(a + 8 + j)));
        }
        normalize(L.dir);
    }
}

void Renderer::moveword(uint32_t w0, uint32_t w1) {
    const int index = (w0 >> 16) & 0xFF, offset = w0 & 0xFFFF;
    switch (index) {
    case 0x02: num_lights_ = std::min<int>(w1 / 24, 7); break;
    case 0x06: segment_[(offset / 4) & 15] = w1 & kMask; break;
    case 0x08:
        fog_mul_ = static_cast<float>(sx16(w1 >> 16));
        fog_off_ = static_cast<float>(sx16(w1));
        break;
    case 0x0A: {
        const int n = offset / 0x18;
        if (n < 8 && offset % 0x18 == 0) {
            lights_[n].col[0] = static_cast<float>(w1 >> 24);
            lights_[n].col[1] = static_cast<float>((w1 >> 16) & 255);
            lights_[n].col[2] = static_cast<float>((w1 >> 8) & 255);
        }
        break;
    }
    }
}

void Renderer::triangle(int i0, int i1, int i2) {
    if (i0 >= 64 || i1 >= 64 || i2 >= 64) return;
    Vertex poly[16], next[16];
    poly[0] = vtx_[i0]; poly[1] = vtx_[i1]; poly[2] = vtx_[i2];
    int n = 3;

    if (!(geometry_mode_ & 0x200000)) { // flat shading
        for (int i = 1; i < 3; i++) {
            poly[i].r = poly[0].r; poly[i].g = poly[0].g; poly[i].b = poly[0].b;
        }
    }

    // Clip against w, the near plane and a generous guard band.
    auto distance = [](const Vertex& v, int plane) {
        switch (plane) {
        case 0: return v.w - 0.001f;
        case 1: return v.z + v.w;
        case 2: return 4 * v.w + v.x;
        case 3: return 4 * v.w - v.x;
        case 4: return 4 * v.w + v.y;
        default: return 4 * v.w - v.y;
        }
    };
    const bool any_screen = poly[0].screen || poly[1].screen || poly[2].screen;
    for (int plane = 0; plane < 6 && !any_screen; plane++) {
        int m = 0;
        for (int i = 0; i < n; i++) {
            const Vertex& a = poly[i];
            const Vertex& b = poly[(i + 1) % n];
            const float da = distance(a, plane), db = distance(b, plane);
            if (da >= 0) next[m++] = a;
            if ((da >= 0) != (db >= 0)) {
                const float k = da / (da - db);
                Vertex c = a;
                c.x += (b.x - a.x) * k; c.y += (b.y - a.y) * k;
                c.z += (b.z - a.z) * k; c.w += (b.w - a.w) * k;
                c.r += (b.r - a.r) * k; c.g += (b.g - a.g) * k;
                c.b += (b.b - a.b) * k; c.a += (b.a - a.a) * k;
                c.s += (b.s - a.s) * k; c.t += (b.t - a.t) * k;
                next[m++] = c;
            }
        }
        n = m;
        if (n < 3) return;
        std::copy(next, next + n, poly);
    }

    ScreenVertex sv[16];
    for (int i = 0; i < n; i++) {
        const Vertex& v = poly[i];
        ScreenVertex& o = sv[i];
        o.iw = v.w > 0.001f ? 1.0f / v.w : 1.0f;
        if (v.screen) {
            o.x = v.sx; o.y = v.sy; o.z = v.sz;
        } else {
            o.x = v.x * o.iw * vp_scale_[0] + vp_trans_[0];
            o.y = -v.y * o.iw * vp_scale_[1] + vp_trans_[1];
            o.z = v.z * o.iw * vp_scale_[2] + vp_trans_[2];
        }
        const float attr[6] = { v.r, v.g, v.b, v.a, v.s, v.t };
        for (int k = 0; k < 6; k++) o.a[k] = attr[k] * o.iw;
    }

    float area = 0;
    for (int i = 1; i + 1 < n; i++)
        area += (sv[i].x - sv[0].x) * (sv[i + 1].y - sv[0].y) - (sv[i + 1].x - sv[0].x) * (sv[i].y - sv[0].y);
    if ((geometry_mode_ & 0x400) && area >= 0) return; // cull back
    if ((geometry_mode_ & 0x200) && area <= 0) return; // cull front

    begin_primitive();
    for (int i = 1; i + 1 < n; i++) raster(sv[0], sv[i], sv[i + 1], tex_tile_);
}

void Renderer::line(int i0, int i1) {
    if (i0 >= 64 || i1 >= 64) return;
    const Vertex& a = vtx_[i0];
    const Vertex& b = vtx_[i1];
    if (a.w <= 0.001f || b.w <= 0.001f) return;
    const float x0 = a.x / a.w * vp_scale_[0] + vp_trans_[0], y0 = -a.y / a.w * vp_scale_[1] + vp_trans_[1];
    const float x1 = b.x / b.w * vp_scale_[0] + vp_trans_[0], y1 = -b.y / b.w * vp_scale_[1] + vp_trans_[1];
    const int steps = std::min(2048, static_cast<int>(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1);
    begin_primitive();
    const float shade[4] = { a.r, a.g, a.b, a.a };
    for (int i = 0; i <= steps; i++) {
        const float k = static_cast<float>(i) / steps;
        const int x = static_cast<int>(x0 + (x1 - x0) * k), y = static_cast<int>(y0 + (y1 - y0) * k);
        if (x >= scissor_[0] && x < scissor_[2] && y >= scissor_[1] && y < scissor_[3])
            shade_pixel(x, y, shade, a.s, a.t, -1, tex_tile_);
    }
}

// ---------------------------------------------------------------- rasterizer

void Renderer::begin_primitive() {
    const bool two = ((other_h_ >> 20) & 3) == 1;
    const uint32_t w0 = combine0_, w1 = combine1_;
    const int rgb_a[2] = { int((w0 >> 20) & 15), int((w0 >> 5) & 15) };
    const int rgb_c[2] = { int((w0 >> 15) & 31), int(w0 & 31) };
    const int a_a[2]   = { int((w0 >> 12) & 7), int((w1 >> 21) & 7) };
    const int a_c[2]   = { int((w0 >> 9) & 7),  int((w1 >> 18) & 7) };
    const int rgb_b[2] = { int((w1 >> 28) & 15), int((w1 >> 24) & 15) };
    const int rgb_d[2] = { int((w1 >> 15) & 7),  int((w1 >> 6) & 7) };
    const int a_b[2]   = { int((w1 >> 12) & 7),  int((w1 >> 3) & 7) };
    const int a_d[2]   = { int((w1 >> 9) & 7),   int(w1 & 7) };

    static const int kA[8] = { COMB, T0, T1, PRIM, SHADE, ENV, ONE, NOISE };
    static const int kB[8] = { COMB, T0, T1, PRIM, SHADE, ENV, KEYC, K4 };
    static const int kC[16] = { COMB, T0, T1, PRIM, SHADE, ENV, KEYS, COMB_A,
                                T0_A, T1_A, PRIM_A, SHADE_A, ENV_A, LODF, PRIMLOD, K5 };
    static const int kD[8] = { COMB, T0, T1, PRIM, SHADE, ENV, ONE, ZERO };
    static const int kAlpha[8] = { COMB, T0, T1, PRIM, SHADE, ENV, ONE, ZERO };
    static const int kAlphaC[8] = { LODF, T0, T1, PRIM, SHADE, ENV, PRIMLOD, ZERO };

    uses_tex0_ = uses_tex1_ = false;
    for (int cycle = two ? 0 : 1; cycle < 2; cycle++) {
        int* m = mux_[cycle];
        m[0] = rgb_a[cycle] < 8 ? kA[rgb_a[cycle]] : ZERO;
        m[1] = rgb_b[cycle] < 8 ? kB[rgb_b[cycle]] : ZERO;
        m[2] = rgb_c[cycle] < 16 ? kC[rgb_c[cycle]] : ZERO;
        m[3] = kD[rgb_d[cycle]];
        m[4] = kAlpha[a_a[cycle]];
        m[5] = kAlpha[a_b[cycle]];
        m[6] = kAlphaC[a_c[cycle]];
        m[7] = kAlpha[a_d[cycle]];
        for (int i = 0; i < 8; i++) {
            if (two && cycle == 1) { // the texel inputs are swapped in cycle 2
                if (m[i] == T0) m[i] = T1; else if (m[i] == T1) m[i] = T0;
                else if (m[i] == T0_A) m[i] = T1_A; else if (m[i] == T1_A) m[i] = T0_A;
            }
            if (m[i] == T0 || m[i] == T0_A) uses_tex0_ = true;
            if (m[i] == T1 || m[i] == T1_A) uses_tex1_ = true;
        }
    }

    std::memcpy(src_[PRIM], prim_, sizeof(prim_));
    std::memcpy(src_[ENV], env_, sizeof(env_));
    set4(src_[ONE], 255, 255, 255, 255);
    set4(src_[ZERO], 0, 0, 0, 0);
    set4(src_[PRIM_A], prim_[3], prim_[3], prim_[3], prim_[3]);
    set4(src_[ENV_A], env_[3], env_[3], env_[3], env_[3]);
    set4(src_[LODF], 0, 0, 0, 0);
    set4(src_[PRIMLOD], prim_lod_, prim_lod_, prim_lod_, prim_lod_);
    set4(src_[COMB], 0, 0, 0, 0);
    set4(src_[COMB_A], 0, 0, 0, 0);
}

void Renderer::raster(const ScreenVertex& p0, const ScreenVertex& p1, const ScreenVertex& p2, int tile) {
    const ScreenVertex* v[3] = { &p0, &p1, &p2 };
    int64_t x[3], y[3];
    for (int i = 0; i < 3; i++) { // 28.4 fixed point
        x[i] = std::llround(std::clamp(v[i]->x, -8192.0f, 8192.0f) * 16.0f);
        y[i] = std::llround(std::clamp(v[i]->y, -8192.0f, 8192.0f) * 16.0f);
    }
    int64_t area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
    if (area == 0) return;
    if (area < 0) { std::swap(x[1], x[2]); std::swap(y[1], y[2]); std::swap(v[1], v[2]); area = -area; }

    const int min_x = std::max<int>(scissor_[0], static_cast<int>(std::min({x[0], x[1], x[2]}) >> 4));
    const int min_y = std::max<int>(scissor_[1], static_cast<int>(std::min({y[0], y[1], y[2]}) >> 4));
    const int max_x = std::min<int>({ scissor_[2], static_cast<int>(cimg_width_),
                                      static_cast<int>(std::max({x[0], x[1], x[2]}) >> 4) + 1 });
    const int max_y = std::min<int>(scissor_[3], static_cast<int>(std::max({y[0], y[1], y[2]}) >> 4) + 1);

    int64_t bias[3];
    for (int e = 0; e < 3; e++) { // edge e is opposite vertex e
        const int a = (e + 1) % 3, b = (e + 2) % 3;
        const int64_t dx = x[b] - x[a], dy = y[b] - y[a];
        bias[e] = (dy < 0 || (dy == 0 && dx > 0)) ? 0 : -1; // top-left rule
    }
    const float inv_area = 1.0f / static_cast<float>(area);
    const bool depth = (geometry_mode_ & 1) != 0;

    for (int py = min_y; py < max_y; py++) {
        for (int px = min_x; px < max_x; px++) {
            const int64_t cx = px * 16 + 8, cy = py * 16 + 8;
            int64_t w[3];
            bool inside = true;
            for (int e = 0; e < 3 && inside; e++) {
                const int a = (e + 1) % 3, b = (e + 2) % 3;
                w[e] = (x[b] - x[a]) * (cy - y[a]) - (y[b] - y[a]) * (cx - x[a]);
                inside = w[e] + bias[e] >= 0;
            }
            if (!inside) continue;
            const float l1 = w[1] * inv_area, l2 = w[2] * inv_area, l0 = 1.0f - l1 - l2;
            const float iw = l0 * v[0]->iw + l1 * v[1]->iw + l2 * v[2]->iw;
            const float rw = 1.0f / iw;
            float a[6];
            for (int k = 0; k < 6; k++) a[k] = (l0 * v[0]->a[k] + l1 * v[1]->a[k] + l2 * v[2]->a[k]) * rw;
            int z = -1;
            if (depth) {
                const float zf = l0 * v[0]->z + l1 * v[1]->z + l2 * v[2]->z;
                z = static_cast<int>(std::clamp(zf * 64.0f, 0.0f, 65531.0f));
            }
            shade_pixel(px, py, a, a[4], a[5], z, tile);
        }
    }
}

void Renderer::shade_pixel(int x, int y, const float shade[4], float s, float t, int z, int tile) {
    if (++pixels_ > 40000000) {      // ~170 full 320x240 layers: something is wrong
        if (!aborted_) std::fprintf(stderr, "[soft-rdp] pixel budget exceeded, display list aborted\n");
        aborted_ = true;
    }
    if (aborted_) return;
    const uint32_t offset = static_cast<uint32_t>(y) * cimg_width_ + x;
    const uint32_t zaddr = zimg_ + offset * 2;
    const int cycle_type = (other_h_ >> 20) & 3;
    if (other_l_ & 4) z = std::min(prim_z_ * 2, 65531); // primitive depth source

    const bool z_cmp = z >= 0 && cycle_type < 2 && (other_l_ & 0x10) && zimg_;
    const bool z_upd = z >= 0 && cycle_type < 2 && (other_l_ & 0x20) && zimg_;
    if (z_cmp) {
        const int old = r16(zaddr);
        if (((other_l_ >> 10) & 3) == 3) { // decal
            if (std::abs(z - old) > 256) return;
        } else if (z > old) {
            return;
        }
    }

    int out[4];
    if (cycle_type >= 2) { // copy mode
        sample(tiles_[tile], s, t, out);
        if ((other_l_ & 3) && out[3] == 0) return;
    } else {
        for (int k = 0; k < 4; k++) src_[SHADE][k] = clamp255(static_cast<int>(shade[k] + 0.5f));
        set4(src_[SHADE_A], src_[SHADE][3], src_[SHADE][3], src_[SHADE][3], src_[SHADE][3]);
        if (uses_tex0_) {
            sample(tiles_[tile], s, t, src_[T0]);
            set4(src_[T0_A], src_[T0][3], src_[T0][3], src_[T0][3], src_[T0][3]);
        }
        if (uses_tex1_) {
            sample(tiles_[(tile + 1) & 7], s, t, src_[T1]);
            set4(src_[T1_A], src_[T1][3], src_[T1][3], src_[T1][3], src_[T1][3]);
        }
        noise_ = noise_ * 1664525u + 1013904223u;
        set4(src_[NOISE], noise_ >> 24, noise_ >> 24, noise_ >> 24, noise_ >> 24);

        for (int c = cycle_type == 1 ? 0 : 1; c < 2; c++) {
            const int* m = mux_[c];
            for (int k = 0; k < 3; k++) {
                int mul = src_[m[2]][k];
                mul += mul >> 7;
                out[k] = clamp255((((src_[m[0]][k] - src_[m[1]][k]) * mul + 128) >> 8) + src_[m[3]][k]);
            }
            int mul = src_[m[6]][3];
            mul += mul >> 7;
            out[3] = clamp255((((src_[m[4]][3] - src_[m[5]][3]) * mul + 128) >> 8) + src_[m[7]][3]);
            std::memcpy(src_[COMB], out, sizeof(out));
            set4(src_[COMB_A], out[3], out[3], out[3], out[3]);
        }

        // Alpha compare and coverage-from-alpha cut-outs.
        if ((other_l_ & 3) == 1 && out[3] < blend_[3]) return;
        if ((other_l_ & 3) == 3 && out[3] < static_cast<int>(noise_ >> 24)) return;
        if ((other_l_ & 0x1000) && out[3] < 128) return;
    }

    const uint32_t caddr = cimg_ + offset * (cimg_siz_ == 3 ? 4 : 2);

    if (cycle_type < 2) {
        int mem[4] = { 0, 0, 0, 255 };
        bool mem_read = false;
        const int alpha = out[3];
        int colour[3] = { out[0], out[1], out[2] };
        const int cycles = cycle_type == 1 ? 2 : 1;
        for (int c = 0; c < cycles; c++) {
            const int shift = c == 0 ? 2 : 0;
            const int p = (other_l_ >> (28 + shift)) & 3, a = (other_l_ >> (24 + shift)) & 3;
            const int m = (other_l_ >> (20 + shift)) & 3, b = (other_l_ >> (16 + shift)) & 3;
            const bool last = c == cycles - 1;
            const bool force = (other_l_ & 0x4000) != 0;
            if ((p == 1 || (m == 1 && (!last || force))) && !mem_read) {
                if (cimg_siz_ == 3) unpack32(r32(caddr), mem);
                else rgba16(r16(caddr), mem);
                mem_read = true;
            }
            const int* table[4] = { colour, mem, blend_, fog_ };
            if (last && !force) { // opaque / anti-aliased edge: take P
                if (p != 0) std::memcpy(colour, table[p], sizeof(colour));
                break;
            }
            const int av = a == 0 ? alpha : a == 1 ? fog_[3] : a == 2 ? src_[SHADE][3] : 0;
            const int bv = (b == 0 || b == 1) ? 255 - av : b == 2 ? 255 : 0;
            int result[3];
            for (int k = 0; k < 3; k++)
                result[k] = clamp255((table[p][k] * av + table[m][k] * bv + 127) / 255);
            std::memcpy(colour, result, sizeof(colour));
        }
        out[0] = colour[0]; out[1] = colour[1]; out[2] = colour[2];
    }

    if (cimg_siz_ == 3) {
        w32(caddr, (uint32_t(out[0]) << 24) | (out[1] << 16) | (out[2] << 8) | 255);
    } else if (cimg_siz_ == 2) {
        w16(caddr, static_cast<uint16_t>(((out[0] >> 3) << 11) | ((out[1] >> 3) << 6) | ((out[2] >> 3) << 1) | 1));
    }
    if (z_upd) w16(zaddr, static_cast<uint16_t>(z));
}

// ---------------------------------------------------------------- textures

void Renderer::tlut_color(int index, int out[4]) const {
    const int a = 0x800 + (index & 255) * 8;
    const uint16_t v = static_cast<uint16_t>((tmem_[a] << 8) | tmem_[a + 1]);
    if (((other_h_ >> 14) & 3) == 3) set4(out, v >> 8, v >> 8, v >> 8, v & 255);
    else rgba16(v, out);
}

void Renderer::texel(const Tile& tile, int i, int j, int out[4]) const {
    const int base = tile.tmem * 8 + j * tile.line * 8;
    const int swap = (j & 1) ? 4 : 0;
    const bool tlut = ((other_h_ >> 14) & 3) != 0;
    switch (tile.siz) {
    case 0: {
        const int byte = tmem_[((base + i / 2) ^ swap) & 0xFFF];
        const int n = (i & 1) ? byte & 15 : byte >> 4;
        if (tlut) tlut_color(tile.palette * 16 + n, out);
        else if (tile.fmt == 3) { // IA31
            const int k = n >> 1, c = (k << 5) | (k << 2) | (k >> 1);
            set4(out, c, c, c, (n & 1) ? 255 : 0);
        } else set4(out, n * 17, n * 17, n * 17, n * 17);
        break;
    }
    case 1: {
        const int b = tmem_[((base + i) ^ swap) & 0xFFF];
        if (tlut) tlut_color(b, out);
        else if (tile.fmt == 3) { const int c = (b >> 4) * 17; set4(out, c, c, c, (b & 15) * 17); }
        else set4(out, b, b, b, b);
        break;
    }
    case 2: {
        if (tile.fmt == 1) { // YUV (UYVY pairs)
            const int a = base + (i & ~1) * 2;
            const int u = tmem_[(a ^ swap) & 0xFFF] - 128;
            const int v = tmem_[((a + 2) ^ swap) & 0xFFF] - 128;
            const int yy = tmem_[((a + ((i & 1) ? 3 : 1)) ^ swap) & 0xFFF];
            set4(out, clamp255(yy + (v * 359 >> 8)), clamp255(yy - ((u * 88 + v * 183) >> 8)),
                 clamp255(yy + (u * 454 >> 8)), 255);
            break;
        }
        const int a = ((base + i * 2) ^ swap) & 0xFFF;
        const int hi = tmem_[a], lo = tmem_[(a + 1) & 0xFFF];
        if (tile.fmt == 3) set4(out, hi, hi, hi, lo);
        else rgba16(static_cast<uint16_t>((hi << 8) | lo), out);
        break;
    }
    default: {
        const int a = ((base + i * 2) ^ swap) & 0x7FF;
        set4(out, tmem_[a], tmem_[(a + 1) & 0x7FF], tmem_[a + 0x800], tmem_[0x800 + ((a + 1) & 0x7FF)]);
        break;
    }
    }
}

void Renderer::sample(const Tile& tile, float s, float t, int out[4]) const {
    auto shift = [](float c, int sh) {
        if (sh == 0) return c;
        return sh <= 10 ? c / static_cast<float>(1 << sh) : c * static_cast<float>(1 << (16 - sh));
    };
    s = shift(s, tile.shifts) - tile.uls / 4.0f;
    t = shift(t, tile.shiftt) - tile.ult / 4.0f;
    s = std::clamp(s, -32768.0f, 32767.0f);
    t = std::clamp(t, -32768.0f, 32767.0f);

    auto wrap = [](int c, int cm, int mask, int size) {
        if ((cm & 2) || mask == 0) c = std::clamp(c, 0, std::max(size, 0));
        if (mask) {
            if ((cm & 1) && ((c >> mask) & 1)) c = ~c;
            c &= (1 << mask) - 1;
        }
        return c;
    };
    const int wmax = (tile.lrs - tile.uls) >> 2, hmax = (tile.lrt - tile.ult) >> 2;
    const bool bilinear = ((other_h_ >> 12) & 3) != 0 && ((other_h_ >> 20) & 3) < 2;

    if (!bilinear) {
        texel(tile, wrap(static_cast<int>(std::floor(s + 0.001f)), tile.cms, tile.masks, wmax),
                    wrap(static_cast<int>(std::floor(t + 0.001f)), tile.cmt, tile.maskt, hmax), out);
        return;
    }
    const int is = static_cast<int>(std::floor(s)), it = static_cast<int>(std::floor(t));
    const int fs = static_cast<int>((s - is) * 256), ft = static_cast<int>((t - it) * 256);
    const int i0 = wrap(is, tile.cms, tile.masks, wmax), i1 = wrap(is + 1, tile.cms, tile.masks, wmax);
    const int j0 = wrap(it, tile.cmt, tile.maskt, hmax), j1 = wrap(it + 1, tile.cmt, tile.maskt, hmax);
    int c00[4], c10[4], c01[4], c11[4];
    texel(tile, i0, j0, c00);
    texel(tile, i1, j0, c10);
    texel(tile, i0, j1, c01);
    texel(tile, i1, j1, c11);
    for (int k = 0; k < 4; k++) {
        const int top = c00[k] * (256 - fs) + c10[k] * fs;
        const int bottom = c01[k] * (256 - fs) + c11[k] * fs;
        out[k] = (top * (256 - ft) + bottom * ft) >> 16;
    }
}

// Copies one run of texels from RDRAM to TMEM. 32-bit texels are split between
// the two TMEM halves; odd lines have their 32-bit words swapped.
void Renderer::tmem_store(uint32_t offset, uint32_t source, int bytes, int siz, bool odd) {
    const uint32_t swap = odd ? 4 : 0;
    if (siz == 3) {
        for (int k = 0; k * 4 < bytes; k++) {
            const uint32_t d = ((offset + k * 2) ^ swap) & 0x7FF;
            tmem_[d] = r8(source + k * 4);
            tmem_[(d + 1) & 0x7FF] = r8(source + k * 4 + 1);
            tmem_[0x800 + d] = r8(source + k * 4 + 2);
            tmem_[0x800 + ((d + 1) & 0x7FF)] = r8(source + k * 4 + 3);
        }
    } else {
        for (int i = 0; i < bytes; i++) tmem_[((offset + i) ^ swap) & 0xFFF] = r8(source + i);
    }
}

void Renderer::load_block(uint32_t w0, uint32_t w1) {
    const Tile& tile = tiles_[(w1 >> 24) & 7];
    const int uls = (w0 >> 12) & 0xFFF, ult = w0 & 0xFFF;
    const int lrs = (w1 >> 12) & 0xFFF, dxt = w1 & 0xFFF;
    const int bits = 4 << timg_siz_;
    const int bytes = std::min(((lrs - uls + 1) * bits + 7) / 8, 4096);
    const uint32_t source = timg_ + (ult * timg_width_ + uls) * bits / 8;
    // dxt advances a line counter once per 64-bit source word.
    for (int done = 0, word = 0; done < bytes; done += 8, word++) {
        const uint32_t dest = tile.tmem * 8 + (timg_siz_ == 3 ? done / 2 : done);
        tmem_store(dest, source + done, std::min(8, bytes - done), timg_siz_, ((word * dxt) >> 11) & 1);
    }
}

void Renderer::load_tile(uint32_t w0, uint32_t w1) {
    Tile& tile = tiles_[(w1 >> 24) & 7];
    tile.uls = (w0 >> 12) & 0xFFF; tile.ult = w0 & 0xFFF;
    tile.lrs = (w1 >> 12) & 0xFFF; tile.lrt = w1 & 0xFFF;
    const int bits = 4 << timg_siz_;
    const int width = (tile.lrs >> 2) - (tile.uls >> 2) + 1;
    const int height = std::min((tile.lrt >> 2) - (tile.ult >> 2) + 1, 1024);
    const int bytes = std::min((width * bits + 7) / 8, 4096);
    for (int y = 0; y < height; y++) {
        const uint32_t source = timg_ + (((tile.ult >> 2) + y) * timg_width_ + (tile.uls >> 2)) * bits / 8;
        tmem_store(tile.tmem * 8 + y * tile.line * 8, source, bytes, timg_siz_, y & 1);
    }
}

void Renderer::load_tlut(uint32_t w0, uint32_t w1) {
    const Tile& tile = tiles_[(w1 >> 24) & 7];
    const int uls = ((w0 >> 12) & 0xFFF) >> 2, ult = (w0 & 0xFFF) >> 2;
    const int count = std::min<int>(((w1 >> 14) & 0x3FF) + 1, 256);
    const uint32_t source = timg_ + (ult * timg_width_ + uls) * 2;
    for (int i = 0; i < count; i++) {
        for (int copy = 0; copy < 4; copy++) {
            const int d = (tile.tmem * 8 + i * 8 + copy * 2) & 0xFFF;
            tmem_[d] = r8(source + i * 2);
            tmem_[(d + 1) & 0xFFF] = r8(source + i * 2 + 1);
        }
    }
}

// ---------------------------------------------------------------- rectangles

void Renderer::fill_rect(uint32_t w0, uint32_t w1) {
    int x1 = ((w0 >> 12) & 0xFFF) >> 2, y1 = (w0 & 0xFFF) >> 2;
    int x0 = ((w1 >> 12) & 0xFFF) >> 2, y0 = (w1 & 0xFFF) >> 2;
    const int cycle_type = (other_h_ >> 20) & 3;
    if (cycle_type >= 2) { x1++; y1++; }
    x0 = std::max(x0, scissor_[0]); y0 = std::max(y0, scissor_[1]);
    x1 = std::min({ x1, scissor_[2], static_cast<int>(cimg_width_) });
    y1 = std::min(y1, scissor_[3]);

    if (cycle_type == 3) {
        for (int y = y0; y < y1; y++) {
            for (int x = x0; x < x1; x++) {
                const uint32_t offset = static_cast<uint32_t>(y) * cimg_width_ + x;
                if (cimg_siz_ == 3) w32(cimg_ + offset * 4, fill_color_);
                else if (cimg_siz_ == 2)
                    w16(cimg_ + offset * 2, static_cast<uint16_t>((offset & 1) ? fill_color_ : fill_color_ >> 16));
            }
        }
        return;
    }
    begin_primitive();
    const float shade[4] = { 0, 0, 0, 0 };
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) shade_pixel(x, y, shade, 0, 0, (other_l_ & 4) ? 0 : -1, 0);
}

void Renderer::tex_rect(uint32_t w0, uint32_t w1, uint32_t st, uint32_t d, bool flip) {
    const float xh = ((w0 >> 12) & 0xFFF) / 4.0f, yh = (w0 & 0xFFF) / 4.0f;
    const float xl = ((w1 >> 12) & 0xFFF) / 4.0f, yl = (w1 & 0xFFF) / 4.0f;
    const int tile = (w1 >> 24) & 7;
    const int cycle_type = (other_h_ >> 20) & 3;
    const float s0 = sx16(st >> 16) / 32.0f, t0 = sx16(st) / 32.0f;
    float dsdx = sx16(d >> 16) / 1024.0f;
    const float dtdy = sx16(d) / 1024.0f;
    float ex = xh, ey = yh;
    if (cycle_type == 2) { dsdx /= 4.0f; ex += 1; ey += 1; } // copy mode is inclusive

    const int x0 = std::max(static_cast<int>(std::ceil(xl)), scissor_[0]);
    const int y0 = std::max(static_cast<int>(std::ceil(yl)), scissor_[1]);
    const int x1 = std::min({ static_cast<int>(std::ceil(ex)), scissor_[2], static_cast<int>(cimg_width_) });
    const int y1 = std::min(static_cast<int>(std::ceil(ey)), scissor_[3]);

    begin_primitive();
    const float shade[4] = { 0, 0, 0, 0 };
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const float dx = x - xl, dy = y - yl;
            const float s = s0 + (flip ? dy : dx) * dsdx;
            const float t = t0 + (flip ? dx : dy) * dtdy;
            shade_pixel(x, y, shade, s, t, (other_l_ & 4) ? 0 : -1, tile);
        }
    }
}

} // namespace soft
