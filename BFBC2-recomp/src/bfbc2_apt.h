#pragma once

// The game's menu scripts (Flash movies, EA's Apt) as this project reads them: Title Update 6's game_03.xex only.
#include "bfbc2_recomp_init.h"

#include "bfbc2_apt_codes.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>

namespace bfbc2::apt {

inline constexpr uint32_t kUi = 0x837AC4A8;             // the game's UI (sub_82E8EBB8 posts the pad's events to it)
inline constexpr uint32_t kPlayer = 0x83D0C550;         // the movie player that runs, and
inline constexpr uint32_t kPlayerContext = 0x83D0C554;  // its second copy (sub_833E4D40 sets and restores both)
inline constexpr uint32_t kStack = 0x83D0CB20;          // the interpreter's stack
inline constexpr uint32_t kExternGetter = 0x83D0CBF0;   // extern.<name>: a function of the name's C string

enum Type { kTypeString = 1, kTypeBool = 5, kTypeFloat = 6, kTypeInt = 7, kTypeExtern = 11, kTypeClip = 12, kTypeArray = 14 };

// One visit to the scripts' objects, on the game's thread, outside the player's own update.
class Apt {
 public:
  Apt(PPCContext& parent, uint8_t* base, uint32_t ui) : ctx_(parent), base_(base), memory_(REX_GUEST_MEMORY()) {
    if (!memory_) return;
    const uint32_t holder = Word(ui + 0x14);
    const uint32_t player = holder ? Word(holder + 4) : 0;
    if (!player) return;
    // Our own piece of the game's stack, below its caller's: the text buffers, then the callees' frames under it.
    const uint32_t old = parent.r1.u32;
    const uint32_t sp = (old - 0xA00) & ~0xFu;
    if (!memory_->Load<rex::be_u32>(sp) || !Put(sp, old)) return;
    ctx_.r1.u64 = sp;
    scratch_ = sp + 0x100;
    old_player_ = Word(kPlayer);
    old_context_ = Word(kPlayerContext);
    Put(kPlayer, player);
    Put(kPlayerContext, player);
    installed_ = true;
    root_ = Keep(Call(sub_83415F30, {0}));
  }
  ~Apt() {
    if (!installed_) return;
    for (auto it = kept_.rbegin(); it != kept_.rend(); ++it) Virtual(*it, 4);
    Put(kPlayer, old_player_);
    Put(kPlayerContext, old_context_);
  }
  Apt(const Apt&) = delete;
  Apt& operator=(const Apt&) = delete;

  // The script engine's values come from a pool of a fixed size: what a loop asks for is given back at once.
  size_t Mark() const { return kept_.size(); }
  void Release(size_t mark) {
    while (kept_.size() > mark) {
      Virtual(kept_.back(), 4);
      kept_.pop_back();
    }
  }

  uint32_t root() const { return root_; }

  uint32_t Word(uint32_t a) const {
    if (a < 0x10000) return 0;
    const auto v = memory_->Load<rex::be_u32>(a);
    return v ? static_cast<uint32_t>(*v) : 0;
  }
  bool Put(uint32_t a, uint32_t v) {
    const rex::be_u32 value = v;
    return bool(memory_->Store(a, value));
  }
  int TypeOf(uint32_t v) const { return v ? int(Word(v + 4) & 0x7F) : -1; }
  bool Defined(uint32_t v) const { return v && ((Word(v + 4) >> 27) & 1) != 0; }

