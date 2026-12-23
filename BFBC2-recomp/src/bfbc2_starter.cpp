// BFBC2Remastered.exe as it is given to others: a program without any of the game in it (CMake target bfbc2_starter).
//
// The real bfbc2_recomp.exe and its DLLs are translated from the game's own programs, so they cannot be passed on. This
// one opens on the Game files page instead: the player chooses his disc image, updates and DLC, and the project's recipe
// (Launcher/setup.js, run with the node.exe that comes along) makes the game from them on his PC, once. From then on
// this program only starts the finished one. Beside it is the folder "data" with the recipe and the project's source
// (Make-Release.bat at the project's root puts it together).
//
// setup.js talks to it in lines on its output, the parts between tabs:
//   S <number> <of> <name>   a step begins        P <0 to 1, or -1> <what>   how far it is
//   L <words>                the log              E <words>   it failed      D   the game is ready
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include "bfbc2_form.h"
#include "bfbc2_game_font.h"
#include "bfbc2_game_text.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_ui_bridge.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

// What the menus' drawing asks of the game's side, which is not here: a letter of Windows' and no texts of the game's.
namespace bfbc2 {
UiBridge& GetUiBridge() {
  static UiBridge bridge;
  return bridge;
}
namespace game_font {
ImFont* Text() { return nullptr; }
ImFont* Title() { return nullptr; }
}  // namespace game_font
namespace game_text {
std::string Find(std::string_view) { return {}; }
}  // namespace game_text
}  // namespace bfbc2

namespace {
namespace fs = std::filesystem;
using namespace bfbc2;
using Clock = std::chrono::steady_clock;

std::string Narrow(const std::wstring& text) {
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr);
  std::string out(size_t(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size, nullptr, nullptr);
  return out;
}
std::wstring Wide(const std::string& text) {
  const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
  std::wstring out(size_t(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), size);
  return out;
}
std::string ReadText(const fs::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::ostringstream out;
  out << in.rdbuf();
  return out.str();
}
std::string Trimmed(std::string text) {
  while (!text.empty() && static_cast<unsigned char>(text.back()) <= ' ') text.pop_back();
  return text;
}
bool Exists(const fs::path& path) {
  std::error_code error;
  return fs::exists(path, error);
}

fs::path ProgramFolder() {
  std::wstring name(32768, L'\0');
  name.resize(GetModuleFileNameW(nullptr, name.data(), DWORD(name.size())));
  return fs::path(name).parent_path();
}

// ---- Where everything is

struct Folders {
  fs::path given;  // "data" as it came
  fs::path data;   // the one that is worked in: the same, or a short one on the same drive
  fs::path game() const { return data / "Games" / "bfbc2" / "app" / "bfbc2_recomp.exe"; }
};

// The tools that build the game take neither long paths nor letters outside of ASCII, and OneDrive would send all of it
// away.
bool GoodPlace(const fs::path& path) {
  const std::wstring text = path.wstring();
  return text.size() <= 32 && std::ranges::all_of(text, [](wchar_t c) { return c > L' ' && c < 127; }) &&
         text.find(L"OneDrive") == std::wstring::npos;
}

Folders FindFolders() {
  Folders f;
  f.given = ProgramFolder() / "data";
  f.data = f.given;
  if (!GoodPlace(f.given)) f.data = f.given.root_path() / "BFBC2-Remastered";
  return f;
}

// The source and the recipe in the folder that is worked in: copied when it is another one, or an older one.
bool BringSource(const Folders& f, std::string& why) {
  if (f.data == f.given) return true;
  const fs::path mark = fs::path("Setup") / "version.txt";
  if (Exists(f.data / mark) && ReadText(f.data / mark) == ReadText(f.given / mark)) return true;
  std::error_code error;
  fs::create_directories(f.data, error);
  for (const char* name : {"BFBC2-recomp", "Setup"}) {  // Setup last: its version says that all is there
    if (!error) fs::copy(f.given / name, f.data / name, fs::copy_options::recursive | fs::copy_options::overwrite_existing, error);
  }
  if (!error) return true;
  why = "The files could not be copied to " + Narrow(f.data.wstring()) + ": " + error.message();
  return false;
}

// Made from this version of the source.
bool Ready(const Folders& f) {
  const std::string made = Trimmed(ReadText(f.data / "Games" / "bfbc2" / "app" / "version.txt"));
  return Exists(f.game()) && !made.empty() && made == Trimmed(ReadText(f.given / "Setup" / "version.txt"));
}

// This program opens on its page. With --play, as the desktop shortcut has it, a game that is ready starts at once. The
// game's own Game files page starts this program with --files (by the variable, which names it), for an update that has
// a program of its own.
constexpr const wchar_t* kFilesOption = L"--files";
constexpr const wchar_t* kPlayOption = L"--play";
constexpr const wchar_t* kStarterVariable = L"BFBC2_STARTER";

bool AskedToPlay() {
  if (GetAsyncKeyState(VK_SHIFT) & 0x8000) return false;
  bool asked = false;
  int count = 0;
  if (LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count)) {
    for (int i = 1; i < count; ++i) asked |= std::wstring_view(arguments[i]) == kPlayOption;
    LocalFree(arguments);
  }
  return asked;
}

