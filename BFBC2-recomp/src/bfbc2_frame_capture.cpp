// bfbc2_recomp - ReXGlue Recompiled Project

#include "bfbc2_frame_capture.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <iterator>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include <fmt/format.h>

#include <rex/crypto/sha256.h>
#include <rex/cvar.h>
#include <rex/graphics/native_guest_renderer.h>
#include <rex/logging.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

REXCVAR_DEFINE_UINT32(
    bfbc2_native_render_pass_census_interval, 0, "BFBC2/Graphics",
    "Log the per-pass draw census every N command-processor frames while "
    "native rendering is enabled (0 = off). Also logs when the selected "
    "main-scene pass changes target.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_UINT32(
    bfbc2_native_render_constant_dump_frame, 0, "BFBC2/Graphics",
    "Write every draw's raw Xenos constants and render-target registers for "
    "this command-processor frame token (0 = off). Requires "
    "bfbc2_native_render_constant_dump_path.")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_STRING(bfbc2_native_render_constant_dump_path, "",
                      "BFBC2/Graphics",
                      "Output file for bfbc2_native_render_constant_dump_frame")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace bfbc2 {
namespace {

constexpr char kGameSha256[] =
    "d42a913aeb1ae6ff1251d7b4913c8bba046426912a8a9c058f43bd0ec8d27b31";
constexpr size_t kFirstCameraWord = 188 * 4;
constexpr uint32_t kMaximumCensusChangeLogs = 32;
// Dump layout: a 4-word file header ('BFCD', version, record words, record
// count), then fixed-size records of kDumpHeaderWords followed by all 512
// float4 constants as raw words. 8192 draws bound the buffer to about 70 MiB.
constexpr uint32_t kDumpMagic = 0x44434642;
constexpr uint32_t kDumpVersion = 1;
constexpr uint32_t kDumpHeaderWords = 24;
constexpr uint32_t kDumpConstantWords = 512 * 4;
constexpr uint32_t kDumpRecordWords = kDumpHeaderWords + kDumpConstantWords;
constexpr uint32_t kMaximumDumpDraws = 8192;
// Guest physical memory is 512 MiB; index data must lie inside it.
constexpr uint64_t kGuestPhysicalSize = 0x20000000;
constexpr uint32_t kIndexFormatInt16 = 0;

std::mutex g_frame_boundary_mutex;
FrameCapture *g_active_capture = nullptr;

// RB_DEPTHCONTROL z_enable, z_write_enable, and zfunc; the rest is stencil.
constexpr uint32_t kDepthTestControlBits = 0x76;

// The render-target part of a pass key, ignoring the camera and stencil
// state, so census logs can report when the main pass moves to another target
// and coverage counts every draw of the main pass. In SP_04 the terrain writes
// stencil and the static models do not, but both are the main scene.
PassKey TargetOf(const PassKey &key) {
  PassKey target = key;
  target.camera_hash = 0;
  target.depth_control &= kDepthTestControlBits;
  return target;
}

std::string FormatPassGroup(const PassGroupStats &group) {
  std::string text = fmt::format(
      "draws {}-{} n={} ps={} idx={} pitch={} msaa={} color0={:08X} "
      "depth={:08X} mask={:X} zctl={:08X} vp=({:.1f},{:.1f}) "
      "vs={:016X} other_vs={} cam={:016X}",
      group.first_draw, group.last_draw, group.draw_count,
      group.pixel_shader_draws, group.index_total,
      group.key.surface_pitch(), (group.key.surface_info >> 16) & 0x3,
      group.key.color_info0, group.key.depth_info, group.key.color_mask,
      group.key.depth_control,
      std::bit_cast<float>(group.key.viewport_x_scale),
      std::bit_cast<float>(group.key.viewport_y_scale),
      group.first_vertex_shader_hash, group.other_vertex_shader_draws,
      group.key.camera_hash);
  if (group.camera) {
    const auto &p = group.camera->camera.projection;
    const auto &c = group.camera->camera_to_world;
    text += fmt::format(
        " pos=({:.2f},{:.2f},{:.2f}) proj=[{:.4f} {:.4f} {:.4f} {:.4f} "
        "{:.4f}]",
        c[12], c[13], c[14], p[0], p[5], p[10], p[11], p[14]);
  }
  return text;
}

} // namespace

FrameCapture::~FrameCapture() { Shutdown(); }

bool FrameCapture::Start(rex::Runtime &runtime) {
  if (started_) {
    return runtime_ == &runtime;
  }
  runtime_ = &runtime;
  const auto game_path = runtime.game_data_root() / "Game.xex";
  const std::string game_hash = rex::crypto::sha256_file(game_path);
  if (game_hash.empty()) {
    REXLOG_ERROR("BFBC2 frame capture cannot hash '{}'",
                 game_path.string());
    runtime_ = nullptr;
    return false;
  }
  if (game_hash != kGameSha256) {
    REXLOG_ERROR(
        "BFBC2 frame capture does not support Game.xex SHA-256 {}",
        game_hash);
    runtime_ = nullptr;
    return false;
  }
  revision_verified_ = true;
  census_interval_ = REXCVAR_GET(bfbc2_native_render_pass_census_interval);
  constant_dump_token_ = REXCVAR_GET(bfbc2_native_render_constant_dump_frame);
  constant_dump_path_ = REXCVAR_GET(bfbc2_native_render_constant_dump_path);
  if (constant_dump_token_ != 0 && constant_dump_path_.empty()) {
    REXLOG_ERROR(
        "BFBC2 constant dump for frame {} requires "
        "bfbc2_native_render_constant_dump_path",
        constant_dump_token_);
    runtime_ = nullptr;
    return false;
  }
  {
    std::lock_guard lock(g_frame_boundary_mutex);
    g_active_capture = this;
  }
  rex::graphics::SetGuestFrameBoundaryObserver(
      &FrameCapture::FrameBoundaryThunk, this);
  rex::graphics::SetGuestDrawObserver(&FrameCapture::DrawThunk, this);
  rex::graphics::SetGuestCommandSwapObserver(
      &FrameCapture::CommandSwapThunk, this);
  started_ = true;
  REXLOG_INFO(
      "BFBC2 frame capture registered revision-checked guest and "
      "command-processor frame boundaries for Game.xex SHA-256 {}",
      kGameSha256);
  if (census_interval_ != 0) {
    REXLOG_INFO("BFBC2 pass census logs every {} command-processor frames",
                census_interval_);
  }
  if (constant_dump_token_ != 0) {
    REXLOG_INFO("BFBC2 constant dump will capture command frame {} to '{}'",
                constant_dump_token_, constant_dump_path_);
  }
  return true;
}

bool FrameCapture::OnPostLaunchModule() {
  if (!started_ || !runtime_) {
    REXLOG_ERROR("BFBC2 frame capture received a module before startup");
    return false;
  }
  return true;
}

void FrameCapture::Shutdown() {
  if (!started_) {
    return;
  }
  rex::graphics::SetGuestFrameBoundaryObserver(nullptr, nullptr);
  rex::graphics::SetGuestDrawObserver(nullptr, nullptr);
  rex::graphics::SetGuestCommandSwapObserver(nullptr, nullptr);
  {
    std::lock_guard lock(g_frame_boundary_mutex);
    if (g_active_capture == this) {
      g_active_capture = nullptr;
    }
  }
  collector_.Reset();
  census_.Reset();
  coverage_.Reset();
  coverage_index_.reset();
  first_main_coverage_logged_ = false;
  runtime_ = nullptr;
  guest_frame_token_.store(0, std::memory_order_release);
  command_frame_token_.store(0, std::memory_order_release);
  started_ = false;
  revision_verified_ = false;
  first_frame_logged_ = false;
  first_command_frame_logged_ = false;
  first_complete_frame_logged_ = false;
  first_draw_logged_ = false;
  first_object_camera_logged_ = false;
  first_view_projection_camera_logged_ = false;
  first_block_camera_logged_ = false;
  census_interval_ = 0;
  census_change_logs_ = 0;
  constant_dump_token_ = 0;
  constant_dump_path_.clear();
  constant_dump_.clear();
  constant_dump_.shrink_to_fit();
  constant_dump_draws_ = 0;
  constant_dump_written_ = false;
  last_main_pass_target_.reset();
  block_camera_.reset();
  cached_camera_constants_.fill(0);
  cached_camera_hash_ = 0;
  has_cached_camera_constants_ = false;
}

void FrameCapture::SetCoverageIndex(
    std::shared_ptr<const StaticCoverageIndex> index) {
  std::lock_guard lock(g_frame_boundary_mutex);
  coverage_index_ = std::move(index);
  coverage_.Reset();
}

void FrameCapture::FrameBoundaryThunk(
    const rex::graphics::GuestFrameBoundaryObservation &observation,
    void *user_data) {
  std::lock_guard lock(g_frame_boundary_mutex);
  if (g_active_capture == user_data) {
    g_active_capture->OnFrameBoundary(observation);
  }
}

void FrameCapture::DrawThunk(
    const rex::graphics::GuestDrawObservation &observation,
    void *user_data) {
  std::lock_guard lock(g_frame_boundary_mutex);
  if (g_active_capture == user_data) {
    g_active_capture->OnGuestDraw(observation);
  }
}

void FrameCapture::CommandSwapThunk(
    const rex::graphics::GuestCommandSwapObservation &observation,
    void *user_data) {
  std::lock_guard lock(g_frame_boundary_mutex);
  if (g_active_capture == user_data) {
    g_active_capture->OnCommandSwap(observation);
  }
}

void FrameCapture::OnFrameBoundary(
    const rex::graphics::GuestFrameBoundaryObservation &) {
  const uint64_t token =
      guest_frame_token_.fetch_add(1, std::memory_order_acq_rel) + 1;
  if (!first_frame_logged_) {
    REXLOG_INFO("BFBC2 frame capture reached guest frame token {}", token);
    first_frame_logged_ = true;
  }
}

void FrameCapture::OnGuestDraw(
    const rex::graphics::GuestDrawObservation &observation) {
  if (!first_draw_logged_) {
    REXLOG_INFO(
        "BFBC2 draw-scoped Xenos observation active (pitch {}, {} "
        "indices, VS {}, PS {})",
        observation.surface_pitch, observation.index_count,
        observation.has_vertex_shader, observation.has_pixel_shader);
    first_draw_logged_ = true;
  }

  std::optional<XenosCameraCandidate> camera;
  uint64_t camera_hash = 0;
  if (observation.shader_float_constants &&
      observation.shader_float_constant_count >= 196) {
    const std::span constants(
        observation.shader_float_constants,
        size_t(observation.shader_float_constant_count) * 4);
    camera = DecodeXenosObjectCameraConstants(constants);
    const bool object_layout = camera.has_value();
    if (!camera) {
      camera = DecodeXenosViewProjectionCameraConstants(constants);
    }
    if (camera) {
      // Identify the camera by its raw eye words, x/y projection scales, and
      // forward axis, so draws that differ only in depth mapping, object
      // transform, or constant layout share one census group.
      std::array<uint32_t, 8> identity{};
      for (size_t i = 0; i < 3; ++i) {
        identity[i] = std::bit_cast<uint32_t>(camera->guest_eye[i]);
        identity[5 + i] = uint32_t(
            std::lround(camera->camera_to_world[8 + i] * 1.0e3f));
      }
      identity[3] =
          uint32_t(std::lround(camera->camera.projection[0] * 1.0e4f));
      identity[4] =
          uint32_t(std::lround(camera->camera.projection[5] * 1.0e4f));
      camera_hash = HashCameraConstants(identity.data(), identity.size());
      if (!object_layout && !first_view_projection_camera_logged_) {
        REXLOG_INFO(
            "BFBC2 decoded a world-to-clip camera from Xenos c0-c9 at "
            "position ({:.3f}, {:.3f}, {:.3f}), projection scale "
            "({:.4f}, {:.4f}), surface pitch {}, {} indices",
            camera->camera_to_world[12], camera->camera_to_world[13],
            camera->camera_to_world[14], camera->camera.projection[0],
            camera->camera.projection[5], observation.surface_pitch,
            observation.index_count);
        first_view_projection_camera_logged_ = true;
      }
      if (object_layout && !first_object_camera_logged_) {
        REXLOG_INFO(
            "BFBC2 decoded a per-object camera from Xenos c0-c12 at "
            "position ({:.3f}, {:.3f}, {:.3f}), projection scale "
            "({:.4f}, {:.4f}), surface pitch {}, {} indices",
            camera->camera_to_world[12], camera->camera_to_world[13],
            camera->camera_to_world[14], camera->camera.projection[0],
            camera->camera.projection[5], observation.surface_pitch,
            observation.index_count);
        first_object_camera_logged_ = true;
      }
    } else {
      const std::span camera_constants = constants.subspan(
          kFirstCameraWord, cached_camera_constants_.size());
      const bool constants_unchanged =
          has_cached_camera_constants_ &&
          std::equal(camera_constants.begin(), camera_constants.end(),
                     cached_camera_constants_.begin());
      if (!constants_unchanged) {
        std::copy(camera_constants.begin(), camera_constants.end(),
                  cached_camera_constants_.begin());
        has_cached_camera_constants_ = true;
        cached_camera_hash_ = HashCameraConstants(
            cached_camera_constants_.data(), cached_camera_constants_.size());
        block_camera_ = DecodeXenosCameraConstants(constants);
        if (block_camera_ && !first_block_camera_logged_) {
          REXLOG_INFO(
              "BFBC2 decoded a camera from Xenos c188-c195 at position "
              "({:.3f}, {:.3f}, {:.3f}), surface pitch {}, {} indices",
              block_camera_->camera_to_world[12],
              block_camera_->camera_to_world[13],
              block_camera_->camera_to_world[14],
              observation.surface_pitch, observation.index_count);
          first_block_camera_logged_ = true;
        }
      }
      if (block_camera_) {
        camera = block_camera_;
        camera_hash = cached_camera_hash_;
      }
    }
  }

  PassDrawSample sample;
  sample.key.surface_info = observation.rb_surface_info;
  sample.key.color_info0 = observation.rb_color_info[0];
  sample.key.depth_info = observation.rb_depth_info;
  sample.key.color_mask = observation.rb_color_mask;
  sample.key.depth_control = observation.rb_depthcontrol;
  sample.key.viewport_x_scale = observation.viewport[0];
  sample.key.viewport_y_scale = observation.viewport[2];
  sample.key.camera_hash = camera_hash;
  sample.index_count = observation.index_count;
  sample.vertex_shader_hash = observation.vertex_shader_hash;
  sample.has_pixel_shader = observation.has_pixel_shader;
  ObserveCoverage(observation, census_.AddDraw(sample, camera));

  if (constant_dump_token_ != 0 && !constant_dump_written_ &&
      command_frame_token_.load(std::memory_order_relaxed) + 1 ==
          constant_dump_token_ &&
      constant_dump_draws_ < kMaximumDumpDraws &&
      observation.shader_float_constants &&
      observation.shader_float_constant_count >= 512) {
    const uint32_t header[kDumpHeaderWords] = {
        uint32_t(constant_dump_token_),
        constant_dump_draws_,
        observation.primitive_type,
        observation.index_count,
        observation.index_buffer_address,
        observation.index_format,
        observation.rb_surface_info,
        observation.rb_color_info[0],
        observation.rb_color_info[1],
        observation.rb_depth_info,
        observation.rb_color_mask,
        observation.rb_depthcontrol,
        observation.pa_cl_vte_cntl,
        observation.viewport[0],
        observation.viewport[1],
        observation.viewport[2],
        observation.viewport[3],
        observation.viewport[4],
        observation.viewport[5],
        uint32_t(observation.vertex_shader_hash),
        uint32_t(observation.vertex_shader_hash >> 32),
        uint32_t(observation.pixel_shader_hash),
        uint32_t(observation.pixel_shader_hash >> 32),
        uint32_t(observation.has_pixel_shader),
    };
    constant_dump_.insert(constant_dump_.end(), std::begin(header),
                          std::end(header));
    constant_dump_.insert(constant_dump_.end(),
                          observation.shader_float_constants,
                          observation.shader_float_constants +
                              kDumpConstantWords);
    ++constant_dump_draws_;
  }
}

void FrameCapture::ObserveCoverage(
    const rex::graphics::GuestDrawObservation &observation,
    std::optional<size_t> pass_group) {
  if (!coverage_index_ || observation.index_buffer_address == 0 ||
      observation.index_format != kIndexFormatInt16 ||
      !coverage_index_->IsCandidateIndexCount(observation.index_count) ||
      !runtime_ || !runtime_->memory()) {
    return;
  }
  const uint64_t address = observation.index_buffer_address & 0x1FFFFFFF;
  const uint64_t size = uint64_t(observation.index_count) * 2;
  if (size > kGuestPhysicalSize - address) {
    coverage_.AddCandidate();
    return;
  }
  // The observer runs immediately before IssueDraw, which reads the same
  // range through the same physical view for this draw.
  const uint8_t *indices =
      runtime_->memory()->TranslatePhysical<const uint8_t *>(
          uint32_t(address));
  const uint64_t hash = HashIndexData(std::span(indices, size_t(size)));
  if (!coverage_index_->HasSignature(observation.index_count, hash)) {
    coverage_.AddCandidate();
    return;
  }
  // The main pass's per-object layout uploads world rows in c0-c2 and
  // object-to-clip in c4-c7. Other main-target and shadow draws swap them:
  // object-to-clip in c0-c3 and world rows in c4-c6.
  std::array<CoverageWorldCandidate, 2> candidates;
  size_t candidate_count = 0;
  if (observation.shader_float_constants &&
      observation.shader_float_constant_count >= 8) {
    const uint32_t *words = observation.shader_float_constants;
    for (const auto [world_word, clip_word] :
         {std::pair{0u, 16u}, std::pair{16u, 0u}}) {
      CoverageWorldCandidate &candidate = candidates[candidate_count];
      for (size_t i = 0; i < candidate.world.size(); ++i) {
        candidate.world[i] = std::bit_cast<float>(words[world_word + i]);
      }
      for (size_t i = 0; i < candidate.clip.size(); ++i) {
        candidate.clip[i] = std::bit_cast<float>(words[clip_word + i]);
      }
      if (std::all_of(candidate.world.begin(), candidate.world.end(),
                      [](float value) { return std::isfinite(value); })) {
        ++candidate_count;
      }
    }
  }
  const std::optional<CoverageInstanceMatch> match =
      coverage_index_->FindInstance(
          observation.index_count, hash,
          std::span(candidates.data(), candidate_count));
  if (!match) {
    coverage_.AddUnplacedMatch(
        pass_group, coverage_index_->DescribeUnplaced(
                        observation.index_count, hash,
                        std::span(candidates.data(), candidate_count)));
    return;
  }
  coverage_.AddMatch(pass_group, match->instance,
                     candidates[match->candidate].clip);
}

std::optional<MainPassCamera> FrameCapture::latest_camera() const {
  std::lock_guard lock(camera_mutex_);
  return latest_camera_;
}

bool FrameCapture::RequestConstantDump(std::string path) {
  std::lock_guard lock(dump_request_mutex_);
  if (path.empty() || !requested_dump_path_.empty()) {
    return false;
  }
  requested_dump_path_ = std::move(path);
  return true;
}

void FrameCapture::WriteConstantDump(uint64_t token) {
  constant_dump_written_ = true;
  const uint32_t file_header[4] = {kDumpMagic, kDumpVersion,
                                   kDumpRecordWords, constant_dump_draws_};
  std::ofstream output(constant_dump_path_,
                       std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char *>(file_header),
               sizeof(file_header));
  output.write(reinterpret_cast<const char *>(constant_dump_.data()),
               std::streamsize(constant_dump_.size() * sizeof(uint32_t)));
  output.close();
  if (!output) {
    REXLOG_ERROR("BFBC2 constant dump could not write '{}'",
                 constant_dump_path_);
  } else {
    REXLOG_INFO(
        "BFBC2 constant dump wrote {} draws for command frame {} to '{}'{}",
        constant_dump_draws_, token, constant_dump_path_,
        constant_dump_draws_ == kMaximumDumpDraws ? " (truncated)" : "");
  }
  constant_dump_.clear();
  constant_dump_.shrink_to_fit();
}

bool FrameCapture::ShouldLogCensus(const PassCensusFrame &frame,
                                   uint64_t token) {
  if (census_interval_ == 0) {
    return false;
  }
  std::optional<PassKey> target;
  if (frame.main_pass) {
    target = TargetOf(frame.groups[*frame.main_pass].key);
  }
  const bool target_changed = target != last_main_pass_target_;
  last_main_pass_target_ = target;
  if (target_changed && census_change_logs_ < kMaximumCensusChangeLogs) {
    ++census_change_logs_;
    return true;
  }
  return token % census_interval_ == 0;
}

void FrameCapture::OnCommandSwap(
    const rex::graphics::GuestCommandSwapObservation &observation) {
  const uint64_t token =
      command_frame_token_.load(std::memory_order_relaxed) + 1;
  const uint64_t guest_token =
      guest_frame_token_.load(std::memory_order_acquire);
  const PassCensusFrame frame =
      census_.EndFrame(observation.frontbuffer_width);

  if (frame.main_pass) {
    const XenosCameraCandidate &main_camera =
        *frame.groups[*frame.main_pass].camera;
    collector_.RecordCamera(main_camera.camera);
    MainPassCamera published;
    published.token = token;
    const auto &camera_to_world = main_camera.camera_to_world;
    published.eye = {camera_to_world[12], camera_to_world[13],
                     camera_to_world[14]};
    published.camera_z = {camera_to_world[8], camera_to_world[9],
                          camera_to_world[10]};
    std::lock_guard lock(camera_mutex_);
    latest_camera_ = published;
  }
  std::optional<StaticCoverage> coverage;
  if (coverage_index_) {
    std::vector<size_t> main_groups;
    if (frame.main_pass) {
      const PassKey main_target = TargetOf(frame.groups[*frame.main_pass].key);
      for (size_t i = 0; i < frame.groups.size(); ++i) {
        if (TargetOf(frame.groups[i].key) == main_target) {
          main_groups.push_back(i);
        }
      }
    }
    coverage = coverage_.EndFrame(
        main_groups, coverage_index_.get(),
        frame.main_pass
            ? &frame.groups[*frame.main_pass].camera->camera.view_projection
            : nullptr);
    collector_.RecordCoverage(*coverage);
  }
  const auto snapshot = collector_.Publish(token, guest_token);
  command_frame_token_.store(token, std::memory_order_release);
  if (constant_dump_token_ == token && !constant_dump_written_) {
    WriteConstantDump(token);
  }
  {
    // Requested dumps start with the next frame's draws, which run on this
    // thread after this swap.
    std::lock_guard lock(dump_request_mutex_);
    if (!requested_dump_path_.empty() &&
        (constant_dump_token_ == 0 || constant_dump_written_)) {
      constant_dump_path_ = std::move(requested_dump_path_);
      requested_dump_path_.clear();
      constant_dump_token_ = token + 1;
      constant_dump_written_ = false;
      constant_dump_draws_ = 0;
      constant_dump_.clear();
    }
  }

  if (!first_command_frame_logged_) {
    REXLOG_INFO(
        "BFBC2 scene publication reached command frame token {} (guest "
        "token {}, frontbuffer {}x{}, snapshot state {})",
        token, guest_token, observation.frontbuffer_width, observation.frontbuffer_height,
        static_cast<uint32_t>(snapshot->state));
    first_command_frame_logged_ = true;
  }
  if (snapshot->complete() && !first_complete_frame_logged_) {
    const PassGroupStats &main = frame.groups[*frame.main_pass];
    REXLOG_INFO(
        "BFBC2 scene publication completed at command frame token {} with "
        "{} static instances; main pass ({}) {}",
        token, snapshot->static_instances->size(),
        MainPassBasisName(frame.main_pass_basis), FormatPassGroup(main));
    first_complete_frame_logged_ = true;
  }

  if (coverage && coverage->main_matched_draws != 0 &&
      !first_main_coverage_logged_) {
    REXLOG_INFO(
        "BFBC2 draw coverage first matched a placed mesh in the main pass at "
        "command frame {}: {} main draws, {} placed, {} placements; "
        "clip agreement {}/{} (max relative error {:.2e})",
        token, coverage->main_matched_draws, coverage->main_placed_draws,
        coverage->main_instances.size(), coverage->clip_agreeing_draws,
        coverage->clip_checked_draws, coverage->max_clip_error);
    first_main_coverage_logged_ = true;
  }

  if (!ShouldLogCensus(frame, token)) {
    return;
  }
  if (coverage) {
    REXLOG_INFO(
        "[Coverage] token={} candidates={} matched={} placed={} "
        "placements={}/{} main_matched={} main_placed={} "
        "main_ambiguous={} main_placements={} resolved={} clip_agree={}/{} "
        "max_clip_error={:.2e}",
        token, coverage->candidate_draws, coverage->matched_draws,
        coverage->placed_draws, coverage->all_instances.size(),
        coverage_index_->instance_count(), coverage->main_matched_draws,
        coverage->main_placed_draws, coverage->main_ambiguous_draws,
        coverage->main_instances.size(),
        coverage->main_pass_resolved(), coverage->clip_agreeing_draws,
        coverage->clip_checked_draws, coverage->max_clip_error);
    std::string passes;
    for (const StaticPassCoverage &pass : coverage->passes) {
      fmt::format_to(std::back_inserter(passes), " {}:{}/{}",
                     pass.pass_group, pass.placed_draws, pass.matched_draws);
    }
    if (!passes.empty()) {
      REXLOG_INFO("[Coverage] token={} placed/matched by pass:{}", token,
                  passes);
    }
    if (frame.main_pass) {
      const auto &camera_to_world =
          frame.groups[*frame.main_pass].camera->camera_to_world;
      REXLOG_INFO("[Coverage] token={} eye=({:.2f}, {:.2f}, {:.2f}) "
                  "camera_z=({:.3f}, {:.3f}, {:.3f})",
                  token, camera_to_world[12], camera_to_world[13],
                  camera_to_world[14], camera_to_world[8], camera_to_world[9],
                  camera_to_world[10]);
    }
    for (const StaticUnplacedDraw &unplaced : coverage->main_unplaced) {
      std::string_view nearest_mesh = "-";
      if (unplaced.nearest_instance && snapshot->static_instances &&
          *unplaced.nearest_instance < snapshot->static_instances->size()) {
        nearest_mesh = (*snapshot->static_instances)[*unplaced.nearest_instance]
                           .mesh.resource_path;
      }
      REXLOG_INFO(
          "[Coverage] token={} unplaced group={} indices={} shared={} "
          "signature_meshes={} at=({:.2f}, {:.2f}, {:.2f}) nearest={} "
          "distance={:.3f} rotation={:.1f} mesh={}",
          token, unplaced.pass_group, unplaced.index_count,
          unplaced.shared_signature, unplaced.signature_meshes,
          unplaced.translation[0],
          unplaced.translation[1], unplaced.translation[2],
          unplaced.nearest_instance
              ? static_cast<int64_t>(*unplaced.nearest_instance)
              : -1,
          unplaced.nearest_distance, unplaced.nearest_rotation_degrees,
          nearest_mesh);
    }
  }
  REXLOG_INFO(
      "[PassCensus] token={} guest={} frontbuffer={}x{} draws={} "
      "groups={} overflow_draws={} main={} basis={}",
      token, guest_token, observation.frontbuffer_width, observation.frontbuffer_height,
      frame.draw_count, frame.groups.size(), frame.overflow_draws,
      frame.main_pass ? static_cast<int64_t>(*frame.main_pass) : -1,
      MainPassBasisName(frame.main_pass_basis));
  for (size_t i = 0; i < frame.groups.size(); ++i) {
    REXLOG_INFO("[PassCensus] {}{:2} {}",
                frame.main_pass == i ? '*' : ' ', i,
                FormatPassGroup(frame.groups[i]));
  }
}

} // namespace bfbc2
