#include "bfbc2_frontend_settings.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <memory>
#include <span>
#include <system_error>
#include <utility>

#include <rex/filesystem/file_system.h>
#include <rex/filesystem/file_system_provider.h>
#include <rex/filesystem/file_system_error.h>

namespace bfbc2 {
namespace {

namespace fs = rex::filesystem;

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

class SettingsReader final : public fs::IFileReader {
 public:
  explicit SettingsReader(std::shared_ptr<const std::string> contents)
      : contents_(std::move(contents)) {}
  rex::u64 GetSize() const override { return contents_->size(); }
  rex::Result<size_t> Read(std::span<rex::u8> buffer, rex::u64 offset) override {
    if (offset >= contents_->size() || buffer.empty()) return size_t{0};
    const size_t count = std::min(buffer.size(), contents_->size() - static_cast<size_t>(offset));
    std::memcpy(buffer.data(), contents_->data() + static_cast<size_t>(offset), count);
    return count;
  }
 private:
  std::shared_ptr<const std::string> contents_;
};

class SettingsProvider final : public fs::IFileSystemProvider {
 public:
  explicit SettingsProvider(std::string contents)
      : contents_(std::make_shared<const std::string>(std::move(contents))) {}
  rex::Result<fs::FileStat> Stat(std::string_view path) override {
    fs::FileStat stat;
    if (path.empty()) {
      stat.attributes = fs::FileAttributes::kDirectory;
      return stat;
    }
    if (!EqualAsciiIgnoreCase(path, kSettingsFileName))
      return std::unexpected(fs::BuildError(fs::FileSystemError::kNotFound, std::string(path)));
    stat.name = kSettingsFileName;
    stat.path = kSettingsFileName;
    stat.attributes = fs::FileAttributes::kReadOnly;
    stat.size = contents_->size();
    stat.allocation_size = (stat.size + 511) / 512 * 512;
    return stat;
  }
  rex::Result<std::vector<fs::FileStat>> List(std::string_view path) override {
    if (!path.empty()) return std::unexpected(fs::BuildError(fs::FileSystemError::kNotDirectory, std::string(path)));
    auto stat = Stat(kSettingsFileName);
    if (!stat) return std::unexpected(stat.error());
    return std::vector<fs::FileStat>{*stat};
  }
  rex::Result<std::unique_ptr<fs::IFileReader>> Open(std::string_view path) override {
    if (!EqualAsciiIgnoreCase(path, kSettingsFileName))
      return std::unexpected(fs::BuildError(path.empty() ? fs::FileSystemError::kIsDirectory : fs::FileSystemError::kNotFound, std::string(path)));
    return std::unique_ptr<fs::IFileReader>(std::make_unique<SettingsReader>(contents_));
  }
 private:
  std::shared_ptr<const std::string> contents_;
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

bool MountSettingsOverlay(fs::IFileSystem& file_system,
                          std::string settings, std::string& error) {
  fs::MountSource source;
  source.provider = std::make_shared<SettingsProvider>(std::move(settings));
  auto mounted = file_system.AddVFSOverlay("game:", std::move(source));
  if (!mounted) {
    error = mounted.error().GetDescription();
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
  return BuildDirectCampaignSettings(source, campaign_level, {}, settings, error);
}

bool BuildDirectCampaignSettings(std::string_view source,
                                 std::string_view campaign_level,
                                 const std::vector<std::string>& extra,
                                 std::string& settings, std::string& error) {
  if (!IsDirectCampaignLevel(campaign_level)) {
    error = "Direct campaign level must be SP_01, SP_02, SP_03, or SP_04";
    return false;
  }
  const std::string client_level =
      "Client.Level Levels/" + std::string(campaign_level);
  const std::string server_level =
      "Server.Level Levels/" + std::string(campaign_level);
  std::vector<std::string_view> directives = {
      "Client.LoadMenu false", client_level, server_level};
  for (const std::string& line : extra) {
    if (line.find_first_of("\r\n") != std::string::npos) {
      error = "A settings line contains a line break";
      return false;
    }
    directives.push_back(line);
  }
  return BuildSettingsOverlay(source, directives, settings, error);
}

bool MountNormalFrontendSettings(rex::filesystem::IFileSystem& file_system,
                                 const std::filesystem::path& game_data_root,
                                 std::string& error) {
  return MountNormalFrontendSettings(file_system, game_data_root, {}, error);
}

bool MountNormalFrontendSettings(rex::filesystem::IFileSystem& file_system,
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
    rex::filesystem::IFileSystem& file_system,
    const std::filesystem::path& game_data_root,
    std::string_view campaign_level, std::string& error) {
  return MountDirectCampaignSettings(file_system, game_data_root, campaign_level, {}, error);
}

bool MountDirectCampaignSettings(
    rex::filesystem::IFileSystem& file_system,
    const std::filesystem::path& game_data_root,
    std::string_view campaign_level, const std::vector<std::string>& extra,
    std::string& error) {
  error.clear();
  std::string source;
  std::string settings;
  if (!ReadSourceSettings(game_data_root, source, error) ||
      !BuildDirectCampaignSettings(source, campaign_level, extra, settings, error)) {
    return false;
  }
  return MountSettingsOverlay(file_system, std::move(settings), error);
}

}  // namespace bfbc2
