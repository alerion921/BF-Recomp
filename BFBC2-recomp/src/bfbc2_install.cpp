// The game's files without the launcher (bfbc2_install.h). The rules are the launcher's (Launcher\lib\dlc.js, xiso.js,
// games.js): the layout of the unpacked packs, their links and headers in the user data, the licence package. The
// Xbox 360 package reader follows the public format description (Free60) as BF1943 Reborn's game_install.cpp does:
// the file table, each file's chain of blocks through the hash tables, every block checked against its SHA1.
#include "bfbc2_install.h"
#include "bfbc2_map_packs.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <bcrypt.h>
#include <shobjidl.h>
#include <winioctl.h>
#endif

#include <rex/app/app.h>
#include <rex/logging.h>

#ifndef BFBC2_DIGEST_DEFAULT
#define BFBC2_DIGEST_DEFAULT ""
#define BFBC2_DIGEST_GAME ""
#define BFBC2_DIGEST_SPLASH ""
#endif
#ifndef BFBC2_DIGEST_DLC
#define BFBC2_DIGEST_DLC ""
#endif
#ifndef BFBC2_DIGEST_PLUGIN
#define BFBC2_DIGEST_PLUGIN ""
#endif

namespace bfbc2::install {
namespace {
namespace fs = std::filesystem;

constexpr uint32_t kTitleId = 0x454108A8;
constexpr uint32_t kMarketplace = 0x00000002, kTitleUpdateType = 0x000B0000;
constexpr uint32_t kUpdateProgramEntry = 0x83201AC8;
constexpr const char* kUpdateProgram = "game_03.xex";
constexpr const char* kPluginFile = "psrestored-bfbc2.xex";
constexpr const char* kLicencePackage = "454108A8FFFFFFFF";

struct Stopped : std::runtime_error {
  Stopped() : std::runtime_error("Stopped.") {}
};
[[noreturn]] void Fail(const std::string& text) { throw std::runtime_error(text); }

uint32_t Be32(const uint8_t* b) { return uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]; }
uint32_t Le32(const uint8_t* b) { return uint32_t(b[3]) << 24 | uint32_t(b[2]) << 16 | uint32_t(b[1]) << 8 | b[0]; }
uint32_t Be24(const uint8_t* b) { return uint32_t(b[0]) << 16 | uint32_t(b[1]) << 8 | b[2]; }
uint32_t Le24(const uint8_t* b) { return uint32_t(b[2]) << 16 | uint32_t(b[1]) << 8 | b[0]; }
uint16_t Le16(const uint8_t* b) { return uint16_t(b[0] | b[1] << 8); }

std::string Lower(std::string text) {
  for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
  return text;
}
std::string Utf8(const fs::path& path) {
  const auto text = path.u8string();
  return {reinterpret_cast<const char*>(text.data()), text.size()};
}
std::string Size(uint64_t bytes) {
  char text[32];
  if (bytes >= 1ull << 30) std::snprintf(text, sizeof(text), "%.1f GB", double(bytes) / double(1ull << 30));
  else std::snprintf(text, sizeof(text), "%llu MB", static_cast<unsigned long long>(std::max<uint64_t>(1, bytes >> 20)));
  return text;
}

// ---- The state

Layout g_layout;
std::mutex g_mutex;
Progress g_progress;
std::atomic<bool> g_cancel{false};
std::atomic<bool> g_busy{false};
std::vector<Part> g_parts;
bool g_parts_read = false;

void Say(const std::string& text, double part = -1) {
  if (g_cancel.load()) throw Stopped();
  std::lock_guard lock(g_mutex);
  g_progress.text = text;
  g_progress.part = part;
}

// ---- Files

// A file read in place, whatever its size.
class Mapped {
 public:
  Mapped() = default;
  Mapped(const Mapped&) = delete;
  Mapped& operator=(const Mapped&) = delete;
  ~Mapped() { Close(); }
#ifdef _WIN32
  bool Open(const fs::path& path) {
    Close();
    file_ = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    LARGE_INTEGER size{};
    if (file_ == INVALID_HANDLE_VALUE || !GetFileSizeEx(file_, &size) || size.QuadPart <= 0) return Close(), false;
    map_ = CreateFileMappingW(file_, nullptr, PAGE_READONLY, 0, 0, nullptr);
    data_ = map_ ? static_cast<const uint8_t*>(MapViewOfFile(map_, FILE_MAP_READ, 0, 0, 0)) : nullptr;
    if (!data_) return Close(), false;
    size_ = uint64_t(size.QuadPart);
    return true;
  }
  void Close() {
    if (data_) UnmapViewOfFile(data_);
    if (map_) CloseHandle(map_);
    if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
    data_ = nullptr, map_ = nullptr, file_ = INVALID_HANDLE_VALUE, size_ = 0;
  }
#else
  bool Open(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    held_.assign(std::istreambuf_iterator<char>(in), {});
    data_ = held_.data(), size_ = held_.size();
    return size_ != 0;
  }
  void Close() { held_.clear(), data_ = nullptr, size_ = 0; }
#endif
  uint64_t size() const { return size_; }
  // Null when it is not all there.
  const uint8_t* At(uint64_t offset, uint64_t length) const {
    return data_ && offset <= size_ && length <= size_ - offset ? data_ + offset : nullptr;
  }

 private:
#ifdef _WIN32
  HANDLE file_ = INVALID_HANDLE_VALUE, map_ = nullptr;
#else
  std::vector<uint8_t> held_;
#endif
  const uint8_t* data_ = nullptr;
  uint64_t size_ = 0;
};

std::vector<uint8_t> ReadStart(const fs::path& path, size_t length) {
  std::vector<uint8_t> out(length);
  std::ifstream in(path, std::ios::binary);
  if (!in) return {};
  in.read(reinterpret_cast<char*>(out.data()), std::streamsize(length));
  out.resize(size_t(std::max<std::streamsize>(0, in.gcount())));
  return out;
}
std::string ReadText(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}
void WriteFile(const fs::path& path, const void* data, size_t size) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(static_cast<const char*>(data), std::streamsize(size));
  if (!out) Fail("Cannot write " + Utf8(path) + ". Is the disk full, or the folder read only?");
}

// The name as it is in the folder, whatever its case (the disc's Default.xex).
fs::path FindFile(const fs::path& folder, std::string_view name) {
  std::error_code ec;
  const std::string wanted = Lower(std::string(name));
  for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    if (Lower(Utf8(it->path().filename())) == wanted) return it->path();
  }
  return {};
}

uint64_t FolderSize(const fs::path& folder) {
  uint64_t bytes = 0;
  std::error_code ec, one;
  for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_regular_file(one)) bytes += it->file_size(one);
  }
  return bytes;
}

void NeedSpace(const fs::path& folder, uint64_t bytes, const std::string& what) {
  std::error_code ec;
  fs::path at = folder;
  while (!at.empty() && !fs::exists(at, ec) && at.has_relative_path()) at = at.parent_path();
  const auto space = fs::space(at, ec);
  if (!ec && space.available < bytes + (256ull << 20)) {
    Fail(what + " needs about " + Size(bytes) + ", and the drive has " + Size(space.available) + " free.");
  }
}

// A folder of ours, a link as the link only: never what it leads to.
bool IsLink(const fs::path& path) {
#ifdef _WIN32
  const DWORD attributes = GetFileAttributesW(path.c_str());
  return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
  std::error_code ec;
  return fs::is_symlink(path, ec);
#endif
}
void Remove(const fs::path& path) {
  std::error_code ec;
#ifdef _WIN32
  if (IsLink(path)) {
    if (!RemoveDirectoryW(path.c_str())) DeleteFileW(path.c_str());
    return;
  }
  // remove_all does not follow links inside either.
#endif
  fs::remove_all(path, ec);
}

// A folder that leads to another (a junction: no rights needed).
void Link(const fs::path& link, const fs::path& target) {
  std::error_code ec;
  fs::create_directories(link.parent_path(), ec);
  Remove(link);
#ifdef _WIN32
  const std::wstring to = fs::absolute(target, ec).lexically_normal().make_preferred().wstring();
  const std::wstring name = L"\\??\\" + to;
  if (!CreateDirectoryW(link.c_str(), nullptr)) Fail("Cannot make " + Utf8(link) + ".");
  const HANDLE handle = CreateFileW(link.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
  struct Header {
    DWORD tag;
    WORD length, reserved, name_offset, name_length, print_offset, print_length;
  };
  const WORD name_bytes = WORD(name.size() * 2), print_bytes = WORD(to.size() * 2);
  std::vector<uint8_t> buffer(sizeof(Header) + name_bytes + 2 + print_bytes + 2);
  auto* header = reinterpret_cast<Header*>(buffer.data());
  header->tag = IO_REPARSE_TAG_MOUNT_POINT;
  header->length = WORD(buffer.size() - 8);
  header->name_length = name_bytes;
  header->print_offset = WORD(name_bytes + 2);
  header->print_length = print_bytes;
  std::memcpy(buffer.data() + sizeof(Header), name.data(), name_bytes);
  std::memcpy(buffer.data() + sizeof(Header) + name_bytes + 2, to.data(), print_bytes);
  DWORD returned = 0;
  const bool made = handle != INVALID_HANDLE_VALUE &&
                    DeviceIoControl(handle, FSCTL_SET_REPARSE_POINT, buffer.data(), DWORD(buffer.size()), nullptr, 0, &returned, nullptr);
  if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle);
  if (!made) {
    RemoveDirectoryW(link.c_str());
    Fail("Cannot link " + Utf8(link) + ". The game's folder has to be on an NTFS drive.");
  }
#else
  fs::create_directory_symlink(target, link, ec);
  if (ec) Fail("Cannot link " + Utf8(link) + ".");
#endif
}

bool Sha1(const uint8_t* data, size_t size, uint8_t out[20]) {
#ifdef _WIN32
  return BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE, nullptr, 0, const_cast<uint8_t*>(data), ULONG(size), out, 20));
#else
  (void)data, (void)size, (void)out;
  return false;
#endif
}

// ---- Xbox 360 programs

