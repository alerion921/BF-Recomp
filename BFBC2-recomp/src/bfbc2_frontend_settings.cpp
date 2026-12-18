#include "bfbc2_frontend_settings.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <system_error>
#include <utility>

#include <rex/filesystem/device.h>
#include <rex/filesystem/entry.h>
#include <rex/filesystem/file.h>
#include <rex/filesystem/vfs.h>

namespace bfbc2 {
namespace {

using rex::X_STATUS;

constexpr std::string_view kSettingsFileName = "XenonGameSettings.cfg";
constexpr std::string_view kSettingsDevice = "\\Device\\Bfbc2NormalFrontendSettings";
constexpr std::string_view kGameSettingsPath =
    "\\Device\\Harddisk0\\Partition1\\XenonGameSettings.cfg";
constexpr std::string_view kMountedSettingsPath =
    "\\Device\\Bfbc2NormalFrontendSettings\\XenonGameSettings.cfg";
constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

bool EqualAsciiIgnoreCase(std::string_view left, std::string_view right) {
  if (left.size() != right.size()) {
    return false;
  }
  const auto lower = [](unsigned char ch) {
    return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch;
  };
  for (size_t i = 0; i < left.size(); ++i) {
    if (lower(static_cast<unsigned char>(left[i])) !=
        lower(static_cast<unsigned char>(right[i]))) {
      return false;
    }
  }
  return true;
}

bool IsFrontendOverride(std::string_view line) {
  const size_t first = line.find_first_not_of(" \t");
  if (first == std::string_view::npos) {
    return false;
  }
  line.remove_prefix(first);
  const size_t end = line.find_first_of(" \t");
  const std::string_view key = line.substr(0, end);
  constexpr std::array<std::string_view, 3> kOverriddenKeys = {
      "Client.LoadMenu", "Client.Level", "Server.Level"};
  return std::any_of(kOverriddenKeys.begin(), kOverriddenKeys.end(),
                     [key](std::string_view candidate) {
                       return EqualAsciiIgnoreCase(key, candidate);
                     });
}

bool IsDirectCampaignLevel(std::string_view campaign_level) {
  constexpr std::array<std::string_view, 4> kCampaignLevels = {
      "SP_01", "SP_02", "SP_03", "SP_04"};
  return std::find(kCampaignLevels.begin(), kCampaignLevels.end(),
                   campaign_level) != kCampaignLevels.end();
}

bool ReadSourceSettings(const std::filesystem::path& game_data_root,
                        std::string& source, std::string& error) {
  std::error_code filesystem_error;
  if (!std::filesystem::is_directory(game_data_root, filesystem_error)) {
    error = "Cannot read game settings from '" + game_data_root.string() +
            "': " + (filesystem_error ? filesystem_error.message()
                                      : "not a directory");
    return false;
  }

  const auto path = game_data_root / kSettingsFileName;
  const bool exists = std::filesystem::exists(path, filesystem_error);
  if (filesystem_error) {
    error = "Cannot inspect '" + path.string() + "': " +
            filesystem_error.message();
    return false;
  }
  if (!exists) {
    source.clear();
    return true;
  }
  if (!std::filesystem::is_regular_file(path, filesystem_error)) {
    error = "Cannot read '" + path.string() + "': " +
            (filesystem_error ? filesystem_error.message()
                              : "not a regular file");
    return false;
  }

  std::ifstream file(path, std::ios::binary);
  if (!file) {
    error = "Cannot open '" + path.string() + "' for reading";
    return false;
  }
  source.clear();
  std::array<char, 4096> buffer{};
  while (file) {
    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    source.append(buffer.data(), static_cast<size_t>(file.gcount()));
  }
  if (file.bad() || !file.eof()) {
    error = "Cannot finish reading '" + path.string() + "'";
    return false;
  }
  return true;
}

class SettingsFile final : public rex::filesystem::File {
 public:
  SettingsFile(uint32_t access, rex::filesystem::Entry* entry,
               std::string_view contents)
      : File(access, entry), contents_(contents) {}

  void Destroy() override { delete this; }

