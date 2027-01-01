#include "bfbc2_host_ranks.h"
#include "bfbc2_progression.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bfbc2_recomp_init.h"

#include <rex/kernel/guest_memory.h>
#include <rex/kernel/title_runtime.h>
#include <rex/logging/log_category.h>
#include <rex/ppc/recompiled_code.h>
#include <rex/types.h>

#include "bfbc2_ui_bridge.h"
#include "bfbc2_host_kits.h"
#include "bfbc2_settings_access.h"

namespace bfbc2 {
UiBridge* GameUiBridge();  // bfbc2_server.cpp
bool IsBotPlayer(uint32_t player);  // bfbc2_bots.cpp
}  // namespace bfbc2

REX_EXTERN(sub_82C11398);  // the server's context
REX_EXTERN(sub_82C0C030);  // a rank: (points, rank)
REX_EXTERN(sub_82C0B8E0);  // OR a bitset into a player's unlocks, signal and refresh
REX_EXTERN(sub_82C7E808);  // the unlock catalog's context
REX_EXTERN(__imp__sub_82CC8B00);
REX_EXTERN(__imp__sub_82CCF668);
REX_EXTERN(__imp__sub_82C1C678);
REX_EXTERN(__imp__sub_82C66C78);
REX_EXTERN(__imp__sub_82EC1548);
REX_EXTERN(sub_82E9BAF0);  // a row of the menu's lists is copied: (where to, from)
REX_EXTERN(sub_82EB67A8);  // and put into a list: (list, before which, row)
REX_EXTERN(sub_82CCF740);

namespace bfbc2::progression {
namespace {

using host_ranks::kRankXp;
using host_ranks::RankFor;
using host_ranks::KeyOf;

// Rank 0 has no title or icon of its own in this game. Hosted matches show the first real rank instead, so every
// player on the scoreboard and in the kill camera has a rank.
int DisplayRank(int rank) { return rank <= 0 ? 1 : rank; }

struct Record {
  long long xp = 0;  // hundredths of a point: delta * xp_percent
  uint32_t points = 0;
  long long last_score = 0;
  bool baseline = false;
  int rank_applied = -2;
};

struct CatalogItem {
  int bit = 0;
  int need = 0;
  std::string id;
};

std::mutex g_mutex;
std::unordered_map<std::string, Record> g_records;
std::unordered_map<std::string, Record> g_bot_records;
std::unordered_map<std::string, int> g_shown;  // rank for the scoreboard, computer players too
std::unordered_map<std::string, CombatStats> g_combat, g_finished;
std::vector<CatalogItem> g_catalog;
double g_catalog_at = -1;
bool g_active = false;
bool g_dirty = false;
uint32_t g_session = 0;
uint32_t g_reset = 0;
std::string g_path;
double g_clock = 0;
double g_saved = 0;
uint32_t g_scratch = 0;

uint8_t* g_base = nullptr;
PPCContext* g_ctx = nullptr;
uint32_t g_stack = 0;

uint32_t Word(uint32_t address) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return 0;
  const auto value = memory->Load<rex::be_u32>(address);
  return value ? static_cast<uint32_t>(*value) : 0;
}

uint32_t Byte(uint32_t address) { return Word(address & ~3u) >> (24 - 8 * (address & 3)) & 0xFF; }

bool Store(uint32_t address, uint32_t value) {
  auto* memory = REX_GUEST_MEMORY();
  if (!memory || address < 0x10000) return false;
  auto span = memory->GetWritableSpan(address, 4);
  if (!span || !span->data()) return false;
  const uint8_t bytes[4] = {uint8_t(value >> 24), uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)};
  std::memcpy(span->data(), bytes, 4);
  return true;
}

std::string Text(uint32_t string) {
  const uint32_t begin = Word(string), end = Word(string + 4);
  std::string out;
  if (!begin || end <= begin || end - begin > 200) return out;
  for (uint32_t at = begin; at < end; ++at) out += char(Byte(at));
  return out;
}