// The digest of a program's sections, which the recompiled code was made from too (as the SDK compares it).
std::string Digest(std::span<const uint8_t> xex) {
  if (xex.size() < 0x20 || std::memcmp(xex.data(), "XEX2", 4)) return {};
  const uint64_t at = uint64_t(Be32(&xex[0x10])) + 0x114;
  if (at + 20 > xex.size()) return {};
  std::string text;
  for (size_t i = 0; i < 20; ++i) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02X", xex[at + i]);
    text += hex;
  }
  return text;
}
std::string Digest(const fs::path& path) { return path.empty() ? std::string() : Digest(ReadStart(path, 0x8000)); }

uint32_t EntryPoint(const fs::path& path) {
  const auto xex = ReadStart(path, 0x1000);
  if (xex.size() < 0x20 || std::memcmp(xex.data(), "XEX2", 4)) return 0;
  const uint32_t count = Be32(&xex[0x14]);
  for (uint32_t i = 0; i < count && 0x20 + uint64_t(i) * 8 <= xex.size(); ++i) {
    if (Be32(&xex[0x18 + i * 8]) == 0x00010100) return Be32(&xex[0x1C + i * 8]);
  }
  return 0;
}

struct Program {
  const char* name;
  std::string_view digest;
};
constexpr std::array<Program, 3> kPrograms = {
    {{"default.xex", BFBC2_DIGEST_DEFAULT}, {"game.xex", BFBC2_DIGEST_GAME}, {"splash.xex", BFBC2_DIGEST_SPLASH}}};

// Empty when the folder's programs are right, else why not.
std::string CheckPrograms(const std::function<std::string(std::string_view)>& digest) {
  for (const Program& program : kPrograms) {
    const std::string found = digest(program.name);
    if (found.empty()) return std::string(program.name) + " is missing or not an Xbox 360 program.";
    if (!program.digest.empty() && found != program.digest) {
      return "This is another edition of the game (" + std::string(program.name) + "). It has to be the European Limited Edition disc. "
             "The USA and Korea discs do not work.";
    }
  }
  return {};
}

// ---- Disc images (XDVDFS)

class Disc {
 public:
  struct File {
    fs::path path;
    uint64_t at = 0, size = 0;
  };
  bool Open(const fs::path& path) {
    if (!image_.Open(path)) return false;
    for (uint64_t base : {0ull, 0xFD90000ull, 0x18300000ull, 0x2080000ull}) {
      const uint8_t* volume = image_.At(base + 32 * kSector, 28);
      if (!volume || std::memcmp(volume, "MICROSOFT*XBOX*MEDIA", 20)) continue;
      base_ = base;
      List(Le32(volume + 20), Le32(volume + 24), {}, 0);
      return !files_.empty();
    }
    return false;
  }
  const std::vector<File>& files() const { return files_; }
  std::span<const uint8_t> Read(std::string_view name) const {
    for (const File& f : files_) {
      if (Lower(Utf8(f.path)) != Lower(std::string(name))) continue;
      const uint8_t* data = image_.At(f.at, f.size);
      return data ? std::span(data, size_t(f.size)) : std::span<const uint8_t>();
    }
    return {};
  }
  const uint8_t* At(uint64_t offset, uint64_t length) const { return image_.At(offset, length); }

 private:
  static constexpr uint64_t kSector = 2048;
  void List(uint32_t sector, uint32_t size, const fs::path& folder, int depth) {
    const uint8_t* table = image_.At(base_ + sector * kSector, size);
    if (!table || depth > 16) return;
    std::vector<uint32_t> left_to_do{0};
    std::set<uint32_t> seen;
    while (!left_to_do.empty()) {
      const uint32_t o = left_to_do.back() * 4;
      left_to_do.pop_back();
      if (!seen.insert(o).second || uint64_t(o) + 14 > size || Le16(table + o) == 0xFFFF) continue;
      const uint8_t* e = table + o;
      if (const uint32_t left = Le16(e)) left_to_do.push_back(left);
      if (const uint32_t right = Le16(e + 2)) left_to_do.push_back(right);
      const uint32_t start = Le32(e + 4), length = Le32(e + 8);
      if (uint64_t(o) + 14 + e[13] > size) continue;
      const std::string name(reinterpret_cast<const char*>(e + 14), e[13]);
      if (name.empty() || name == "." || name == ".." || name.find_first_of("\\/:*?\"<>|") != std::string::npos) continue;
      if (e[12] & 0x10) {
        if (length) List(start, length, folder / name, depth + 1);
      } else {
        files_.push_back({folder / name, base_ + start * kSector, length});
      }
    }
  }
  Mapped image_;
  uint64_t base_ = 0;
  std::vector<File> files_;
};

void InstallDisc(const fs::path& image, const Layout& layout) {
  Say("Reading the disc image");
  Disc disc;
  if (!disc.Open(image)) Fail(Utf8(image.filename()) + " is not an Xbox 360 disc image.");
  if (const std::string why = CheckPrograms([&](std::string_view name) { return Digest(disc.Read(name)); }); !why.empty()) Fail(why);
  uint64_t total = 0, done = 0, there = 0;
  std::error_code ec;
  std::vector<const Disc::File*> files;
  const Disc::File* last = nullptr;
  for (const auto& f : disc.files()) {
    // The console's own system update is of no use here.
    if (Lower(Utf8(*f.path.begin())) == "$systemupdate") continue;
    // default.xex last: an installation cut short is not taken for a finished one.
    if (Lower(Utf8(f.path)) == "default.xex") last = &f;
    else files.push_back(&f);
    total += f.size;
    if (fs::file_size(layout.files / f.path, ec) == f.size && !ec) there += f.size;
  }
  if (last) files.push_back(last);
  NeedSpace(layout.files, total - std::min(total, there), "The game");
  for (const Disc::File* f : files) {
    const fs::path to = layout.files / f->path;
    if (fs::file_size(to, ec) == f->size && !ec) {
      done += f->size;
      continue;
    }
    fs::create_directories(to.parent_path(), ec);
    fs::path part = to;
    part += ".part";
    {
      std::ofstream out(part, std::ios::binary | std::ios::trunc);
      for (uint64_t at = 0; at < f->size;) {
        const uint64_t length = std::min<uint64_t>(f->size - at, 8u << 20);
        const uint8_t* data = disc.At(f->at + at, length);
        if (!data) Fail("The disc image ends inside " + Utf8(f->path) + ": it is not complete.");
        out.write(reinterpret_cast<const char*>(data), std::streamsize(length));
        if (!out) Fail("Cannot write " + Utf8(to) + ". Is the disk full?");
        at += length;
        done += length;
        Say("Installing the game: " + Size(done) + " of " + Size(total), double(done) / double(total));
      }
    }
    fs::rename(part, to, ec);
    if (ec) Fail("Cannot write " + Utf8(to) + " (" + ec.message() + ").");
  }
}

void CopyFolder(const fs::path& from, const fs::path& to, const std::string& what, bool game) {
  std::error_code ec;
  const uint64_t total = std::max<uint64_t>(1, FolderSize(from));
  uint64_t done = 0;
  NeedSpace(to, total, what);
  std::vector<fs::path> files;
  fs::path last;
  for (fs::recursive_directory_iterator it(from, ec), end; !ec && it != end; it.increment(ec)) {
    if (!it->is_regular_file()) continue;
    const fs::path file = it->path().lexically_relative(from);
    if (game && Lower(Utf8(*file.begin())) == "$systemupdate") continue;
    if (game && Lower(Utf8(file)) == "default.xex") last = file;
    else files.push_back(file);
  }
  if (!last.empty()) files.push_back(last);
  for (const fs::path& file : files) {
    Say(what + ": " + Size(done) + " of " + Size(total), double(done) / double(total));
    fs::create_directories((to / file).parent_path(), ec);
    fs::copy_file(from / file, to / file, fs::copy_options::overwrite_existing, ec);
    if (ec) Fail("Cannot copy " + Utf8(file) + " (" + ec.message() + ").");
    done += fs::file_size(to / file, ec);
  }
}

// ---- Xbox 360 packages (STFS)

class Package {
 public:
  struct File {
    fs::path path;
    bool folder = false, in_a_row = false;
    uint32_t blocks = 0, start = 0, size = 0;
  };
  // Only the start of the file is read here.
  static std::optional<uint32_t> TypeOf(const fs::path& path, uint32_t* title = nullptr) {
    const auto h = ReadStart(path, 0x500);
    if (h.size() < 0x500 || (std::memcmp(h.data(), "CON ", 4) && std::memcmp(h.data(), "LIVE", 4) && std::memcmp(h.data(), "PIRS", 4)))
      return std::nullopt;
    if (title) *title = Be32(&h[0x360]);
    return Be32(&h[0x344]);
  }
  bool Open(const fs::path& path) {
    if (!data_.Open(path)) return false;
    const uint8_t* h = data_.At(0, 0x971A);
    if (!h) return false;
    const uint8_t* volume = h + 0x379;
    shift_ = (volume[2] & 1) ? 0 : 1;
    step_ = shift_ ? 0xAC : 0xAB;
    table_blocks_ = volume[3] | uint32_t(volume[4]) << 8;
    table_start_ = Le24(volume + 5);
    first_ = (uint64_t(Be32(h + 0x340)) + 0xFFF) & ~uint64_t(0xFFF);
    std::memcpy(name_be_.data(), h + 0x411, name_be_.size());
    for (size_t i = 0; i + 1 < name_be_.size(); i += 2) {
      const uint16_t c = uint16_t(name_be_[i] << 8 | name_be_[i + 1]);
      if (!c) break;
      name_ += c < 0x80 ? char(c) : '?';
    }
    for (size_t i = 0; i < 16; ++i) {
      const uint8_t* licence = h + 0x22C + i * 0x10;
      if (Be32(licence + 12)) licence_ |= Be32(licence + 8);
    }
    version_ = Be32(h + 0x358);
    return ReadTable();
  }
  const std::string& name() const { return name_; }
  const std::array<uint8_t, 0x80>& name_be() const { return name_be_; }
  uint32_t licence() const { return licence_; }
  uint32_t version() const { return version_; }

