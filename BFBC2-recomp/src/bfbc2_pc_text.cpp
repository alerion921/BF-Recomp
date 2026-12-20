#include "bfbc2_pc_text.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <rex/cvar.h>
#include <rex/filesystem/file_system_error.h>
#include <rex/filesystem/file_system_provider.h>
#include <rex/logging.h>

namespace bfbc2::pc_text {
namespace {

namespace fs = rex::filesystem;

constexpr std::string_view kDistDir = "dist";
constexpr std::string_view kXenonDir = "xenon";
constexpr std::string_view kOverlayName = "build_overlay-00.fbrb";
constexpr std::string_view kXenonPath = "dist\\xenon";
constexpr std::string_view kOverlayPath = "dist\\xenon\\build_overlay-00.fbrb";

std::string Trim(std::string_view text) {
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
    text.remove_prefix(1);
  }
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
    text.remove_suffix(1);
  }
  return std::string(text);
}

std::string UpperAscii(std::string_view text) {
  std::string out(text);
  for (char& c : out) {
    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  }
  return out;
}

std::string FirstKeyToken(const char* cvar) {
  const std::string raw = rex::cvar::GetFlagByName(cvar);
  std::string_view rest(raw);
  while (!rest.empty()) {
    const size_t comma = rest.find(',');
    const std::string_view part = comma == std::string_view::npos ? rest : rest.substr(0, comma);
    std::string token = Trim(part);
    if (!token.empty()) {
      return token;
    }
    if (comma == std::string_view::npos) {
      break;
    }
    rest.remove_prefix(comma + 1);
  }
  return {};
}

std::string KeyNameText(std::string_view token) {
  const std::string key = UpperAscii(Trim(token));
  if (key.empty()) return {};
  if (key == "RETURN" || key == "ENTER") return "ENTER";
  if (key == "ESCAPE" || key == "ESC") return "ESC";
  if (key == "SPACEBAR") return "SPACE";
  if (key == "CONTROL" || key == "CTRL" || key == "LEFTCONTROL" || key == "RIGHTCONTROL") {
    return "CTRL";
  }
  if (key == "LEFTSHIFT" || key == "RIGHTSHIFT") return "SHIFT";
  if (key == "LEFTALT" || key == "RIGHTALT" || key == "LMENU" || key == "RMENU") return "ALT";
  if (key == "WHEELUP") return "WHEEL UP";
  if (key == "WHEELDOWN") return "WHEEL DOWN";
  if (key == "BACK") return "BACKSPACE";
  if (key == "PAGEUP" || key == "PRIOR") return "PGUP";
  if (key == "PAGEDOWN" || key == "NEXT") return "PGDN";
  if (key == "INSERT") return "INS";
  if (key == "DELETE") return "DEL";
  return key;
}

std::string KeyLabelText(std::string token) {
  token = Trim(token);
  if (token.empty()) return {};
  if (token != "+" && token.find('+') != std::string::npos) {
    std::string joined;
    std::string_view rest(token);
    while (!rest.empty()) {
      const size_t plus = rest.find('+');
      const std::string_view part = plus == std::string_view::npos ? rest : rest.substr(0, plus);
      const std::string label = KeyNameText(part);
      if (!label.empty()) {
        if (!joined.empty()) joined += '+';
        joined += label;
      }
      if (plus == std::string_view::npos) break;
      rest.remove_prefix(plus + 1);
    }
    return joined;
  }
  return KeyNameText(token);
}

std::string BoundKeyText(const char* cvar, const char* fallback) {
  const std::string token = FirstKeyToken(cvar);
  if (token.empty() || token == "-") return fallback;
  std::string label = KeyLabelText(token);
  return label.empty() ? std::string(fallback) : label;
}

using Replacements = std::map<std::string, std::string, std::less<>>;

void AddReplacement(Replacements& replacements, const std::string& old_text,
                    std::string new_text) {
  if (new_text.empty() || new_text == old_text || new_text.size() > old_text.size()) {
    return;
  }
  replacements.emplace(old_text, std::move(new_text));
}

void AddSplashReplacement(Replacements& replacements, const char* old_text,
                          const std::string& prefix, const std::string& key,
                          const std::string& suffix, const char* fallback) {
  std::string text = prefix + key + suffix;
  if (text.size() > std::strlen(old_text)) {
    text = fallback;
  }
  AddReplacement(replacements, old_text, std::move(text));
}