bool StartGame(const Folders& f) {
  std::wstring self(32768, L'\0');
  self.resize(GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())));
  SetEnvironmentVariableW(kStarterVariable, self.c_str());
  const fs::path game = f.game(), folder = game.parent_path();
  std::wstring line = L"\"" + game.wstring() + L"\"";
  // What this program was started with goes on to the game.
  int count = 0;
  if (LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &count)) {
    for (int i = 1; i < count; ++i) if (const std::wstring_view one = arguments[i]; one != kFilesOption && one != kPlayOption) line += L" \"" + std::wstring(arguments[i]) + L"\"";
    LocalFree(arguments);
  }
  STARTUPINFOW start{};
  start.cb = sizeof(start);
  PROCESS_INFORMATION process{};
  if (!CreateProcessW(game.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &start, &process)) return false;
  AllowSetForegroundWindow(process.dwProcessId);
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

// ---- The recipe, in a process of its own

class Recipe {
 public:
  struct View {
    bool running = false, failed = false, done = false;
    int step = 0, steps = 0;
    std::string name, doing, log, error;
    double part = -1;
  };
  ~Recipe() { Stop(); }

  void Start(const Folders& folders, const std::string& iso, const std::vector<std::string>& packages) {
    Stop();
    {
      std::lock_guard lock(mutex_);
      view_ = {};
      view_.running = true;
      view_.doing = "Starting";
    }
    stop_ = false;
    thread_ = std::thread([this, folders, iso, packages] { Run(folders, iso, packages); });
  }
  void Stop() {
    stop_ = true;
    {
      std::lock_guard lock(job_mutex_);
      if (job_) TerminateJobObject(job_, 1);
    }
    if (thread_.joinable()) thread_.join();
  }
  View Get() const {
    std::lock_guard lock(mutex_);
    return view_;
  }

 private:
  void Fail(std::string why) {
    std::lock_guard lock(mutex_);
    view_.running = false;
    if (!view_.failed) view_.error = std::move(why);
    view_.failed = true;
  }

  // The player's server in the background is the game's program too (bfbc2_host.cpp): while it runs, no new one can take
  // its place.
  void StopServer() {
    constexpr const wchar_t* kStopName = L"Local\\bfbc2-recomp-server-stop";
    for (int i = 0; i < 48 && !stop_; ++i) {
      HANDLE stop = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStopName);
      if (!stop) return;
      SetEvent(stop);
      CloseHandle(stop);
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
  }

  void Run(const Folders& f, const std::string& iso, const std::vector<std::string>& packages) {
    StopServer();
    if (std::string why; !BringSource(f, why)) return Fail(why);
    const fs::path node = f.data / "Setup" / "node.exe", script = f.data / "Setup" / "setup.js";
    if (stop_) return Fail(kStopped);
    if (!Exists(node) || !Exists(script)) return Fail("Files are missing. Unpack the whole zip again and start this program from there.");
    std::wstring line = L"\"" + node.wstring() + L"\" \"" + script.wstring() + L"\" \"" + f.data.wstring() + L"\" --pipe";
    if (!iso.empty()) line += L" --iso \"" + Wide(iso) + L"\"";
    if (!packages.empty()) line += L" --dlc";
    for (const std::string& package : packages) line += L" \"" + Wide(package) + L"\"";

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    if (!CreatePipe(&read, &write, &inherit, 0)) return Fail("The setup could not be started.");
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    HANDLE nothing = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
    // Everything that it starts ends with this program.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    STARTUPINFOW start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = nothing;
    start.hStdOutput = start.hStdError = write;
    PROCESS_INFORMATION process{};
    const BOOL made = CreateProcessW(node.c_str(), line.data(), nullptr, nullptr, TRUE,
                                     CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, f.data.c_str(), &start, &process);
    CloseHandle(write);
    CloseHandle(nothing);
    if (!made) {
      CloseHandle(read);
      CloseHandle(job);
      return Fail("The setup could not be started.");
    }
    AssignProcessToJobObject(job, process.hProcess);
    {
      std::lock_guard lock(job_mutex_);
      job_ = job;
      if (stop_) TerminateJobObject(job, 1);
    }
    ResumeThread(process.hThread);
    std::string rest;
    char buffer[4096];
    for (DWORD got = 0; ReadFile(read, buffer, sizeof(buffer), &got, nullptr) && got;) {
      rest.append(buffer, got);
      for (size_t end; (end = rest.find('\n')) != std::string::npos; rest.erase(0, end + 1)) Take(Trimmed(rest.substr(0, end)));
    }
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(read);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    {
      std::lock_guard lock(job_mutex_);
      job_ = nullptr;
      CloseHandle(job);
    }
    std::lock_guard lock(mutex_);
    view_.running = false;
    view_.done = view_.done && code == 0;
    if (!view_.done && !view_.failed) {
      view_.failed = true;
      view_.error = stop_ ? kStopped : "The setup ended before it was finished.";
    }
  }