  X_STATUS ReadSync(std::span<uint8_t> buffer, size_t offset,
                    size_t* bytes_read) override {
    if (bytes_read) {
      *bytes_read = 0;
    }
    if (!(file_access_ & (rex::filesystem::FileAccess::kGenericRead |
                          rex::filesystem::FileAccess::kFileReadData))) {
      return X_STATUS_ACCESS_DENIED;
    }
    if (buffer.empty()) {
      return X_STATUS_SUCCESS;
    }
    if (offset >= contents_.size()) {
      return X_STATUS_END_OF_FILE;
    }
    const size_t count = std::min(buffer.size(), contents_.size() - offset);
    std::memcpy(buffer.data(), contents_.data() + offset, count);
    if (bytes_read) {
      *bytes_read = count;
    }
    return X_STATUS_SUCCESS;
  }

  X_STATUS WriteSync(std::span<const uint8_t>, size_t,
                     size_t* bytes_written) override {
    if (bytes_written) {
      *bytes_written = 0;
    }
    return X_STATUS_ACCESS_DENIED;
  }

 private:
  std::string_view contents_;
};

class SettingsEntry final : public rex::filesystem::Entry {
 public:
  SettingsEntry(rex::filesystem::Device* device, std::string contents)
      : Entry(device, nullptr, "") {
    attributes_ = rex::filesystem::kFileAttributeDirectory;
    children_.push_back(
        std::make_unique<SettingsEntry>(device, this, std::move(contents)));
  }

  SettingsEntry(rex::filesystem::Device* device, rex::filesystem::Entry* parent,
                std::string contents)
      : Entry(device, parent, kSettingsFileName),
        contents_(std::move(contents)) {
    attributes_ = rex::filesystem::kFileAttributeNormal |
                  rex::filesystem::kFileAttributeReadOnly;
    size_ = contents_.size();
    allocation_size_ = size_;
  }

  X_STATUS Open(uint32_t desired_access,
                rex::filesystem::File** out_file) override {
    if (desired_access & (rex::filesystem::FileAccess::kGenericWrite |
                          rex::filesystem::FileAccess::kGenericAll |
                          rex::filesystem::FileAccess::kFileWriteData |
                          rex::filesystem::FileAccess::kFileAppendData)) {
      return X_STATUS_ACCESS_DENIED;
    }
    *out_file = new SettingsFile(desired_access, this, contents_);
    return X_STATUS_SUCCESS;
  }

 private:
  std::string contents_;
};

class SettingsDevice final : public rex::filesystem::Device {
 public:
  explicit SettingsDevice(std::string contents)
      : Device(kSettingsDevice), contents_(std::move(contents)) {}

  bool Initialize() override {
    root_ = std::make_unique<SettingsEntry>(this, std::move(contents_));
    return true;
  }
  void Dump(rex::string::StringBuffer* buffer) override {
    root_->Dump(buffer, 0);
  }
  rex::filesystem::Entry* ResolvePath(std::string_view path) override {
    return root_->ResolvePath(path);
  }
  const std::string& name() const override { return name_; }
  uint32_t attributes() const override { return 0; }
  uint32_t component_name_max_length() const override { return 255; }
  uint32_t total_allocation_units() const override { return 128 * 1024; }
  uint32_t available_allocation_units() const override { return 128 * 1024; }
  uint32_t sectors_per_allocation_unit() const override { return 1; }
  uint32_t bytes_per_sector() const override { return 0x200; }

