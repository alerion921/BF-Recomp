#include "bfbc2_discord.h"

#include <chrono>
#include <ctime>
#include <system_error>

#include <rex/cvar.h>
#include <rex/logging.h>

#include "bfbc2_host.h"
#include "bfbc2_ui_bridge.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

REXCVAR_DEFINE_BOOL(discord_rich_presence, true, "BFBC2/Online",
                    "Show game activity, mode, map and elapsed time in the Discord desktop app");

namespace bfbc2::discord {
namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
constexpr std::string_view kHello = R"({"v":1,"client_id":"1588576616563474504"})";

bool Send(HANDLE pipe, uint32_t opcode, std::string_view payload) {
  const auto packet = Frame(opcode, payload);
  DWORD written = 0;
  return WriteFile(pipe, packet.data(), DWORD(packet.size()), &written, nullptr) && written == packet.size();
}

HANDLE Connect() {
  for (int i = 0; i < 10; ++i) {
    const auto path = LR"(\\?\pipe\discord-ipc-)" + std::to_wstring(i);
    HANDLE pipe = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr);
    if (pipe == INVALID_HANDLE_VALUE) continue;
    DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
    if (SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr) && Send(pipe, kHandshake, kHello)) return pipe;
    CloseHandle(pipe);
  }
  return INVALID_HANDLE_VALUE;
}

bool Receive(HANDLE pipe, std::string& buffer, bool& ready) {
  char bytes[8192];
  DWORD size = 0;
  if (!ReadFile(pipe, bytes, sizeof(bytes), &size, nullptr)) return GetLastError() == ERROR_NO_DATA;
  buffer.append(bytes, size);
  for (;;) {
    uint32_t opcode;
    std::string payload;
    const auto result = ReadFrame(buffer, opcode, payload);
    if (result == ReadResult::kIncomplete) return true;
    if (result == ReadResult::kInvalid || opcode == kClose) return false;
    if (opcode == kPing) {
      if (!Send(pipe, kPong, payload)) return false;
    } else if (opcode == kFrame) {
      JsonReader reader{payload};
      const Json message = reader.Read();
      if (reader.bad || message.kind != Json::kObject) return false;
      const auto& event = message["evt"].text;
      if (event == "ERROR") {
        REXLOG_WARN("[Discord] Rich Presence rejected (code {})", message["data"]["code"].Int());
        return false;
      }
      if (event == "READY") ready = true;
    }
  }
}

}  // namespace

void Presence::Update(const OnlineMode& online, double now) {
  if (!REXCVAR_GET(discord_rich_presence) || host::ServerMode()) {
    if (!start_) return;
    start_ = 0;
    {
      std::lock_guard lock(mutex_);
      activity_.clear();
    }
    wake_.notify_one();
    return;
  }
  if (start_ && now < next_update_) return;
  next_update_ = now + 1;
  const int phase = rex::cvar::Query<int32_t>("client_phase");
  auto& bridge = GetUiBridge();
  std::span<const PrivateLevel> levels;
  char level[sizeof(bridge.loading_level)]{};
  if (phase == 2) {
    levels = online.private_levels();
    if (bridge.loading_lock.test_and_set(std::memory_order_acquire)) return;
    std::memcpy(level, bridge.loading_level, sizeof(level) - 1);
    bridge.loading_lock.clear(std::memory_order_release);
  }
  // The disc-only campaign has frame timing but no TU6 menu or HUD hooks.
  const bool disc = phase == 2 && !bridge.updates.load() && levels.empty();
  if (!start_) start_ = std::time(nullptr);
  auto activity = GameActivity(phase, disc || bridge.level_there.load(), disc || bridge.campaign.load(),
                               level, levels, start_);
  {
    std::lock_guard lock(mutex_);
    if (activity_ == activity && worker_.joinable()) return;
    activity_ = std::move(activity);
  }
  wake_.notify_one();
  if (!worker_.joinable()) {
    try {
      worker_ = std::jthread([this](std::stop_token stop) { Run(stop); });
    } catch (const std::system_error& error) {
      REXLOG_WARN("[Discord] Could not start Rich Presence: {}", error.what());
      next_update_ = now + 30;
    }
  }
}

void Presence::Run(std::stop_token stop) {
  // Only the worker touches the pipe. Opt-out interrupts both polling and reconnect waits.
  const auto wait = [&](auto delay) {
    std::unique_lock lock(mutex_);
    wake_.wait_for(lock, stop, delay, [this] { return activity_.empty(); });
  };
  const auto pid = GetCurrentProcessId();
  uint64_t nonce = 0;
  while (!stop.stop_requested()) {
    {
      std::unique_lock lock(mutex_);
      if (!wake_.wait(lock, stop, [this] { return !activity_.empty(); })) return;
    }
    HANDLE pipe = Connect();
    if (pipe != INVALID_HANDLE_VALUE) {
      bool ready = false;
      std::string buffer, sent;
      const auto deadline = Clock::now() + 10s;
      Clock::time_point next{};
      while (!stop.stop_requested() && Receive(pipe, buffer, ready)) {
        const auto now = Clock::now();
        if (!ready && now >= deadline) break;
        std::string wanted;
        {
          std::lock_guard lock(mutex_);
          if (activity_.empty()) break;
          if (ready && now >= next && activity_ != sent) wanted = activity_;
        }
        if (!wanted.empty() && !stop.stop_requested()) {
          if (!Send(pipe, kFrame, SetActivity(pid, ++nonce, wanted))) break;
          sent = std::move(wanted);
          next = now + 5s;
        }
        wait(500ms);
      }
      if (!sent.empty()) Send(pipe, kFrame, SetActivity(pid, ++nonce, {}));
      CloseHandle(pipe);
    }
    wait(15s);
  }
}

}  // namespace bfbc2::discord
