// soft_rdp.h - CPU implementation of the F3DEX2 display list + RDP subset
// used by Pokemon Stadium. Renders straight into the N64 framebuffers in
// RDRAM, so CPU-drawn pixels and render-to-texture keep working.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <vector>

namespace soft {

struct ViState {
    uint32_t status = 0, origin = 0, width = 0;
    uint32_t h_start = 0, v_start = 0, x_scale = 0, y_scale = 0;
};

struct Image {               // 0x00RRGGBB, top-down (matches a BI_RGB 32bpp DIB)
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;
};

// Converts the framebuffer the VI is scanning out. Returns false if the VI is blank.
bool scanout(const uint8_t* rdram, const ViState& vi, Image& out);

class Renderer {
public:
    explicit Renderer(uint8_t* rdram) : rdram_(rdram) {}
    void run_display_list(uint32_t address);
    // Statistics for the most recent display list (diagnostics).
    uint32_t last_commands() const { return commands_; }
    uint64_t last_pixels() const { return pixels_; }
    bool last_aborted() const { return aborted_; }

private:
    struct Vertex {
        float x, y, z, w;         // clip space
        float r, g, b, a, s, t;   // colour 0..255, texcoord in texels
        bool screen;              // position overridden by G_MODIFYVTX
        float sx, sy, sz;
    };
    struct Tile {
        int fmt = 0, siz = 0, line = 0, tmem = 0, palette = 0;
        int cms = 0, cmt = 0, masks = 0, maskt = 0, shifts = 0, shiftt = 0;
        int uls = 0, ult = 0, lrs = 0, lrt = 0;   // 10.2
    };
    struct Light { float col[3] = {0, 0, 0}; float dir[3] = {0, 0, 0}; };
    struct ScreenVertex { float x, y, z, iw, a[6]; };

    // memory
    uint8_t  r8 (uint32_t a) const { return rdram_[(a & kMask) ^ 3]; }
    uint16_t r16(uint32_t a) const { return *reinterpret_cast<const uint16_t*>(rdram_ + ((a & kMask) ^ 2)); }
    uint32_t r32(uint32_t a) const { return *reinterpret_cast<const uint32_t*>(rdram_ + (a & kMask & ~3u)); }
    void w16(uint32_t a, uint16_t v) { *reinterpret_cast<uint16_t*>(rdram_ + ((a & kMask) ^ 2)) = v; }
    void w32(uint32_t a, uint32_t v) { *reinterpret_cast<uint32_t*>(rdram_ + (a & kMask & ~3u)) = v; }
    uint32_t seg(uint32_t a) const { return (segment_[(a >> 24) & 15] + (a & 0xFFFFFF)) & kMask; }

    // geometry
    void load_matrix(uint32_t addr, uint32_t params);
    void load_vertices(uint32_t addr, int first, int count);
    void modify_vertex(int where, int index, uint32_t value);
    void triangle(int i0, int i1, int i2);
    void line(int i0, int i1);
    bool culled(int first, int last) const;
    void movemem(uint32_t w0, uint32_t w1);
    void moveword(uint32_t w0, uint32_t w1);
    void set_other_mode(uint32_t& mode, uint32_t w0, uint32_t w1);

    // rasterizer / RDP
    void begin_primitive();
    void raster(const ScreenVertex& v0, const ScreenVertex& v1, const ScreenVertex& v2, int tile);
    void shade_pixel(int x, int y, const float shade[4], float s, float t, int z, int tile);
    void sample(const Tile& tile, float s, float t, int out[4]) const;
    void texel(const Tile& tile, int i, int j, int out[4]) const;
    void tlut_color(int index, int out[4]) const;
    void fill_rect(uint32_t w0, uint32_t w1);
    void tex_rect(uint32_t w0, uint32_t w1, uint32_t st, uint32_t d, bool flip);
    void load_block(uint32_t w0, uint32_t w1);
    void load_tile(uint32_t w0, uint32_t w1);
    void load_tlut(uint32_t w0, uint32_t w1);
    void tmem_store(uint32_t offset, uint32_t src, int bytes, int siz, bool odd);

    static constexpr uint32_t kMask = 0x00FFFFFF;

    uint8_t* rdram_;
    uint32_t segment_[16] = {};

    float modelview_[32][4][4] = {};
    int   mv_top_ = 0;
    float projection_[4][4] = {};
    float mvp_[4][4] = {};
    Vertex vtx_[64] = {};
    float vp_scale_[3] = {160, 120, 511}, vp_trans_[3] = {160, 120, 511};
    Light lights_[10], lookat_[2];
    int   num_lights_ = 0;
    float fog_mul_ = 0, fog_off_ = 0;
    uint32_t geometry_mode_ = 0;
    float tex_sc_ = 0, tex_tc_ = 0;
    int   tex_tile_ = 0;

    uint32_t other_h_ = 0, other_l_ = 0;
    uint32_t cimg_ = 0, cimg_width_ = 320, zimg_ = 0;
    int      cimg_siz_ = 2;
    uint32_t timg_ = 0, timg_width_ = 1;
    int      timg_siz_ = 2;
    int      scissor_[4] = {0, 0, 320, 240};
    uint32_t fill_color_ = 0;
    int      fog_[4] = {}, blend_[4] = {}, prim_[4] = {}, env_[4] = {};
    int      prim_lod_ = 0, prim_z_ = 0;
    uint32_t combine0_ = 0, combine1_ = 0;
    Tile     tiles_[8];
    uint8_t  tmem_[4096] = {};

    // combiner state prepared per primitive
    int  src_[21][4] = {};
    int  mux_[2][8] = {};
    bool uses_tex0_ = false, uses_tex1_ = false;
    uint32_t noise_ = 0x12345678;

    uint32_t commands_ = 0;
    uint64_t pixels_ = 0;
    bool aborted_ = false;          // set when a display list blows its pixel budget
    bool seen_unknown_[256] = {};
};

} // namespace soft