Replacements BuildReplacements() {
  const std::string start = BoundKeyText("keybind_start", "MENU");
  const std::string back = BoundKeyText("keybind_back", "BACK");
  const std::string use = BoundKeyText("keybind_b", "USE");
  const std::string zoom = BoundKeyText("keybind_left_trigger", "ZOOM");
  const std::string melee = BoundKeyText("keybind_right_shoulder", "MELEE");
  const std::string grenade = BoundKeyText("keybind_left_shoulder", "GRENADE");
  const std::string dpad_left = BoundKeyText("keybind_dpad_left", "LEFT");

  Replacements r;
  AddSplashReplacement(r, "PRESS START TO BEGIN", "PRESS ", start, " TO BEGIN", "PRESS ANY KEY");
  AddSplashReplacement(r, "PRESS START BUTTON TO BEGIN", "PRESS ", start, " TO BEGIN",
                       "PRESS ANY KEY");
  AddSplashReplacement(r, "Press START to begin ", "Press ", start, " to begin", "Press any key");
  AddSplashReplacement(r, "Press START button to begin", "Press ", start, " to begin",
                       "Press any key");

  const char* spot_olds[] = {
      "Press the Socialize button to Spot an enemy and reveal his position to your teammates.",
      "Press the SELECT button to Spot an enemy and reveal his position to your teammates.",
      "Press the BACK button to Spot an enemy and reveal his position to your teammates.",
  };
  for (const char* old_text : spot_olds) {
    AddReplacement(r, old_text,
                   "Press " + back +
                       " to Spot an enemy and reveal his position to your teammates.");
  }

  const char* orders_olds[] = {
      "Press the Socialize button (default Q) when looking at an objective icon to give your "
      "squad orders.",
      "Press the SELECT button when looking at an objective icon to give your squad orders.",
      "Press the BACK button when looking at an objective icon to give your squad orders.",
  };
  for (const char* old_text : orders_olds) {
    AddReplacement(r, old_text,
                   "Press " + back +
                       " when looking at an objective icon to give your squad orders.");
  }

  const char* scoreboard_olds[] = {
      "Holding the Scoreboard button (deafult TAB) will show the scoreboard.",
      "Holding the SELECT button will show the scoreboard.",
      "Holding the BACK button will show the scoreboard.",
  };
  for (const char* old_text : scoreboard_olds) {
    AddReplacement(r, old_text, "Holding " + back + " will show the scoreboard.");
  }

  const char* squad_order_olds[] = {
      "Orders can be given to your squad by aiming at an objective and pressing the Socialize "
      "button (deafult Q).",
      "Orders can be given to your squad by aiming at an objective and pressing the SELECT "
      "button.",
      "Orders can be given to your squad by aiming at an objective and pressing the BACK button.",
  };
  for (const char* old_text : squad_order_olds) {
    AddReplacement(r, old_text,
                   "Orders can be given to your squad by aiming at an objective and pressing " +
                       back + ".");
  }

  const char* binocular_olds[] = {
      "You can always use your binoculars by pressing the SELECT button.",
      "You can always use your binoculars by pressing the back button.",
  };
  for (const char* old_text : binocular_olds) {
    AddReplacement(r, old_text, "You can always use your binoculars by pressing " + back + ".");
  }

  const char* squad_menu_olds[] = {
      "You can join or leave your squad at anytime by pressing the START button and selecting "
      "the SQUADS menu.",
      "You can join or leave your squad at anytime by pressing START and selecting the SQUADS "
      "menu.",
  };
  for (const char* old_text : squad_menu_olds) {
    AddReplacement(r, old_text,
                   "Press " + start + " and open SQUADS to join or leave your squad.");
  }

  AddReplacement(r, "PRESS LEFT TRIGGER TO DEPLOY C4", "PRESS " + zoom + " TO DEPLOY C4");
  AddReplacement(r,
                 "Use the Zoom button to give you better control and increased weapon accuracy.",
                 "Use " + zoom +
                     " to give you better control and increased weapon accuracy.");
  AddReplacement(r, "Knife enemies with the melee button.", "Knife enemies with " + melee + ".");
  AddReplacement(r,
                 "You can knife your way through doors using the melee button.",
                 "You can knife your way through doors using " + melee + ".");
  AddReplacement(
      r, "If you have hand grenades, you can throw them by pressing the grenade button.",
      "If you have hand grenades, you can throw them by pressing " + grenade + ".");

  const char* grenade_launcher_olds[] = {
      "Your assault rifle is also equipped with a grenade launcher. Switch to 40mm grenades by "
      "pressing the directional buttons left.",
      "Your assault rifle is also equipped with a grenade launcher. Switch to 40mm grenades by "
      "pressing D-pad left.",
  };
  for (const char* old_text : grenade_launcher_olds) {
    AddReplacement(r, old_text,
                   "Your assault rifle is also equipped with a grenade launcher. Switch to 40mm "
                   "grenades by pressing " +
                       dpad_left + ".");
  }

  const char* crate_olds[] = {
      "Weapon Supply Crates contain all the weapons you\x81ve found on your travels. Use a crate "
      "by pressing the circle button to open it and gear up for battle.",
      "Weapon Supply Crates contain all the weapons you\x81ve found on your travels. Use a crate "
      "by pressing B to open it and gear up for battle.",
  };
  for (const char* old_text : crate_olds) {
    AddReplacement(
        r, old_text,
        "Weapon Supply Crates contain all the weapons you\x81ve found on your travels. Use a "
        "crate by pressing " +
            use + " to open it and gear up for battle.");
  }

  const char* tripwire_olds[] = {
      "Disarm enemy tripwires by crouching close to them and pressing the circle button \x84 "
      "otherwise expect some company.",
      "Disarm enemy tripwires by crouching close to them and pressing the B button \x84 "
      "otherwise expect some company.",
  };
  for (const char* old_text : tripwire_olds) {
    AddReplacement(r, old_text,
                   "Disarm enemy tripwires by crouching close to them and pressing " + use +
                       " \x84 otherwise expect some company.");
  }

  const char* mounted_olds[] = {
      "Mounted weapons can be used by pressing the circle button when you are in their radius.",
      "Mounted weapons can be used by pressing B when you are in their radius.",
  };
  for (const char* old_text : mounted_olds) {
    AddReplacement(r, old_text,
                   "Mounted weapons can be used by pressing " + use +
                       " when you are in their radius.");
  }
  return r;
}