  void Take(const std::string& line) {
    std::vector<std::string> parts;
    std::istringstream in(line);
    for (std::string part; std::getline(in, part, '\t');) parts.push_back(part);
    if (parts.empty()) return;
    const auto at = [&](size_t i) { return i < parts.size() ? parts[i] : std::string(); };
    std::lock_guard lock(mutex_);
    if (parts[0] == "S") {
      view_.step = std::atoi(at(1).c_str());
      view_.steps = std::atoi(at(2).c_str());
      view_.name = at(3);
      view_.doing.clear();
      view_.part = -1;
    } else if (parts[0] == "P") {
      view_.part = std::strtod(at(1).c_str(), nullptr);
      if (!at(2).empty()) view_.doing = at(2);
    } else if (parts[0] == "L") {
      if (!at(1).empty()) view_.log = at(1);
    } else if (parts[0] == "E") {
      view_.failed = true;
      view_.error = at(1);
    } else if (parts[0] == "D") {
      view_.done = true;
    }
  }

  static constexpr const char* kStopped = "It was stopped. It goes on from there the next time.";
  mutable std::mutex mutex_;
  std::mutex job_mutex_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  HANDLE job_ = nullptr;
  View view_;
};

// ---- Choosing files

std::vector<std::string> Choose(HWND window, const wchar_t* title, bool several, bool disc, bool folder = false) {
  std::vector<std::string> out;
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
  FILEOPENDIALOGOPTIONS options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | (several ? FOS_ALLOWMULTISELECT : 0) | (folder ? FOS_PICKFOLDERS : 0));
  dialog->SetTitle(title);
  const COMDLG_FILTERSPEC images[] = {{L"Disc image or default.xex", L"*.iso;*.xex"}, {L"All files", L"*.*"}};
  if (disc) dialog->SetFileTypes(2, images);
  if (SUCCEEDED(dialog->Show(window))) {
    IShellItemArray* items = nullptr;
    if (SUCCEEDED(dialog->GetResults(&items))) {
      DWORD count = 0;
      items->GetCount(&count);
      for (DWORD i = 0; i < count; ++i) {
        IShellItem* item = nullptr;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item))) {
          if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            out.push_back(Narrow(path));
            CoTaskMemFree(path);
          }
          item->Release();
        }
      }
      items->Release();
    }
  }
  dialog->Release();
  return out;
}

// "BFBC2 Remastered" on the desktop: straight into the game.
bool MakeShortcut() {
  std::wstring self(32768, L'\0');
  self.resize(GetModuleFileNameW(nullptr, self.data(), DWORD(self.size())));
  PWSTR desktop = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) return false;
  const fs::path file = fs::path(desktop) / "BFBC2 Remastered.lnk";
  CoTaskMemFree(desktop);
  IShellLinkW* link = nullptr;
  if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
  link->SetPath(self.c_str());
  link->SetWorkingDirectory(fs::path(self).parent_path().c_str());
  link->SetIconLocation(self.c_str(), 0);
  link->SetArguments(kPlayOption);
  link->SetDescription(L"Battlefield: Bad Company 2");
  IPersistFile* store = nullptr;
  bool made = false;
  if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&store)))) {
    made = SUCCEEDED(store->Save(file.c_str(), TRUE));
    store->Release();
  }
  link->Release();
  return made;
}

// This program was called bfbc2_recomp.exe before. Who unpacks a new version over an old one has both: the old one goes,
// and the shortcut on the desktop leads to this one.
void DropOldProgram() {
  const fs::path old = ProgramFolder() / "bfbc2_recomp.exe";
  std::error_code error;
  if (!fs::is_regular_file(old, error) || fs::file_size(old, error) > 8 * 1024 * 1024 || !Exists(ProgramFolder() / "data" / "Setup") ||
      !fs::remove(old, error)) {
    return;
  }
  PWSTR desktop = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_Desktop, 0, nullptr, &desktop))) return;
  const fs::path link = fs::path(desktop) / "BFBC2 Remastered.lnk";
  CoTaskMemFree(desktop);
  if (Exists(link)) (void)MakeShortcut();
}