  // A variable as a script at the root would read it (_root, dice, extern, river).
  uint32_t Variable(const char* name) { return Look(root_, name, false); }
  // object.name, or object[index] of an array.
  uint32_t Member(uint32_t object, std::string_view name) {
    if (!Defined(object)) return 0;
    if (TypeOf(object) == kTypeExtern) {
      PPCFunc* get = Function(Word(kExternGetter));
      if (!get || !Text(scratch_ + 16, name)) return 0;
      return Keep(Call(*get, {scratch_ + 16}));
    }
    return Look(object, name, true);
  }
  uint32_t Path(uint32_t object, std::initializer_list<const char*> names) {
    for (const char* name : names) {
      object = Member(object, name);
      if (!Defined(object)) return 0;
    }
    return object;
  }
  int Length(uint32_t array) const {
    return Defined(array) && TypeOf(array) == kTypeArray ? std::clamp(int(Word(array + 0x28)), 0, 256) : 0;
  }
  uint32_t At(uint32_t array, int index) {
    if (index < 0 || index >= Length(array)) return 0;
    const uint32_t data = Word(array + 0x20);
    const uint32_t value = data ? Word(data + 4 * uint32_t(index)) : 0;
    return Defined(value) ? value : 0;
  }
  // object[index] of anything: the main menu keeps its headings in a movie clip (mainHolder = new MovieClip()).
  uint32_t Item(uint32_t object, int index) {
    if (TypeOf(object) == kTypeArray) return At(object, index);
    const uint32_t value = index >= 0 ? Member(object, std::to_string(index)) : 0;
    return Defined(value) ? value : 0;
  }
  // As the interpreter turns a value into text.
  std::string String(uint32_t value) {
    if (!Defined(value) || !scratch_) return {};
    const uint32_t out = scratch_ + 0x200;
    Byte(out, 0);
    Call(sub_833F99B0, {value, out});
    std::string text;
    for (uint32_t i = 0; i < 900; ++i) {
      const char c = char(base_[out + i]);
      if (!c) break;
      text += c;
    }
    return text;
  }
  // A long one, read where it is: String copies it into our small room.
  std::string LongString(uint32_t value, size_t most) {
    if (!Defined(value) || TypeOf(value) != kTypeString) return String(value);
    const uint32_t from = Word(value + 8);
    std::string text;
    if (!from) return text;
    for (uint32_t at = from + 8; text.size() < most; ++at) {
      const char c = char(Word(at & ~3u) >> (24 - 8 * (at & 3)));
      if (!c) break;
      text += c;
    }
    return text;
  }
  double Number(uint32_t value, double fallback) {
    if (!Defined(value)) return fallback;
    switch (TypeOf(value)) {
      case kTypeInt: return int32_t(Word(value + 8));
      case kTypeFloat: {
        const float f = std::bit_cast<float>(Word(value + 8));
        return std::isfinite(f) ? f : fallback;
      }
      case kTypeBool:
      case kTypeString: {
        const std::string text = String(value);
        if (text == "true") return 1;
        if (text == "false") return 0;
        char* end = nullptr;
        const double v = std::strtod(text.c_str(), &end);
        return end != text.c_str() && std::isfinite(v) ? v : fallback;
      }
      default: return fallback;
    }
  }
  double Number(uint32_t object, std::string_view name, double fallback) { return Number(Member(object, name), fallback); }

  // The movie clip in a clip that has something of this name in it: for one that has no name itself. A clip's list of
  // what is in it: its instance (+0x20) has it at +0x20, the first one in its first word; each has the next at +0x18.
  uint32_t ChildWith(uint32_t clip, std::string_view name) {
    const auto list = [this](uint32_t of) -> uint32_t {
      if (!of || TypeOf(of) != kTypeClip) return 0;
      const uint32_t instance = Word(of + 0x20), kind = instance ? Word(instance + 8) >> 26 : 0;
      return kind == 5 || kind == 9 ? Word(instance + 0x20) : 0;  // a sprite or a movie
    };
    const uint32_t mine = Defined(clip) ? list(clip) : 0;
    uint32_t child = mine ? Word(mine) : 0;
    for (int i = 0; i < 64 && child; ++i, child = Word(child + 0x18)) {
      if (list(child) && Defined(child) && Defined(Member(child, name))) return child;
    }
    return 0;
  }