struct PatchStats {
  size_t replaced = 0;
};

PatchStats PatchStrings(std::string& data, const Replacements& replacements) {
  PatchStats stats;
  size_t pos = 0;
  while (pos < data.size()) {
    const size_t end = data.find('\0', pos);
    if (end == std::string::npos) {
      break;
    }
    const std::string_view text(data.data() + pos, end - pos);
    if (!text.empty()) {
      const auto it = replacements.find(text);
      if (it != replacements.end() && it->second.size() <= text.size()) {
        std::memcpy(data.data() + pos, it->second.data(), it->second.size());
        if (it->second.size() < text.size()) {
          std::memset(data.data() + pos + it->second.size(), 0, text.size() - it->second.size());
        }
        ++stats.replaced;
      }
    }
    pos = end + 1;
  }
  return stats;
}

bool EqualAsciiIgnoreCase(std::string_view left, std::string_view right) {
  if (left.size() != right.size()) return false;
  const auto lower = [](unsigned char c) {
    return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c;
  };
  for (size_t i = 0; i < left.size(); ++i) {
    if (lower(static_cast<unsigned char>(left[i])) !=
        lower(static_cast<unsigned char>(right[i]))) {
      return false;
    }
  }
  return true;
}

class PatchedReader final : public fs::IFileReader {
 public:
  explicit PatchedReader(std::shared_ptr<const std::string> contents)
      : contents_(std::move(contents)) {}
  rex::u64 GetSize() const override { return contents_->size(); }
  rex::Result<size_t> Read(std::span<rex::u8> buffer, rex::u64 offset) override {
    if (offset >= contents_->size() || buffer.empty()) return size_t{0};
    const size_t count =
        std::min(buffer.size(), contents_->size() - static_cast<size_t>(offset));
    std::memcpy(buffer.data(), contents_->data() + static_cast<size_t>(offset), count);
    return count;
  }

 private:
  std::shared_ptr<const std::string> contents_;
};

class PatchedOverlayProvider final : public fs::IFileSystemProvider {
 public:
  explicit PatchedOverlayProvider(std::string contents)
      : contents_(std::make_shared<const std::string>(std::move(contents))) {}

  void SetContents(std::shared_ptr<const std::string> contents) {
    std::lock_guard lock(mutex_);
    contents_ = std::move(contents);
  }

  rex::Result<fs::FileStat> Stat(std::string_view path) override {
    if (path.empty()) {
      fs::FileStat stat;
      stat.attributes = fs::FileAttributes::kDirectory;
      return stat;
    }
    if (EqualAsciiIgnoreCase(path, kDistDir)) {
      return DirectoryStat(kDistDir);
    }
    if (EqualAsciiIgnoreCase(path, kXenonPath)) {
      return DirectoryStat(kXenonDir);
    }
    if (EqualAsciiIgnoreCase(path, kOverlayPath)) {
      const auto contents = Snapshot();
      fs::FileStat stat;
      stat.name = std::string(kOverlayName);
      stat.attributes = fs::FileAttributes::kReadOnly;
      stat.size = contents->size();
      stat.allocation_size = (stat.size + 511) / 512 * 512;
      return stat;
    }
    return std::unexpected(fs::BuildError(fs::FileSystemError::kNotFound, std::string(path)));
  }

