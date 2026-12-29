#pragma once

// Online play without Xbox Live: hosting a map as a listen server (listed on
// the master server and answering the launcher's beacon), or joining one by
// address. F9 in ordinary Play opens an unlisted match instead.

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace rex::kernel {
class TitleRuntime;
}
namespace rex::filesystem {
class IFileSystem;
}

namespace bfbc2 {

namespace host {
struct Plan;
}
struct EffectivePackageView;

// A page from the web, on the calling thread. most: the longest body in bytes.
bool HttpGet(const std::string& url, std::string& body, int timeout_ms = 8000, size_t most = 1u << 16);
// The same with a JSON question; json: what is asked.
bool HttpPost(const std::string& url, const std::string& json, std::string& body, int timeout_ms = 8000, size_t most = 1u << 20);

struct PrivateLevel {
  std::string id;
  std::string label;
};

enum class PrivatePage { kPicker, kCoop, kTeam, kOnlineChoice, kError };

// PS Restored's plugin for online play on their servers, when the launcher's DLC support step
// translated it (game\plugins\PsRestored.xex). As in Xenia, \Device\Plugins is a folder of the
// user data, <user data>\plugins\454108A8, where the plugin keeps console.key and plugin.log.
// OnlineMode loads the translated copy once Title Update 6's multiplayer program runs.
bool RegisterPsRestored(rex::filesystem::IFileSystem& file_system, const std::filesystem::path& game_root,
                        const std::filesystem::path& user_root, const EffectivePackageView& packages);

// Frontend multiplayer loading deadlines and any launcher host/join settings.
std::vector<std::string> OnlineSettingsDirectives();

// Defer the launcher request while the renderer prepares its first frame.
void SetOnlineGraphicsPending(bool pending);

class OnlineMode {
 public:
  ~OnlineMode() { Shutdown(); }

  // Hooks the downloadable content's Game.xex (dlc_version != 0) once it loads.
  void Start(rex::kernel::TitleRuntime* runtime, const EffectivePackageView& packages,
             std::function<void(PrivatePage)> show_private);
  const std::vector<PrivateLevel>& private_levels() const { return levels_; }
  bool PrivateReady() const;
  int DirectPort() const;
  // A match hosted in the game itself, with its rules (the first map is started); false while the menu is not ready.
  bool HostMatch(const host::Plan& plan);
  // Joins ip:port or name:port; map: its level folder when it is known (Onslaught needs to know).
  bool JoinServer(const std::string& address, const std::string& map);
  // A negative selection continues the original main menu's online request.
  bool QueuePrivate(int level, bool direct = false);
  void ShowPrivate(PrivatePage page);
  // F9 opens the picker or immediately runs a pending launcher request.
  void Trigger();
  // Hosting started: the server-list beacon and the master server announcements.
  void StartServices(const host::Plan& plan);
  // It is over; the threads end by themselves.
  void StopServices() { services_stop_ = true; }
  void Shutdown();

 private:
  std::vector<PrivateLevel> levels_;
  std::function<void(PrivatePage)> show_private_;
  std::atomic<bool> stop_{false};
  std::atomic<bool> services_{false}, services_stop_{false};
  std::thread install_;
  std::thread beacon_;
  std::thread master_;
};

}  // namespace bfbc2
