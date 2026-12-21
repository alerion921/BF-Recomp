#include "bfbc2_frontend_settings.h"

#include <rex/filesystem/devices/host_path_device.h>
#include <rex/filesystem/file.h>
#include <rex/filesystem/vfs.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace {

using rex::X_STATUS;

bool Check(bool condition, const char* expression, int line) {
  if (!condition) {
    std::fprintf(stderr, "line %d: %s\n", line, expression);
  }
  return condition;
}

#define CHECK(expression)                             \
  do {                                                \
    if (!Check((expression), #expression, __LINE__)) \
      return 1;                                       \
  } while (false)

class TemporaryDirectory {
 public:
  TemporaryDirectory() {
    const auto suffix =
        std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("bfbc2-frontend-settings-test-" + std::to_string(suffix));
    std::filesystem::create_directories(path_);
  }

  ~TemporaryDirectory() {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

std::string ReadFile(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(file),
                     std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
  const std::string source =
      "\xEF\xBB\xBF"
      "  cLiEnT.LoAdMeNu\tfalse\r\n"
      "# Client.LoadMenu false\r\n"
      "Client.Level Levels/SP_02\n"
      "CLIENT.LOADMENU true\n"
      "Server.Level Levels/SP_02\r"
      "Client.LoadMenuExtra false\n"
      "Test.Other caf\xE9";
  const std::string expected =
      "\xEF\xBB\xBF"
      "# Client.LoadMenu false\r\n"
      "Client.LoadMenuExtra false\n"
      "Test.Other caf\xE9\r\n"
      "Client.LoadMenu true\r\n";
  const std::string direct_expected =
      "\xEF\xBB\xBF"
      "# Client.LoadMenu false\r\n"
      "Client.LoadMenuExtra false\n"
      "Test.Other caf\xE9\r\n"
      "Client.LoadMenu false\r\n"
      "Client.Level Levels/SP_04\r\n"
      "Server.Level Levels/SP_04\r\n";

  std::string settings;
  std::string error;
  CHECK(bfbc2::BuildNormalFrontendSettings(source, settings, error));
  CHECK(settings == expected);
  CHECK(error.empty());
  CHECK(bfbc2::BuildNormalFrontendSettings("", settings, error));
  CHECK(settings == "Client.LoadMenu true\r\n");
  CHECK(bfbc2::BuildNormalFrontendSettings("\xEF\xBB\xBF", settings, error));
  CHECK(settings == "\xEF\xBB\xBF" "Client.LoadMenu true\r\n");
  CHECK(bfbc2::BuildNormalFrontendSettings("Client.LoadMenu", settings, error));
  CHECK(settings == "Client.LoadMenu true\r\n");
  CHECK(bfbc2::BuildDirectCampaignSettings(source, "SP_04", settings, error));
  CHECK(settings == direct_expected);
  CHECK(bfbc2::BuildDirectCampaignSettings("", "SP_01", settings, error));
  CHECK(settings ==
        "Client.LoadMenu false\r\nClient.Level Levels/SP_01\r\n"
        "Server.Level Levels/SP_01\r\n");
  CHECK(!bfbc2::BuildDirectCampaignSettings(source, "SP_05", settings, error));
  CHECK(!error.empty());
  CHECK(bfbc2::BuildDirectCampaignSettings(
      "", "SP_01", {"Render.ShadowsEnable false"}, settings, error));
  CHECK(settings ==
        "Client.LoadMenu false\r\nClient.Level Levels/SP_01\r\n"
        "Server.Level Levels/SP_01\r\nRender.ShadowsEnable false\r\n");
  CHECK(!bfbc2::BuildDirectCampaignSettings(
      "", "SP_01", {"Render.ShadowsEnable false\n"}, settings, error));
  CHECK(!error.empty());
  CHECK(!bfbc2::BuildDirectCampaignSettings(std::string("a\0b", 3), "SP_02",
                                            settings, error));
  CHECK(!bfbc2::BuildNormalFrontendSettings(std::string("a\0b", 3), settings,
                                            error));
  CHECK(!error.empty());

  TemporaryDirectory temporary;
  const auto game_root = temporary.path() / "game data";
  std::filesystem::create_directories(game_root);
  const auto settings_path = game_root / "XenonGameSettings.cfg";
  {
    std::ofstream file(settings_path, std::ios::binary);
    file.write(source.data(), static_cast<std::streamsize>(source.size()));
    CHECK(file.good());
  }
  {
    std::ofstream file(game_root / "other.cfg", std::ios::binary);
    file << "unchanged";
    CHECK(file.good());
  }

  rex::filesystem::VirtualFileSystem file_system;
  auto host_device = std::make_unique<rex::filesystem::HostPathDevice>(
      "\\Device\\Harddisk0\\Partition1", game_root, true);
  CHECK(host_device->Initialize());
  CHECK(file_system.RegisterDevice(std::move(host_device)));
  CHECK(file_system.RegisterSymbolicLink("game:", "\\Device\\Harddisk0\\Partition1"));
  CHECK(file_system.RegisterSymbolicLink("d:", "\\Device\\Harddisk0\\Partition1"));
  auto* original_entry = file_system.ResolvePath("game:\\XenonGameSettings.cfg");
  CHECK(original_entry != nullptr);
  CHECK(original_entry->device()->mount_path() == "\\Device\\Harddisk0\\Partition1");
  CHECK(bfbc2::MountNormalFrontendSettings(file_system, game_root, error));

  auto* entry = file_system.ResolvePath("game:\\XenonGameSettings.cfg");
  CHECK(entry != nullptr);
  CHECK(entry->size() == expected.size());
  CHECK(entry == file_system.ResolvePath("D:\\xenongamesettings.cfg"));
  CHECK(entry == file_system.ResolvePath(
                     "\\Device\\Harddisk0\\Partition1\\XenonGameSettings.cfg"));
  auto* other_entry = file_system.ResolvePath("game:\\other.cfg");
  CHECK(other_entry != nullptr);
  CHECK(other_entry->device()->mount_path() == "\\Device\\Harddisk0\\Partition1");
  CHECK(ReadFile(settings_path) == source);

  rex::filesystem::File* file = nullptr;
  rex::filesystem::FileAction action{};
  CHECK(file_system.OpenFile(nullptr, "game:\\XenonGameSettings.cfg",
                             rex::filesystem::FileDisposition::kOpen,
                             rex::filesystem::FileAccess::kGenericRead, false,
                             true, &file, &action) == X_STATUS_SUCCESS);
  CHECK(file != nullptr);
  CHECK(action == rex::filesystem::FileAction::kOpened);
  std::vector<uint8_t> buffer(expected.size() + 8);
  size_t bytes_read = 0;
  CHECK(file->ReadSync(buffer, 0, &bytes_read) == X_STATUS_SUCCESS);
  CHECK(bytes_read == expected.size());
  CHECK(std::string(buffer.begin(), buffer.begin() + bytes_read) == expected);
  CHECK(file->ReadSync(buffer, 7, &bytes_read) == X_STATUS_SUCCESS);
  CHECK(std::string(buffer.begin(), buffer.begin() + bytes_read) ==
        expected.substr(7));
  CHECK(file->ReadSync(buffer, expected.size(), &bytes_read) ==
        X_STATUS_END_OF_FILE);
  CHECK(bytes_read == 0);
  size_t bytes_written = 99;
  CHECK(file->WriteSync(std::span<const uint8_t>(buffer), 0, &bytes_written) ==
        X_STATUS_ACCESS_DENIED);
  CHECK(bytes_written == 0);
  file->Destroy();

  CHECK(!bfbc2::MountNormalFrontendSettings(file_system, game_root, error));
  CHECK(!error.empty());
  CHECK(file_system.ResolvePath("game:\\XenonGameSettings.cfg") == entry);

  rex::filesystem::VirtualFileSystem direct_file_system;
  auto direct_host_device =
      std::make_unique<rex::filesystem::HostPathDevice>(
          "\\Device\\Harddisk0\\Partition1", game_root, true);
  CHECK(direct_host_device->Initialize());
  CHECK(direct_file_system.RegisterDevice(std::move(direct_host_device)));
  CHECK(direct_file_system.RegisterSymbolicLink(
      "game:", "\\Device\\Harddisk0\\Partition1"));
  CHECK(bfbc2::MountDirectCampaignSettings(direct_file_system, game_root,
                                           "SP_04", error));
  auto* direct_entry =
      direct_file_system.ResolvePath("game:\\XenonGameSettings.cfg");
  CHECK(direct_entry != nullptr);
  CHECK(direct_entry->size() == direct_expected.size());
  CHECK(ReadFile(settings_path) == source);

  const auto empty_root = temporary.path() / "empty";
  std::filesystem::create_directories(empty_root);
  rex::filesystem::VirtualFileSystem empty_file_system;
  CHECK(empty_file_system.RegisterSymbolicLink("game:", "\\Device\\Harddisk0\\Partition1"));
  CHECK(bfbc2::MountNormalFrontendSettings(empty_file_system, empty_root, error));
  auto* empty_entry =
      empty_file_system.ResolvePath("game:\\XenonGameSettings.cfg");
  CHECK(empty_entry != nullptr);
  CHECK(empty_entry->size() == std::string_view("Client.LoadMenu true\r\n").size());
  CHECK(!std::filesystem::exists(empty_root / "XenonGameSettings.cfg"));

  const auto nul_root = temporary.path() / "null-bytes";
  std::filesystem::create_directories(nul_root);
  {
    std::ofstream nul_file(nul_root / "XenonGameSettings.cfg", std::ios::binary);
    nul_file.write("a\0b", 3);
    CHECK(nul_file.good());
  }
  rex::filesystem::VirtualFileSystem nul_file_system;
  CHECK(!bfbc2::MountNormalFrontendSettings(nul_file_system, nul_root, error));
  CHECK(error.find("null bytes") != std::string::npos);
  CHECK(ReadFile(nul_root / "XenonGameSettings.cfg") == std::string("a\0b", 3));

  const auto invalid_root = temporary.path() / "invalid";
  std::filesystem::create_directories(invalid_root / "XenonGameSettings.cfg");
  rex::filesystem::VirtualFileSystem invalid_file_system;
  CHECK(!bfbc2::MountNormalFrontendSettings(invalid_file_system, invalid_root,
                                            error));
  CHECK(!error.empty());
  return 0;
}