template <class Function>
uint32_t Call(Function* function, std::initializer_list<uint32_t> arguments) {
  PPCContext& c = *g_ctx;
  c.r1.u64 = g_stack;
  PPCRegister* const to[] = {&c.r3, &c.r4, &c.r5, &c.r6, &c.r7, &c.r8};
  size_t i = 0;
  for (const uint32_t argument : arguments) {
    if (i < std::size(to)) to[i]->u64 = argument;
    ++i;
  }
  c.f1.f64 = 0;
  function(c, g_base);
  return c.r3.u32;
}

uint32_t Scratch() {
  if (g_scratch) return g_scratch;
  auto* memory = REX_GUEST_MEMORY();
  if (!memory) return 0;
  auto made = memory->Allocate(0x8000, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
  if (made) g_scratch = *made;
  return g_scratch;
}

std::string PathOf(const char* text) {
  size_t length = 0;
  while (length < 1024 && text[length]) ++length;
  return std::string(text, length);
}

void SaveLocked() {
  // A stopped listen server can get its last flush when the next one starts.
  // Never recreate a progression file the host just archived.
  auto* bridge = GameUiBridge();
  if (g_path.empty() || !bridge) return;
  std::lock_guard file_guard(bridge->progression_file);
  if (bridge->progression_reset.load() != g_reset) return;
  std::error_code error;
  const std::filesystem::path path(std::u8string(g_path.begin(), g_path.end()));
  std::filesystem::create_directories(path.parent_path(), error);
  std::ofstream out(path, std::ios::trunc);
  if (!out) return;
  for (const auto& [key, record] : g_records) {
    out << key << '\t' << record.xp << '\n';
  }
  out.flush();
  g_dirty = false;
  g_saved = g_clock;
}

void Save() {
  std::lock_guard lock(g_mutex);
  SaveLocked();
}

void LoadFile() {
  if (g_path.empty()) return;
  const std::filesystem::path path(std::u8string(g_path.begin(), g_path.end()));
  std::ifstream in(path);
  if (!in) return;
  std::lock_guard lock(g_mutex);
  for (std::string line; std::getline(in, line);) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0) continue;
    const std::string key = KeyOf(std::string_view(line).substr(0, tab));
    if (key.empty()) continue;
    try {
      const long long xp = std::stoll(line.substr(tab + 1));
      if (xp >= 0) g_records[key].xp = std::max(g_records[key].xp, xp);
    } catch (...) {
    }
  }
}

// The hosted save has a total XP counter, without separate class scores.
// Keep the rank requirements in menu/shared_config for universal unlocks.
// For class, vehicle and bonus items use a shared hosted rank progression.
// Converted BC1 choices point to the same persistent IDs. Vietnam's normal
// weapons and BF1943's fixed kit have no independent rank requirements.
// New players are shown as rank 1, but have earned rank 0 until 6500 XP.
// The four basic class tools must be in the loadout from the first spawn.
bool StarterTool(std::string_view id) {
  return id == "ammb" || id == "rept" || id == "medk" || id == "mots";
}

