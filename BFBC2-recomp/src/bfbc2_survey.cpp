// bfbc2_recomp - ReXGlue Recompiled Project
// ReXGlue 0.15 migration

#include "bfbc2_survey.h"

#include <array>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <string_view>

#include <imgui.h>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/ui/ui_system.h>

#include "bfbc2_native_renderer.h"
#include "bfbc2_survey_math.h"

REXCVAR_DEFINE_BOOL(bfbc2_survey, false, "BFBC2/Debug",
    "Show the survey panel and enable the survey hotkeys")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(bfbc2_survey_target, "", "BFBC2/Debug",
    "Survey target as x,y,z in world units")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(bfbc2_survey_target_label, "", "BFBC2/Debug",
    "Survey target description shown in the panel")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

REXCVAR_DEFINE_STRING(bfbc2_survey_output_dir, "", "BFBC2/Debug",
    "Directory for survey constant dumps")
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);

namespace bfbc2 {
    namespace {

        struct SurveyView {
            const char* name;
            float alpha;
        };

        constexpr std::array<SurveyView, 3> kCaptureViews{ {
            {"overlay", 0.5f},
            {"guest", 0.0f},
            {"native", 1.0f},
        } };

        constexpr auto kSettleTime = std::chrono::milliseconds(1200);
        constexpr auto kHoldTime = std::chrono::milliseconds(1300);

        const char* ViewName(float alpha) {
            if (alpha <= 0.0f) {
                return "guest only";
            }

            if (alpha >= 1.0f) {
                return "native opaque";
            }

            return "overlay 50%";
        }

    }  // namespace

    bool SurveyDialog::Enabled() {
        return REXCVAR_GET(bfbc2_survey);
    }

    SurveyDialog::SurveyDialog(NativeRenderSystem& renderer)
        : renderer_(renderer) {
        const std::string target = REXCVAR_GET(bfbc2_survey_target);

        if (!target.empty()) {
            target_ = ParseSurveyTarget(target);

            if (!target_) {
                REXLOG_ERROR(
                    "[Survey] cannot parse --bfbc2_survey_target '{}'",
                    target);
            }
        }

        target_label_ = REXCVAR_GET(bfbc2_survey_target_label);
        output_directory_ = REXCVAR_GET(bfbc2_survey_output_dir);

        REXLOG_INFO(
            "[Survey] panel active; F7 cycles the view, F8 captures");
    }

    SurveyDialog::~SurveyDialog() {
        if (capture_step_ >= 0) {
            renderer_.SetOverlayAlpha(saved_alpha_);
        }
    }

    void SurveyDialog::CycleView() {
        if (capture_step_ >= 0) {
            return;
        }

        if (renderer_.mode() != NativeRenderMode::kOverlay) {
            REXLOG_WARN(
                "[Survey] the view hotkey needs "
                "--bfbc2_native_render_mode=overlay");
            return;
        }

        const float alpha = renderer_.overlay_alpha();

        const float next =
            alpha <= 0.0f ? 1.0f :
            alpha >= 1.0f ? 0.5f :
            0.0f;

        renderer_.SetOverlayAlpha(next);

        REXLOG_INFO("[Survey] view {}", ViewName(next));
    }

    void SurveyDialog::StartCapture() {
        if (capture_step_ >= 0) {
            return;
        }

        ++capture_count_;

        saved_alpha_ = renderer_.overlay_alpha();

        const auto camera = renderer_.LatestCamera();

        if (camera) {
            REXLOG_INFO(
                "[Survey] capture={} token={} "
                "eye=({:.2f}, {:.2f}, {:.2f}) "
                "camera_z=({:.4f}, {:.4f}, {:.4f})",
                capture_count_,
                camera->token,
                camera->eye[0],
                camera->eye[1],
                camera->eye[2],
                camera->camera_z[0],
                camera->camera_z[1],
                camera->camera_z[2]);
        }
        else {
            REXLOG_WARN(
                "[Survey] capture={} has no main-pass camera",
                capture_count_);
        }

        if (!output_directory_.empty()) {
            std::error_code directory_error;

            std::filesystem::create_directories(
                output_directory_, directory_error);

            if (directory_error) {
                REXLOG_WARN(
                    "[Survey] could not create output directory: {}",
                    directory_error.message());
            }
            else {
                const std::string path =
                    (std::filesystem::path(output_directory_) /
                        ("constants-capture-" +
                            std::to_string(capture_count_) + ".bin"))
                    .string();

                if (!renderer_.RequestConstantDump(path)) {
                    REXLOG_WARN(
                        "[Survey] capture={} could not request "
                        "a constant dump",
                        capture_count_);
                }
            }
        }

        capture_step_ = 0;
        capture_shot_logged_ = false;
        capture_step_start_ = Clock::now();

        renderer_.SetOverlayAlpha(kCaptureViews[0].alpha);
    }