  void Extract(const fs::path& to, const std::string& what) const {
    uint64_t total = 1, done = 0, bad = 0;
    for (const File& f : files_) total += f.folder ? 0 : f.size;
    NeedSpace(to, total, what);
    std::error_code ec;
    for (const File& f : files_) {
      const fs::path path = to / f.path;
      if (f.folder) {
        fs::create_directories(path, ec);
        continue;
      }
      fs::create_directories(path.parent_path(), ec);
      std::ofstream out(path, std::ios::binary | std::ios::trunc);
      uint32_t block = f.start, left = f.size;
      for (uint32_t i = 0; i < f.blocks && left; ++i) {
        const uint32_t size = std::min<uint32_t>(left, kBlock);
        const uint8_t* data = Block(block);
        if (!data) Fail("The package is cut short (" + Utf8(f.path) + ").");
        const uint8_t* entry = HashOf(block);
        uint8_t hash[20];
        if (entry && Sha1(data, kBlock, hash) && std::memcmp(entry, hash, 20)) ++bad;
        out.write(reinterpret_cast<const char*>(data), size);
        left -= size;
        done += size;
        block = f.in_a_row || !entry ? block + 1 : Be24(entry + 21);
        if (i % 256 == 0) Say(what + ": " + Size(done) + " of " + Size(total), double(done) / double(total));
      }
      if (!out) Fail("Cannot write " + Utf8(path) + ". Is the disk full?");
    }
    if (bad) Fail("The package is damaged: " + std::to_string(bad) + " of its blocks do not match their checksums.");
  }

 private:
  static constexpr uint32_t kBlock = 0x1000, kPerTable = 0xAA, kPerSecond = 0xAA * 0xAA;
  // Where a data block is, behind the hash tables before it.
  const uint8_t* Block(uint32_t n) const {
    uint64_t at = n + (uint64_t((n + kPerTable) / kPerTable) << shift_);
    if (n >= kPerTable) at += uint64_t((n + kPerSecond) / kPerSecond) << shift_;
    if (n >= kPerSecond) at += uint64_t(1) << shift_;
    const uint64_t offset = first_ + at * kBlock;
    if (const uint8_t* data = data_.At(offset, kBlock)) return data;
    // The last block may be cut to what is used.
    if (offset >= data_.size()) return nullptr;
    const uint64_t rest = data_.size() - offset;
    tail_.assign(kBlock, 0);
    std::memcpy(tail_.data(), data_.At(offset, rest), size_t(rest));
    return tail_.data();
  }
  // A block's hash and the block after it.
  const uint8_t* HashOf(uint32_t n) const {
    uint64_t table = 0;
    if (n >= kPerTable) {
      table = uint64_t(n / kPerTable) * step_ + (uint64_t(n / kPerSecond + 1) << shift_);
      if (n >= kPerSecond) table += uint64_t(1) << shift_;
    }
    return data_.At(first_ + table * kBlock + (n % kPerTable) * 0x18, 0x18);
  }
  bool ReadTable() {
    std::vector<uint8_t> raw;
    uint32_t block = table_start_;
    for (uint32_t i = 0; i < table_blocks_; ++i) {
      const uint8_t* data = Block(block);
      const uint8_t* entry = HashOf(block);
      if (!data || !entry) return false;
      raw.insert(raw.end(), data, data + kBlock);
      block = Be24(entry + 21);
    }
    for (size_t i = 0; i + 0x40 <= raw.size() && raw[i]; i += 0x40) {
      const uint8_t* e = &raw[i];
      File f;
      const std::string name(reinterpret_cast<const char*>(e), e[0x28] & 0x3F);
      if (name.empty() || name == "." || name == ".." || name.find_first_of("\\/:*?\"<>|") != std::string::npos) return false;
      const int16_t parent = int16_t(e[0x32] << 8 | e[0x33]);
      f.path = parent >= 0 && size_t(parent) < files_.size() ? files_[size_t(parent)].path / name : fs::path(name);
      f.folder = e[0x28] & 0x80;
      f.in_a_row = e[0x28] & 0x40;
      f.blocks = Le24(e + 0x29);
      f.start = Le24(e + 0x2F);
      f.size = Be32(e + 0x34);
      files_.push_back(std::move(f));
    }
    return !files_.empty();
  }
  Mapped data_;
  mutable std::vector<uint8_t> tail_;
  uint32_t shift_ = 1, step_ = 0xAC, table_blocks_ = 0, table_start_ = 0, licence_ = 0, version_ = 0;
  uint64_t first_ = 0;
  std::string name_;
  std::array<uint8_t, 0x80> name_be_{};
  std::vector<File> files_;
};

// ---- Packs

// "Version 3" of an unpacked pack's package.mft; 0: none.
int PackVersion(const fs::path& folder) {
  const std::string text = ReadText(folder / "package.mft");
  for (size_t at = 0; (at = text.find("Version", at)) != std::string::npos; at += 7) {
    if (at && text[at - 1] != '\n' && text[at - 1] != ' ' && text[at - 1] != '\t') continue;
    return std::atoi(text.c_str() + at + 7);
  }
  return 0;
}
bool IsLoosePack(const fs::path& folder) {
  if (FindFile(folder, "package.mft").empty()) return false;
  const std::string text = ReadText(folder / "package.mft");
  return PackVersion(folder) > 0 && text.find("BundleTarget package:") != std::string::npos &&
         (!FindFile(folder, "game.xex").empty() || !FindFile(folder, "game.xex.orig").empty());
}
// The unpacked pack with this version, or nothing.
fs::path FindPack(int version) {
  std::error_code ec;
  for (fs::directory_iterator it(g_layout.dlc, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (name.starts_with('.') || !it->is_directory()) continue;
    if (PackVersion(it->path()) == version) return it->path();
  }
  return {};
}
fs::path FindTitleUpdate() {
  std::error_code ec;
  for (fs::directory_iterator it(g_layout.updates, ec), end; !ec && it != end; it.increment(ec)) {
    if (it->is_directory() && EntryPoint(it->path() / kUpdateProgram) == kUpdateProgramEntry) return it->path();
  }
  return {};
}
bool IsPlugin(const fs::path& file) {
  std::error_code ec;
  if (fs::file_size(file, ec) > (4u << 20) || ec) return false;
  const std::string text = ReadText(file);
  return text.starts_with("XEX2") && text.find("PS Restored plugin bfbc2") != std::string::npos;
}

fs::path ContentRoot(const fs::path& user) { return user / "0000000000000000" / "454108A8"; }

// The content manager's description of a pack (XCONTENT_AGGREGATE_DATA and its licence).
std::vector<uint8_t> HeaderOf(const std::string& package, std::span<const uint8_t> name_be, uint32_t licence) {
  std::vector<uint8_t> h(0x148);
  const auto put = [&](size_t at, uint32_t v) {
    h[at] = uint8_t(v >> 24), h[at + 1] = uint8_t(v >> 16), h[at + 2] = uint8_t(v >> 8), h[at + 3] = uint8_t(v);
  };
  put(0, 1);
  put(4, kMarketplace);
  std::memcpy(&h[8], name_be.data(), std::min<size_t>(name_be.size(), 0x100));
  std::memcpy(&h[0x108], package.data(), std::min<size_t>(package.size(), 42));
  put(0x140, kTitleId);
  if (licence) for (int i = 0; i < 4; ++i) h.push_back(uint8_t(licence >> (8 * i)));
  return h;
}
std::vector<uint8_t> WideName(std::string_view text) {
  std::vector<uint8_t> out(0x80);
  for (size_t i = 0; i < text.size() && i < 63; ++i) out[i * 2 + 1] = uint8_t(text[i]);
  return out;
}

// What the launcher keeps beside an unpacked pack: read back for its name and licence.
std::string JsonText(const std::string& json, std::string_view key) {
  const size_t at = json.find("\"" + std::string(key) + "\"");
  if (at == std::string::npos) return {};
  size_t from = json.find(':', at);
  if (from == std::string::npos) return {};
  from = json.find_first_not_of(" \t\r\n", from + 1);
  if (from == std::string::npos) return {};
  if (json[from] != '"') return json.substr(from, json.find_first_of(",}\r\n", from) - from);
  std::string out;
  for (size_t i = from + 1; i < json.size() && json[i] != '"'; ++i) {
    if (json[i] == '\\' && i + 1 < json.size()) ++i;
    out += json[i];
  }
  return out;
}
std::string JsonQuote(std::string_view text) {
  std::string out = "\"";
  for (char c : text) {
    if (c == '"' || c == '\\') out += '\\';
    if (static_cast<unsigned char>(c) >= 0x20) out += c;
  }
  return out + "\"";
}

struct PackLook {
  const char* name;
  const char* maps;
};
PackLook LookOf(int version) {
  switch (version) {
    case 1: return {"Extra Map Modes", "\"Panama Canal\", \"Valparaiso\", \"Laguna Alta\", \"Isla Inocentes\", \"Atacama Desert\", "
                                       "\"Arica Harbor\", \"White Pass\", \"Nelson Bay\", \"Laguna Presa\", \"Port Valdez\""};
    case 2: return {"Onslaught", "\"Valparaiso (Onslaught)\", \"Isla Inocentes (Onslaught)\", \"Atacama Desert (Onslaught)\", "
                                 "\"Nelson Bay (Onslaught)\""};
    case 3: return {"Vietnam & Bad Company 1 Maps", "\"Vantage Point\", \"Hill 137\", \"Cao Son Temple\", \"Phu Bai Valley\", "
                                                    "\"Operation Hastings\", \"Harvest Day\", \"Oasis\", \"Cold War\", \"Heavy Metal\""};
    default: return {"", ""};
  }
}

std::string Hex(std::span<const uint8_t> bytes) {
  std::string out;
  for (uint8_t b : bytes) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02x", b);
    out += hex;
  }
  return out;
}

// The launcher's record of a pack (Games\bfbc2\dlc\<package>.json).
void Record(const std::string& package, const std::string& name, const fs::path& source, std::span<const uint8_t> name_be,
            uint32_t licence, uint32_t version) {
  const fs::path folder = g_layout.dlc / package;
  // Some packs have the store's own program beside a changed one: the store's is the one this was made from.
  std::error_code ec;
  if (fs::exists(folder / "game.xex.orig", ec)) {
    if (fs::exists(folder / "game.xex", ec)) fs::rename(folder / "game.xex", folder / "game.xex.modified", ec);
    fs::rename(folder / "game.xex.orig", folder / "game.xex", ec);
  }
  const int update = PackVersion(folder);
  const PackLook look = LookOf(update);
  std::string json = "{\n  \"name\": " + JsonQuote(*look.name ? look.name : name) + ",\n  \"source\": " + JsonQuote(Utf8(source)) +
                     ",\n  \"nameBe\": \"" + Hex(name_be) + "\",\n  \"licenseMask\": " + std::to_string(licence) +
                     ",\n  \"packageVersion\": " + std::to_string(version) + ",\n  \"update\": " +
                     (update ? std::to_string(update) : std::string("null")) + ",\n  \"size\": " + std::to_string(FolderSize(folder)) +
                     ",\n  \"installed\": \"" + "\",\n  \"maps\": [" + look.maps + "]\n}\n";
  WriteFile(g_layout.dlc / (package + ".json"), json.data(), json.size());
}