 private:
  std::string name_ = "Bfbc2NormalFrontendSettings";
  std::string contents_;
  std::unique_ptr<SettingsEntry> root_;
};

bool BuildSettingsOverlay(std::string_view source,
                          std::span<const std::string_view> directives,
                          std::string& settings, std::string& error) {
  error.clear();
  if (source.find('\0') != std::string_view::npos) {
    error = "XenonGameSettings.cfg contains null bytes";
    return false;
  }

  std::string result;
  if (source.starts_with(kUtf8Bom)) {
    result.append(kUtf8Bom);
    source.remove_prefix(kUtf8Bom.size());
  }
  while (!source.empty()) {
    const size_t line_end = source.find_first_of("\r\n");
    size_t chunk_end = line_end == std::string_view::npos ? source.size()
                                                          : line_end + 1;
    if (line_end != std::string_view::npos && source[line_end] == '\r' &&
        chunk_end < source.size() && source[chunk_end] == '\n') {
      ++chunk_end;
    }
    if (!IsFrontendOverride(source.substr(0, line_end))) {
      result.append(source.substr(0, chunk_end));
    }
    source.remove_prefix(chunk_end);
  }
  if (!result.empty() && result != kUtf8Bom && result.back() != '\r' &&
      result.back() != '\n') {
    result.append("\r\n");
  }
  for (std::string_view directive : directives) {
    result.append(directive);
    result.append("\r\n");
  }
  settings = std::move(result);
  return true;
}

bool MountSettingsOverlay(rex::filesystem::VirtualFileSystem& file_system,
                          std::string settings, std::string& error) {
  std::string existing_target;
  if (file_system.FindSymbolicLink(kGameSettingsPath, existing_target)) {
    error = "A game-settings VFS alias is already registered";
    return false;
  }

  auto device = std::make_unique<SettingsDevice>(std::move(settings));
  auto* device_pointer = device.get();
  if (!device->Initialize() || !file_system.RegisterDevice(std::move(device))) {
    error = "Cannot register the in-memory settings device";
    return false;
  }
  if (!file_system.RegisterSymbolicLink(kGameSettingsPath, kMountedSettingsPath)) {
    file_system.UnregisterDevice(kSettingsDevice);
    error = "Cannot register the in-memory settings alias";
    return false;
  }
  const auto* entry = file_system.ResolvePath("game:\\XenonGameSettings.cfg");
  if (!entry || entry->device() != device_pointer) {
    file_system.UnregisterSymbolicLink(kGameSettingsPath);
    file_system.UnregisterDevice(kSettingsDevice);
    error = "The in-memory settings alias did not resolve to its device";
    return false;
  }
  return true;
}

}  // namespace

bool BuildNormalFrontendSettings(std::string_view source, std::string& settings,
                                 std::string& error) {
  return BuildNormalFrontendSettings(source, {}, settings, error);
}

bool BuildNormalFrontendSettings(std::string_view source,
                                 const std::vector<std::string>& extra,
                                 std::string& settings, std::string& error) {
  std::vector<std::string_view> directives = {"Client.LoadMenu true"};
  for (const std::string& line : extra) {
    if (line.find_first_of("\r\n") != std::string::npos) {
      error = "A settings line contains a line break";
      return false;
    }
    directives.push_back(line);
  }
  return BuildSettingsOverlay(source, directives, settings, error);
}

bool BuildDirectCampaignSettings(std::string_view source,
                                 std::string_view campaign_level,
                                 std::string& settings, std::string& error) {
  if (!IsDirectCampaignLevel(campaign_level)) {
    error = "Direct campaign level must be SP_01, SP_02, SP_03, or SP_04";
    return false;
  }
  const std::string client_level =
      "Client.Level Levels/" + std::string(campaign_level);
  const std::string server_level =
      "Server.Level Levels/" + std::string(campaign_level);
  const std::array<std::string_view, 3> directives = {
      "Client.LoadMenu false", client_level, server_level};
  return BuildSettingsOverlay(source, directives, settings, error);
}

bool MountNormalFrontendSettings(rex::filesystem::VirtualFileSystem& file_system,
                                 const std::filesystem::path& game_data_root,
                                 std::string& error) {
  return MountNormalFrontendSettings(file_system, game_data_root, {}, error);
}

bool MountNormalFrontendSettings(rex::filesystem::VirtualFileSystem& file_system,
                                 const std::filesystem::path& game_data_root,
                                 const std::vector<std::string>& extra,
                                 std::string& error) {
  error.clear();
  std::string source;
  std::string settings;
  if (!ReadSourceSettings(game_data_root, source, error) ||
      !BuildNormalFrontendSettings(source, extra, settings, error)) {
    return false;
  }
  return MountSettingsOverlay(file_system, std::move(settings), error);
}

bool MountDirectCampaignSettings(
    rex::filesystem::VirtualFileSystem& file_system,
    const std::filesystem::path& game_data_root,
    std::string_view campaign_level, std::string& error) {
  error.clear();
  std::string source;
  std::string settings;
  if (!ReadSourceSettings(game_data_root, source, error) ||
      !BuildDirectCampaignSettings(source, campaign_level, settings, error)) {
    return false;
  }
  return MountSettingsOverlay(file_system, std::move(settings), error);
}

}  // namespace bfbc2