    void SurveyDialog::UpdateCapture() {
        if (capture_step_ < 0) {
            return;
        }

        const auto elapsed = Clock::now() - capture_step_start_;

        const SurveyView& view =
            kCaptureViews[static_cast<size_t>(capture_step_)];

        if (!capture_shot_logged_ && elapsed >= kSettleTime) {
            REXLOG_INFO(
                "[Survey] shot capture={} view={}",
                capture_count_,
                view.name);

            capture_shot_logged_ = true;
        }

        if (elapsed < kSettleTime + kHoldTime) {
            return;
        }

        ++capture_step_;

        capture_shot_logged_ = false;
        capture_step_start_ = Clock::now();

        if (static_cast<size_t>(capture_step_) >=
            kCaptureViews.size()) {
            capture_step_ = -1;

            renderer_.SetOverlayAlpha(saved_alpha_);

            REXLOG_INFO(
                "[Survey] capture={} done",
                capture_count_);

            return;
        }

        renderer_.SetOverlayAlpha(
            kCaptureViews[static_cast<size_t>(capture_step_)].alpha);
    }

    bool SurveyDialog::Draw(ImGuiIO& io) {
        (void)io;

        // ReXGlue 0.15: handle survey hotkeys through ImGui
        // instead of the removed legacy keybind registry.
        if (ImGui::IsKeyPressed(ImGuiKey_F7, false)) {
            CycleView();
        }

        if (ImGui::IsKeyPressed(ImGuiKey_F8, false)) {
            StartCapture();
        }

        if (capture_step_ >= 0) {
            // Hide the panel during screenshots.
            UpdateCapture();
            return true;
        }

        constexpr float kMargin = 10.0f;

        ImGui::SetNextWindowPos(
            ImVec2(kMargin, kMargin),
            ImGuiCond_Always);

        ImGui::SetNextWindowBgAlpha(0.55f);

        if (ImGui::Begin(
            "##bfbc2_survey",
            nullptr,
            ImGuiWindowFlags_NoDecoration |
            ImGuiWindowFlags_NoInputs |
            ImGuiWindowFlags_NoNav |
            ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoFocusOnAppearing |
            ImGuiWindowFlags_AlwaysAutoResize)) {

            const auto camera = renderer_.LatestCamera();

            if (camera) {
                ImGui::Text(
                    "Position  %.1f, %.1f, %.1f",
                    camera->eye[0],
                    camera->eye[1],
                    camera->eye[2]);
            }
            else {
                ImGui::TextUnformatted(
                    "Position  (no main-pass camera yet)");
            }

            if (target_) {
                if (!target_label_.empty()) {
                    ImGui::Text(
                        "Target    %s",
                        target_label_.c_str());
                }

                ImGui::Text(
                    "          %.1f, %.1f, %.1f",
                    (*target_)[0],
                    (*target_)[1],
                    (*target_)[2]);

                if (camera) {
                    const SurveyBearing bearing =
                        ComputeSurveyBearing(
                            camera->eye,
                            camera->camera_z,
                            *target_);

                    ImGui::Text(
                        "Distance  %.0f m (%.0f m level, %+.0f m height)",
                        bearing.distance,
                        bearing.horizontal_distance,
                        bearing.height_difference);

                    ImGui::Text(
                        "Turn      %.0f deg %s",
                        std::abs(bearing.turn_degrees),
                        bearing.turn_degrees >= 0.0f
                        ? "right"
                        : "left");

                    ImGui::Text(
                        "Look      %.0f deg %s",
                        std::abs(bearing.pitch_degrees),
                        bearing.pitch_degrees >= 0.0f
                        ? "up"
                        : "down");
                }
            }

            ImGui::Text(
                "View      %s   [F7] cycle  [F8] capture (%u taken)",
                ViewName(renderer_.overlay_alpha()),
                capture_count_);
        }

        ImGui::End();

        // Keep the dialog alive in the new UI system.
        return true;
    }

}  // namespace bfbc2