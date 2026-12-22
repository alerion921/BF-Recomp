#pragma once

#include <vector>

#include <rex/app/title_app.h>
#include "bfbc2_online.h"
#include "bfbc2_package_manifest.h"
#include "bfbc2_settings_dialog.h"

class Bfbc2RecompApp final : public rex::app::TitleApp {
 public:
  Bfbc2RecompApp() : TitleApp("bfbc2_recomp", GetRecompiledModule()) {}
  rex::AppSysRequirements GetRequirements() const override;
  rex::Result<void> OnConfigure(rex::SettingsRegistry& settings) override;
  void OnRegisterModules(std::vector<rex::IModule*>& modules) override;
  rex::Result<void> OnInit() override;
  rex::Result<void> OnTitleLaunch(rex::kernel::TitleRuntime& title) override;
  void OnTitleUnload(rex::kernel::TitleRuntime& title) override;

  // The game's own programs are not there: a page to choose the disc image comes instead of the game.
  bool FilesMissing() const;
  void ChooseFiles();

 private:
  bfbc2::EffectivePackageView package_view_;
  bfbc2::OnlineMode online_;
  std::shared_ptr<bfbc2::RuntimeSettingsDialog> dialog_;
  rex::ScopeGuard dialog_guard_;
};
