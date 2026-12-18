// bfbc2_recomp - ReXGlue Recompiled Project

#pragma once

#include <memory>

#include <rex/rex_app.h>

#include "bfbc2_gameplay_test.h"
#include "bfbc2_measurement_digest.h"
#include "bfbc2_native_renderer.h"
#include "bfbc2_online.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_regpu_settings.h"
#include "bfbc2_settings_dialog.h"
#include "bfbc2_survey.h"

class Bfbc2RecompApp : public rex::ReXApp {
public:
  using rex::ReXApp::ReXApp;

  static std::unique_ptr<rex::ui::WindowedApp>
  Create(rex::ui::WindowedAppContext &ctx) {
    return std::unique_ptr<Bfbc2RecompApp>(
        new Bfbc2RecompApp(ctx, "bfbc2_recomp", bfbc2_recomp_PPCImageConfig));
  }

  void OnLoadXexImage(std::string &xex_image) override {
    xex_image = "game:\\Default.xex";
  }

  void OnPostInitLogging() override;
  void OnPreSetup(rex::RuntimeConfig &config) override;
  void OnPostLoadXexImage() override;
  void OnPreLaunchModule() override;
  void OnPostLaunchModule(rex::system::XThread *thread) override;
  void OnCreateDialogs(rex::ui::ImGuiDrawer *drawer) override;
  void OnShutdown() override;

private:
  bfbc2::GpuSystem gpu_system_ = bfbc2::GpuSystem::kReXGlue;
  bfbc2::EffectivePackageView package_view_;
  bfbc2::MeasurementDigest measurement_digest_;
  bfbc2::NativeRenderSystem native_renderer_;
  bfbc2::GameplayTest gameplay_test_;
  bfbc2::OnlineMode online_;
  std::unique_ptr<bfbc2::RuntimeSettingsDialog> runtime_settings_dialog_;
  std::unique_ptr<bfbc2::SurveyDialog> survey_dialog_;
};