std::string NameOf(const std::string& path) {
  const size_t slash = path.find_last_of("\\/");
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

// ---- What is installed (the folders and notes are the recipe's: Launcher/lib/dlc.js)

struct Installed {
  bool disc = false, update3 = false, title_update = false, plugin = false;
  std::string others;  // the names of further packs
  bool Online() const { return update3 && title_update && plugin; }
};

// A value of a small JSON file that Node wrote ("key": value), without its quotes.
std::string JsonValue(const std::string& text, const std::string& key) {
  size_t at = text.find("\"" + key + "\":");
  if (at == std::string::npos) return {};
  at = text.find_first_not_of(" ", at + key.size() + 3);
  if (at == std::string::npos) return {};
  if (text[at] != '"') return text.substr(at, text.find_first_of(",\r\n}", at) - at);
  const size_t end = text.find('"', at + 1);
  return end == std::string::npos ? std::string() : text.substr(at + 1, end - at - 1);
}

Installed LookAt(const Folders& f) {
  Installed out;
  const fs::path game = f.data / "Games" / "bfbc2";
  out.disc = !JsonValue(ReadText(game / "state.json"), "data").empty();
  out.plugin = Exists(game / "userdata" / "plugins" / "454108A8" / "psrestored-bfbc2.xex");
  std::error_code error;
  for (fs::directory_iterator it(game / "title-update", error), end; !error && it != end; it.increment(error)) {
    out.title_update |= Exists(it->path() / "game_03.xex");
  }
  error.clear();
  for (fs::directory_iterator it(game / "dlc", error), end; !error && it != end; it.increment(error)) {
    fs::path folder = it->path();
    if (folder.extension() != ".json") continue;
    const std::string note = ReadText(folder);
    if (!Exists(folder.replace_extension())) continue;
    if (JsonValue(note, "update") == "3") out.update3 = true;
    else if (const std::string name = JsonValue(note, "name"); !name.empty()) out.others += (out.others.empty() ? "" : ", ") + name;
  }
  // Map packs (bfbc2_map_packs.h)
  int maps = 0;
  error.clear();
  for (fs::directory_iterator it(game / "maps", error), end; !error && it != end; it.increment(error)) {
    std::error_code inside;
    for (fs::directory_iterator level(it->path() / "levels", inside), last; !inside && level != last; level.increment(inside)) maps += Exists(level->path() / "level-00.fbrb");
  }
  if (maps) out.others += (out.others.empty() ? "" : ", ") + std::to_string(maps) + " added maps";
  return out;
}

// ---- The page

class FilesPage {
 public:
  explicit FilesPage(Folders folders) : folders_(std::move(folders)) {
    // What was chosen the last time, for going on.
    std::istringstream in(ReadText(folders_.data / "Games" / "chosen.txt"));
    for (std::string line; std::getline(in, line);) {
      line = Trimmed(line);
      if (line.size() < 3) continue;
      std::string file = line.substr(2);
      if (!Exists(fs::path(Wide(file)))) continue;
      if (line[0] == 'I') iso_ = std::move(file);
      else if (line[0] == 'D') packages_.push_back(std::move(file));
    }
    Look();
    older_ = Exists(folders_.game());
    ready_ = Ready(folders_);
    runtime_there_ = HasRuntime();
    form_.Reset(ready_ ? "play" : have_.disc || !iso_.empty() ? "go" : "iso");
  }

  bool busy() const { return recipe_.Get().running; }
  bool start() const { return start_; }
  void Stop() { recipe_.Stop(); }
  void Tell(std::string text) { note_ = std::move(text); }

  void Draw(ImGuiIO& io, HWND window) {
    using namespace look;
    const Recipe::View run = recipe_.Get();
    const Stage s = StageOf(ImGui::GetBackgroundDrawList(), io.DisplaySize, 1);
    const Ink ink = InkOf(s);
    s.list->AddRectFilledMultiColor(ImVec2(0, 0), io.DisplaySize, IM_COL32(30, 32, 33, 255), IM_COL32(20, 21, 22, 255), IM_COL32(8, 8, 8, 255),
                                    IM_COL32(12, 12, 12, 255));
    Title(s, "BFBC2 REMASTERED", "GAME FILES", 700);
    form_.Begin(s, io, true);
    constexpr float w = 640, px = kLeft + w + 24, pw = kRight - px;
    const bool disc = have_.disc || !iso_.empty();

    // How it stands.
    const bool all = ready_ && runtime_there_ && have_.Online();
    std::string missing;
    for (const auto& [there, name] : {std::pair(have_.update3, "Update 3"), {have_.title_update, "Title Update 6"}, {have_.plugin, "the PS Restored plugin"}}) {
      if (!there) missing += (missing.empty() ? "" : ", ") + std::string(name);
    }
    const std::string note = !note_.empty()     ? note_
                             : run.running      ? "The game is being made from your files. You can use the PC meanwhile."
                             : all              ? "All good, ready to play: the campaign, multiplayer and the online servers."
                             : ready_ && !runtime_there_ ? "The game is ready. Install Microsoft's runtime at the right first."
                             : ready_           ? "Ready to play. Missing for online: " + missing + "."
                             : disc             ? older_ ? "Not ready yet: the game has to be brought up to date." : "Not ready yet: the game has to be made from your files."
                                                : "Choose your disc image (ISO). It has to be the European Limited Edition.";
    const ImU32 green = s.Color(130, 210, 100);
    s.Box(kLeft, 126, w, 40, all && !run.running && note_.empty() ? s.Color(70, 130, 50, 150) : s.Color(0, 0, 0, 130));
    s.Box(kLeft, 126, 4, 40, ready_ ? all ? green : ink.note : disc ? ink.orange : ink.red);
    Words(s, kLeft + 18, 126, w - 30, 40, note, ink.white, 'l', 17);

    // Every part of it.
    enum class Is { kGood, kChosen, kMissing, kExtra };
    float line = 174;
    const auto row = [&](const char* name, const char* kind, Is is, const std::string& state) {
      const ImU32 light = is == Is::kGood ? green : is == Is::kChosen ? ink.orange : is == Is::kMissing ? ink.red : s.Color(110, 110, 106);
      s.Box(kLeft, line, w, 34, s.Color(255, 255, 255, 14));
      s.Box(kLeft + 14, line + 12, 10, 10, light);
      Words(s, kLeft + 38, line, 226, 34, name, ink.white);
      Words(s, kLeft + 274, line, 100, 34, kind, ink.grey, 'l', 13);
      Words(s, kLeft + 376, line, w - 390, 34, state, is == Is::kGood ? s.Color(150, 214, 120) : is == Is::kExtra ? ink.grey : light, 'r', 15);
      line += 37;
    };
    const auto part_row = [&](const char* name, bool there, std::string_view named) {
      const bool chosen = Chosen(named);
      row(name, "FOR ONLINE", chosen ? Is::kChosen : there ? Is::kGood : Is::kMissing, chosen ? "CHOSEN" : there ? "INSTALLED" : "MISSING");
    };
    row("GAME DISC", "REQUIRED", !iso_.empty() ? Is::kChosen : have_.disc ? Is::kGood : Is::kMissing,
        !iso_.empty() ? NameOf(iso_) : have_.disc ? "INSTALLED" : "MISSING");
    part_row("MULTIPLAYER UPDATE 3", have_.update3, "454108A800000003");
    part_row("TITLE UPDATE 6", have_.title_update, "tu0000000");
    part_row("PS RESTORED PLUGIN", have_.plugin, "psrestored");
    row("OTHER DLC", "NOT NEEDED", have_.others.empty() ? Is::kExtra : Is::kGood, have_.others.empty() ? "NONE" : Upper(have_.others));
    row("THE GAME ITSELF", "", ready_ ? Is::kGood : run.running ? Is::kChosen : Is::kMissing,
        ready_ ? "READY" : run.running ? "BEING MADE" : older_ ? "NOT UP TO DATE" : "NOT MADE YET");

    float y = 406;
    if (!run.running) {
      constexpr float half = (w - 8) * 0.5f;
      if (form_.Button("iso", kLeft, y, half, disc ? "Choose another ISO" : "Choose the game's ISO", false, 'c', 42)) {
        if (const auto files = Choose(window, L"Bad Company 2, European Limited Edition disc", false, true); !files.empty()) {
          iso_ = files[0];
          note_.clear();
          form_.Choose("go");
        }
      }
      const std::string dlc = packages_.empty() ? "Choose updates and DLC" : "Updates and DLC: " + std::to_string(packages_.size()) + " chosen";
      if (form_.Button("dlc", kLeft + half + 8, y, half, dlc.c_str(), false, 'c', 42)) {
        if (auto files = Choose(window, L"Your updates, DLC packages and the PS Restored plugin (several with Ctrl)", true, false); !files.empty()) packages_ = std::move(files);
      }
      const char* make = ready_ ? "Add them to the game" : older_ ? "Bring the game up to date" : "Make the game ready";
      if (form_.Button("go", kLeft, y + 50, ready_ ? half : w, make, !disc || (ready_ && packages_.empty()), 'c', 46)) Go();
      if (ready_ && form_.Button("play", kLeft + half + 8, y + 50, half, "Start the game", !runtime_there_, 'c', 46)) start_ = true;
      y += 108;
      if (ready_) {
        // A pack of maps is a folder, which the files' dialog does not take. It needs no part of the game built again.
        if (form_.Button("maps", kLeft, y - 4, half, "Add a map pack (folder)", false, 'c', 36)) {
          if (const auto folders = Choose(window, L"The map pack's folder (pack_loose or pack_dlc)", false, false, true); !folders.empty()) {
            std::erase(packages_, folders[0]);
            packages_.push_back(folders[0]);
            note_ = "\"" + NameOf(folders[0]) + "\" is chosen. Press \"Add them to the game\".";
            form_.Choose("go");
          }
        }
        if (form_.Button("shortcut", kLeft + half + 8, y - 4, half, shortcut_ ? "The shortcut is on the desktop" : "Make a shortcut on the desktop", shortcut_, 'c', 36)) {
          shortcut_ = MakeShortcut();
          note_ = shortcut_ ? "" : "The shortcut could not be made.";
        }
        y += 42;
      }
      if (run.failed) {
        y += s.WriteWrapped(kLeft, y, w, run.error, 17, ink.red) + 10;
        s.WriteWrapped(kLeft, y, w, "Press the button again to go on from there. The whole log is in " + Narrow((folders_.data / "Games" / "bfbc2" / "logs").wstring()), 15, ink.grey);
      } else {
        const char* what = ready_ || older_ ? "Only what changed is built again. An update with a program of its own takes the longest, up to an hour. Your own files stay as they are."
                                            : "This is done once. The tools for it are downloaded and the game is built on this PC, which takes an hour or two and about 30 GB. After that the game starts from here at once. Your own files stay as they are.";
        s.WriteWrapped(kLeft, y, w, what, 16, ink.grey);
      }
    } else {
      s.Box(kLeft, y, w, 148, s.Color(0, 0, 0, 130));
      s.Box(kLeft, y, w, 2, ink.orange);
      Fit(s, kLeft + 18, y + 16, w - 120, Upper(run.name.empty() ? "Getting ready" : run.name), 21, ink.white);
      if (run.steps) Fit(s, kLeft + w - 118, y + 18, 100, std::to_string(run.step) + " OF " + std::to_string(run.steps), 16, ink.orange, 'r');
      Progress(s, kLeft + 18, y + 52, w - 36, float(run.part));
      const std::string much = run.part >= 0 ? std::to_string(int(run.part * 100)) + "%  " : std::string();
      Fit(s, kLeft + 18, y + 68, w - 36, much + run.doing, 16, ink.white);
      Fit(s, kLeft + 18, y + 92, w - 36, run.log, 14, ink.grey);
      const int gone = int(std::chrono::duration<double>(Clock::now() - began_).count());
      char clock[32];
      std::snprintf(clock, sizeof(clock), "%d:%02d:%02d", gone / 3600, gone / 60 % 60, gone % 60);
      Fit(s, kLeft + 18, y + 118, 200, clock, 16, ink.grey);
      if (form_.Button("stop", kLeft + w - 138, y + 112, 120, "Stop", false, 'c', 26)) recipe_.Stop();
    }

    // What to look for.
    s.Box(px, 126, pw, 486, s.Color(0, 0, 0, 90));
    s.Box(px, 126, pw, 2, ink.orange);
    float at = 142;
    const auto part = [&](const char* name, const char* about, const char* look_for) {
      s.Write(px + 16, at, name, 18, ink.orange);
      at += 26;
      at += s.WriteWrapped(px + 16, at, pw - 32, about, 16, ink.white) + 6;
      at += s.WriteWrapped(px + 16, at, pw - 32, look_for, 15, ink.grey) + 18;
    };
    part("GAME DISC", "The campaign, and what everything else builds on.", "The European Limited Edition disc for Xbox 360, as an .iso file.");
    at -= 14;
    at += s.WriteWrapped(px + 16, at, pw - 32, "The USA and Korea discs do not work.", 15, ink.red) + 18;
    part("MULTIPLAYER UPDATE 3", "All multiplayer maps and modes, Onslaught and Vietnam.", "The package 454108A800000003 (1.7 GB), often named VIP Map Pack 7.");
    part("TITLE UPDATE 6", "The newest multiplayer program. The online servers need it.", "The package tu00000007_00000000 (13 MB).");
    part("PS RESTORED PLUGIN", "Signs you in to the online servers.", "psrestored-bfbc2.xex, from their own site.");
    if (!runtime_there_) {
      if (form_.Button("runtime", px + 16, 562, pw - 32, "Get Microsoft's Visual C++ runtime", false, 'c', 36)) {
        ShellExecuteW(nullptr, L"open", L"https://aka.ms/vs/17/release/vc_redist.x64.exe", nullptr, nullptr, SW_SHOWNORMAL);
      }
      s.WriteWrapped(px + 16, 524, pw - 32, "The game needs this from Microsoft, and it is not on this PC yet:", 15, ink.note);
    }

    form_.End();

    if (run.done && !run.running && !was_done_) {
      was_done_ = ready_ = true;
      iso_.clear();
      packages_.clear();
      Remember();
      form_.Choose("play");
    }
    if (Clock::now() - looked_ > std::chrono::seconds(1)) Look();
    SetThreadExecutionState(ES_CONTINUOUS | (run.running ? ES_SYSTEM_REQUIRED : 0));  // the PC does not go to sleep over it
  }

 private:
  static bool HasRuntime() {
    wchar_t system[MAX_PATH];
    if (!GetSystemDirectoryW(system, MAX_PATH)) return true;
    return std::ranges::all_of(std::initializer_list<const wchar_t*>{L"vcruntime140.dll", L"vcruntime140_1.dll", L"msvcp140.dll"},
                               [&](const wchar_t* name) { return Exists(fs::path(system) / name); });
  }

  void Look() {
    looked_ = Clock::now();
    have_ = LookAt(folders_);
    runtime_there_ = HasRuntime();
  }

  // One of the chosen files is this part, by its name. (An archive is told apart only when it is unpacked.)
  bool Chosen(std::string_view named) const {
    return std::ranges::any_of(packages_, [&](const std::string& file) { return Lower(NameOf(file)).find(Lower(std::string(named))) != std::string::npos; });
  }
  static std::string Lower(std::string text) {
    for (char& c : text) c = char(std::tolower(static_cast<unsigned char>(c)));
    return text;
  }

  void Remember() const {
    std::error_code error;
    fs::create_directories(folders_.data / "Games", error);
    std::ofstream out(folders_.data / "Games" / "chosen.txt", std::ios::binary);
    if (!iso_.empty()) out << "I " << iso_ << "\n";
    for (const std::string& package : packages_) out << "D " << package << "\n";
  }

  void Go() {
    std::error_code error;
    const auto space = fs::space(folders_.data.root_path(), error);
    if (!error && !older_ && space.available < (30ull << 30)) {
      note_ = "About 30 GB of free space is needed on drive " + Narrow(folders_.data.root_name().wstring());
      return;
    }
    note_.clear();
    Remember();
    began_ = Clock::now();
    was_done_ = ready_ = false;
    recipe_.Start(folders_, iso_, packages_);
  }

  Folders folders_;
  Recipe recipe_;
  Form form_;
  std::string iso_, note_;
  std::vector<std::string> packages_;
  Clock::time_point began_ = Clock::now(), looked_ = began_;
  Installed have_;
  bool older_ = false, runtime_there_ = true, ready_ = false, was_done_ = false, start_ = false, shortcut_ = false;
};

// ---- The window

struct Screen {
  ID3D11Device* device = nullptr;
  ID3D11DeviceContext* context = nullptr;
  IDXGISwapChain* chain = nullptr;
  ID3D11RenderTargetView* target = nullptr;
  UINT width = 0, height = 0;  // the window's new size

  void Target() {
    ID3D11Texture2D* back = nullptr;
    if (SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&back)))) {
      device->CreateRenderTargetView(back, nullptr, &target);
      back->Release();
    }
  }
  void Drop() {
    if (target) target->Release();
    target = nullptr;
  }
  bool Open(HWND window) {
    DXGI_SWAP_CHAIN_DESC d{};
    d.BufferCount = 2;
    d.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    d.OutputWindow = window;
    d.SampleDesc.Count = 1;
    d.Windowed = TRUE;
    d.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    for (const D3D_DRIVER_TYPE type : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
      if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, 0, levels, 2, D3D11_SDK_VERSION, &d, &chain, &device, &got, &context))) {
        Target();
        return true;
      }
    }
    return false;
  }
} g_screen;