// The licences that a console's small purchase packages gave: without them the game locks the packs' levels.
std::vector<std::string> LicencesOf(const std::vector<fs::path>& packs) {
  std::set<std::string> got;
  for (const fs::path& pack : packs) {
    std::error_code ec;
    bool any = false;
    for (fs::directory_iterator it(pack / "levels", ec), end; !ec && it != end; it.increment(ec)) {
      const std::string level = Lower(Utf8(it->path().filename()));
      any = true;
      if (level.starts_with("nam_")) got.insert("nam");
      if (level.starts_with("ons_")) got.insert("ons");
      if (level == "mp_001sr" || level == "mp_002sr" || level == "mp_005sr" || level == "mp_012sr") got.insert("sqr");
      static const std::set<std::string> kVipLevels = {"mp_001sdm", "mp_003", "mp_003sr", "mp_005gr", "mp_006cq", "mp_007gr", "mp_008",
                                                       "mp_008cq", "mp_008sdm", "mp_009gr", "mp_009sr", "mp_012cq"};
      if (level.starts_with("bc1_") || level.starts_with("mp_sp_") || kVipLevels.contains(level)) got.insert("ciab");
    }
    if (any) for (const char* kit : {"ka", "ke", "km", "kr"}) got.insert(kit);
  }
  return {got.begin(), got.end()};
}

// The packs and the title update into a user data folder. This build runs Update 3 with Title Update 6's program or
// the disc's own: a pack without both would stop the game's start.
void LinkContent(const fs::path& user) {
  const fs::path content = ContentRoot(user) / "00000002", headers = ContentRoot(user) / "Headers" / "00000002",
                 updates = ContentRoot(user) / "000B0000";
  const fs::path title_update = FindTitleUpdate();
  const bool complete = !FindPack(3).empty() && !title_update.empty();
  std::vector<fs::path> linked;
  std::error_code ec;
  fs::create_directories(content, ec);
  fs::create_directories(headers, ec);
  std::vector<fs::path> packs;
  for (fs::directory_iterator it(g_layout.dlc, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string name = Utf8(it->path().filename());
    if (!name.starts_with('.') && it->is_directory()) packs.push_back(it->path());
  }
  for (const fs::path& pack : packs) {
    const std::string package = Utf8(pack.filename());
    const fs::path link = content / pack.filename(), header = headers / (package + ".header");
    const int version = PackVersion(pack);
    if (version && !complete) {
      Remove(link);
      Remove(header);
      continue;
    }
    if (version) linked.push_back(pack);
    // What the launcher linked, or switched off, stays as it is.
    if (fs::exists(link / "package.mft", ec) && fs::exists(header, ec)) continue;
    Link(link, pack);
    const std::string json = ReadText(g_layout.dlc / (package + ".json"));
    std::vector<uint8_t> name_be;
    const std::string hex = JsonText(json, "nameBe");
    for (size_t i = 0; i + 1 < hex.size(); i += 2) name_be.push_back(uint8_t(std::strtoul(hex.substr(i, 2).c_str(), nullptr, 16)));
    if (name_be.empty()) name_be = WideName(package);
    const auto bytes = HeaderOf(package, name_be, uint32_t(std::strtoul(JsonText(json, "licenseMask").c_str(), nullptr, 10)));
    WriteFile(header, bytes.data(), bytes.size());
  }
  if (complete) {
    const fs::path link = updates / title_update.filename();
    if (EntryPoint(link / kUpdateProgram) != kUpdateProgramEntry) Link(link, title_update);
  }
  const auto licences = LicencesOf(linked);
  const fs::path licence = content / kLicencePackage, licence_header = headers / (std::string(kLicencePackage) + ".header");
  if (licences.empty()) {
    Remove(licence);
    Remove(licence_header);
    return;
  }
  std::string mft = "Signature " + std::string(40, '0') + "\r\n";
  for (const std::string& l : licences) mft += "ProvideLicense " + l + "\r\n";
  if (IsLink(licence)) Remove(licence);
  if (ReadText(licence / "package.mft") != mft) WriteFile(licence / "package.mft", mft.data(), mft.size());
  const auto bytes = HeaderOf(kLicencePackage, WideName("BF Recomp DLC licenses"), 0);
  WriteFile(licence_header, bytes.data(), bytes.size());
}

// The online plugin's file beside the game's files, where the game loads it from.
void PlacePlugin() {
  const fs::path plugin = g_layout.user / "plugins" / "454108A8" / kPluginFile, copy = g_layout.files / "plugins" / "PsRestored.xex";
  std::error_code ec;
  if (!fs::exists(plugin, ec) || Digest(copy) == Digest(plugin)) return;
  fs::create_directories(copy.parent_path(), ec);
  fs::copy_file(plugin, copy, fs::copy_options::overwrite_existing, ec);
  if (ec) Fail("Cannot write " + Utf8(copy) + " (" + ec.message() + ").");
}

// ---- What was chosen

struct Found {
  std::vector<std::string> done, skipped;
  std::set<std::string> maps;  // of map packs, in this run
  bool game = false;
};

#ifdef _WIN32
// 7-Zip when it is there (every format), else the tar that Windows brings.
void Unpack(const fs::path& archive, const fs::path& to) {
  wchar_t folder[MAX_PATH] = {};
  std::wstring command;
  std::error_code ec;
  for (const wchar_t* variable : {L"ProgramW6432", L"ProgramFiles"}) {
    if (!GetEnvironmentVariableW(variable, folder, MAX_PATH)) continue;
    const fs::path tool = fs::path(folder) / "7-Zip" / "7z.exe";
    if (fs::exists(tool, ec)) command = L"\"" + tool.wstring() + L"\" x -y -p- -bd -bso0 -o\"" + to.wstring() + L"\" \"" + archive.wstring() + L"\"";
    if (!command.empty()) break;
  }
  if (command.empty()) {
    GetSystemDirectoryW(folder, MAX_PATH);
    const fs::path tool = fs::path(folder) / "tar.exe";
    if (!fs::exists(tool, ec)) Fail("Opening archives needs 7-Zip or a newer Windows. Unpack it yourself and choose the folder.");
    command = L"\"" + tool.wstring() + L"\" -xf \"" + archive.wstring() + L"\" -C \"" + to.wstring() + L"\"";
  }
  fs::create_directories(to, ec);
  NeedSpace(to, fs::file_size(archive, ec) * 2, Utf8(archive.filename()));
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process))
    Fail("Cannot open " + Utf8(archive.filename()) + ".");
  DWORD code = 1;
  try {
    while (WaitForSingleObject(process.hProcess, 500) == WAIT_TIMEOUT) {
      Say("Unpacking " + Utf8(archive.filename()) + ": " + Size(FolderSize(to)));
    }
    GetExitCodeProcess(process.hProcess, &code);
  } catch (...) {
    TerminateProcess(process.hProcess, 1);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    throw;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  if (code) Fail("Cannot open " + Utf8(archive.filename()) + ". Unpack it yourself and choose the folder.");
}
#else
void Unpack(const fs::path& archive, const fs::path&) { Fail("Unpack " + Utf8(archive.filename()) + " and choose the folder."); }
#endif

bool IsArchive(const fs::path& file) {
  const auto b = ReadStart(file, 8);
  if (b.size() < 8) return false;
  static constexpr uint8_t k7z[] = {0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C}, kXz[] = {0xFD, 0x37, 0x7A, 0x58, 0x5A, 0x00};
  return !std::memcmp(b.data(), "PK\3\4", 4) || !std::memcmp(b.data(), k7z, 6) || !std::memcmp(b.data(), "Rar!", 4) ||
         !std::memcmp(b.data(), kXz, 6) || (b[0] == 0x1F && b[1] == 0x8B);
}

void InstallPackage(const fs::path& file, uint32_t type, Found& found) {
  Package package;
  if (!package.Open(file)) Fail(Utf8(file.filename()) + " cannot be read: it is damaged or not complete.");
  const std::string name = Utf8(file.filename());
  // The folder is only given its name once everything is in it.
  const fs::path store = type == kTitleUpdateType ? g_layout.updates : g_layout.dlc, incoming = store / ".incoming-package";
  Remove(incoming);
  const std::string label = type == kTitleUpdateType ? "Title Update 6" : package.name().empty() ? name : package.name();
  try {
    package.Extract(incoming, "Installing " + label);
    if (type == kTitleUpdateType && EntryPoint(incoming / kUpdateProgram) != kUpdateProgramEntry) {
      Remove(incoming);
      found.skipped.push_back(name + " is another title update, not number 6");
      return;
    }
  } catch (...) {
    Remove(incoming);
    throw;
  }
  Remove(store / name);
  std::error_code ec;
  fs::rename(incoming, store / name, ec);
  if (ec) Fail("Cannot write " + Utf8(store / name) + " (" + ec.message() + "). Close the game's other copies and try again.");
  if (type == kTitleUpdateType) {
    const std::string json = "{\n  \"name\": \"Title Update 6\",\n  \"package\": " + JsonQuote(package.name()) + ",\n  \"source\": " +
                             JsonQuote(Utf8(file)) + ",\n  \"packageVersion\": " + std::to_string(package.version()) + ",\n  \"size\": " +
                             std::to_string(FolderSize(store / name)) + "\n}\n";
    WriteFile(store / (name + ".json"), json.data(), json.size());
    found.done.push_back("Title Update 6");
  } else {
    Record(name, label, file, package.name_be(), package.licence(), package.version());
    const PackLook look = LookOf(PackVersion(store / name));
    found.done.push_back(*look.name ? "Update " + std::to_string(PackVersion(store / name)) : label);
  }
}

