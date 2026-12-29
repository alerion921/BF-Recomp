#include "native_x_renderer_bfbc2.h"

#include "bfbc2_shader_archives.h"

namespace bfbc2 {
namespace {

// The pipelines that earlier play found: shaders by their hashes and the state they are drawn with, nothing of the
// game's own. Made again from a storage (userdata/cache/native_x_renderer/454108A8.pipelines) with
// --native_x_renderer_make_pipeline_list=<this file> --native_x_renderer_pipeline_list_inputs=<storage>.
constexpr uint8_t kPipelineList[] = {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#embed "454108A8.pipelines.list"
#pragma clang diagnostic pop
};

}  // namespace

const native_x_renderer::Profile& NativeXRendererProfile() {
  static const native_x_renderer::Profile profile = [] {
    native_x_renderer::Profile p;
    p.game = "Battlefield: Bad Company 2";
    p.xdk_version = "2.0.9328.16384";
    p.output_width = 1280;
    p.output_height = 720;
    p.title_id = 0x454108A8;
    p.pipeline_list = kPipelineList;
    p.pipeline_list_size = sizeof(kPipelineList);
    p.read_shader_archives = &ReadShaderArchives;

    // Game.xex resolves its finished scene through the same D3D wrapper at 0x833AF1AC in the
    // frontend (outer 0x8331DF3C) and during gameplay (outer 0x832BCDEC). Every resolve of every
    // pass goes through that wrapper at the same size check, so take the frame's first 1280x720
    // resolve; the output-size copy from 0x833C38C0 is a later post-process composite.
    p.scene_resolve_caller = 0x833AF1AC;
    // Multiplayer Update 3 and TU6 game_03 call the DLC's Resolve (82B5A330)
    // from their copies of the wrapper. Skip each one's later composite too.
    p.scene_resolve_aliases = {0x82EDB74C, 0x82EDC324};
    p.scene_resolve_once = true;
    p.scene_resolve_skip_outer_callers = {0x833C38C0, 0x82EF0448, 0x82EF0A10, 0};
    p.upscale_resolve_caller = 0x833AF1AC;
    p.unscaled_screen_fractions = true;

    native_x_renderer::DeviceLayout& d = p.device;
    d.vs_constants_dirty = 0;
    d.ps_constants_dirty = 8;
    d.fetch_constants_dirty = 24;
    d.fetch_dirty_slot0_bit = 31;
    d.command_buffer_write = 48;
    d.fetch_constants = 1152;
    d.vs_float_constants = 1920;
    d.ps_float_constants = 6016;
    d.bool_loop_constants = 10112;
    d.register_groups = {{
        {10368, 0x2000, 16},
        {10444, 0x2100, 21},
        {10528, 0x2180, 5},
        {10548, 0x2200, 12},
        {10596, 0x2280, 21},
        {10680, 0x2300, 38},
        {10832, 0x2380, 8},
    }};
    d.fence_counter = 10908;
    d.write_back_block = 10896;
    d.flags = 10940;
    d.vertex_declaration = 11992;
    d.index_buffer = 12612;
    d.render_targets = 12616;
    d.depth_stencil = 12632;
    d.vertex_buffers = 12636;
    d.textures = 12720;
    d.viewport = 12824;
    d.pixel_shader = 12868;
    d.vertex_shader = 12872;
    d.predication_mask = 12884;
    d.tile_count = 12924;
    d.tile_rects = 12928;
    d.inline_draw_end = 13652;
    d.recording_flags = 10940;
    d.recording_mask = 0x80;

    native_x_renderer::ObjectLayout& o = p.objects;
    o.texture_fetch = 28;
    o.surface_info = 24;
    o.surface_color_depth_info = 28;
    o.surface_size = 36;
    o.surface_width_minus_one = {18, 14};
    o.surface_height_minus_one = {3, 15};
    o.buffer_address = 24;
    o.buffer_size = 28;
    return p;
  }();
  return profile;
}

}  // namespace bfbc2