  rex::Result<std::vector<fs::FileStat>> List(std::string_view path) override {
    if (path.empty()) {
      return std::vector<fs::FileStat>{DirectoryStat(kDistDir)};
    }
    if (EqualAsciiIgnoreCase(path, kDistDir)) {
      return std::vector<fs::FileStat>{DirectoryStat(kXenonDir)};
    }
    if (EqualAsciiIgnoreCase(path, kXenonPath)) {
      auto file = Stat(kOverlayPath);
      if (!file) return std::unexpected(file.error());
      return std::vector<fs::FileStat>{*file};
    }
    if (EqualAsciiIgnoreCase(path, kOverlayPath)) {
      return std::unexpected(
          fs::BuildError(fs::FileSystemError::kNotDirectory, std::string(path)));
    }
    return std::unexpected(fs::BuildError(fs::FileSystemError::kNotFound, std::string(path)));
  }

  rex::Result<std::unique_ptr<fs::IFileReader>> Open(std::string_view path) override {
    if (EqualAsciiIgnoreCase(path, kOverlayPath)) {
      return std::unique_ptr<fs::IFileReader>(std::make_unique<PatchedReader>(Snapshot()));
    }
    if (path.empty() || EqualAsciiIgnoreCase(path, kDistDir) ||
        EqualAsciiIgnoreCase(path, kXenonPath)) {
      return std::unexpected(
          fs::BuildError(fs::FileSystemError::kIsDirectory, std::string(path)));
    }
    return std::unexpected(fs::BuildError(fs::FileSystemError::kNotFound, std::string(path)));
  }

 private:
  static fs::FileStat DirectoryStat(std::string_view name) {
    fs::FileStat stat;
    stat.name = std::string(name);
    stat.attributes = fs::FileAttributes::kDirectory;
    return stat;
  }

  std::shared_ptr<const std::string> Snapshot() const {
    std::lock_guard lock(mutex_);
    return contents_;
  }

  mutable std::mutex mutex_;
  std::shared_ptr<const std::string> contents_;
};

std::mutex g_mutex;
std::string g_original;
std::shared_ptr<PatchedOverlayProvider> g_provider;

}  // namespace

bool Install(rex::filesystem::IFileSystem& files, const std::filesystem::path& game_root,
             std::string& error) {
  error.clear();
  const auto source_path = game_root / "dist" / "xenon" / std::string(kOverlayName);
  std::ifstream file(source_path, std::ios::binary);
  if (!file) {
    error = "cannot open '" + source_path.string() + "'";
    return false;
  }
  std::string contents;
  file.seekg(0, std::ios::end);
  const std::streamoff size = file.tellg();
  if (size < 0) {
    error = "cannot size '" + source_path.string() + "'";
    return false;
  }
  contents.resize(static_cast<size_t>(size));
  file.seekg(0, std::ios::beg);
  if (size > 0) {
    file.read(contents.data(), size);
    if (!file) {
      error = "cannot read '" + source_path.string() + "'";
      return false;
    }
  }

  std::string patched = contents;
  const PatchStats stats = PatchStrings(patched, BuildReplacements());
  if (stats.replaced == 0) {
    REXLOG_WARN("[bfbc2_pc_text] No prompt strings matched in {}", source_path.string());
    return true;
  }

  auto provider = std::make_shared<PatchedOverlayProvider>(std::move(patched));
  fs::MountSource source;
  source.provider = provider;
  auto mounted = files.AddVFSOverlay("game:", std::move(source));
  if (!mounted) {
    error = "cannot mount patched overlay: " + mounted.error().message;
    return false;
  }
  {
    std::lock_guard lock(g_mutex);
    g_original = std::move(contents);
    g_provider = std::move(provider);
  }
  REXLOG_INFO("[bfbc2_pc_text] Rewrote {} PC prompt strings in {}", stats.replaced,
              source_path.string());
  return true;
}

void OnBindingsChanged() {
  std::lock_guard lock(g_mutex);
  if (!g_provider) return;
  std::string patched = g_original;
  const PatchStats stats = PatchStrings(patched, BuildReplacements());
  if (stats.replaced == 0) return;
  g_provider->SetContents(std::make_shared<const std::string>(std::move(patched)));
  REXLOG_INFO("[bfbc2_pc_text] Rewrote {} PC prompt strings after keybind change",
              stats.replaced);
}

}  // namespace bfbc2::pc_text
