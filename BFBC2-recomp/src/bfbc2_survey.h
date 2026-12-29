#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include <rex/ui/ui_system.h>

namespace bfbc2 {

    class NativeRenderSystem;

    class SurveyDialog final : public rex::ui::DialogBase {
    public:
        static bool Enabled();

        explicit SurveyDialog(NativeRenderSystem& renderer);

        ~SurveyDialog() override;

        bool Draw(ImGuiIO& io) override;

        bool NeedsContinuousPaint() const override {
            return true;
        }

        bool WantsExclusiveInput() const override {
            return false;
        }

    private:
        using Clock = std::chrono::steady_clock;

        void CycleView();
        void StartCapture();
        void UpdateCapture();

        NativeRenderSystem& renderer_;

        std::optional<std::array<float, 3>> target_;
        std::string target_label_;
        std::string output_directory_;

        uint32_t capture_count_ = 0;

        int capture_step_ = -1;
        bool capture_shot_logged_ = false;

        float saved_alpha_ = 0.5f;

        Clock::time_point capture_step_start_{};
    };

}  // namespace bfbc2