int HostedRequirement(std::string_view id) {
  if (StarterTool(id)) return 0;
  static const std::unordered_map<std::string_view, int> ranks = {
      {"mcs", 0}, {"s12k", 1}, {"mp443", 2}, {"m1911", 3}, {"sp_sprint", 4},
      {"sp_ammsupp", 5}, {"sp_grsupp", 6}, {"sp_expsupp", 7}, {"sp_shotgun_c", 8},
      {"m1a1", 9}, {"trad", 10}, {"mp412", 11}, {"m93r", 12}, {"sp_bodarm", 13},
      {"sp_buldmplus", 14}, {"sp_shotgun_s", 15}, {"sp_expdmplus", 16}, {"spas12", 17},
      {"mk14ebr", 18}, {"n2k", 19}, {"u12", 20}, {"g3", 21},

      {"xm8", 2}, {"scar", 2}, {"m249", 2}, {"t194", 2}, {"qby88", 2},
      {"40mmsmk", 3}, {"atm", 3}, {"defi", 3}, {"mst", 3},
      {"f2000", 4}, {"aks74u", 4}, {"qju88", 4}, {"sv98", 4},
      {"sp_assault_r", 5}, {"sp_smg_r", 5}, {"sp_lmg_r", 5}, {"sp_sniper_r", 5},
      {"40mmsg", 6}, {"m2cg", 6}, {"sp_medheal", 6}, {"svu", 6},
      {"aug", 7}, {"pp2", 7}, {"m60", 7}, {"sp_sczmplus", 7},
      {"sp_assault_s", 8}, {"sp_smg_s", 8}, {"sp_lmg_s", 8}, {"sp_sniper_s", 8},
      {"an94", 9}, {"xm8c", 9}, {"xm8lmg", 9}, {"gol", 9},
      {"sp_assault_a", 10}, {"sp_smg_a", 10}, {"sp_lmg_aim", 10}, {"sp_spscope", 10},
      {"m416", 11}, {"uzi", 11}, {"mg36", 11}, {"vss", 11},
      {"m136", 12}, {"sp_medradius", 12}, {"m16", 13}, {"ump", 13}, {"mg3", 13}, {"m95", 13},

      {"sp_vehmosens", 1}, {"sp_harveharm", 3}, {"sp_tnsmk", 5}, {"sp_vreload", 7},
      {"sp_tnzm", 9}, {"sp_coaxmg", 11}, {"sp_vdamage", 13},
      {"bay", 2}, {"c4timed", 5}, {"aui", 6}, {"ld", 8}, {"m1", 10},
      {"m16k", 14}, {"umpk", 14}, {"mg3k", 14}, {"m95k", 14}, {"sp_alt_a", 14}, {"sp_alt_r", 5}, {"sp_alt_s", 8},
      {"sp_shotgun_f", 15},
  };
  const auto it = ranks.find(id);
  return it == ranks.end() ? -1 : it->second;
}

void RefreshCatalog() {
  if (g_catalog_at >= 0 && g_clock < g_catalog_at) return;
  const bool first = g_catalog_at < 0;
  g_catalog_at = g_clock + 1.0;
  const size_t previous = g_catalog.size();
  g_catalog.clear();
  const uint32_t context = Call(&sub_82C7E808, {});
  const uint32_t catalog = context ? Word(context + 28) : 0;
  const uint32_t array = catalog ? Word(catalog + 8) : 0;
  const uint32_t end = catalog ? Word(catalog + 12) : 0;
  if (!array || end <= array || end - array > 4 * 4096) return;
  for (uint32_t at = array; at < end; at += 4) {
    const uint32_t item = Word(at);
    // TU6 PersistentWeapon: +60 is the type, +64 the ID string and
    // +76 the runtime bit index. Type zero is always usable (82CC8B00).
    if (!item || !Word(item + 60)) continue;
    const int bit = int(Word(item + 76));
    if (bit < 0 || uint32_t(bit) >= (end - array) / 4) continue;
    const auto id = Text(item + 64);
    const int need = HostedRequirement(KeyOf(id));
    if (need >= 0) g_catalog.push_back({bit, need, id});
  }
  if (first || previous != g_catalog.size()) {
    REXLOG_INFO("[Progression] {} hosted unlocks mapped from {} catalog entries", g_catalog.size(), (end - array) / 4);
  }
}

void ApplyUnlocks(uint32_t player, int rule, int rank, uint32_t scratch) {
  const uint32_t bits = Word(player + 0x74), count = Word(player + 0x7C), words = Word(player + 0x80);
  if (!bits || !count || !words || words > 1024 || count > words * 32 || !scratch || g_catalog.empty()) return;
  // This is the server player's replicated bitset, scoped to this match.
  // Replace only catalog bits we own. Preserve unrelated flags and licenses.
  std::vector<uint32_t> managed(words), want(words);
  for (const CatalogItem& item : g_catalog) {
    const uint32_t bit = uint32_t(item.bit);
    if (bit >= count) continue;
    const uint32_t mask = 1u << (bit & 31);
    managed[bit >> 5] |= mask;
    if (rule == 1 || rank >= item.need) want[bit >> 5] |= mask;
  }
  bool changed = false;
  for (uint32_t w = 0; w < words; ++w) {
    const uint32_t current = Word(bits + 4 * w);
    if ((current & managed[w]) == want[w]) continue;
    changed = true;
    // The native update only ORs bits. Revoke stale grants first, then
    // signal replication and refresh specializations even for removal only.
    const uint32_t keep = current & (~managed[w] | want[w]);
    if (keep != current) Store(bits + 4 * w, keep);
  }
  if (!changed) return;
  const uint32_t source = scratch, at = scratch + 0x40;
  for (uint32_t w = 0; w < words; ++w) Store(at + 4 * w, want[w]);
  Store(source, 0);
  Store(source + 4, at);
  Store(source + 8, 0);
  Store(source + 12, count);
  Store(source + 16, words);
  Call(&sub_82C0B8E0, {player, source});
}

}  // namespace
}  // namespace bfbc2::progression