// A pack of maps that were made for the game. A map is in one pack only: the newest that has it.
void InstallMaps(const map_packs::Pack& from, Found& found) {
  map_packs::Pack pack = from;
  std::error_code ec;
  if (!fs::equivalent(from.folder.parent_path(), g_layout.maps, ec)) {
    const fs::path incoming = g_layout.maps / ".incoming-pack", to = g_layout.maps / pack.id;
    Remove(incoming);
    try {
      NeedSpace(g_layout.maps, FolderSize(from.folder), "The map pack");
      int at = 0;
      for (const map_packs::Map& map : pack.maps) {
        CopyFolder(map.folder, incoming / "levels" / map.id, "Installing the map " + map.name + " (" + std::to_string(++at) + " of " + std::to_string(pack.maps.size()) + ")", false);
      }
      if (!pack.sounds.empty()) {
        Say("Installing the maps' sounds");
        fs::copy_file(pack.sounds, incoming / "streaming_sounds-00.fbrb", fs::copy_options::overwrite_existing, ec);
        if (ec) Fail("Cannot copy " + Utf8(pack.sounds) + " (" + ec.message() + ").");
      }
      if (!pack.vo.empty() || !pack.voice_streams.empty() || !pack.common_voices.empty()) {
        Say("Installing the maps' voices");
        if (!pack.vo.empty()) {
          fs::copy_file(pack.vo, incoming / "vo-00.fbrb", fs::copy_options::overwrite_existing, ec);
          if (ec) Fail("Cannot copy " + Utf8(pack.vo) + " (" + ec.message() + ").");
        }
        for (const map_packs::VoiceFile& voice : pack.voice_streams) {
          fs::copy_file(voice.file, incoming / voice.file.filename(), fs::copy_options::overwrite_existing, ec);
          if (ec) Fail("Cannot copy " + Utf8(voice.file) + " (" + ec.message() + ").");
        }
        if (!pack.common_voices.empty()) {
          const fs::path voices = incoming / "levels" / "mp2_common" / "vo";
          fs::create_directories(voices, ec);
          for (const map_packs::VoiceFile& voice : pack.common_voices) {
            fs::copy_file(voice.file, voices / voice.file.filename(), fs::copy_options::overwrite_existing, ec);
            if (ec) Fail("Cannot copy " + Utf8(voice.file) + " (" + ec.message() + ").");
          }
        }
      }
      if (!pack.weapons.empty()) {
        Say("Installing the maps' weapons");
        const fs::path weapons = incoming / "async" / "weapon";
        fs::create_directories(weapons, ec);
        for (const fs::path& weapon : pack.weapons) {
          fs::copy_file(weapon, weapons / weapon.filename(), fs::copy_options::overwrite_existing, ec);
          if (ec) Fail("Cannot copy " + Utf8(weapon) + " (" + ec.message() + ").");
        }
      }
      if (!pack.armory.empty()) {
        Say("Installing the maps' kits");
        const fs::path armory = incoming / "armory";
        fs::create_directories(armory, ec);
        for (const fs::path& file : pack.armory) {
          fs::copy_file(file, armory / file.filename(), fs::copy_options::overwrite_existing, ec);
          if (ec) Fail("Cannot copy " + Utf8(file) + " (" + ec.message() + ").");
        }
      }
      const std::string note = map_packs::Note(pack);
      WriteFile(incoming / "pack.json", note.data(), note.size());
    } catch (...) {
      Remove(incoming);
      throw;
    }
    Remove(to);
    for (const map_packs::Pack& other : map_packs::Installed(g_layout.maps, true)) {
      if (other.folder.filename() == ".incoming-pack") continue;
      size_t left = other.maps.size();
      for (const map_packs::Map& map : other.maps) {
        if (std::ranges::find(pack.maps, map.id, &map_packs::Map::id) == pack.maps.end()) continue;
        Remove(map.folder);
        --left;
      }
      if (!left) Remove(other.folder);
    }
    ec.clear();
    fs::rename(incoming, to, ec);
    if (ec) Fail("Cannot write " + Utf8(to) + " (" + ec.message() + "). Close the game's other copies and try again.");
  }
  for (const map_packs::Map& map : pack.maps) found.maps.insert(map.id);
  found.done.push_back("the map pack \"" + pack.name + "\" (" + std::to_string(pack.maps.size()) + (pack.maps.size() == 1 ? " map)" : " maps)"));
}

void Visit(const fs::path& source, int archives, int depth, Found& found) {
  Say("Looking in " + Utf8(source.filename()));
  std::error_code ec;
  if (fs::is_directory(source, ec)) {
    if (IsLink(source) && depth) return;
    if (IsLoosePack(source)) {
      std::string name = Utf8(source.filename());
      const bool id = name.size() >= 16 && std::ranges::all_of(name, [](unsigned char c) { return std::isxdigit(c); });
      const int version = PackVersion(source);
      if (!id) name = "454108A80000000" + std::to_string(version);
      const fs::path to = g_layout.dlc / name;
      if (fs::equivalent(source, to, ec)) return;
      Remove(to);
      CopyFolder(source, to, "Installing Update " + std::to_string(version), false);
      const auto wide = WideName("Battlefield Bad Company 2 Update #" + std::to_string(version));
      Record(name, "Update " + std::to_string(version), source, wide, 0, 0);
      found.done.push_back("Update " + std::to_string(version));
      return;
    }
    if (const map_packs::Pack pack = map_packs::Look(source); !pack.maps.empty()) {
      // The tool writes the same maps in more than one form: once is enough.
      if (!std::ranges::all_of(pack.maps, [&](const map_packs::Map& map) { return found.maps.contains(map.id); })) InstallMaps(pack, found);
      return;
    }
    if (!FindFile(source, "default.xex").empty()) {
      const std::string why = CheckPrograms([&](std::string_view name) { return Digest(FindFile(source, name)); });
      if (!why.empty()) Fail(why);
      if (!fs::equivalent(source, g_layout.files, ec)) CopyFolder(source, g_layout.files, "Copying the game", true);
      found.game = true;
      found.done.push_back("the game");
      return;
    }
    if (depth > 8) return;
    std::vector<fs::path> inside;
    for (fs::directory_iterator it(source, ec), end; !ec && it != end; it.increment(ec)) inside.push_back(it->path());
    std::ranges::sort(inside);
    for (const fs::path& path : inside) Visit(path, archives, depth + 1, found);
    return;
  }
  if (!fs::is_regular_file(source, ec)) return;
  if (Lower(Utf8(source.filename())) == "default.xex" && !depth) return Visit(source.parent_path(), archives, 0, found);
  if (Lower(Utf8(source.extension())) == ".xex" && IsPlugin(source)) {
    if (*BFBC2_DIGEST_PLUGIN && Digest(source) != BFBC2_DIGEST_PLUGIN) {
      found.skipped.push_back("this PS Restored plugin is another version than the one this build has");
      return;
    }
    const fs::path to = g_layout.user / "plugins" / "454108A8" / kPluginFile;
    fs::create_directories(to.parent_path(), ec);
    if (!fs::equivalent(source, to, ec)) fs::copy_file(source, to, fs::copy_options::overwrite_existing, ec = {});
    if (ec) Fail("Cannot write " + Utf8(to) + " (" + ec.message() + ").");
    found.done.push_back("the PS Restored plugin");
    return;
  }
  uint32_t title = 0;
  if (const auto type = Package::TypeOf(source, &title)) {
    if (title != kTitleId) found.skipped.push_back(Utf8(source.filename()) + " belongs to another game");
    else if (*type != kMarketplace && *type != kTitleUpdateType) found.skipped.push_back(Utf8(source.filename()) + " is not an update or a pack");
    else InstallPackage(source, *type, found);
    return;
  }
  const uint64_t size = fs::file_size(source, ec);
  if (Lower(Utf8(source.extension())) == ".iso" || size > (4ull << 30)) {
    if (Disc disc; disc.Open(source)) {
      InstallDisc(source, g_layout);
      found.game = true;
      found.done.push_back("the game");
      return;
    }
  }
  if (IsArchive(source)) {
    if (archives >= 3) return;
    static std::atomic<int> number{0};
    const fs::path to = g_layout.root / ".incoming" / std::to_string(++number);
    Remove(to);
    Unpack(source, to);
    try {
      Visit(to, archives + 1, 0, found);
    } catch (...) {
      Remove(to);
      throw;
    }
    Remove(to);
  }
}

std::string Join(const std::vector<std::string>& words) {
  std::string out;
  for (size_t i = 0; i < words.size(); ++i) out += (!i ? "" : i + 1 == words.size() ? " and " : ", ") + words[i];
  return out;
}

void Run(std::vector<fs::path> sources) {
  Found found;
  std::string error;
  bool stopped = false;
  try {
    std::error_code ec;
    for (const fs::path& folder : {g_layout.files, g_layout.dlc, g_layout.updates, g_layout.user, g_layout.maps}) fs::create_directories(folder, ec);
    for (const fs::path& source : sources) Visit(source, 0, 0, found);
    if (!found.done.empty()) {
      Say("Finishing");
      LinkContent(g_layout.user);
      PlacePlugin();
    }
  } catch (const Stopped&) {
    stopped = true;
  } catch (const std::exception& e) {
    error = e.what();
  }
  Remove(g_layout.root / ".incoming");
  std::string result;
  if (stopped) result = "Stopped. What was finished before stays.";
  else if (!error.empty()) result = error;
  else if (found.done.empty()) result = found.skipped.empty() ? "Nothing of Bad Company 2 was found there." : "Nothing was installed: " + Join(found.skipped) + ".";
  else result = "Installed " + Join(found.done) + "." + (found.skipped.empty() ? "" : " Left out: " + Join(found.skipped) + ".");
  REXLOG_INFO("[Install] {}", result);
  {
    std::lock_guard lock(g_mutex);
    g_progress.running = false;
    g_progress.finished = true;
    g_progress.failed = !stopped && (!error.empty() || found.done.empty());
    g_progress.game = g_progress.game || found.game;
    g_progress.restart = g_progress.restart || !found.done.empty();
    g_progress.result = result;
    g_progress.part = -1;
    g_parts_read = false;
    ++g_progress.version;
  }
  g_busy = false;
}

fs::path ProgramFolder() {
#ifdef _WIN32
  std::wstring path(32768, L'\0');
  path.resize(GetModuleFileNameW(nullptr, path.data(), DWORD(path.size())));
  return fs::path(path).parent_path();
#else
  std::error_code ec;
  return fs::read_symlink("/proc/self/exe", ec).parent_path();
#endif
}

}  // namespace

