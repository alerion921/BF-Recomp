#pragma once

// Online play without Xbox Live: hosting a map as a listen server (listed on
// the master server and answering the launcher's beacon), or joining one by
// address. Driven by the --online_* cvars the launcher passes.

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

namespace rex {
class Runtime;
}

namespace bfbc2 {

// XenonGameSettings.cfg lines for the online mode (the server port, and the
// address being joined); empty when neither hosting nor joining.
std::vector<std::string> OnlineSettingsDirectives();

// Defer the launcher request while the renderer prepares its first frame.
void SetOnlineGraphicsPending(bool pending);

class OnlineMode {
 public:
  ~OnlineMode() { Shutdown(); }

  // Hooks the downloadable content's Game.xex (dlc_version != 0) once it loads.
  void Start(rex::Runtime* runtime, uint32_t dlc_version);
  // Host or join now (the F9 key), e.g. when the automatic start missed.
  void Trigger();
  // Hosting started: the server-list beacon and the master server announcements.
  void StartServices();
  void Shutdown();

 private:
  std::atomic<bool> stop_{false};
  std::atomic<bool> services_{false};
  std::thread install_;
  std::thread beacon_;
  std::thread master_;
};

}  // namespace bfbc2