namespace bfbc2::host_kits {
// Use the server's actual team tables even when there are no bots. The
// Flash unlock lists can be empty for a fully equipped converted soldier.
namespace {
struct TeamKits {
  uint32_t session = 0, list = 0;
  int round = -1;
  std::vector<Kit> kits;
};
std::array<TeamKits, 2> g_teams;
std::mutex g_kit_mutex;

void ReadKits(uint32_t context, uint32_t session, int round) {
  using progression::KeyOf;
  using progression::Text;
  using progression::Word;
  const uint32_t level = Word(context + 0x30), parts = Word(level + 0x78), teams = Word(parts + 4);
  if (!teams) return;
  for (unsigned side = 1; side <= g_teams.size(); ++side) {
    const uint32_t team = Word(teams + 4 * side), data = Word(team + 0x88);
    const uint32_t count = Word(data + 0x2C), list = Word(data + 0x30);
    if (!list || !count || count > 32) continue;
    auto& old = g_teams[side - 1];
    if (old.session == session && old.round == round && old.list == list && old.kits.size() == count) continue;
    TeamKits next{session, list, round, {}};
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t asset = Word(list + 4 * i), kit = Word(asset + 0x50);
      const uint32_t places = Word(kit + 0x1B8), weapons = Word(kit + 0x1BC);
      auto& row = next.kits.emplace_back();
      row.soldier = KeyOf(Text(asset + 0xC));
      if (!weapons || places > 16) continue;
      for (unsigned slot = 0; slot < places && slot < row.weapons.size(); ++slot) {
        const uint32_t weapon = Word(weapons + 4 * slot);
        if (!weapon) continue;
        auto name = KeyOf(Text(weapon + 0xC));
        row.weapons[slot] = name.substr(name.find_last_of('/') + 1);
      }
    }
    // The level can publish a team before its soldier assets are resolved.
    // Retry until at least the first kit is populated.
    if (next.kits.front().weapons[0].empty()) continue;
    std::lock_guard lock(g_kit_mutex);
    old = std::move(next);
  }
}
}  // namespace

Kit Selected(uint32_t session, int round, int team, int raw) {
  std::lock_guard lock(g_kit_mutex);
  if (team < 1 || team > 4 || raw < 0) return {};
  const auto& side = g_teams[size_t(team - 1) % 2];
  if (side.session != session || side.round != round || size_t(raw) >= side.kits.size()) return {};
  return side.kits[size_t(raw)];
}
}  // namespace bfbc2::host_kits