Layout DefaultLayout() {
  Layout l;
  const fs::path folder = ProgramFolder();
  l.root = Lower(Utf8(folder.filename())) == "app" ? folder.parent_path() : folder;
  l.files = l.root / "files";
  l.dlc = l.root / "dlc";
  l.updates = l.root / "title-update";
  l.maps = l.root / "maps";
  l.user = l.root / "userdata";
  return l;
}
void SetLayout(Layout layout) {
  std::lock_guard lock(g_mutex);
  g_layout = std::move(layout);
  g_parts_read = false;
}
const Layout& GetLayout() { return g_layout; }

bool GameInstalled(const std::filesystem::path& files) {
  return CheckPrograms([&](std::string_view name) { return Digest(FindFile(files, name)); }).empty();
}

const std::vector<Part>& Overview(bool refresh) {
  // Of the UI thread; the worker only says that it is old.
  {
    std::lock_guard lock(g_mutex);
    if (g_parts_read && !refresh) return g_parts;
    g_parts_read = true;
  }
  std::vector<Part> parts = {
      {Part::kGame, Part::kMissing, true, "Game disc", "The campaign, and what everything else builds on.",
       "The European Limited Edition disc for Xbox 360 as an .iso file, or the folder it was extracted to. The USA and Korea discs do not work.", {}},
      {Part::kUpdate3, Part::kMissing, true, "Multiplayer Update 3",
       "All the multiplayer maps and modes, Onslaught, Vietnam and the Bad Company 1 maps. It has Updates 1 and 2 in it.",
       "The package 454108A800000003 (1.7 GB), often named Update #4 or VIP Map Pack 7, or an archive with it.", {}},
      {Part::kTitleUpdate, Part::kMissing, true, "Title Update 6", "The newest multiplayer program. The online servers need it.",
       "The package tu00000007_00000000 (13 MB).", {}},
      {Part::kPlugin, Part::kMissing, true, "PS Restored plugin", "Signs you in to the PS Restored servers, where online games are played.",
       "psrestored-bfbc2.xex from psrestored.online, or the zip it comes in.", {}},
      {Part::kUpdate2, Part::kMissing, false, "Update 2", "Onslaught. Not needed: Update 3 has it.", "The package 454108A800000002.", {}},
      {Part::kUpdate1, Part::kMissing, false, "Update 1", "More modes for the first maps. Not needed: Update 3 has them.", "The Map Pack package.", {}},
      {Part::kMaps, Part::kMissing, false, "Map packs", "More maps to host: Battlefield 1943's and Bad Company's, or others that were made for the game. They are on the page \"Host a game\". Who joins needs the same pack.",
       "A folder or an archive that the Battlefield Map Conversion Tool made (pack_loose or pack_dlc). Multiplayer Update 3 has to be installed.", {}},
  };
  const Layout l = g_layout;
  if (FindFile(l.files, "default.xex").empty()) {
    parts[0].detail = "Not installed.";
  } else {
    parts[0].detail = CheckPrograms([&](std::string_view name) { return Digest(FindFile(l.files, name)); });
    parts[0].state = parts[0].detail.empty() ? Part::kInstalled : Part::kWrong;
    if (parts[0].detail.empty()) parts[0].detail = Utf8(l.files);
  }
  const bool third = !FindPack(3).empty();
  const auto pack = [&](size_t at, int version) {
    const fs::path folder = FindPack(version);
    parts[at].state = !folder.empty() ? Part::kInstalled : third ? Part::kIncluded : Part::kMissing;
    parts[at].detail = folder.empty() ? "" : Utf8(folder);
  };
  pack(1, 3);
  pack(4, 2);
  pack(5, 1);
  if (const fs::path update = FindTitleUpdate(); !update.empty()) {
    const bool right = !*BFBC2_DIGEST_DLC || Digest(update / kUpdateProgram) == BFBC2_DIGEST_DLC;
    parts[2].state = right ? Part::kInstalled : Part::kWrong;
    parts[2].detail = right ? Utf8(update) : "Its program is not the one this build was made from.";
  }
  const fs::path plugin = l.user / "plugins" / "454108A8" / kPluginFile;
  if (const std::string digest = Digest(plugin); !digest.empty()) {
    const bool right = !*BFBC2_DIGEST_PLUGIN || digest == BFBC2_DIGEST_PLUGIN;
    parts[3].state = right ? Part::kInstalled : Part::kWrong;
    parts[3].detail = right ? Utf8(plugin) : "Another version than the one this build has.";
  }
  for (const map_packs::Pack& pack : map_packs::Installed(l.maps)) {
    Part& part = parts.back();
    part.state = Part::kInstalled;
    if (!part.detail.empty()) part.detail += "\n";
    part.detail += pack.name + ": ";
    for (size_t i = 0; i < pack.maps.size(); ++i) part.detail += (i ? ", " : "") + pack.maps[i].name;
  }
  g_parts = std::move(parts);
  return g_parts;
}

bool ReadyOnline() {
  return std::ranges::all_of(Overview(), [](const Part& p) { return !p.required || p.state == Part::kInstalled; });
}

bool Install(std::vector<std::filesystem::path> sources) {
  if (sources.empty() || g_busy.exchange(true)) return false;
  g_cancel = false;
  {
    std::lock_guard lock(g_mutex);
    g_progress.running = true;
    g_progress.finished = g_progress.failed = false;
    g_progress.text = "Starting";
    g_progress.part = -1;
    g_progress.result.clear();
  }
  std::thread(Run, std::move(sources)).detach();
  return true;
}
void Cancel() { g_cancel = true; }

bool RemoveMapPacks() {
  if (g_busy.exchange(true)) return false;
  Remove(g_layout.maps);
  std::error_code ec;
  const bool gone = !fs::exists(g_layout.maps, ec);
  {
    std::lock_guard lock(g_mutex);
    g_progress.restart = true;
    g_progress.finished = true;
    g_progress.failed = !gone;
    g_progress.result = gone ? "The map packs were removed." : "Not all of the maps could be removed: the game or its server uses one. Restart the game and try again.";
    g_parts_read = false;
    ++g_progress.version;
  }
  g_busy = false;
  return gone;
}

Progress GetProgress() {
  std::lock_guard lock(g_mutex);
  return g_progress;
}

namespace {
std::atomic<int> g_key_taken{0};
std::string g_key_name;  // under g_mutex

// A key from another installation, for the name that it was picked for: the one there was is kept beside it. The present
// player's is console.key itself, the others' wait in keys (UseKey).
void TakeKey(const fs::path& file) {
  std::error_code ec;
  std::string name;
  {
    std::lock_guard lock(g_mutex);
    name = g_key_name;
  }
  const std::vector<std::string> players = KnownPlayers();
  const bool other = !name.empty() && !players.empty() && Lower(players.front()) != Lower(name);
  const fs::path folder = g_layout.user / "plugins" / "454108A8";
  const fs::path active = other ? folder / "keys" / ("player " + Lower(name) + ".key") : folder / "console.key";
  // As large as each one that the plugin makes.
  if (fs::file_size(file, ec) != 33 || ec) {
    g_key_taken = -1;
    return;
  }
  if (fs::equivalent(file, active, ec)) {
    g_key_taken = 1;
    return;
  }
  fs::create_directories(active.parent_path(), ec);
  if (fs::exists(active, ec)) {
    fs::path kept = active;
    kept += ".before";
    for (int i = 2; fs::exists(kept, ec) && i < 100; ++i) kept = active, kept += ".before" + std::to_string(i);
    if (!fs::copy_file(active, kept, ec)) {
      g_key_taken = -1;
      return;
    }
  }
  g_key_taken = fs::copy_file(file, active, fs::copy_options::overwrite_existing, ec) ? 1 : -1;
}
}  // namespace

int KeyTaken() { return g_key_taken.exchange(0); }

void KeyFor(const std::string& name) {
  std::lock_guard lock(g_mutex);
  g_key_name = CleanPlayerName(name);
}

namespace {
void ForgetSearch();
}

void TakeFoundKey(const std::string& name, const std::filesystem::path& file) {
  KeyFor(name);
  TakeKey(file);
  ForgetSearch();
}

// ---- Keys of other installations

