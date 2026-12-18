// DLC 83200e28: the client sends a Frostbite string followed by an
// XUID and a fixed 16-byte name. Local games can send an empty string,
// which makes the listen server generate "Player" plus a slot number.
#include "bfbc2_recomp_init.h"

#include <algorithm>
#include <cstring>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>
#include <rex/memory.h>
#include <rex/runtime.h>
#include <rex/system/xmemory.h>

namespace {
// sub_82BF3DB8 reserves 208 bytes. sp+80..103 are unused until after
// these two synchronous writes. Neither serializer retains the pointer.
uint32_t WriteName(PPCRegister& stack, PPCRegister& source, bool profile) {
  const auto name = rex::cvar::Query<std::string>("user_profile_name");
  auto* runtime = rex::Runtime::instance();
  if (name.empty() || !runtime || !runtime->memory()) return 0;
  const uint32_t size = static_cast<uint32_t>(std::min<size_t>(15, name.size()));
  auto* mem = runtime->memory();
  const uint32_t temp = stack.u32 + 80;
  auto* bytes = mem->TranslateVirtual<uint8_t*>(temp);
  if (profile) {
    if (!source.u32) return 0;
    // Preserve the original identity, including an offline zero XUID.
    std::memcpy(bytes, mem->TranslateVirtual<const uint8_t*>(source.u32), 8);
  } else {
    auto* range = mem->TranslateVirtual<rex::be<uint32_t>*>(temp);
    range[0] = temp + 8;
    range[1] = temp + 8 + size;
  }
  std::memset(bytes + 8, 0, 16);
  std::memcpy(bytes + 8, name.data(), size);
  source.u64 = temp;
  return size;
}
}  // namespace

void Bfbc2ConnectName(PPCRegister& string, PPCRegister& stack) {
  if (const auto size = WriteName(stack, string, false)) {
    REXLOG_INFO("[Online] Sending launcher profile name ({} bytes)", size);
  }
}

void Bfbc2ConnectProfile(PPCRegister& profile, PPCRegister& stack) {
  WriteName(stack, profile, true);
}
