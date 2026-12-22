// Compiled into Game and GameDlc. Ambient rain and snow control
// (bfbc2.bfbc2_precipitation; launcher and F1: Effects > Weather).
//
// Every emitter template wrapper is looked up by name at 0x82f70088 (TU6).
// The wrapper keeps its definition at +4 and the definition's Name string at
// +0xb8; Bfbc2EmitterLookup tags wrappers whose definition name is an ambient
// snow or rain emitter.
//
// An emitter's byte +0xd0 bit 0x20 is its spawning flag: render/simulation
// 0x82f707d8 tests it at 0x82f70898 and skips spawning when it is clear, while
// the game clears it itself when an emitter expires. When precipitation is
// off, Bfbc2EmitterCreated and Bfbc2EmitterUpdate clear the bit on tagged
// emitters, and Bfbc2EmitterRender clears it in the loaded render flags. The
// game still updates and cleans up the emitter normally; particles already in
// the air finish their lifetime. The game state is otherwise untouched.
#include "bfbc2_recomp_init.h"

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

#include "bfbc2_settings_access.h"

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>

namespace {
std::mutex g_mutex;
std::unordered_set<uint32_t> g_precipitation;
std::unordered_set<uint32_t> g_other;

bool AmbientPrecipitationName(uint32_t definition) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !definition) return false;
  const auto pointer = memory->Load<rex::be_u32>(definition + 0xb8);
  if (!pointer || !*pointer) return false;

  std::string name;
  name.reserve(96);
  bool terminated = false;
  const uint32_t address = static_cast<uint32_t>(*pointer);
  for (uint32_t i = 0; i < 240 && address <= UINT32_MAX - i; ++i) {
    const auto byte = memory->Load<uint8_t>(address + i);
    if (!byte) return false;
    if (*byte == 0) {
      terminated = true;
      break;
    }
    char c = static_cast<char>(*byte);
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    name.push_back(c);
  }
  if (!terminated || name.empty()) return false;

  const size_t slash = name.rfind('/');
  const std::string_view base =
      slash == std::string::npos ? std::string_view(name) : std::string_view(name).substr(slash + 1);
  const bool ambient =
      name.find("/ambient/") != std::string::npos || base.starts_with("em_amb_");
  if (!ambient) return false;
  if (name.find("cutscene") != std::string::npos || name.find("satcrash") != std::string::npos ||
      name.find("impact") != std::string::npos || name.find("destruction") != std::string::npos) {
    return false;
  }
  return base.find("_snow") != std::string_view::npos ||
         base.find("_rain") != std::string_view::npos;
}

void RememberWrapper(uint32_t wrapper, uint32_t definition) {
  if (!wrapper || !definition) return;
  {
    std::lock_guard lock(g_mutex);
    if (g_precipitation.contains(wrapper) || g_other.contains(wrapper)) return;
  }
  const bool precipitation = AmbientPrecipitationName(definition);
  std::lock_guard lock(g_mutex);
  (precipitation ? g_precipitation : g_other).insert(wrapper);
}

bool IsPrecipitation(uint32_t wrapper) {
  if (!wrapper) return false;
  std::lock_guard lock(g_mutex);
  return g_precipitation.contains(wrapper);
}

bool PrecipitationDisabled() {
  return bfbc2::ReadSetting<std::string>("bfbc2.bfbc2_precipitation", std::string("on")) == "off";
}

void ClearSpawnFlag(uint32_t emitter) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !emitter) return;
  auto span = memory->GetWritableSpan(emitter + 0xd0, 1);
  if (!span) return;
  uint8_t flags = static_cast<uint8_t>(span->data()[0]);
  flags = static_cast<uint8_t>(flags & ~0x20u);
  span->data()[0] = static_cast<std::byte>(flags);
}

uint32_t EmitterWrapper(uint32_t emitter) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || !emitter) return 0;
  const auto wrapper = memory->Load<rex::be_u32>(emitter + 0x150);
  return wrapper ? static_cast<uint32_t>(*wrapper) : 0;
}
}  // namespace

// r3: wrapper (cached or new), r29: definition whose Name is read.
void Bfbc2EmitterLookup(PPCRegister& wrapper, PPCRegister& definition) {
  RememberWrapper(wrapper.u32, definition.u32);
}

// r3: new emitter returned by the factory, r29: its wrapper.
void Bfbc2EmitterCreated(PPCRegister& emitter, PPCRegister& wrapper) {
  if (!PrecipitationDisabled() || !IsPrecipitation(wrapper.u32)) return;
  ClearSpawnFlag(emitter.u32);
}

// r3: emitter, r9: wrapper just loaded from emitter+0x150.
void Bfbc2EmitterUpdate(PPCRegister& emitter, PPCRegister& wrapper) {
  if (!PrecipitationDisabled() || !IsPrecipitation(wrapper.u32)) return;
  ClearSpawnFlag(emitter.u32);
}

// r6: emitter+0xd0 flags just loaded, r24: emitter.
void Bfbc2EmitterRender(PPCRegister& flags, PPCRegister& emitter) {
  if (!PrecipitationDisabled()) return;
  if (!IsPrecipitation(EmitterWrapper(emitter.u32))) return;
  flags.u64 &= ~uint64_t{0x20};
}