namespace {
std::atomic<bool> g_looking{false};
std::vector<FoundKey> g_found;  // under g_mutex, for the name
std::string g_found_name;

std::string FileBytes(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string DayOf(const fs::path& file) {
#ifdef _WIN32
  WIN32_FILE_ATTRIBUTE_DATA data{};
  SYSTEMTIME utc{}, local{};
  if (!GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &data) || !FileTimeToSystemTime(&data.ftLastWriteTime, &utc) ||
      !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) return {};
  char text[16];
  std::snprintf(text, sizeof(text), "%02u.%02u.%04u", local.wDay % 100u, local.wMonth % 100u, local.wYear % 10000u);
  return text;
#else
  (void)file;
  return {};
#endif
}

int64_t TimeOf(const fs::path& file) {
  std::error_code ec;
  const auto time = fs::last_write_time(file, ec);
  return ec ? 0 : int64_t(time.time_since_epoch().count());
}

void ForgetSearch() {
  std::lock_guard lock(g_mutex);
  g_found_name.clear();
}

// This installation's files in keys that begin so: "player alerion.refused", "player alerion.key.before".
std::vector<fs::path> KeysCalled(const std::string& begin) {
  std::vector<fs::path> out;
  std::error_code ec;
  for (fs::directory_iterator it(g_layout.user / "plugins" / "454108A8" / "keys", ec), end; !ec && it != end; it.increment(ec)) {
    if (Utf8(it->path().filename()).starts_with(begin)) out.push_back(it->path());
  }
  return out;
}

// user: an installation's userdata. What it has for the name, if anything that is not here already.
void KeyIn(const fs::path& user, const std::string& name, const std::vector<std::string>& mine, std::vector<FoundKey>& out) {
  std::error_code ec;
  const fs::path keys = user / "plugins" / "454108A8";
  FoundKey found;
  found.file = keys / "keys" / ("player " + Lower(name) + ".key");
  found.named = fs::is_regular_file(found.file, ec);
  if (!found.named) {
    found.file = keys / "console.key";
    // players.txt has the present player first, and console.key is his. An older version has no such file.
    std::ifstream in(user.parent_path() / "players.txt");
    std::string line;
    if (std::getline(in, line)) {
      if (Lower(line.substr(0, line.find('\t'))) != Lower(name)) return;
      found.named = true;
    }
  }
  if (fs::file_size(found.file, ec) != 33 || ec) return;
  const std::string bytes = FileBytes(found.file);
  if (std::ranges::find(mine, bytes) != mine.end()) return;
  for (const FoundKey& other : out) {
    if (FileBytes(other.file) == bytes) return;
  }
  found.folder = Utf8(user.parent_path());
  found.day = DayOf(found.file);
  out.push_back(std::move(found));
}

void Look(const std::string& name) {
  std::vector<FoundKey> out;
#ifdef _WIN32
  const fs::path own = g_layout.user / "plugins" / "454108A8";
  // console.key is the present player's.
  const std::vector<std::string> players = KnownPlayers();
  const fs::path here = !players.empty() && Lower(players.front()) == Lower(name) ? own / "console.key" : own / "keys" / ("player " + Lower(name) + ".key");
  const std::vector<std::string> mine = {FileBytes(here)};
  // One that was here before another took its place.
  for (const fs::path& file : KeysCalled("player " + Lower(name) + ".key.before")) {
    const std::string bytes = FileBytes(file);
    if (bytes.size() != 33 || bytes == mine.front() || std::ranges::any_of(out, [&](const FoundKey& o) { return FileBytes(o.file) == bytes; })) continue;
    FoundKey found;
    found.file = file;
    found.folder = "This installation";
    found.day = DayOf(file);
    found.named = true;
    out.push_back(std::move(found));
  }
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(25);
  // A level at a time, so what lies near the top of a drive comes first.
  std::vector<fs::path> level, next;
  const DWORD drives = GetLogicalDrives();
  for (int i = 0; i < 26; ++i) {
    const wchar_t root[] = {wchar_t(L'A' + i), L':', L'\\', 0};
    if ((drives >> i & 1) && GetDriveTypeW(root) == DRIVE_FIXED) level.emplace_back(root);
  }
  static constexpr const wchar_t* kSkip[] = {L"windows", L"program files", L"program files (x86)", L"programdata", L"appdata", L"node_modules",
                                             L"system volume information", L"cmakefiles", L"thirdparty", L"third_party", L"_deps", L"steamapps"};
  for (int depth = 0; depth < 9 && !level.empty(); ++depth) {
    next.clear();
    for (const fs::path& folder : level) {
      if (std::chrono::steady_clock::now() > end) break;
      WIN32_FIND_DATAW data{};
      const HANDLE find = FindFirstFileExW((folder / L"*").c_str(), FindExInfoBasic, &data, FindExSearchLimitToDirectories, nullptr, FIND_FIRST_EX_LARGE_FETCH);
      if (find == INVALID_HANDLE_VALUE) continue;
      do {
        if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        const wchar_t* folder_name = data.cFileName;
        if (folder_name[0] == L'.' || folder_name[0] == L'$') continue;
        if (std::ranges::any_of(kSkip, [&](const wchar_t* skip) { return _wcsicmp(skip, folder_name) == 0; })) continue;
        const fs::path inside = folder / folder_name;
        if (_wcsicmp(folder_name, L"userdata") == 0) {
          std::error_code ec;
          if (!fs::equivalent(inside, g_layout.user, ec)) KeyIn(inside, name, mine, out);
        } else {
          next.push_back(inside);
        }
      } while (FindNextFileW(find, &data));
      FindClose(find);
    }
    level.swap(next);
  }
#endif
  // PS Restored keeps a name for the key that it was first used with: the oldest one is the likeliest.
  std::vector<std::string> refused;
  for (const fs::path& file : KeysCalled("player " + Lower(name) + ".refused")) refused.push_back(FileBytes(file));
#ifdef _WIN32
  const bool have = mine.front().size() == 33, bad = have && std::ranges::find(refused, mine.front()) != refused.end();
  const int64_t time = TimeOf(here);
#else
  const bool have = false, bad = false;
  const int64_t time = 0;
#endif
  for (FoundKey& found : out) {
    found.refused = std::ranges::find(refused, FileBytes(found.file)) != refused.end();
    found.time = TimeOf(found.file);
    found.better = !found.refused && (have ? bad || found.time < time : found.named);
  }
  std::ranges::stable_sort(out, [](const FoundKey& a, const FoundKey& b) {
    if (a.refused != b.refused) return b.refused;
    return a.time < b.time;
  });
  REXLOG_INFO("[Player] {} other installations on this PC have a key that may be this name's", out.size());
  {
    std::lock_guard lock(g_mutex);
    g_found = std::move(out);
    g_found_name = name;
  }
  g_looking = false;
}
}  // namespace

bool FindKeys(const std::string& name, std::vector<FoundKey>& found) {
  if (g_looking) return false;
  {
    std::lock_guard lock(g_mutex);
    if (!g_found_name.empty() && Lower(g_found_name) == Lower(name)) {
      found = g_found;
      return true;
    }
  }
  if (!g_looking.exchange(true)) std::thread(Look, name).detach();
  return false;
}

void KeyRefused(const std::string& name) {
  std::error_code ec;
  const fs::path folder = g_layout.user / "plugins" / "454108A8";
  const std::string bytes = FileBytes(folder / "console.key"), begin = "player " + Lower(name) + ".refused";
  if (bytes.size() != 33) return;
  const std::vector<fs::path> before = KeysCalled(begin);
  if (std::ranges::any_of(before, [&](const fs::path& file) { return FileBytes(file) == bytes; })) return;
  fs::create_directories(folder / "keys", ec);
  fs::copy_file(folder / "console.key", folder / "keys" / (begin + std::to_string(before.size() + 1) + ".key"), fs::copy_options::skip_existing, ec);
  ForgetSearch();
}

// ---- Starting again

namespace {
constexpr const wchar_t* kBefore = L"BFBC2_WAIT_FOR";
}

// The game's own threads do not all end when they are told to, and the SDK starts the new run only when everything is
// gone: that took up to seven seconds, and nothing came when something stood still. So the new run is started at once,
// waits for this one, and this one has a limit.
bool Restart(void (*on_started)(uint32_t)) {
  static std::atomic<bool> once{false};
  if (once.exchange(true)) return false;
#ifdef _WIN32
  wchar_t program[32768];
  const DWORD length = GetModuleFileNameW(nullptr, program, DWORD(std::size(program)));
  std::wstring command = GetCommandLineW();
  SetEnvironmentVariableW(kBefore, std::to_wstring(GetCurrentProcessId()).c_str());
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION made{};
  const bool started = length && length < std::size(program) &&
                       CreateProcessW(program, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &made);
  SetEnvironmentVariableW(kBefore, nullptr);
  if (started) {
    if (on_started) on_started(made.dwProcessId);
    AllowSetForegroundWindow(made.dwProcessId);
    CloseHandle(made.hThread);
    CloseHandle(made.hProcess);
    REXLOG_INFO("[Restart] the next run waits for this one");
    std::thread([] {
      std::this_thread::sleep_for(std::chrono::seconds(5));
      TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
    rex::app::RequestShutdown(0);
    return true;
  }
  if (on_started) {
    // A fallback restart cannot transfer the dedicated server to the next game.
    once = false;
    return false;
  }
  REXLOG_ERROR("[Restart] Windows could not start the program (error {}); the SDK does it", GetLastError());
#endif
  rex::app::RequestRestart();
  return true;
}

void WaitForThatBefore() {
#ifdef _WIN32
  wchar_t text[16] = {};
  const DWORD length = GetEnvironmentVariableW(kBefore, text, DWORD(std::size(text)));
  if (!length || length >= std::size(text)) return;
  SetEnvironmentVariableW(kBefore, nullptr);
  if (const HANDLE before = OpenProcess(SYNCHRONIZE, FALSE, DWORD(_wtoi(text)))) {
    WaitForSingleObject(before, 10000);
    CloseHandle(before);
  }
#endif
}

void Browse(Pick pick, void* window) {
#ifdef _WIN32
  {
    std::lock_guard lock(g_mutex);
    if (g_progress.picking || g_progress.running) return;
    g_progress.picking = true;
  }
  std::thread([pick, window] {
    std::vector<fs::path> chosen;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
      DWORD options = 0;
      dialog->GetOptions(&options);
      options |= FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR;
      if (pick == Pick::kFolder) options |= FOS_PICKFOLDERS;
      if (pick == Pick::kFiles) options |= FOS_ALLOWMULTISELECT;
      dialog->SetOptions(options);
      const COMDLG_FILTERSPEC disc[] = {{L"Disc image or default.xex", L"*.iso;default.xex"}, {L"All files", L"*.*"}};
      const COMDLG_FILTERSPEC key[] = {{L"console.key", L"*.key"}, {L"All files", L"*.*"}};
      if (pick == Pick::kKey) dialog->SetFileTypes(2, key);
      const COMDLG_FILTERSPEC files[] = {{L"All files", L"*.*"}, {L"Archives", L"*.zip;*.7z;*.rar;*.tar;*.gz"}, {L"PS Restored plugin", L"*.xex"}};
      if (pick == Pick::kDisc) dialog->SetFileTypes(2, disc);
      if (pick == Pick::kFiles) dialog->SetFileTypes(3, files);
      dialog->SetTitle(pick == Pick::kDisc     ? L"Bad Company 2, European Limited Edition disc"
                       : pick == Pick::kKey    ? L"The console.key that belongs to this name (userdata\\plugins\\454108A8)"
                       : pick == Pick::kFolder ? L"Choose a folder with the game or its updates"
                                               : L"Choose the updates: packages, archives or the plugin");
      if (SUCCEEDED(dialog->Show(static_cast<HWND>(window)))) {
        IShellItemArray* items = nullptr;
        DWORD count = 0;
        if (SUCCEEDED(dialog->GetResults(&items))) {
          items->GetCount(&count);
          for (DWORD i = 0; i < count; ++i) {
            IShellItem* item = nullptr;
            wchar_t* path = nullptr;
            if (FAILED(items->GetItemAt(i, &item))) continue;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
              chosen.emplace_back(path);
              CoTaskMemFree(path);
            }
            item->Release();
          }
          items->Release();
        }
      }
      dialog->Release();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    {
      std::lock_guard lock(g_mutex);
      g_progress.picking = false;
    }
    if (pick == Pick::kKey) {
      if (!chosen.empty()) TakeKey(chosen.front());
      return;
    }
    Install(std::move(chosen));
  }).detach();
#else
  (void)pick, (void)window;
#endif
}

void PrepareUserData() {
  try {
    LinkContent(g_layout.user);
    PlacePlugin();
  } catch (const std::exception& e) {
    REXLOG_ERROR("[Install] the user data could not be prepared: {}", e.what());
  }
}

bool PrepareServerData(const std::filesystem::path& user) {
  try {
    std::error_code ec;
    fs::create_directories(user, ec);
    LinkContent(user);
    return true;
  } catch (const std::exception& e) {
    REXLOG_ERROR("[Install] the server's user data could not be prepared: {}", e.what());
    return false;
  }
}

std::string CleanPlayerName(std::string_view name) {
  std::string out;
  for (char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_') out += c;
  }
  while (!out.empty() && out.front() == ' ') out.erase(out.begin());
  if (out.size() > 15) out.resize(15);
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string ChosenName(const std::string& given) {
  std::ifstream in(g_layout.root / "player.txt");
  std::string name, before;
  if (!std::getline(in, name)) return {};
  std::getline(in, before);
  for (std::string* s : {&name, &before}) {
    if (!s->empty() && s->back() == '\r') s->pop_back();
  }
  return given.empty() || given == before || given == name ? CleanPlayerName(name) : std::string();
}

#ifdef _WIN32
static std::wstring StarterPath() {
  std::wstring path(32768, L'\0');
  path.resize(std::min<size_t>(GetEnvironmentVariableW(L"BFBC2_STARTER", path.data(), DWORD(path.size())), path.size()));
  std::error_code ec;
  return !path.empty() && fs::is_regular_file(path, ec) ? path : std::wstring();
}

bool HasStarter() {
  static const bool there = !StarterPath().empty();
  return there;
}

bool OpenStarter() {
  const std::wstring path = StarterPath();
  if (path.empty()) return false;
  std::wstring line = L"\"" + path + L"\" --files";
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, fs::path(path).parent_path().c_str(), &start, &process)) return false;
  AllowSetForegroundWindow(process.dwProcessId);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}