  // Where the clip's own origin is on the stage (MovieClip.localToGlobal's chain).
  bool Origin(uint32_t clip, float& x, float& y) const {
    double px = 0, py = 0;
    int depth = 0;
    for (; clip && depth < 32; ++depth) {
      if (TypeOf(clip) != kTypeClip) return false;
      const uint32_t character = Word(clip + 0x20);
      const uint32_t state = character ? Word(character + 4) : 0;
      if (!state) return false;
      if (const uint32_t matrix = Word(state + 8)) {
        double m[6];
        for (uint32_t i = 0; i < 6; ++i) {
          m[i] = std::bit_cast<float>(Word(matrix + 4 * i));
          if (!std::isfinite(m[i])) return false;
        }
        const double nx = m[0] * px + m[2] * py + m[4];
        py = m[1] * px + m[3] * py + m[5];
        px = nx;
      }
      clip = Word(clip + 0x1C);
    }
    if (clip || depth == 0) return false;
    x = float(px);
    y = float(py);
    return std::isfinite(px) && std::isfinite(py);
  }

  // What a text shows: its key, or the words, and what the script puts in (dicecomponents.TextManager keeps both).
  // The words of a menu's row are in a component of the row's clip.
  std::string Caption(uint32_t clip) {
    if (!Defined(clip)) return {};
    const auto own = [this](uint32_t component) {
      if (!Defined(component)) return std::string();
      std::string text = String(Member(component, "__txt"));
      if (text.empty()) return text;
      const uint32_t args = Member(component, "__args");
      for (int i = 0; i < Length(args); ++i) text += '\x1f' + String(At(args, i));
      return text;
    };
    std::string text = own(clip);
    if (!text.empty()) return text;
    for (const char* name : {"text", "txt", "label", "textClip"}) {
      const uint32_t child = Member(clip, name);
      if (!Defined(child)) continue;
      if (text = own(child); !text.empty()) return text;
      if (text = own(Member(child, String(Member(clip, "_name")))); !text.empty()) return text;
      if (text = own(Member(child, "txt")); !text.empty()) return text;
    }
    return String(Path(clip, {"field", "text"}));
  }
  // A text made for a script's argument.
  uint32_t Make(std::string_view text) {
    if (!installed_ || (!text.empty() && !Text(scratch_ + 0x200, text))) return 0;
    if (text.empty()) Byte(scratch_ + 0x200, 0);
    return Keep(Call(sub_833F5600, {scratch_ + 0x200}));
  }

  // A whole number for a script's argument.
  uint32_t Int(int32_t value) { return installed_ ? Keep(Call(sub_833EAE70, {uint32_t(value)})) : 0; }
  // Use the movie's own array constructor (count, array of AptValue pointers).
  // An empty slot is the interpreter's undefined value, never a null pointer.
  uint32_t BlankArray(unsigned count) {
    if (!installed_ || !count || count > 32) return 0;
    const uint32_t blank = Call(sub_830F0468, {});
    if (!IsObject(blank)) return 0;
    const uint32_t items = scratch_ + 0x100;
    for (unsigned i = 0; i < count; ++i) {
      if (!Put(items + i * 4, blank)) return 0;
    }
    return Keep(Call(sub_830F0460, {count, items}));
  }
  // object.name = value, as the interpreter's SetMember does it.
  void Set(uint32_t object, std::string_view name, uint32_t value) {
    if (!installed_ || !Defined(object) || !value || !Text(scratch_ + 16, name)) return;
    Call(sub_833E8E98, {scratch_, scratch_ + 16});
    Call(sub_834163F8, {kStack, object, object, scratch_, value, 1, 0, 1});
    Call(sub_833EC200, {Word(scratch_)});
  }
  // Takes a clip with all that is in it out of sight, or shows it; its scripts go on. Only when it is not so already.
  void Hide(uint32_t clip, bool hidden) {
    if (!Defined(clip) || TypeOf(clip) != kTypeClip) return;
    const double alpha = Number(clip, "_alpha", -1);
    if (alpha < 0 || (alpha < 1) == hidden) return;
    Set(clip, "_alpha", Int(hidden ? 0 : 100));
  }