namespace bfbc2::progression {

void Frame(uint32_t players, float dt, PPCContext* ctx, uint8_t* base, uint32_t stack) {
  auto* bridge = GameUiBridge();
  if (!bridge) return;
  auto& hosting = bridge->hosting;
  const bool on = hosting.on.load(std::memory_order_relaxed);
  const uint32_t session = hosting.session.load(std::memory_order_relaxed);
  if (session != g_session || (on && !g_active)) {
    if (g_active) Save();
    {
      std::lock_guard lock(g_mutex);
      g_records.clear();
      g_bot_records.clear();
      g_shown.clear();
      g_combat.clear();
      g_finished.clear();
    }
    g_session = session;
    g_reset = bridge->progression_reset.load();
    g_active = false;
    g_dirty = false;
    g_catalog.clear();
    g_catalog_at = -1;
    g_path = on ? PathOf(hosting.progression) : std::string();
    if (on) {
      LoadFile();
      g_active = true;
    }
  }
  if (!on) {
    if (g_active) {
      Save();
      g_active = false;
    }
    return;
  }
  if (!ctx || !base || !players) return;
  g_ctx = ctx;
  g_base = base;
  g_stack = stack;
  g_active = true;
  if (dt > 0 && dt < 0.5f) g_clock += dt;

  const uint32_t context = Call(&sub_82C11398, {});
  if (!context || Word(context + 0x2C) != players) return;
  host_kits::ReadKits(context, session, hosting.round.load(std::memory_order_relaxed));
  const uint32_t statistics = Word(context + 0x48);
  const uint32_t points_list = statistics ? Word(statistics + 0x24) : 0;
  const uint32_t begin = points_list ? Word(points_list + 8) : 0;
  const uint32_t end = points_list ? Word(points_list + 12) : 0;
  if (!begin || end <= begin || end - begin > 4 * 64) return;
  const uint32_t pb = Word(players + 0x58), pe = Word(players + 0x5C);
  if (!pb || pe <= pb || pe - pb > 4 * 64) return;

  RefreshCatalog();
  const int xp_percent = std::max(0, hosting.xp_percent.load(std::memory_order_relaxed));
  const int rule = hosting.unlock_rule.load(std::memory_order_relaxed);
  const uint32_t scratch = Scratch();

  std::unordered_map<std::string, int> prior;
  {
    std::lock_guard lock(g_mutex);
    prior = g_shown;
  }
  std::unordered_map<std::string, int> shown;
  decltype(bridge->humans) humans{};
  size_t human_count = 0;
  const uint32_t slots = (end - begin) / 4;
  for (uint32_t at = pb; at < pe; at += 4) {
    const uint32_t player = Word(at);
    if (!player) continue;
    const bool bot = IsBotPlayer(player) || Byte(player + 0xC5D);
    const std::string name = Text(player + 0xB2C);
    if (name.empty()) continue;
    if (!bot && name.size() <= 15 && human_count < humans.size())
      std::memcpy(humans[human_count++].data(), name.data(), name.size());
    const std::string key = KeyOf(name);
    if (key.empty()) continue;
    const uint32_t number = Word(player + 0x64);
    const uint32_t record = number < slots ? Word(begin + 4 * number) : 0;
    const uint32_t points = record ? Word(record + 0x48) : 0;
    if (!points) {
      int display = -1, earned = 0;
      {
        std::lock_guard lock(g_mutex);
        const auto& table = bot ? g_bot_records : g_records;
        const auto found = table.find(key);
        if (found != table.end()) {
          earned = RankFor(found->second.xp);
          display = DisplayRank(earned);
        } else if (const auto was = prior.find(key); was != prior.end()) display = was->second;
      }
      if (!bot) ApplyUnlocks(player, rule, earned, scratch);
      if (display > 0) shown[key] = display;
      continue;
    }
    const int32_t score = int32_t(Word(points + 0x54));

    long long xp = 0;
    bool rank_changed = false;
    int rank = 0, real_rank = 0, earned_from = -1;
    {
      std::lock_guard lock(g_mutex);
      auto& table = bot ? g_bot_records : g_records;
      auto& combat = g_combat[key];
      combat.kills = int(Word(points + 0x4C));
      combat.deaths = int(Word(points + 0x50));
      if (!bot && !table.contains(key)) g_dirty = true;
      Record& rec = table[key];
      if (!rec.baseline || rec.points != points) {
        rec.points = points;
        rec.last_score = score;
        rec.baseline = true;
        rec.rank_applied = -2;
      } else if (score < rec.last_score) {
        rec.last_score = score;
      } else if (score > rec.last_score) {
        const int32_t delta = score - rec.last_score;
        rec.last_score = score;
        earned_from = RankFor(rec.xp);
        rec.xp += static_cast<long long>(delta) * xp_percent;
        if (!bot) g_dirty = true;
      }
      xp = rec.xp;
      real_rank = RankFor(rec.xp);
      rank = DisplayRank(real_rank);
      rank_changed = rec.rank_applied != rank;
    }
    if (!bot && earned_from >= 0 && real_rank > earned_from &&
        key == KeyOf(ReadSetting<std::string>("bfbc2.user_profile_name", ""))) {
      char icon[64];
      std::snprintf(icon, sizeof(icon), "awards/images/ranks/r%03d", rank);
      bridge->rewards.Push(UiBridge::Reward::Promotion, ("Rank " + std::to_string(rank)).c_str(), icon);
      if (rule != 1) for (const auto& item : g_catalog) {
        if (item.need <= earned_from || item.need > real_rank) continue;
        bridge->earned_items.Push(UiBridge::Reward::Unlock, item.id.c_str());
      }
    }
    if (int(Word(points + 0x48)) != rank || rank_changed) {
      Call(&sub_82C0C030, {points, uint32_t(rank)});
      {
        std::lock_guard lock(g_mutex);
        auto& table = bot ? g_bot_records : g_records;
        const auto it = table.find(key);
        if (it != table.end()) it->second.rank_applied = rank;
      }
      if (rank_changed) {
        REXLOG_INFO("[Progression] {}{}: {} XP, rank {} ({}%)", name, bot ? " (bot)" : "", xp / 100, rank, xp_percent);
      }
    }
    if (!bot) ApplyUnlocks(player, rule, real_rank, scratch);
    shown[key] = DisplayRank(rank);
  }
  {
    std::lock_guard lock(bridge->humans_lock);
    bridge->humans = humans;
    bridge->humans_session = session;
    bridge->humans_at = std::chrono::steady_clock::now();
  }
  {
    std::lock_guard lock(g_mutex);
    g_shown.swap(shown);
  }
  if (g_dirty && g_clock - g_saved > 1.0) Save();
}
void RoundEnd() {
  if (!g_active) return;
  std::lock_guard lock(g_mutex);
  g_finished = std::move(g_combat);
  g_combat.clear();
  for (auto& [key, record] : g_records) {
    record.baseline = false;
    record.points = 0;
    record.rank_applied = -2;
  }
  for (auto& [key, record] : g_bot_records) {
    record.baseline = false;
    record.points = 0;
    record.rank_applied = -2;
  }
  SaveLocked();
}

CombatStats CombatOf(std::string_view name, bool finished) {
  auto* bridge = GameUiBridge();
  if (bridge && bridge->hosting.on.load()) {
    std::lock_guard lock(g_mutex);
    const auto& table = finished && !g_finished.empty() ? g_finished : g_combat;
    if (auto it = table.find(KeyOf(name)); it != table.end()) return it->second;
  }
  return {-1, -1, -1};
}

void ScoreAward(uint32_t player, uint32_t message) {
  auto* bridge = GameUiBridge();
  if (!bridge || !bridge->hosting.on.load() || !player || !message) return;
  // awards/pointsystemparams.dbx. Exclude spotting, sensor and objective
  // bonuses, which can be awarded alongside the actual kill assist.
  const auto id = Text(message);
  if (id != "P_POINT_KILL_ASS" && id != "P_POINT_CRITKILL_ASS" &&
      id != "P_POINT_SQ_ASS" && id != "P_POINT_SQ_CRITASS" && id != "P_POINT_VEHKILL_ASS") return;
  const auto key = KeyOf(Text(player + 0xB2C));
  if (key.empty()) return;
  std::lock_guard lock(g_mutex);
  ++g_combat[key].assists;
}

long long EarnedXp(std::string_view name) {
  std::lock_guard lock(g_mutex);
  const auto found = g_records.find(KeyOf(name));
  return found == g_records.end() ? -1 : found->second.xp / 100;
}

int RequiredRank(std::string_view id) { return HostedRequirement(KeyOf(id)); }

long long RequiredXp(std::string_view id) {
  const int rank = RequiredRank(id);
  return rank < 0 ? -1 : kRankXp[rank];
}

int RankOfName(std::string_view name) {
  auto* bridge = GameUiBridge();
  if (!bridge || !bridge->hosting.on.load(std::memory_order_relaxed)) return -1;
  const std::string key = KeyOf(name);
  if (key.empty()) return -1;
  std::lock_guard lock(g_mutex);
  if (const auto it = g_records.find(key); it != g_records.end()) return DisplayRank(RankFor(it->second.xp));
  if (const auto bot = g_bot_records.find(key); bot != g_bot_records.end()) return DisplayRank(RankFor(bot->second.xp));
  const auto shown = g_shown.find(key);
  return shown == g_shown.end() ? -1 : shown->second;
}

}  // namespace bfbc2::progression