#else
bool HasStarter() { return false; }
bool OpenStarter() { return false; }
#endif

namespace {
fs::path KeyFolder() { return g_layout.user / "plugins" / "454108A8"; }
fs::path KeyOf(const std::string& name) { return KeyFolder() / "keys" / ("player " + Lower(name) + ".key"); }

std::string IdFromName(const std::string& name) {
  const std::string lower = Lower(name);
  uint8_t hash[20] = {};
  Sha1(reinterpret_cast<const uint8_t*>(lower.data()), lower.size(), hash);
  std::string id = "0009";
  for (int i = 0; i < 6; ++i) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02X", hash[i]);
    id += hex;
  }
  return id;
}

// name, id: the one who played last first.
std::vector<std::pair<std::string, std::string>> ReadPlayers() {
  std::vector<std::pair<std::string, std::string>> out;
  std::ifstream in(g_layout.root / "players.txt");
  for (std::string line; std::getline(in, line) && out.size() < 64;) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t tab = line.find('\t');
    if (tab == std::string::npos || !tab || line.size() - tab != 17) continue;
    out.emplace_back(line.substr(0, tab), line.substr(tab + 1));
  }
  return out;
}

// A key for a player who has none: 128 random bits from Windows, as the 32 digits that the plugin reads. The one that
// the plugin would make itself hangs on nothing but the console's clock (its random numbers are always the same here).
void MakeKey() {
  std::error_code ec;
  const fs::path active = KeyFolder() / "console.key", fresh = KeyFolder() / "console.key.new";
  if (fs::exists(active, ec) || ec) return;
  std::array<uint8_t, 16> bits{};
  if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, bits.data(), ULONG(bits.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG))) return;
  std::string text;
  for (const uint8_t byte : bits) {
    char hex[3];
    std::snprintf(hex, sizeof(hex), "%02x", unsigned(byte));
    text += hex;
  }
  text += '\n';
  bool written = false;
  {
    std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
    out << text;
    written = bool(out.flush());
  }
  if (written) fs::rename(fresh, active, ec);
  if (!written || ec) {
    fs::remove(fresh, ec);
    REXLOG_ERROR("[Player] no key could be written; the online plugin makes one");
  } else {
    REXLOG_INFO("[Player] this name has a new key of its own");
  }
}

// console.key is the present player's; the others' wait in keys. Nothing is taken away before its copy is there.
void UseKey(const std::string& before, const std::string& name) {
  std::error_code ec;
  const fs::path active = KeyFolder() / "console.key";
  fs::create_directories(KeyFolder() / "keys", ec);
  if (fs::is_regular_file(active, ec) && !fs::copy_file(active, KeyOf(before), fs::copy_options::overwrite_existing, ec)) {
    REXLOG_ERROR("[Player] the key of the name before could not be kept; it stays in use: {}", ec.message());
    return;
  }
  if (fs::is_regular_file(KeyOf(name), ec)) {
    if (Lower(before) != Lower(name) || !fs::exists(active, ec)) {
      fs::copy_file(KeyOf(name), active, fs::copy_options::overwrite_existing, ec);
    }
  } else if (Lower(before) != Lower(name)) {
    fs::remove(active, ec);
  }
  MakeKey();
}

// The campaign and the settings go along with the player.
void CarrySave(const std::string& from, const std::string& to) {
  if (from == to) return;
  const fs::path save = fs::path("454108A8") / "00000001" / "PROF_SAVE" / "PROF_SAVE";
  const fs::path header = fs::path("454108A8") / "Headers" / "00000001" / "PROF_SAVE.header";
  std::error_code ec, none;
  const fs::path source = g_layout.user / from, target = g_layout.user / to;
  const auto newer = fs::last_write_time(source / save, ec);
  if (ec) return;
  const auto there = fs::last_write_time(target / save, none);
  if (!none && there >= newer) return;
  for (const fs::path& file : {header, save}) {
    if (!fs::is_regular_file(source / file, ec)) continue;
    fs::create_directories((target / file).parent_path(), ec);
    if (fs::exists(target / file, ec)) {
      const fs::path kept = g_layout.root / "save-backups" / to / file.filename();
      fs::create_directories(kept.parent_path(), ec);
      if (!fs::copy_file(target / file, kept, fs::copy_options::overwrite_existing, ec)) return;
    }
    if (!fs::copy_file(source / file, target / file, fs::copy_options::overwrite_existing, ec)) {
      REXLOG_ERROR("[Player] the save could not be taken along: {}", ec.message());
      return;
    }
  }
}
}  // namespace

std::string UsePlayer(const std::string& name, const std::string& given_id) {
  auto players = ReadPlayers();
  const std::string lower = Lower(name);
  const auto known = std::ranges::find_if(players, [&](const auto& p) { return Lower(p.first) == lower; });
  const std::string before = players.empty() ? name : players.front().first;
  const std::string before_id = players.empty() ? std::string() : players.front().second;
  std::string id = !given_id.empty() ? given_id
                   : known != players.end() ? known->second
                   : players.empty() ? ProfileIdFor(name) : IdFromName(name);
  if (given_id.empty() && !before_id.empty()) CarrySave(before_id, id);
  UseKey(before, name);
  if (known != players.end()) players.erase(known);
  players.insert(players.begin(), {name, id});
  std::error_code ec;
  fs::create_directories(g_layout.root, ec);
  std::ofstream out(g_layout.root / "players.txt", std::ios::trunc);
  for (const auto& [who, theirs] : players) out << who << '\t' << theirs << '\n';
  if (Lower(before) != lower) REXLOG_INFO("[Player] another name than last time: it plays online with its own profile id and key");
  return id;
}

std::vector<std::string> KnownPlayers() {
  std::vector<std::string> out;
  for (const auto& player : ReadPlayers()) out.push_back(player.first);
  return out;
}

bool HasKey(const std::string& name) {
  std::error_code ec;
  return fs::is_regular_file(KeyOf(name), ec);
}

bool ForgetPlayer(const std::string& name) {
  auto players = ReadPlayers();
  const auto known = std::ranges::find_if(players, [&](const auto& p) { return Lower(p.first) == Lower(name); });
  // The first one is who plays now.
  if (known == players.end() || known == players.begin()) return false;
  const std::string id = known->second;
  players.erase(known);
  const bool shared = std::ranges::any_of(players, [&](const auto& p) { return p.second == id; });
  std::error_code ec;
  const fs::path kept = g_layout.root / "save-backups" / "names" / CleanPlayerName(name);
  fs::create_directories(kept, ec);
  const auto keep = [&](const fs::path& from) {
    if (!fs::exists(from, ec)) return true;
    const fs::path to = kept / from.filename();
    fs::remove_all(to, ec);
    fs::rename(from, to, ec);
    if (ec) REXLOG_ERROR("[Player] {} could not be put away: {}", Utf8(from.filename()), ec.message());
    return !ec;
  };
  if (!keep(KeyOf(name))) return false;
  if (!shared && id.size() == 16) (void)keep(g_layout.user / id);
  std::ofstream out(g_layout.root / "players.txt", std::ios::trunc);
  for (const auto& [who, theirs] : players) out << who << '\t' << theirs << '\n';
  REXLOG_INFO("[Player] a name was taken off the list; its key and save are in save-backups");
  return bool(out.flush());
}

bool ChooseName(const std::string& name, const std::string& given) {
  std::error_code ec;
  fs::create_directories(g_layout.root, ec);
  std::ofstream out(g_layout.root / "player.txt", std::ios::trunc);
  out << name << '\n' << given << '\n';
  return bool(out.flush());
}

std::string ProfileIdFor(const std::string& name) {
  // The newest save there is.
  std::error_code ec, one;
  std::string id;
  fs::file_time_type newest{};
  for (fs::directory_iterator it(g_layout.user, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string folder = Utf8(it->path().filename());
    if (folder.size() != 16 || (!folder.starts_with("0009") && !folder.starts_with("B13E"))) continue;
    const fs::path save = it->path() / "454108A8" / "00000001" / "PROF_SAVE" / "PROF_SAVE";
    const auto time = fs::last_write_time(save, one);
    if (one || (!id.empty() && time <= newest)) continue;
    id = folder;
    newest = time;
  }
  if (!id.empty()) return id;
  return IdFromName(name);
}

}  // namespace bfbc2::install
