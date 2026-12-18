// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include <rex/ui/imgui_dialog.h>

namespace bfbc2 {

class NativeRenderSystem;

// Manual survey mode: a corner panel tells the player where a target is
// relative to the current view, and hotkeys switch the native overlay and
// capture a guest/native comparison of the current viewpoint. Each capture
// logs "[Survey] shot capture=N view=V" while that view is on screen, so an
// external watcher (scripts/Watch-SurveyCaptures.ps1) can take screenshots.
class SurveyDialog final : public rex::ui::ImGuiDialog {
public:
  SurveyDialog(rex::ui::ImGuiDrawer *imgui_drawer, NativeRenderSystem &renderer);
  ~SurveyDialog();

  // Whether --bfbc2_survey requested the panel.
  static bool Enabled();

  bool WantsContinuousRepaint() const override { return false; }

protected:
  void OnDraw(ImGuiIO &io) override;

private:
  using Clock = std::chrono::steady_clock;

  void CycleView();
  void StartCapture();
  void UpdateCapture();

  NativeRenderSystem &renderer_;
  std::optional<std::array<float, 3>> target_;
  std::string target_label_;
  std::string output_directory_;
  uint32_t capture_count_ = 0;
  // Capture sequence state: index into the view list, or -1 when idle.
  int capture_step_ = -1;
  bool capture_shot_logged_ = false;
  Clock::time_point capture_step_start_{};
  float saved_alpha_ = 0.5f;
};

}  // namespace bfbc2