REX_HOOK_RAW(sub_82CC8B00) {
  const uint32_t player = ctx.r3.u32, item = ctx.r4.u32;
  __imp__sub_82CC8B00(ctx, base);
  auto* bridge = bfbc2::GameUiBridge();
  if (!player || !item || (ctx.r3.u32 & 0xFF) || !bridge ||
      !bridge->hosting.on.load(std::memory_order_relaxed)) return;
  if (bridge->hosting.unlock_rule.load(std::memory_order_relaxed) == 1) {
    ctx.r3.u64 = 1;
    return;
  }
  // The first kit can be assembled before ApplyUnlocks replicates its bits.
  // Only consider four-character persistent IDs on a native denial.
  using bfbc2::progression::Word;
  const uint32_t start = Word(item + 64), end = Word(item + 68);
  if (start && end > start && end - start == 4 &&
      bfbc2::progression::StarterTool(bfbc2::host_ranks::KeyOf(bfbc2::progression::Text(item + 64))))
    ctx.r3.u64 = 1;
}

// What a player's specializations do is asked with two things of his: which he has chosen (+132, a bit for each type), and
// the specialization of each type that he owns (+136). This refreshes the second after something was unlocked, and clears
// his choice on the way: more ammunition, body armor and the rest were gone until he chose a kit again. A hosted match
// unlocks all the time.
REX_HOOK_RAW(sub_82CCF668) {
  using bfbc2::progression::Word;
  const uint32_t player = ctx.r3.u32, chosen = player ? Word(player + 132) : 0;
  __imp__sub_82CCF668(ctx, base);
  auto* bridge = bfbc2::GameUiBridge();
  if (!player || !bridge || !bridge->hosting.on.load(std::memory_order_relaxed)) return;
  if (chosen) bfbc2::progression::Store(player + 132, chosen);
  // With everything open the menu offers what no unlock was ever noted for.
  if (bridge->hosting.unlock_rule.load(std::memory_order_relaxed) == 1) {
    ctx.r3.u64 = player;
    sub_82CCF740(ctx, base);
  }
}