  // A button's event, down then up, as the pad's listener posts it.
  void Press(uint32_t ui, uint32_t code) {
    if (!installed_) return;
    for (uint32_t up = 0; up < 2; ++up) {
      Put(scratch_, code);
      Put(scratch_ + 4, up);
      Put(scratch_ + 8, 2);
      Call(sub_830F1B80, {ui, scratch_});
    }
  }
  // A clip's own function, with the clip as its this and values that this visit read for arguments.
  void InvokeOn(uint32_t clip, std::string_view name, std::initializer_list<uint32_t> values) {
    if (!installed_ || !Defined(clip) || values.size() > 4 || !Text(scratch_ + 16, name)) return;
    uint32_t count = 0;
    for (uint32_t value : values) {
      if (!value) return;
      Put(scratch_ + 0x180 + 4 * count++, value);
    }
    Call(sub_833E4DF0, {Word(kPlayer), scratch_ + 16, 0, clip, count, scratch_ + 0x180});
  }
  // A script function by its path, with texts for arguments.
  void Invoke(uint32_t ui, std::string_view path, std::initializer_list<std::string_view> texts) {
    if (!installed_ || texts.size() > 4) return;
    uint32_t count = 0;
    for (std::string_view text : texts) {
      if (!Text(scratch_ + 0x200, text)) return;
      const uint32_t value = Keep(Call(sub_833F5600, {scratch_ + 0x200}));
      if (!value) return;
      Put(scratch_ + 0x180 + 4 * count++, value);
    }
    if (!Text(scratch_ + 16, path)) return;
    Call(sub_830F1BE8, {ui, scratch_ + 16, count, scratch_ + 0x180});
  }

 private:
  static PPCFunc* Function(uint32_t address) {
    return address >= 0x82000000 && address < 0x84000000 ? rex::ppc::ResolveFunction(address) : nullptr;
  }
  uint32_t Call(PPCFunc& function, std::initializer_list<uint32_t> args) {
    PPCContext call = ctx_;
    auto at = args.begin();
    for (auto* reg : {&call.r3, &call.r4, &call.r5, &call.r6, &call.r7, &call.r8, &call.r9, &call.r10}) {
      reg->u64 = at == args.end() ? 0 : *at++;
    }
    function(call, base_);
    return call.r3.u32;
  }
  void Byte(uint32_t a, uint8_t v) { base_[a] = v; }
  // Room for 239 characters at scratch + 16, for 1023 at scratch + 0x200.
  bool Text(uint32_t a, std::string_view text) {
    if (!scratch_ || text.empty() || text.size() > 230) return false;
    std::memcpy(base_ + a, text.data(), text.size());
    base_[a + text.size()] = 0;
    return true;
  }
  bool IsObject(uint32_t v) const {
    const uint32_t vtable = v ? Word(v) : 0;
    return vtable >= 0x82000000 && vtable < 0x84000000;
  }
  bool Virtual(uint32_t v, uint32_t slot) {
    PPCFunc* function = IsObject(v) ? Function(Word(Word(v) + slot)) : nullptr;
    if (!function) return false;
    Call(*function, {v});
    return true;
  }
  // Values made by a lookup are held until the visit ends.
  uint32_t Keep(uint32_t v) {
    if (!IsObject(v)) return 0;
    if (std::ranges::find(kept_, v) == kept_.end()) {
      if (!Virtual(v, 0)) return 0;
      kept_.push_back(v);
    }
    return v;
  }
  uint32_t Look(uint32_t scope, std::string_view name, bool member) {
    if (!scope || !Text(scratch_ + 16, name)) return 0;
    Call(sub_833E8E98, {scratch_, scratch_ + 16});
    const uint32_t result = Call(sub_8340D788, {kStack, scope, 0, scratch_, 1, member ? 0u : 1u, member ? 1u : 0u});
    Call(sub_833EC200, {Word(scratch_)});
    return Keep(result);
  }

  PPCContext ctx_;
  uint8_t* base_;
  rex::kernel::GuestMemory* memory_;
  uint32_t scratch_ = 0, root_ = 0, old_player_ = 0, old_context_ = 0;
  bool installed_ = false;
  std::vector<uint32_t> kept_;
};

}  // namespace bfbc2::apt
