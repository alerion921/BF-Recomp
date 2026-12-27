// BFBC2Remastered.exe for the workspace and release ZIPs: a program without any of the game in it (CMake target bfbc2_starter).
//
// The real bfbc2_recomp.exe and its DLLs are translated from the game's own programs, so they cannot be passed on. This
// one queues the disc, updates, DLC and map folders for Launcher/setup.js. After installation the library can start
// the game or apply changes. Adding map folders alone to a current build skips recompilation. Beside it is the folder "data" with the recipe and the project's source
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
  bool workspace = false;
  fs::path setup() const { return data / (workspace ? "Launcher" : "Setup") / "setup.js"; }
  fs::path node() const { return workspace ? data / "Tools" / "node" / "node.exe" : data / "Setup" / "node.exe"; }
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
  const auto root = ProgramFolder();
  if (Exists(root / "Launcher" / "setup.js") && Exists(root / "BFBC2-recomp" / "CMakeLists.txt")) {
    f.workspace = true;
    f.given = f.data = root;
    return f;
  }
  f.given = root / "data";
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
  if (f.workspace) return Exists(f.game()) && !Exists(f.data / "Games" / "bfbc2" / "build.pending");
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

  void Start(const Folders& folders, const std::string& iso, const std::vector<std::string>& packages, const std::vector<std::string>& maps) {
    Stop();
    {
      std::lock_guard lock(mutex_);
      view_ = {};
      view_.running = true;
      view_.doing = "Starting";
    }
    stop_ = false;
    thread_ = std::thread([this, folders, iso, packages, maps] { Run(folders, iso, packages, maps); });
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

  void Run(const Folders& f, const std::string& iso, const std::vector<std::string>& packages, const std::vector<std::string>& maps) {
    StopServer();
    if (std::string why; !BringSource(f, why)) return Fail(why);
    const fs::path node = f.node(), script = f.setup();
    if (stop_) return Fail(kStopped);
    if (!Exists(node) || !Exists(script)) return Fail(f.workspace ? "Run Build-Launcher.bat to restore the build tools." : "Files are missing. Unpack the whole zip again and start this program from there.");
    std::wstring line = L"\"" + node.wstring() + L"\" \"" + script.wstring() + L"\" \"" + f.data.wstring() + L"\" --pipe";
    if (!iso.empty()) line += L" --iso \"" + Wide(iso) + L"\"";
    if (!packages.empty()) line += L" --dlc";
    for (const std::string& package : packages) line += L" \"" + Wide(package) + L"\"";

    if (!maps.empty()) line += L" --maps";
    for (const auto& folder : maps) line += L" \"" + Wide(folder) + L"\"";
    if (line.size() >= 32767) return Fail("Too many paths selected. Install fewer packages at a time.");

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
  dialog->SetOptions(options | FOS_FORCEFILESYSTEM | (folder ? FOS_PATHMUSTEXIST : FOS_FILEMUSTEXIST) | (several ? FOS_ALLOWMULTISELECT : 0) | (folder ? FOS_PICKFOLDERS : 0));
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
  int extras = 0, maps = 0;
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
  out.disc = (f.workspace && Exists(game / "files" / "default.xex")) || !JsonValue(ReadText(game / "state.json"), "data").empty();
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
    else ++out.extras;
  }
  // Map packs (bfbc2_map_packs.h)
  error.clear();
  for (fs::directory_iterator it(game / "maps", error), end; !error && it != end; it.increment(error)) {
    if (it->path().filename().wstring().starts_with(L".") || Exists(it->path() / "off")) continue;
    std::error_code inside;
    for (fs::directory_iterator level(it->path() / "levels", inside), last; !inside && level != last; level.increment(inside)) out.maps += Exists(level->path() / "level-00.fbrb") && Exists(level->path() / "loader-00.fbrb");
  }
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
      else if (line[0] == 'M') maps_.push_back(std::move(file));
      else if (line[0] == 'D') {
        std::error_code ec;
        auto& queue = fs::is_directory(Wide(file), ec) ? maps_ : packages_;
        queue.push_back(std::move(file));
      }
    }
    Look();
    form_.Reset(ready_ && !Pending() ? "play" : have_.disc || !iso_.empty() ? "go" : "iso");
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
    if (run.done && !run.running && !was_done_) {
      was_done_ = true;
      iso_.clear();
      packages_.clear();
      maps_.clear();
      Remember();
      Look();
      note_ = ready_ ? "Installation complete." : "Setup finished but the game is missing. Check the log.";
      form_.Reset(ready_ ? "play" : "go");
    }
    if (!run.running && Clock::now() - looked_ > std::chrono::seconds(1)) Look();
    const auto green = s.Color(146, 214, 134);
    const auto muted = s.Color(176, 184, 187);
    const auto panel = s.Color(255, 255, 255, 13);
    const bool disc = have_.disc || !iso_.empty();
    const bool pending = Pending();
    const bool maps_only = ready_ && iso_.empty() && packages_.empty() && !maps_.empty();
    Title(s, "BFBC2 REMASTERED", run.running ? "INSTALLING" : folders_.workspace ? "WORKSPACE" : ready_ ? "GAME LIBRARY" : "GAME SETUP", 760);
    Fit(s, 780, 73, kRight - 780, run.running ? "SETUP IN PROGRESS" : ready_ && runtime_there_ ? "READY TO PLAY" :
        older_ ? "UPDATE REQUIRED" : "FIRST INSTALL", 17, ready_ && runtime_there_ ? green : ink.orange, 'r');
    s.Box(kLeft, 125, kRight - kLeft, 1, s.Color(255, 255, 255, 46));
    form_.Begin(s, io, true);
    if (run.running) {
      s.Box(kLeft, 204, kRight - kLeft, 258, panel);
      Fit(s, 96, 236, 860, Upper(run.name.empty() ? "Preparing files" : run.name), 26, ink.white);
      if (run.steps) Fit(s, 966, 240, 218, "STEP " + std::to_string(run.step) + " / " + std::to_string(run.steps), 17, ink.orange, 'r');
      Progress(s, 96, 294, 1088, float(run.part));
      Fit(s, 96, 330, 1088, (run.part >= 0 ? std::to_string(int(run.part * 100)) + "%    " : "") + run.doing, 18, ink.white);
      Fit(s, 96, 367, 1088, run.log, 15, muted);
      const int gone = int(std::chrono::duration<double>(Clock::now() - began_).count());
      Fit(s, 96, 412, 900, "Elapsed   " + std::to_string(gone / 60) + " min " + std::to_string(gone % 60) + " sec", 16, muted);
      if (form_.Button("stop", kRight - 170, 500, 170, "Stop setup", false, 'c', 40)) recipe_.Stop();
    } else {
      constexpr float w = 696, x = kLeft + w + 28, right = kRight - x;
      s.Write(kLeft, 152, "INSTALL SOURCES", 16, muted);
      const auto source = [&](float y, const char* num, const char* title, const std::string& detail,
                              const char* id, const char* label, bool chosen) {
        s.Box(kLeft, y, w, 90, panel);
        s.Box(kLeft, y, 3, 90, chosen ? ink.orange : s.Color(255, 255, 255, 38));
        s.Write(kLeft + 20, y + 20, num, 18, ink.orange);
        s.Write(kLeft + 64, y + 16, title, 21, ink.white);
        Fit(s, kLeft + 64, y + 49, w - 278, detail, 16, chosen ? ink.orange : muted);
        return form_.Button(id, kLeft + w - 196, y + 24, 178, label, false, 'c', 42);
      };
      if (source(186, "01", "Base game", !iso_.empty() ? NameOf(iso_) : have_.disc ? "Disc installed" : "European Limited Edition for Xbox 360",
                 "iso", disc ? "Change disc" : "Choose ISO", !iso_.empty())) {
        const auto files = Choose(window, L"Choose the European Limited Edition ISO or default.xex", false, true);
        if (!files.empty()) { iso_ = files.front(); Changed(); }
      }
      if (source(288, "02", "Updates & DLC", packages_.empty() ? "Update 3, Title Update 6, DLC or online plugin" :
                 std::to_string(packages_.size()) + " files selected", "dlc", "Add files", !packages_.empty())) {
        Add(packages_, Choose(window, L"Select updates, DLC, archives or the PS Restored plugin", true, false));
      }
      if (source(390, "03", "Map packs", maps_.empty() ? "Optional. Requires Multiplayer Update 3." :
                 std::to_string(maps_.size()) + " folders selected", "maps", "Add folders", !maps_.empty())) {
        Add(maps_, Choose(window, L"Select map pack folders (pack_loose or pack_dlc)", true, false, true));
      }
      s.Write(x, 152, pending ? "INSTALL QUEUE" : "INSTALLED CONTENT", 16, muted);
      s.Box(x, 186, right, 294, s.Color(0, 0, 0, 88));
      if (pending) {
        const int first = iso_.empty() ? 0 : 1;
        const int split = first + int(packages_.size()), count = split + int(maps_.size());
        selected_ = std::clamp(selected_, 0, count - 1);
        form_.Table("queue", x + 10, 196, right - 20, 220, count, selected_, [&](int i, float tx, float ty, float tw, bool, ImU32 color) {
          Fit(s, tx + 8, ty + 9, 56, i < first ? "DISC" : i < split ? "DLC" : "MAPS", 13, color);
          const auto& file = i < first ? iso_ : i < split ? packages_[i - first] : maps_[i - split];
          Fit(s, tx + 68, ty + 7, tw - 82, NameOf(file), 16, color);
        }, false, 36);
        if (form_.Button("remove", x + 12, 428, right - 24, "Remove selected", false, 'c', 38)) {
          if (selected_ < first) iso_.clear();
          else if (selected_ < split) packages_.erase(packages_.begin() + (selected_ - first));
          else maps_.erase(maps_.begin() + (selected_ - split));
          Changed();
        }
      } else {
        float y = 202;
        const auto status = [&](const char* label, bool ok, const std::string& value) {
          Words(s, x + 18, y, 235, 42, label, ink.white, 'l', 17);
          Words(s, x + 256, y, right - 274, 42, value, ok ? green : muted, 'r', 15);
          y += 43;
        };
        status("Base game", have_.disc, have_.disc ? "Installed" : "Required");
        status("Multiplayer Update 3", have_.update3, have_.update3 ? "Installed" : "For maps");
        status("Title Update 6", have_.title_update, have_.title_update ? "Installed" : "Multiplayer");
        status("PS Restored", have_.plugin, have_.plugin ? "Installed" : "Online only");
        status("Additional DLC", have_.extras > 0, std::to_string(have_.extras));
        status("Extra maps", have_.maps > 0, std::to_string(have_.maps));
      }
      const bool needs_update = !maps_.empty() && !have_.update3 && packages_.empty();
      const std::string hint = !note_.empty() ? note_ : run.failed && !edited_ ? run.error :
          !disc ? "Choose your disc first. You can queue updates and map packs before installing." :
          needs_update ? "Add Multiplayer Update 3 to install these maps." :
          maps_only ? "The selected maps will be installed without rebuilding the game." :
          !older_ ? "Allow about 30 GB and 1-2 hours for the first build. Setup downloads the tools automatically." :
          pending ? "Check your queue, then apply all changes together." :
          !ready_ ? "Update the game to use the latest version." :
          !runtime_there_ ? "Install the Microsoft Visual C++ runtime to play." :
          folders_.workspace ? "Play starts your current build. Choose Build changes after editing game source." :
          have_.Online() ? "Campaign and online multiplayer are ready." : "You can add multiplayer files at any time.";
      s.list->PushClipRect(s.At(kLeft, 496), s.At(kRight, 566), true);
      s.WriteWrapped(kLeft, 504, kRight - kLeft, hint, 18, (run.failed && !edited_) || needs_update ? ink.red : ink.white);
      s.list->PopClipRect();
      if (ready_ && !pending && runtime_there_) {
        const float playWidth = folders_.workspace ? w - 268 : w;
        if (form_.Button("play", kLeft, 576, playWidth, "Play", false, 'c', 54)) start_ = true;
        if (folders_.workspace && form_.Button("build", kLeft + playWidth + 12, 576, 256, "Build changes", !disc, 'c', 54)) Go();
      } else if (ready_ && !pending) {
        if (form_.Button("runtime", kLeft, 576, w, "Get Visual C++ runtime", false, 'c', 54))
          ShellExecuteW(nullptr, L"open", L"https://aka.ms/vs/17/release/vc_redist.x64.exe", nullptr, nullptr, SW_SHOWNORMAL);
      } else if (form_.Button("go", kLeft, 576, w, maps_only ? "Install maps" : ready_ ? "Apply changes" : older_ ? "Update game" : "Install game",
                              !disc || needs_update, 'c', 54)) Go();
      if (run.failed) {
        if (form_.Button("logs", x, 576, right, "Open setup logs", false, 'c', 54))
          ShellExecuteW(nullptr, L"open", (folders_.data / "Games" / "bfbc2" / "logs").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      } else if (ready_ && form_.Button("shortcut", x, 576, right, shortcut_ ? "Shortcut created" : "Create desktop shortcut", shortcut_, 'c', 54)) {
        shortcut_ = MakeShortcut();
        if (!shortcut_) note_ = "Could not create the shortcut.";
      }
      Fit(s, kLeft, 661, kRight - kLeft, Narrow(folders_.data.wstring()), 15, muted);
    }
    form_.End();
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
    ready_ = Ready(folders_);
    older_ = Exists(folders_.game());
    runtime_there_ = HasRuntime();
  }

  bool Pending() const { return !iso_.empty() || !packages_.empty() || !maps_.empty(); }

  void Changed() {
    edited_ = true;
    note_.clear();
    Remember();
  }

  void Add(std::vector<std::string>& queue, const std::vector<std::string>& files) {
    if (files.empty()) return;
    for (const auto& file : files) {
      if (std::ranges::none_of(queue, [&](const auto& item) { return Lower(item) == Lower(file); })) queue.push_back(file);
    }
    selected_ = int(!iso_.empty()) + int(packages_.size()) + (&queue == &maps_ ? int(maps_.size()) : 0) - 1;
    Changed();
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
    for (const auto& folder : maps_) out << "M " << folder << "\n";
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
    was_done_ = edited_ = false;
    recipe_.Start(folders_, iso_, packages_, maps_);
  }

  Folders folders_;
  Recipe recipe_;
  Form form_;
  std::string iso_, note_;
  std::vector<std::string> packages_, maps_;
  int selected_ = 0;
  bool edited_ = false;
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
  if (!folders.workspace) DropOldProgram();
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
    if (!folders.workspace && !Exists(folders.given / "Setup" / "setup.js")) page.Tell("The folder \"data\" is missing. Unpack the whole zip and start this program from there.");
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