// More bullets in a magazine. What a player chose is a bit for each type of specialization; the game sends all of them
// both ways, and has names for three types that nothing of it has or asks for. The first of these is ours. The other
// program sees it too, and one that does not know it leaves it alone. Only in the matches of players: on PS Restored
// nothing offers or counts it.
constexpr uint32_t kMagazineType = 1, kMoreMagazinesType = 13;
constexpr int kMoreBullets = 10;

bool PlayersMatch() {
  const auto* bridge = bfbc2::GameUiBridge();
  return bridge && (bridge->hosting.on.load(std::memory_order_relaxed) || bridge->players_match.load(std::memory_order_relaxed));
}

// How many times its bullets a magazine holds: (the weapon's data, player), for the server's weapon and the player's own.
// The kinds 0 to 4 are those that more magazines are for (sub_82C66CA8): rifles, shotguns, SMGs, machine guns, snipers.
REX_HOOK_RAW(sub_82C66C78) {
  using bfbc2::progression::Word;
  const uint32_t weapon = ctx.r3.u32, player = ctx.r4.u32;
  __imp__sub_82C66C78(ctx, base);
  if (!weapon || !player || Word(weapon + 132) > 4 || !(Word(player + 132) >> kMagazineType & 1) || !PlayersMatch()) return;
  const uint32_t fires = Word(weapon + 152), shot = fires ? Word(fires + 64) : 0;
  const int holds = shot ? int32_t(Word(shot + 368 + 20)) : 0;
  if (holds < 1 || holds > 240) return;
  // The game cuts off what is behind the point.
  ctx.f1.f64 = double(float((float(int(float(holds) * float(ctx.f1.f64))) + float(kMoreBullets) + 0.02f) / float(holds)));
}