FilesPage* g_page = nullptr;

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM w, LPARAM l) {
  if (ImGui_ImplWin32_WndProcHandler(window, message, w, l)) return 1;
  switch (message) {
    case WM_SIZE:
      if (w != SIZE_MINIMIZED) g_screen.width = LOWORD(l), g_screen.height = HIWORD(l);
      return 0;
    case WM_SYSCOMMAND:
      if ((w & 0xFFF0) == SC_KEYMENU) return 0;
      break;
    case WM_CLOSE:
      if (g_page && g_page->busy() &&
          MessageBoxW(window, L"The game is not finished yet. Stop and close?\nIt goes on from there the next time.", L"BFBC2 Remastered",
                      MB_YESNO | MB_ICONQUESTION) != IDYES) {
        return 0;
      }
      DestroyWindow(window);
      return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    default: break;
  }
  return DefWindowProcW(window, message, w, l);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
  const Folders folders = FindFolders();
  // Straight into the game, unless Shift is held.
  if (AskedToPlay() && Ready(folders) && StartGame(folders)) return 0;

  if (HANDLE one = CreateMutexW(nullptr, TRUE, L"BFBC2RemasteredStarter"); one && GetLastError() == ERROR_ALREADY_EXISTS) {
    if (HWND other = FindWindowW(L"BFBC2RemasteredStarter", nullptr)) SetForegroundWindow(other);
    return 0;
  }
  (void)CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
  DropOldProgram();
  ImGui_ImplWin32_EnableDpiAwareness();
  const float scale = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY));
  WNDCLASSEXW c{};
  c.cbSize = sizeof(c);
  c.lpfnWndProc = WindowProc;
  c.hInstance = instance;
  c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
  c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  c.lpszClassName = L"BFBC2RemasteredStarter";
  RegisterClassExW(&c);
  RECT r{0, 0, LONG(1280 * scale), LONG(720 * scale)};
  AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
  const int w = std::min<int>(r.right - r.left, GetSystemMetrics(SM_CXSCREEN)), h = std::min<int>(r.bottom - r.top, GetSystemMetrics(SM_CYSCREEN));
  HWND window = CreateWindowW(c.lpszClassName, L"BFBC2 Remastered", WS_OVERLAPPEDWINDOW, (GetSystemMetrics(SM_CXSCREEN) - w) / 2,
                              (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h, nullptr, nullptr, instance, nullptr);
  if (!window || !g_screen.Open(window)) {
    MessageBoxW(nullptr, L"The window could not be opened: no Direct3D 11.", L"BFBC2 Remastered", MB_ICONERROR);
    return 1;
  }
  ShowWindow(window, SW_SHOWDEFAULT);
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.IniFilename = nullptr;
  // One of Windows' own letters.
  wchar_t fonts[MAX_PATH];
  if (const UINT size = GetWindowsDirectoryW(fonts, MAX_PATH); size) {
    for (const wchar_t* name : {L"seguisb.ttf", L"segoeui.ttf"}) {
      const fs::path file = fs::path(fonts) / "Fonts" / name;
      if (Exists(file) && io.Fonts->AddFontFromFileTTF(Narrow(file.wstring()).c_str(), 20)) break;
    }
  }
  ImGui_ImplWin32_Init(window);
  ImGui_ImplDX11_Init(g_screen.device, g_screen.context);

  bool start = false;
  {
    FilesPage page(folders);
    g_page = &page;
    if (!Exists(folders.given / "Setup" / "setup.js")) page.Tell("The folder \"data\" is missing. Unpack the whole zip and start this program from there.");
    for (bool on = true; on;) {
      for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
        if (message.message == WM_QUIT) on = false;
      }
      if (!on) break;
      if (IsIconic(window)) {
        Sleep(100);
        continue;
      }
      if (g_screen.width) {
        g_screen.Drop();
        g_screen.chain->ResizeBuffers(0, g_screen.width, g_screen.height, DXGI_FORMAT_UNKNOWN, 0);
        g_screen.width = g_screen.height = 0;
        g_screen.Target();
      }
      ImGui_ImplDX11_NewFrame();
      ImGui_ImplWin32_NewFrame();
      ImGui::NewFrame();
      page.Draw(io, window);
      ImGui::Render();
      constexpr float black[4] = {0, 0, 0, 1};
      g_screen.context->OMSetRenderTargets(1, &g_screen.target, nullptr);
      if (g_screen.target) g_screen.context->ClearRenderTargetView(g_screen.target, black);
      ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
      if (g_screen.chain->Present(1, 0) == DXGI_STATUS_OCCLUDED) Sleep(50);
      if (page.start()) start = true;
      if (page.start()) break;
    }
    g_page = nullptr;
    page.Stop();
  }
  ImGui_ImplDX11_Shutdown();
  ImGui_ImplWin32_Shutdown();
  ImGui::DestroyContext();
  g_screen.Drop();
  if (IsWindow(window)) DestroyWindow(window);
  if (start && !StartGame(folders)) MessageBoxW(nullptr, L"The game could not be started.", L"BFBC2 Remastered", MB_ICONERROR);
  return 0;
}
