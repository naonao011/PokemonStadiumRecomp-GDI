// gdi_stubs.cpp - link replacements for the parts removed by PSR_RENDERER_GDI:
// RT64's debug rings and the OpenGL pre-boot launcher.
// SPDX-License-Identifier: GPL-3.0-or-later
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "recompui_launcher.h"

extern "C" {
uint64_t rt64_vtx_ring_write_idx(void) { return 0; }
uint32_t rt64_vtx_ring_capacity(void) { return 0; }
int rt64_vtx_ring_read(uint64_t, uint64_t*, float*) { return 0; }
uint64_t rt64_tmem_ring_write_idx(void) { return 0; }
uint32_t rt64_tmem_ring_capacity(void) { return 0; }
int rt64_tmem_ring_read(uint64_t, uint64_t*, uint32_t*, uint64_t*) { return 0; }
uint64_t rt64_sprite_ring_write_idx(void) { return 0; }
uint32_t rt64_sprite_ring_capacity(void) { return 0; }
int rt64_sprite_ring_read(uint64_t, uint64_t*, int32_t*, uint32_t*) { return 0; }
void rt64_psr_segments_copy(uint32_t* out16, uint64_t* out_seq) {
    if (out16) std::memset(out16, 0, 16 * sizeof(uint32_t));
    if (out_seq) *out_seq = 0;
}
uint64_t rt64_interp_seq(void) { return 0; }
uint64_t rt64_interp_step(void) { return 0; }
uint64_t rt64_interp_task_index(void) { return 0; }
uint64_t rt64_interp_current_pc(void) { return 0; }
uint64_t rt64_interp_dl_start(void) { return 0; }
void rt64_interp_recent_copy(uint64_t*, size_t, size_t* n, uint64_t* seq) {
    if (n) *n = 0;
    if (seq) *seq = 0;
}
size_t rt64_interp_cf_event_size(void) { return 0; }
void rt64_interp_cf_recent_copy(void*, size_t, size_t* n, uint64_t* seq) {
    if (n) *n = 0;
    if (seq) *seq = 0;
}
}

namespace pkmnstadium::recompui {
bool run(const char* rom_path_in, char* out_rom, std::size_t out_len) {
    if (out_rom && out_len) std::snprintf(out_rom, out_len, "%s", rom_path_in ? rom_path_in : "");
    return true;
}
PortAssignment port_assignment(int) { return {}; }
bool startup_fullscreen() { return false; }
std::string startup_graphics_api() { return "auto"; }
int startup_ds_option() { return 1; }
int startup_msaa() { return 0; }
std::string startup_audio_device() {
    const char* d = std::getenv("PSR_AUDIO_DEVICE");
    return d ? d : "";
}
} // namespace pkmnstadium::recompui
