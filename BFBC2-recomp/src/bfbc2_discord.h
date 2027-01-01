#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <thread>

#include "bfbc2_json.h"
#include "bfbc2_online.h"

namespace bfbc2::discord {

inline std::string Activity(std::string_view details, std::string_view state, int64_t start) {
  std::string json = "{\"details\":" + JsonQuote(details);
  if (!state.empty()) json += ",\"state\":" + JsonQuote(state);
  return json + ",\"timestamps\":{\"start\":" + std::to_string(start) + "}}";
}

inline std::string GameActivity(int phase, bool loaded, bool campaign, std::string level,
                                std::span<const PrivateLevel> levels, int64_t start) {
  if (phase == 0) return Activity("Starting up", {}, start);
  if (phase == 1) return Activity("In the main menu", {}, start);
  if (!loaded) return Activity("Loading", {}, start);
  if (campaign) return Activity("Playing the campaign", {}, start);

  // Only publish a label from the installed map list, never a raw level path or server text.
  for (char& c : level) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
  const auto match = std::ranges::find(levels, level, &PrivateLevel::id);
  if (match == levels.end()) return Activity("Multiplayer", {}, start);
  return Activity(level.starts_with("ONS_") ? "Playing co-op" : "Multiplayer", match->label, start);
}

inline std::string SetActivity(uint32_t pid, uint64_t nonce, std::string_view activity) {
  return "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(pid) +
         ",\"activity\":" + (activity.empty() ? "null" : std::string(activity)) +
         "},\"nonce\":\"" + std::to_string(nonce) + "\"}";
}

// Discord's Windows IPC stream has two little-endian words before each payload.
enum Opcode : uint32_t { kHandshake, kFrame, kClose, kPing, kPong };
struct Header {
  uint32_t opcode, length;
};
static_assert(sizeof(Header) == 8);

inline std::string Frame(uint32_t opcode, std::string_view payload) {
  const Header header{opcode, uint32_t(payload.size())};
  std::string packet(reinterpret_cast<const char*>(&header), sizeof(header));
  packet.append(payload);
  return packet;
}

enum class ReadResult { kIncomplete, kComplete, kInvalid };
inline ReadResult ReadFrame(std::string& buffer, uint32_t& opcode, std::string& payload) {
  Header header;
  if (buffer.size() < sizeof(header)) return ReadResult::kIncomplete;
  std::memcpy(&header, buffer.data(), sizeof(header));
  if (header.length > 64 * 1024) return ReadResult::kInvalid;
  if (buffer.size() < sizeof(header) + header.length) return ReadResult::kIncomplete;
  opcode = header.opcode;
  payload.assign(buffer, sizeof(header), header.length);
  buffer.erase(0, sizeof(header) + header.length);
  return ReadResult::kComplete;
}

class Presence {
 public:
  void Update(const OnlineMode& online, double now);

 private:
  void Run(std::stop_token stop);
  int64_t start_ = 0;
  double next_update_ = 0;
  std::mutex mutex_;
  std::condition_variable_any wake_;
  std::string activity_;
  std::jthread worker_;  // stops and joins before the shared state is destroyed
};

}  // namespace bfbc2::discord