// The menu's lists of what a kit can take: (them, ..), returns a table of lists by place. A list is {begin, end, room},
// a row of it 20 bytes: a weapon or not, two marks, its name at +4 and the type at +16. Ours stands behind the one with
// more magazines, wherever that is offered.
REX_HOOK_RAW(sub_82EC1548) {
  using bfbc2::progression::Store;
  using bfbc2::progression::Word;
  __imp__sub_82EC1548(ctx, base);
  const uint32_t table = ctx.r3.u32;
  if (!table || !PlayersMatch()) return;
  const PPCContext result = ctx;
  const uint32_t buckets = Word(table + 4), count = Word(table + 8);
  if (!buckets || count > 4096) return;
  for (uint32_t b = 0; b < count; ++b) {
    int most = 64;
    for (uint32_t node = Word(buckets + 4 * b); node && most-- > 0; node = Word(node + 20)) {
      const uint32_t list = node + 4, begin = Word(list), end = Word(list + 4);
      uint32_t after = 0;
      bool there = false;
      if (!begin || end < begin || end - begin > 20 * 256) continue;
      for (uint32_t row = begin; row < end; row += 20) {
        if (bfbc2::progression::Byte(row)) continue;
        if (Word(row + 16) == kMoreMagazinesType) after = row + 20;
        if (Word(row + 16) == kMagazineType) there = true;
      }
      if (!after || there) continue;
      // This is the menu's thread: a place of its own, and its own calls.
      static uint32_t place = 0;
      if (!place) {
        auto* memory = REX_GUEST_MEMORY();
        if (!memory) return;
        const auto made = memory->Allocate(4096, 4096, rex::kernel::GuestProtect::kReadWrite, rex::kernel::GuestHeap::kSystem);
        if (!made) return;
        place = *made;
      }
      const uint32_t row = place, name = place + 0x20;
      const std::string_view text = bfbc2::progression::kMagazineUpgrade;
      Store(row, 0x00010000);  // no weapon, to be seen, not locked
      Store(row + 4, name);
      Store(row + 8, name + uint32_t(text.size()));
      Store(row + 12, name + uint32_t(text.size()) + 1);
      Store(row + 16, kMagazineType);
      for (uint32_t i = 0; i <= text.size(); i += 4) {
        uint32_t four = 0;
        for (uint32_t k = 0; k < 4; ++k) four = four << 8 | (i + k < text.size() ? uint8_t(text[i + k]) : 0);
        Store(name + i, four);
      }
      if (after == end && end < Word(list + 8)) {
        ctx.r3.u64 = end;
        ctx.r4.u64 = row;
        sub_82E9BAF0(ctx, base);
        Store(list + 4, end + 20);
      } else {
        ctx.r3.u64 = list;
        ctx.r4.u64 = after;
        ctx.r5.u64 = row;
        sub_82EB67A8(ctx, base);
      }
      ctx = result;
    }
  }
  ctx = result;
}

// The server takes a player's kit: (player, its number, weapons, chosen specializations).
REX_HOOK_RAW(sub_82C1C678) {
  using bfbc2::progression::Word;
  const uint32_t player = ctx.r3.u32, number = ctx.r4.u32, chosen = ctx.r6.u32;
  auto* bridge = bfbc2::GameUiBridge();
  const bool hosted = player && bridge && bridge->hosting.on.load(std::memory_order_relaxed);
  if (hosted && chosen) {
    bool missing = false;
    for (uint32_t type = kMagazineType + 1; type < 26; ++type) missing |= (chosen >> type & 1) && !Word(player + 136 + 4 * type);
    if (missing) {
      const PPCContext call = ctx;
      sub_82CCF740(ctx, base);
      ctx = call;
    }
  }
  __imp__sub_82C1C678(ctx, base);
  static int said = 0;
  if (!hosted || said >= 40 || bfbc2::IsBotPlayer(player) || bfbc2::progression::Byte(player + 0xC5D)) return;
  ++said;
  std::string all;
  for (uint32_t type = 1; type < 26; ++type) {
    if (!(Word(player + 132) >> type & 1)) continue;
    const uint32_t one = Word(player + 136 + 4 * type);
    all += (all.empty() ? "" : ", ") + (type == kMagazineType ? std::string(bfbc2::progression::kMagazineUpgrade) : one ? bfbc2::progression::Text(one + 64) : "none of type " + std::to_string(type));
  }
  REXLOG_INFO("[Armory] a player's kit {}: specializations {}", number, all.empty() ? "none" : all);
}

void Bfbc2HostedScore(PPCRegister& player, PPCRegister& message) {
  bfbc2::progression::ScoreAward(player.u32, message.u32);
}
