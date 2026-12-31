#include "bfbc2_hud_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include <imgui_internal.h>
#include <rex/cvar.h>

#include "bfbc2_crosshair.h"
#include "bfbc2_game_font.h"
#include "bfbc2_game_images.h"
#include "bfbc2_icon_atlas.h"
#include "bfbc2_icons.h"
#include "bfbc2_keybinds.h"
#include "bfbc2_kits.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_ui_bridge.h"

REXCVAR_DEFINE_BOOL(bfbc2_hud, true, "BFBC2",
                    "Crosshairs, ammunition, squad, map and all icons in a match in the look of the PC menus; off: as the game draws them");

REXCVAR_DEFINE_DOUBLE(bfbc2_prompt_size, 1.0, "BFBC2",
                      "Size of what a match says on the screen: prompts, tips, points and who killed whom; 1 is the game's own");

namespace bfbc2 {
namespace {

using Hud = UiBridge::Hud;

std::string_view ActiveSet() {
  UiBridge& bridge = GetUiBridge();
  const std::string_view set = kits::SetName(bridge.kit_set.load(std::memory_order_relaxed));
  if (set != "maps") return set;
  char level[64]{};
  while (bridge.loading_lock.test_and_set(std::memory_order_acquire)) {}
  std::memcpy(level, bridge.loading_level, sizeof(level));
  bridge.loading_lock.clear(std::memory_order_release);
  size_t length = 0;
  while (length < sizeof(level) && level[length]) ++length;
  return kits::SetForLevel(set, std::string_view(level, length));
}

struct Pen : look::Ink {
  Stage s;
  icons::Palette colors;
  ImU32 plate, own, foe, mate;
  Pen(const Stage& stage, const icons::Palette& palette)
      : look::Ink(look::InkOf(stage)), s(stage), colors(palette), plate(stage.Color(10, 10, 10, 176)), own(Of(palette.friendly)),
        foe(Of(palette.enemy)), mate(Of(palette.squad)) {}
  ImU32 Of(icons::Rgb c, int alpha = 255) const { return s.Color(c.r, c.g, c.b, alpha); }
};

// The stage at another size around a place of it that stays where it is.
Stage Around(Stage s, float x, float y, float size) {
  s.left += x * s.scale * (1 - size);
  s.top += y * s.scale * (1 - size);
  s.scale *= size;
  return s;
}

// Words with nothing behind them: a soft dark edge keeps them apart from the picture.
void Edged(const Stage& s, float x, float y, const std::string& text, float size, ImU32 color) {
  const ImU32 dark = s.Color(0, 0, 0, 90);
  for (const auto& [dx, dy] : {ImVec2(-1, 0), ImVec2(1, 0), ImVec2(0, -1), ImVec2(0, 1), ImVec2(0.8f, 0.8f)}) s.Write(x + dx, y + dy, text, size, dark);
  s.Write(x, y, text, size, color);
}

bool Picture(const Stage& s, const char* name, float x, float y, float w, float h) {
  const game_images::Picture* picture = name[0] ? game_images::Find(name, false) : nullptr;
  if (!picture) return false;
  const float scale = std::min(w / picture->width, h / picture->height), pw = picture->width * scale, ph = picture->height * scale;
  x += (w - pw) * 0.5f;
  y += (h - ph) * 0.5f;
  s.list->AddImage(picture->texture->GetTexRef(), s.At(x, y), s.At(x + pw, y + ph), ImVec2(0, 0), ImVec2(1, 1), s.Color(255, 255, 255));
  return true;
}

void Ammunition(const Pen& p, const Hud& hud) {
  // The game's box.
  constexpr float x = 1024, y = 612, w = 155, h = 56, split = x + 96;
  const Stage& s = p.s;
  s.Box(x, y, w, h, p.plate);
  s.Box(x, y, w, 2, p.orange);
  const bool named = hud.weapon[0] != 0;
  if (named) look::Fit(s, x + 9, y + 4, w - 18, Upper(FieldText(hud.weapon)), 12, p.grey);
  char text[16];
  std::snprintf(text, sizeof(text), "%03d", std::clamp(hud.clip, 0, 999));
  const float size = named ? 33.f : 38.f, ty = named ? y + 18 : y + 8;
  const ImU32 color = hud.clip == 0 ? p.red : hud.low ? p.orange : p.white;
  // The zeros in front are only its place.
  int zeros = 0;
  while (zeros < 2 && text[zeros] == '0') ++zeros;
  const std::string front(text, size_t(zeros)), rest(text + zeros);
  float at = x + 9;
  if (zeros) {
    s.Write(at, ty, front, size, s.Color(255, 255, 255, 60));
    at += s.Width(front, size);
  }
  s.Write(at, ty, rest, size, color);
  s.Box(split - 8, y + 20, 1, h - 26, s.Color(255, 255, 255, 50));
  std::snprintf(text, sizeof(text), "%03d", std::clamp(hud.reserve, 0, 999));
  s.Write(x + w - 9 - s.Width(text, 19), y + 34, text, 19, hud.reserve > 0 ? p.white : p.faint);
  if (hud.grenades >= 0) {
    std::snprintf(text, sizeof(text), "%d", std::min(hud.grenades, 99));
    const float gw = s.Width(text, 15), gx = x + w - 9 - gw;
    const ImU32 ink = hud.grenades ? p.orange : p.faint;
    s.Write(gx, y + 17, text, 15, ink);
    s.list->AddCircleFilled(s.At(gx - 11, y + 27), 4.6f * s.scale, ink);
    s.Box(gx - 13, y + 19.5f, 4, 4, ink);
    s.list->AddLine(s.At(gx - 9, y + 20.5f), s.At(gx - 5.5f, y + 24), ink, 1.4f * s.scale);
  }
}

void Squad(const Pen& p, const Hud& hud) {
  // The game's rows: the first one at the bottom.
  constexpr float bottom = 648, row = 20;
  const float x = hud.killed ? 104.f : hud.own_map ? 306.f : 268.f;  // Vietnam's map is round and wider
  const Stage& s = p.s;
  if (hud.looking) {
    const std::string text = FieldText("@PC_LOOKING_FOR_SQUAD");
    s.Box(x, bottom, s.Width(text, 14) + 20, row - 1, p.plate);
    s.Box(x, bottom, 3, row - 1, p.orange);
    s.Write(x + 11, bottom + 1, text, 14, p.white);
    return;
  }
  float w = 0;
  for (int i = 0; i < hud.mate_count; ++i) w = std::max(w, s.Width(hud.mates[i].name, 15) + (hud.mates[i].leader ? 14 : 0));
  w += 36;
  for (int i = 0; i < hud.mate_count; ++i) {
    const Hud::Mate& mate = hud.mates[i];
    const float y = bottom - float(i) * row;
    const bool dead = mate.kit < 0 && !mate.local;
    const ImU32 color = dead ? s.Color(200, 200, 196, 110) : p.mate;
    s.Box(x, y, w, row - 1, p.plate);
    s.Box(x, y, 3, row - 1, dead ? s.Color(120, 120, 118, 160) : p.mate);
    if (mate.local && mate.kit < 0)
      s.list->AddTriangleFilled(s.At(x + 15, y + 4), s.At(x + 20, y + 14), s.At(x + 10, y + 14), p.white);
    else look::KitSign(s, x + 15, y + 9.5f, dead ? -1 : mate.kit, color);
    s.Write(x + 27, y + 0.5f, mate.name, 15, dead ? color : p.white);
    if (mate.leader) {
      const float cx = x + w - 11, cy = y + 9.5f;
      s.list->AddTriangleFilled(s.At(cx, cy - 4), s.At(cx + 4, cy + 3), s.At(cx - 4, cy + 3), p.orange);
    }
  }
}

void Map(const Pen& p, const Hud& hud) {
  // The game's map with its frame; its picture is the game's.
  constexpr float w = 166, head = 32, bottom = 668, edge = 3;  // the map's picture is from 502 on
  // Vietnam's is the game's own round one: the head stands over it and not on it.
  const bool round = hud.own_map && hud.map;
  const float x = round ? 190 - w * 0.5f : 96;
  const float y = round ? 430.f : hud.map ? 473.f : bottom - head;  // hardcore has no map, only its head
  const Stage& s = p.s;
  const ImU32 frame = s.Color(10, 10, 10, 255);
  const bool headed = hud.conquest || hud.rush;
  const float side = headed ? y + head : 502;
  if (hud.map && !round) {
    s.Box(x, side, edge, bottom - side, frame);
    s.Box(x + w - edge, side, edge, bottom - side, frame);
    s.Box(x, bottom - edge, w, edge, frame);
  }
  if (!headed) {
    if (round) return;
    s.Box(x, 500, w, 2, p.orange);
    return;
  }
  s.Box(x, y, w, head, frame);
  s.Box(x, y, w, 2, p.orange);
  const float blink = 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 9);
  for (int side = 0; side < 2; ++side) {
    const std::string team = Upper(MenuText(hud.team[side])), tickets = std::to_string(std::max(hud.tickets[side], 0));
    const ImU32 color = side ? p.foe : p.own;
    const auto place = [&](const std::string& text, float size) { return side ? x + w - 7 - s.Width(text, size) : x + 7; };
    s.Write(place(team, 13), y + 3, team, 13, color);
    if (hud.rush && (side == 0) != hud.attacking) continue;  // who defends has no count
    s.Write(place(tickets, 16), y + 14, tickets, 16, hud.tickets[side] < 10 ? s.Color(236, 84, 58, 120 + int(135 * blink)) : p.white);
  }
  const float middle = x + w * 0.5f;
  if (hud.rush) {
    // The crates: a diamond to attack, a square to defend, as their marks in the world.
    const auto color = p.colors.bomb_attack, own = p.colors.bomb_defend;
    const int count = (hud.crate[0] >= 0) + (hud.crate[1] >= 0);
    int at = 0;
    for (int i = 0; i < 2; ++i) {
      if (hud.crate[i] < 0) continue;
      const float cx = middle + (float(at++) - float(count - 1) * 0.5f) * 26, cy = y + 16;
      const bool gone = hud.crate[i] == 2, armed = hud.crate[i] == 1;
      const int alpha = gone ? 70 : armed ? 90 + int(165 * blink) : 255;
      const ImU32 line = p.Of(hud.attacking ? color : own, alpha), fill = p.Of(hud.attacking ? color : own, armed ? alpha * 2 / 3 : alpha / 5);
      if (hud.attacking) {
        const ImVec2 a = s.At(cx, cy - 11), b = s.At(cx + 11, cy), c = s.At(cx, cy + 11), d = s.At(cx - 11, cy);
        s.list->AddQuadFilled(a, b, c, d, fill);
        s.list->AddQuad(a, b, c, d, line, 1.6f * s.scale);
      } else {
        s.Box(cx - 8.5f, cy - 8.5f, 17, 17, fill);
        s.list->AddRect(s.At(cx - 8.5f, cy - 8.5f), s.At(cx + 8.5f, cy + 8.5f), line, 0, 0, 1.6f * s.scale);
      }
      const std::string letter(1, char('A' + i));
      s.Write(cx - s.Width(letter, 13) * 0.5f, cy - 8.5f, letter, 13, s.Color(255, 255, 255, gone ? 90 : 255));
      if (gone) s.list->AddLine(s.At(cx - 9, cy + 9), s.At(cx + 9, cy - 9), s.Color(255, 255, 255, 150), 1.6f * s.scale);
    }
    return;
  }
  const auto of = [&](int team, int alpha) { return p.Of(team == 2 ? p.colors.flag_own : team == 1 ? p.colors.flag_enemy : p.colors.flag_free, alpha); };
  // Leave room for a three-digit ticket count even on nine-flag layouts.
  const float gap = std::min(15.f, 82.f / float(std::max(hud.flags, 1)));
  const float radius = std::min(5.5f, gap * 0.38f);
  for (int i = 0; i < hud.flags; ++i) {
    const float cx = middle + (float(i) - float(hud.flags - 1) * 0.5f) * gap, cy = y + 22;
    const int alpha = hud.flag_blinks[i] ? 70 + int(185 * blink) : 255;
    const ImVec2 a = s.At(cx, cy - radius), b = s.At(cx + radius, cy), c = s.At(cx, cy + radius), d = s.At(cx - radius, cy);
    if (hud.flag[i]) s.list->AddQuadFilled(a, b, c, d, of(hud.flag[i], alpha * 2 / 5));
    s.list->AddQuad(a, b, c, d, of(hud.flag[i], alpha), 1.5f * s.scale);
  }
  if (hud.capture) {
    // The flag that is taken or lost now.
    constexpr float bar = 70;
    s.Box(middle - bar * 0.5f, y + 8, bar, 4, s.Color(255, 255, 255, 50));
    s.Box(middle - bar * 0.5f, y + 8, bar * hud.capture_part, 4, p.Of(hud.capture_own ? p.colors.flag_own : p.colors.flag_enemy));
  }
}

// The computer's soldiers (Onslaught) have their kit's text for a name: KILL_KIT0 to KILL_KIT3.
std::string SoldierName(std::string_view name) { return name.starts_with("KILL_KIT") ? FieldText(name) : std::string(name); }

// One line of who killed whom, from x to the right or around it.
void KillRow(const Pen& p, Stage s, const Hud::Kill& kill, float x, float y, float size, bool middle) {
  s.fade = kill.fade;
  const auto side = [&](int team) {
    const icons::Rgb c = team == 1 ? p.colors.squad : team == 2 ? p.colors.friendly : p.colors.enemy;
    return team ? s.Color(c.r, c.g, c.b) : s.Color(240, 240, 236);
  };
  const std::string who = SoldierName(kill.who), whom = SoldierName(kill.whom);
  std::string by = FieldText(kill.by);
  for (const char* label : {"TANK CANNON SHERMAN", "TANK CANON SHERMAN"}) {
    if (const auto pos = Upper(by).find(label); pos != std::string::npos) by.replace(pos, std::strlen(label), "M4 Sherman");
  }
  constexpr float gap = 7, pad = 8;
  const float a = s.Width(who, size), b = s.Width(by, size), c = whom.empty() ? 0 : gap + s.Width(whom, size);
  const float w = a + gap + b + c + 2 * pad, h = size + 7;
  if (middle) x -= w * 0.5f;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 150));
  s.Box(x, y, 3, h, side(kill.who_side));
  y += 2;
  s.Write(x + pad, y, who, size, side(kill.who_side));
  s.Write(x + pad + a + gap, y, by, size, s.Color(214, 214, 210));
  if (c > 0) s.Write(x + pad + a + gap + b + gap, y, whom, size, side(kill.whom_side));
}

void Kills(const Pen& p, const Hud& hud, float size) {
  const float top = hud.killed && hud.killer.shown ? 146.f : 48.f;
  const Stage feed = Around(p.s, 96, top, size), own = Around(p.s, 640, 546, size);
  for (int i = 0; i < hud.feed_count; ++i) KillRow(p, feed, hud.feed[i], 96, top + hud.feed[i].y, 14, false);
  for (int i = 0; i < hud.own_count; ++i) KillRow(p, own, hud.own[i], 640, 560 + hud.own[i].y, 15, true);
}

void Points(const Pen& p, const Hud& hud, float size) {
  Stage s = Around(p.s, 640, 546, size);
  s.fade = hud.score_fade;
  const std::string text = Upper(FieldText(hud.score));
  const float w = s.Width(text, 19);
  Edged(s, 640 - w * 0.5f, 505, text, 19, s.Color(240, 240, 236));
  if (hud.total <= 0) return;
  Edged(s, 640 + w * 0.5f + 14, 498, "+" + std::to_string(hud.total), 27, s.Color(236, 140, 22));
}

// Who it was, along the top; the game's tip at the bottom right.
void Killer(const Pen& p, const Hud& hud) {
  const Stage& s = p.s;
  const Hud::Killer& k = hud.killer;
  constexpr float x = 66, y = 40, h = 92, first = 280, top = y + 24, pictures = 40;
  const ImU32 plate = s.Color(10, 10, 10, 205), line = s.Color(255, 255, 255, 34);
  if (k.suicide) {
    s.Box(x, y, 300, 46, plate);
    s.Box(x, y, 4, 46, p.orange);
    s.Write(x + 18, y + 6, Upper(FieldText("HUD_KILL_CAM_SUICIDE_MSG")), 26, p.white, true);
  } else if (k.shown) {
    struct Cell {
      const char* title;
      float w;
    };
    const bool specials = k.special[0][0] || k.special[1][0];
    const Cell cells[] = {{"HUD_KILL_CAM_RANK", 118}, {"HUD_KILL_CAM_HEALTH", 96}, {"HUD_KILL_CAM_KIT", 104}, {"HUD_KILL_CAM_WEAPON", 158},
                          {"HUD_KILL_CAM_SPEC", specials ? 250.f : 0.f}};
    float w = first;
    for (const Cell& cell : cells) w += cell.w;
    s.Box(x, y, w, h, plate);
    s.Box(x, y, w, 2, p.orange);
    s.Box(x, y, 4, h, k.nemesis ? p.red : p.orange);
    look::Fit(s, x + 18, y + 13, first - 30, Upper(FieldText(k.nemesis ? "HUD_KILL_CAM_NEMESIS" : "HUD_KILL_CAM_KILLER")), 15, k.nemesis ? p.red : p.orange);
    look::Fit(s, x + 18, y + 37, first - 30, SoldierName(k.name), 27, p.white);
    float at = x + first;
    for (int i = 0; i < 5; ++i) {
      const float cw = cells[i].w, middle = at + cw * 0.5f, words = y + h - 24;
      if (cw <= 0) continue;
      s.Box(at, y + 10, 1, h - 20, line);
      std::string title = Upper(FieldText(cells[i].title));
      if (title.ends_with(':')) title.pop_back();
      look::Fit(s, at + 6, y + 6, cw - 12, title, 11.5f, p.grey, 'c');
      const auto under = [&](const std::string& text, float from, float room) { look::Fit(s, from + 6, words, room - 12, Upper(text), 14, p.white, 'c'); };
      if (i == 0) {
        Picture(s, k.rank_picture, at + 8, top, cw - 16, pictures);
        under(FieldText(k.rank), at, cw);
      } else if (i == 1) {
        const int part = int(std::lround(k.health * 100));
        const std::string text = std::to_string(part) + "%";
        const ImU32 color = part > 60 ? p.white : part > 25 ? p.orange : p.red;
        s.Write(middle - s.Width(text, 24) * 0.5f, y + 28, text, 24, color);
        s.Box(at + 14, words + 6, cw - 28, 5, s.Color(255, 255, 255, 46));
        s.Box(at + 14, words + 6, (cw - 28) * k.health, 5, color);
      } else if (i == 2) {
        if (k.kit >= 0 && k.kit <= 4) {
          look::KitSign(s, middle, top + pictures * 0.5f, k.kit, p.white, 2.3f);
          under(MenuText(kits::LabelKey(k.kit, ActiveSet())), at, cw);
        }
      } else if (i == 3) {
        Picture(s, k.weapon_picture, at + 10, top, cw - 20, pictures);
        under(FieldText(k.weapon), at, cw);
      } else {
        const int count = (k.special[0][0] != 0) + (k.special[1][0] != 0);
        const float room = cw / float(std::max(count, 1));
        float from = at;
        for (int j = 0; j < 2; ++j) {
          if (!k.special[j][0]) continue;
          Picture(s, k.special_picture[j], from + 10, top, room - 20, pictures);
          under(FieldText(k.special[j]), from, room);
          from += room;
        }
      }
      at += cw;
    }
  }
  if (!k.tip[1][0]) return;
  constexpr float right = look::kRight, w = look::kSide, pad = 14;
  const std::string words = FieldText(k.tip[1]);
  const float tall = Stage::Font(false)->CalcTextSizeA(16 * s.scale, FLT_MAX, (w - 2 * pad - 4) * s.scale, words.c_str()).y / s.scale + 42, ty = 662 - tall;
  s.Box(right - w, ty, w, tall, plate);
  s.Box(right - w, ty, 4, tall, p.orange);
  look::Fit(s, right - w + pad + 4, ty + 8, w - 2 * pad, Upper(FieldText(k.tip[0])), 14, p.orange);
  s.WriteWrapped(right - w + pad + 4, ty + 29, w - 2 * pad - 4, words, 16, p.white);
}

// What the use key does here, where the game writes it; under it how far a charge is armed or disarmed.
void Prompt(const Pen& pen, const Hud& hud, float dt, float bigger) {
  static float shown = 0;
  static bool worked = false;
  constexpr float middle = 640, y = 409, h = 30, size = 17, pad = 14;
  Stage s = Around(pen.s, middle, y + h * 0.5f, bigger);
  s.fade = hud.prompt_fade;
  const look::Ink ink = look::InkOf(s);
  const bool reload = std::string_view(hud.prompt) == "HUD_CTX_RELOAD";
  std::string text = Upper(FieldText(hud.prompt));
  const std::string key = hud.prompt_plain ? std::string() : Upper(keybinds::DisplayName(keybinds::FirstKey(
      hud.place <= 0 || hud.place > 8 ? reload ? "keybind_x" : "keybind_b" : reload ? "bfbc2_vkey_reload" : "bfbc2_vkey_exit")));
  const bool pictures = hud.item[0].picture[0] || hud.item[1].picture[0];
  if (hud.item[0].name[0] && !pictures) text += "  " + Upper(FieldText(hud.item[0].name));
  const float cap = key.empty() ? 0 : look::KeyWidth(s, key) + 9, w = std::max(cap + s.Width(text, size) + 2 * pad, hud.work ? 220.f : 0.f);
  const float x = middle - w * 0.5f, in = middle - (cap + s.Width(text, size)) * 0.5f;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 190));
  s.Box(x, y, w, 2, ink.orange);
  if (cap > 0) look::KeyCap(s, in, y + 4, key);
  s.Write(in + cap, y + 6, text, size, ink.white);
  if (hud.item_kit >= 0) {
    s.Box(middle - 22, y + h + 3, 44, 36, s.Color(10, 10, 10, 190));
    look::KitSign(s, middle, y + h + 21, hud.item_kit, ink.white, 2);
  } else if (pictures) {
    const int count = hud.item[1].name[0] ? 2 : 1;
    constexpr float each = 150, gap = 3;
    float at = middle - (each * float(count) + gap * float(count - 1)) * 0.5f;
    for (int i = 0; i < count; ++i, at += each + gap) {
      s.Box(at, y + h + 3, each, 58, s.Color(10, 10, 10, 190));
      Picture(s, hud.item[i].picture, at + 10, y + h + 6, each - 20, 34);
      look::Fit(s, at + 6, y + h + 41, each - 12, Upper(FieldText(hud.item[i].name)), 13, ink.white, 'c');
    }
  }
  if (!worked || !hud.work || hud.work_part < shown - 0.2f) shown = hud.work_part;
  worked = hud.work;
  if (!hud.work) return;
  shown += (hud.work_part - shown) * std::min(1.f, dt * 16);
  const bool disarm = std::string_view(hud.prompt).find("DISARM") != std::string_view::npos;
  const icons::Rgb c = disarm ? pen.colors.bomb_defend : pen.colors.bomb_attack;
  s.Box(x, y + h + 3, w, 14, s.Color(10, 10, 10, 190));
  s.Box(x + 3, y + h + 6, w - 6, 8, s.Color(255, 255, 255, 40));
  s.Box(x + 3, y + h + 6, (w - 6) * shown, 8, s.Color(c.r, c.g, c.b));
}

// The vehicle: what it is, how much of it is left, who sits where. Over the ammunition, as wide as its box.
void Vehicle(const Pen& p, const Hud& hud) {
  const Stage& s = p.s;
  const Hud::Vehicle& v = hud.vehicle;
  constexpr float x = 1024, w = 155, h = 46, row = 19;
  const float y = (hud.ammo ? 612.f - 5 : 668.f) - h;
  const float blink = 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 9);
  s.Box(x, y, w, h, p.plate);
  s.Box(x, y, w, 2, p.orange);
  const bool low = v.health < 33;
  const ImU32 color = v.repair ? p.mate : low ? s.Color(236, 84, 58, 120 + int(135 * blink)) : p.white;
  const std::string part = std::to_string(v.health) + "%";
  const float room = s.Width(part, 21);
  // The name as large as it fits beside the number.
  std::string name = Upper(v.name);
  const float place = w - 24 - room;
  if (const size_t word = name.find(' '); word != std::string::npos && s.Width(name, 10.5f) > place) name.resize(word);  // "UH-60"
  const float wide = s.Width(name, 13), letters = wide > place ? std::max(9.f, 13 * place / wide) : 13.f;
  look::Fit(s, x + 9, y + 11 + (13 - letters) * 0.6f, place + 2, name, letters, p.grey);
  s.Write(x + w - 9 - room, y + 6, part, 21, color);
  s.Box(x + 9, y + 34, w - 18, 5, s.Color(255, 255, 255, 46));
  s.Box(x + 9, y + 34, (w - 18) * float(v.health) / 100, 5, color);
  for (int i = 0; i < v.seats; ++i) {
    const auto& seat = v.seat[i];
    const float top = y - 3 - float(v.seats - i) * row;
    const bool free = !seat.name[0];
    const ImU32 ink = free ? s.Color(200, 200, 196, 110) : seat.side == 1 ? p.mate : p.own;
    s.Box(x, top, w, row - 1, p.plate);
    s.Box(x, top, 3, row - 1, free ? s.Color(120, 120, 118, 160) : ink);
    const float cx = x + 15, cy = top + 9;
    const float unit = s.scale;
    if (seat.kind == 1) {  // a wheel
      s.list->AddCircle(s.At(cx, cy), 5.2f * unit, ink, 0, 1.5f * unit);
      s.list->AddCircleFilled(s.At(cx, cy), 1.5f * unit, ink);
      for (const auto& [dx, dy] : {ImVec2(-5, 0), ImVec2(5, 0), ImVec2(0, 5)}) s.list->AddLine(s.At(cx, cy), s.At(cx + dx, cy + dy), ink, 1.3f * unit);
    } else if (seat.kind == 2) {  // a gun
      s.Box(cx - 5.5f, cy - 0.5f, 6, 4.5f, ink);
      s.Box(cx, cy + 0.4f, 6.5f, 2, ink);
      s.Box(cx - 4.2f, cy - 3.5f, 3, 2.4f, ink);
    } else {  // a head and shoulders
      s.list->AddCircleFilled(s.At(cx, cy - 2.8f), 2.4f * unit, ink);
      s.list->PathArcTo(s.At(cx, cy + 5), 4.6f * unit, 3.1416f, 6.2832f);
      s.list->PathFillConvex(ink);
    }
    const std::string name = free ? seat.locked ? "-" : FieldText("@PC_SEAT_FREE") : seat.name;
    look::Fit(s, x + 27, top + 1, w - 34, name, 14, free ? ink : p.white);
  }
}

// Squad deathmatch: the squads by their kills, over the map.
void Deathmatch(const Pen& p, const Hud& hud) {
  const Stage& s = p.s;
  constexpr float x = 96, w = 166, row = 20, head = 21;
  const float y = (hud.map ? 495.f : 668.f) - head - 4 * row;
  s.Box(x, y, w, head + 4 * row, p.plate);
  s.Box(x, y, w, 2, p.orange);
  s.Write(x + 9, y + 4, Upper(FieldText("@PC_KILLS_TO_WIN")), 12, p.grey);
  const std::string most = std::to_string(hud.kills_to_win);
  s.Write(x + w - 9 - s.Width(most, 13), y + 3.5f, most, 13, p.white);
  int order[4] = {0, 1, 2, 3};
  std::ranges::stable_sort(order, [&](int a, int b) { return hud.kills[a] > hud.kills[b]; });
  for (int i = 0; i < 4; ++i) {
    const int squad = order[i];
    const bool own = squad == hud.own_squad;
    const float top = y + head + float(i) * row;
    if (own) s.Box(x, top, w, row - 1, s.Color(255, 255, 255, 26));
    s.Box(x, top, 3, row - 1, own ? p.mate : p.foe);
    s.Write(x + 9, top + 1, std::to_string(i + 1), 14, p.grey);
    look::Fit(s, x + 24, top + 1, 98, Upper(MenuText("MP_LOADING_TEAM_TDM_" + std::to_string(squad))), 14, own ? p.mate : p.white);
    const std::string kills = std::to_string(hud.kills[squad]);
    s.Write(x + w - 9 - s.Width(kills, 15), top + 0.5f, kills, 15, own ? p.mate : p.white);
  }
}

// The first keys of these actions, side by side: "WASD", or the words when they are not single letters.
std::string KeysOf(std::initializer_list<const char*> rows) {
  std::string keys;
  for (const char* row : rows) keys += Upper(keybinds::FirstKey(row));
  return keys.size() == rows.size() ? keys : FieldText("@PC_MOVE_KEYS");
}

// The keys that change the seat: the one for the next seat when it has one, else "1 - 5".
std::string SeatKeys() {
  if (const std::string next = keybinds::FirstKey("bfbc2_vkey_next_seat"); !next.empty()) return Upper(keybinds::DisplayName(next));
  const std::string first = keybinds::FirstKey("bfbc2_vkey_seat_1"), last = keybinds::FirstKey("bfbc2_vkey_seat_5");
  return first.empty() || last.empty() ? Upper(keybinds::DisplayName(first + last))
                                       : Upper(keybinds::DisplayName(first)) + " - " + Upper(keybinds::DisplayName(last));
}

// The key of what the game explains or asks for, from the Controls page: by what the words are about, else by the pad's
// input that the game means (its InputNodeType), which is another action on foot, at a wheel and at a gun (hud.place).
std::string KeyOf(const char* text, int input, int place) {
  const auto key = [](const char* row) { return Upper(keybinds::DisplayName(keybinds::FirstKey(row))); };
  const bool pilot = place == int(keybinds::kPilot), uav = place == int(keybinds::kUav), gunner = place == 8;
  const bool drives = pilot || uav || place == int(keybinds::kGround), own_hands = !drives && !gunner;
  struct Means {
    std::string_view words;
    const char* foot;
    const char* wheel;  // null: the same
  };
  static constexpr Means kMeans[] = {
      {"VEHICLE_HINT_ACCELERATE", "bfbc2_vkey_forward", nullptr},
      {"VEHICLE_HINT_BRAKE", "bfbc2_vkey_back", nullptr},
      {"VEHICLE_HINT_FIRE", "bfbc2_vkey_fire", nullptr},
      {"VEHICLE_HINT_ZOOM", "bfbc2_vkey_secondary", "bfbc2_vkey_zoom"},
      {"VEHICLE_HINT_FLY_UP", "bfbc2_vkey_climb", nullptr},
      {"VEHICLE_HINT_FLY_DOWN", "bfbc2_vkey_descend", nullptr},
      {"TOOLTIP_SP_01_FIREWEAPON", "keybind_right_trigger", "bfbc2_vkey_fire"},
      {"TOOLTIP_SP_01_ZOOMWEAPON", "keybind_left_trigger", "bfbc2_vkey_zoom"},
      {"TOOLTIP_SP_01_THROWGRENADE", "keybind_left_shoulder", nullptr},
      {"TOOLTIP_SP_01_PLACETNT", "keybind_right_trigger", nullptr},
      {"TOOLTIP_SP_01_DETONATETNT", "keybind_left_trigger", nullptr},
      {"TOOLTIP_SP_01_USEKNIFE", "keybind_right_shoulder", nullptr},
      {"TOOLTIP_SP003B_KNIFE", "keybind_right_shoulder", nullptr},
      {"TOOLTIP_SP_01_CROUCH", "keybind_rstick_press", nullptr},
      {"TOOLTIP_SP_01_EXITVEHICLE", "bfbc2_vkey_exit", nullptr},
      {"TOOLTIP_SP_02_TANK_BINOCS", "bfbc2_fkey_special", "bfbc2_vkey_scoreboard"},
      {"TOOLTIP_SP_02_SWITCH_PRIMARY", "bfbc2_fkey_primary", nullptr},
  };
  const std::string_view words = text;
  // The text's name, or its words where the game had looked them up already.
  const auto is = [&](std::string_view name) {
    return words == name || (words.find('_') == std::string_view::npos && (place || !name.starts_with("VEHICLE_")) && words == FieldText(name));
  };
  if (is("VEHICLE_HINT_CHANGE_POSITION")) return SeatKeys();
  if (is("TOOLTIP_SP_01_LOOK")) return FieldText("@PC_MOUSE");
  // Climbing and diving by the throttle's words: the pilot's keys for it.
  if (pilot && is("VEHICLE_HINT_ACCELERATE")) return key("bfbc2_vkey_climb");
  if (pilot && is("VEHICLE_HINT_BRAKE")) return key("bfbc2_vkey_descend");
  for (const Means& m : kMeans) {
    if (is(m.words)) return key(!own_hands && !gunner && m.wheel ? m.wheel : m.foot);
  }
  if (input < 0) return {};
  if (input > 19 && input < 26) return FieldText("@PC_MOUSE");
  if (input > 33) return FieldText("@PC_MOUSE");
  if (input >= 16) {
    return pilot ? KeysOf({"bfbc2_vkey_yaw_left", "bfbc2_vkey_yaw_right"})
           : own_hands || gunner ? KeysOf({"keybind_lstick_up", "keybind_lstick_left", "keybind_lstick_down", "keybind_lstick_right"})
                                 : KeysOf({"bfbc2_vkey_forward", "bfbc2_vkey_left", "bfbc2_vkey_back", "bfbc2_vkey_right"});
  }
  // On foot and with his own weapon in a seat; at a gun; at a wheel. By the InputNodeType: Start, Back, Y, A, X, B, the
  // d-pad (up, down, left, right), LT, LB, RT, RB, the sticks pressed.
  static constexpr const char* kFoot[16] = {
      "keybind_start", "bfbc2_fkey_spot", "bfbc2_fkey_next_weapon", "keybind_a", "keybind_x", "keybind_b", "keybind_dpad_up",
      "keybind_dpad_down", "keybind_dpad_left", "keybind_dpad_right", "keybind_left_trigger", "keybind_left_shoulder",
      "keybind_right_trigger", "keybind_right_shoulder", "keybind_lstick_press", "keybind_rstick_press"};
  static constexpr const char* kGun[16] = {
      "bfbc2_vkey_menu", "bfbc2_vkey_spot", "bfbc2_vkey_switch_weapon", nullptr, "bfbc2_vkey_reload", "bfbc2_vkey_exit",
      "bfbc2_vkey_camera", "bfbc2_vkey_countermeasure", "bfbc2_vkey_countermeasure", "bfbc2_vkey_countermeasure",
      "bfbc2_vkey_secondary", "bfbc2_vkey_alt_fire", "bfbc2_vkey_fire", "bfbc2_vkey_alt_fire", "bfbc2_vkey_look_back", "bfbc2_vkey_look_back"};
  static constexpr const char* kWheel[16] = {
      "bfbc2_vkey_menu", "bfbc2_vkey_spot", "bfbc2_vkey_switch_weapon", nullptr, "bfbc2_vkey_reload", "bfbc2_vkey_exit",
      "bfbc2_vkey_camera", "bfbc2_vkey_countermeasure", "bfbc2_vkey_countermeasure", "bfbc2_vkey_countermeasure",
      "bfbc2_vkey_back", "bfbc2_vkey_fire", "bfbc2_vkey_forward", "bfbc2_vkey_secondary", "bfbc2_vkey_look_back", "bfbc2_vkey_look_back"};
  if (own_hands) {
    if (place && input == 3) return SeatKeys();
    return key(kFoot[input]);
  }
  if (input == 3) return SeatKeys();
  if (pilot && (input == 10 || input == 12)) return key(input == 12 ? "bfbc2_vkey_climb" : "bfbc2_vkey_descend");
  if (uav && (input == 10 || input == 11 || input == 12)) {
    return key(input == 10 ? "bfbc2_vkey_uav_up" : input == 11 ? "bfbc2_vkey_uav_down" : "bfbc2_vkey_fire");
  }
  return key(gunner ? kGun[input] : kWheel[input]);
}

// What the game explains, at the right side; beside a vehicle's seats.
void Hints(const Pen& p, const Hud& hud, float size) {
  const float right = hud.vehicle.shown ? 1012.f : 1179.f;
  Stage s = Around(p.s, right, 504, size);
  s.fade = hud.hint_fade;
  const look::Ink ink = look::InkOf(s);
  constexpr float row = 30, pad = 12, most = 470;
  float w = 0;
  int count = 0;
  for (const auto& hint : hud.hint) {
    if (!hint.text[0]) continue;
    const std::string key = KeyOf(hint.text, hint.input, hud.place);
    w = std::max(w, std::min(most, s.Width(FieldText(hint.text), 16)) + (key.empty() ? 0 : look::KeyWidth(s, key) + 9));
    ++count;
  }
  if (!count) return;
  w += 2 * pad;
  float y = 504 - float(count) * row * 0.5f;
  s.Box(right - w, y - 5, w, float(count) * row + 10, s.Color(10, 10, 10, 190));
  s.Box(right - w, y - 5, 4, float(count) * row + 10, ink.orange);
  for (const auto& hint : hud.hint) {
    if (!hint.text[0]) continue;
    const std::string key = KeyOf(hint.text, hint.input, hud.place);
    float at = right - w + pad + 2;
    if (!key.empty()) at += look::KeyCap(s, at, y + 4, key) + 9;
    look::Fit(s, at, y + 5, right - pad - at + 4, FieldText(hint.text), 16, ink.white);
    y += row;
  }
}

// A line in the middle on a plate.
void Line(const Stage& s, float y, const std::string& text, float size, ImU32 color, ImU32 mark) {
  const float w = std::min(s.Width(text, size), 900.f) + 32, h = size + 14;
  s.Box(640 - w * 0.5f, y, w, h, s.Color(10, 10, 10, 190));
  s.Box(640 - w * 0.5f, y, w, 2, mark);
  look::Fit(s, 640 - w * 0.5f + 16, y + 5, w - 32, text, size, color, 'c');
}

// What the server, the round or the campaign says in the middle.
void Messages(const Pen& p, const Hud& hud, float size) {
  Stage s = Around(p.s, 640, 200, size);
  const auto ink = [&](float fade) {
    s.fade = fade;
    return look::InkOf(s);
  };
  if (hud.last_man) {
    const look::Ink i = ink(1);
    Line(s, 60, Upper(FieldText("HUD_LAST_MAN_STANDING")), 18, i.red, i.red);
  }
  if (hud.order && hud.order_fade > 0.02f) {
    const look::Ink i = ink(hud.order_fade);
    const std::string title = Upper(FieldText(hud.order == 1 ? "SPAWN_HINT_ATTACKER" : "SPAWN_HINT_DEFENDER"));
    const std::string text = Upper(FieldText(hud.order == 1 ? "SPAWN_HINT_ATTACKER_SUB" : "SPAWN_HINT_DEFENDER_SUB"));
    const float w = std::max(s.Width(title, 46, true), s.Width(text, 20)) + 60;
    s.Box(640 - w * 0.5f, 98, w, 92, s.Color(10, 10, 10, 190));
    s.Box(640 - w * 0.5f, 98, w, 3, i.orange);
    s.Write(640 - s.Width(title, 46, true) * 0.5f, 106, title, 46, i.white, true);
    s.Write(640 - s.Width(text, 20) * 0.5f, 157, text, 20, i.orange);
  }
  float y = 206;
  if (hud.notice[0] && hud.notice_fade > 0.02f) {
    const look::Ink i = ink(hud.notice_fade);
    Line(s, y, FieldText(hud.notice), 19, i.white, i.orange);
    y += 38;
  }
  if (hud.revived[0] && hud.revived_fade > 0.02f) {
    const look::Ink i = ink(hud.revived_fade);
    Line(s, y, Upper(FieldText(hud.revived)), 18, i.white, p.mate);
    y += 38;
  }
  if (hud.counter[0]) {
    const look::Ink i = ink(1);
    Line(s, y, Upper(FieldText(hud.counter)) + "  " + hud.counter_left, 20, i.white, i.orange);
    y += 40;
  }
  if (hud.mission[0] && hud.mission_fade > 0.02f) {
    const look::Ink i = ink(hud.mission_fade);
    if (hud.mission_done) {
      Line(s, y, Upper(FieldText("HUD_OBJECTIVE_COMPLETED")), 15, i.orange, i.orange);
      Line(s, y + 32, FieldText(hud.mission), 20, i.white, s.Color(0, 0, 0, 0));
    } else {
      Line(s, y, FieldText(hud.mission), 20, i.white, i.orange);
      float at = y + 37;
      for (const auto& more : hud.mission_more) {
        if (!more[0] || std::string_view(more) == hud.mission) continue;
        Line(s, at, FieldText(more), 16, i.grey, s.Color(0, 0, 0, 0));
        at += 32;
      }
    }
  }
  if (hud.mission_death) {
    const look::Ink i = ink(1);
    Line(s, 340, Upper(FieldText("SP_YOU_WERE_KILLED")), 34, i.red, i.red);
  }
  if (hud.outcome) {
    const look::Ink i = ink(1);
    const std::string title = Upper(FieldText(hud.outcome == 1 ? "@PC_VICTORY" : "@PC_DEFEAT"));
    const float w = s.Width(title, 64, true) + 90;
    s.Box(640 - w * 0.5f, 268, w, 96, s.Color(10, 10, 10, 200));
    s.Box(640 - w * 0.5f, 268, w, 3, hud.outcome == 1 ? i.orange : i.red);
    s.Write(640 - s.Width(title, 64, true) * 0.5f, 281, title, 64, hud.outcome == 1 ? i.white : i.red, true);
    if (hud.outcome_text[0]) Line(s, 372, Upper(FieldText(hud.outcome_text)), 20, i.white, s.Color(0, 0, 0, 0));
  }
}

// A missile's lock on what is aimed at.
void Lock(const Pen& p, const Hud& hud, float size) {
  const Stage s = Around(p.s, 640, 600, size);
  const bool done = hud.lock > 0.995f;
  const float blink = 0.5f + 0.5f * std::sin(float(ImGui::GetTime()) * 14);
  const std::string text = Upper(FieldText(done ? "HUD_CTX_MISSILE_LOCK" : "@PC_LOCKING"));
  constexpr float w = 200, x = 640 - w * 0.5f, y = 596;
  const ImU32 color = done ? s.Color(236, 84, 58, 130 + int(125 * blink)) : p.white;
  s.Box(x, y, w, 40, p.plate);
  s.Box(x, y, w, 2, done ? p.red : p.orange);
  s.Write(640 - s.Width(text, 16) * 0.5f, y + 6, text, 16, color);
  s.Box(x + 10, y + 29, w - 20, 5, s.Color(255, 255, 255, 46));
  s.Box(x + 10, y + 29, (w - 20) * hud.lock, 5, done ? p.red : p.orange);
}

// The round's time in co-op, and the best one before.
void Timer(const Pen& p, const Hud& hud) {
  const Stage& s = p.s;
  constexpr float x = 96, w = 166, h = 46, y = 495 - h;
  s.Box(x, y, w, h, p.plate);
  s.Box(x, y, w, 2, p.orange);
  s.Write(x + 9, y + 6, FieldText(hud.timer), 21, p.white);
  if (hud.best[0]) s.Write(x + 9, y + 29, Upper(FieldText("HUD_BEST_TIME")) + "  " + FieldText(hud.best), 12, p.grey);
}

// Text in lines no longer than `width`.
std::vector<std::string> Wrapped(const Stage& s, const std::string& text, float size, float width) {
  std::vector<std::string> lines;
  std::string line;
  for (size_t at = 0; at < text.size();) {
    size_t end = text.find_first_of(" \n", at);
    if (end == std::string::npos) end = text.size();
    const std::string word = text.substr(at, end - at), longer = line.empty() ? word : line + ' ' + word;
    if (!line.empty() && s.Width(longer, size) > width) {
      lines.push_back(std::move(line));
      line = word;
    } else {
      line = longer;
    }
    if (end < text.size() && text[end] == '\n') {
      lines.push_back(std::move(line));
      line.clear();
    }
    at = end + 1;
  }
  if (!line.empty()) lines.push_back(std::move(line));
  return lines;
}

// What is said, at the bottom in the middle; it grows upwards.
void Subtitles(const Pen& p, const UiBridge::Extra& extra) {
  Stage s = p.s;
  s.fade = extra.subtitle_fade;
  constexpr float size = 20, row = 27, bottom = 640;
  std::vector<std::string> lines;
  for (const auto& text : extra.subtitle) {
    if (!text[0]) continue;
    for (std::string& line : Wrapped(s, FieldText(text), size, 820)) lines.push_back(std::move(line));
  }
  float y = bottom - row * float(lines.size());
  for (const std::string& line : lines) {
    const float w = s.Width(line, size);
    s.Box(640 - w * 0.5f - 12, y, w + 24, row, s.Color(10, 10, 10, 165));
    s.Write(640 - w * 0.5f, y + 3, line, size, s.Color(240, 240, 236));
    y += row;
  }
}

// Who made the game, while the campaign begins.
void Names(const Pen& p, const UiBridge::Extra& extra) {
  for (int side = 0; side < 2; ++side) {
    if (extra.credits_fade[side] < 0.01f) continue;
    Stage s = p.s;
    s.fade = extra.credits_fade[side];
    float y = 336;
    for (const auto& name : extra.credits[side]) {
      if (name[0]) {
        const std::string text = FieldText(name);
        Edged(s, side ? 1184 - s.Width(text, 18) : 96, y, text, 18, s.Color(240, 240, 236));
      }
      y += 23;
    }
  }
}

// A mission's bar or number.
void Meter(const Pen& p, const UiBridge::Extra& extra) {
  Stage s = p.s;
  s.fade = extra.meter_fade;
  const look::Ink ink = look::InkOf(s);
  constexpr float w = 260, x = 640 - w * 0.5f, y = 452;
  const std::string text = std::to_string(int(std::lround(extra.meter * 100)));
  if (extra.meter_number) {
    const float wide = s.Width(text, 30) + 36;
    s.Box(640 - wide * 0.5f, y - 10, wide, 44, s.Color(10, 10, 10, 190));
    s.Box(640 - wide * 0.5f, y - 10, wide, 2, ink.orange);
    s.Write(640 - s.Width(text, 30) * 0.5f, y - 4, text, 30, ink.white);
    return;
  }
  s.Box(x, y, w, 22, s.Color(10, 10, 10, 190));
  s.Box(x, y, w, 2, ink.orange);
  s.Box(x + 8, y + 9, w - 16, 6, s.Color(255, 255, 255, 46));
  s.Box(x + 8, y + 9, (w - 16) * extra.meter, 6, ink.orange);
}

// The gadgets that the soldier has, while one is chosen.
void Gadgets(const Pen& p, const UiBridge::Extra& extra) {
  Stage s = p.s;
  s.fade = extra.gadgets_fade;
  const look::Ink ink = look::InkOf(s);
  constexpr float w = 150, h = 74, gap = 4, y = 594;
  float x = 640 - (w * float(extra.gadgets) + gap * float(extra.gadgets - 1)) * 0.5f;
  for (int i = 0; i < extra.gadgets; ++i, x += w + gap) {
    const auto& gadget = extra.gadget[i];
    s.Box(x, y, w, h, s.Color(10, 10, 10, 190));
    s.Box(x, y, w, 2, ink.orange);
    Picture(s, gadget.picture, x + 10, y + 7, w - 20, 38);
    look::Fit(s, x + 6, y + 47, w - 12, Upper(FieldText(gadget.name)), 13, ink.white, 'c');
    s.Box(x + 10, y + h - 9, w - 20, 4, s.Color(255, 255, 255, 46));
    s.Box(x + 10, y + h - 9, (w - 20) * float(gadget.part) / 100, 4, gadget.part > 25 ? ink.orange : ink.red);
  }
}

// The game saves, or a picture was taken: at the right, under the frame rate.
void Note(Stage s, const UiBridge::Extra& extra) {
  s.fade = extra.note_fade;
  const look::Ink ink = look::InkOf(s);
  const std::string text = Upper(FieldText(extra.note));
  constexpr float right = look::kRight, y = 150, h = 32;
  const float lead = extra.turning ? 26.f : 0.f, w = s.Width(text, 16) + 28 + lead;
  s.Box(right - w, y, w, h, s.Color(10, 10, 10, 200));
  s.Box(right - w, y, 4, h, ink.orange);
  s.Write(right - w + 14 + lead, y + 6.5f, text, 16, ink.white);
  if (!extra.turning) return;
  const ImVec2 middle = s.At(right - w + 24, y + h * 0.5f);
  const float from = float(std::fmod(ImGui::GetTime() * 5, 6.2831853));
  s.list->AddCircle(middle, 7 * s.scale, s.Color(255, 255, 255, 50), 0, 2 * s.scale);
  s.list->PathArcTo(middle, 7 * s.scale, from, from + 1.9f);
  s.list->PathStroke(ink.orange, 0, 2 * s.scale);
}

void Paused(Stage s, float part, const ImVec2& size) {
  s.fade = part;
  s.list->AddRectFilled(ImVec2(0, 0), size, s.Color(8, 8, 8, 150));
  const std::string text = Upper(FieldText("GAME_PAUSED"));
  const look::Ink ink = look::InkOf(s);
  const float w = s.Width(text, 46, true) + 80;
  s.Box(640 - w * 0.5f, 316, w, 78, s.Color(10, 10, 10, 200));
  s.Box(640 - w * 0.5f, 316, w, 3, ink.orange);
  s.Write(640 - s.Width(text, 46, true) * 0.5f, 329, text, 46, ink.white, true);
}

// The game's movies take 30 steps a second, and what they fade is gone from them at the last one. Here a fade runs with
// the picture, and what is said stays until it is really gone.
struct Smooth {
  float shown = 0;
  bool Step(float target, float dt) {
    // A little faster to come than to go.
    shown += (target - shown) * (1 - std::exp(-dt * (target > shown ? 16.f : 11.f)));
    if (std::abs(target - shown) < 0.004f) shown = target;
    return shown > 0.02f;
  }
};

template <size_t N>
bool Same(const char (&a)[N], const char (&b)[N]) {
  return std::strncmp(a, b, N) == 0;
}

void RewardCard(Stage s, UiBridge::Rewards& pending, float dt) {
  using Reward = UiBridge::Reward;
  static Reward card;
  static float age = 0;
  static unsigned epoch = 0;
  static std::string last_badge;
  const auto current = pending.epoch.load();
  if (epoch != current) { card = {}; epoch = current; last_badge.clear(); }
  while (!card.title[0]) {
    if (!pending.Pop(card)) return;
    // A native award and replicated score change can describe the same
    // promotion, sometimes seconds apart. Compare the badge filenames.
    if (card.kind == Reward::Promotion && card.image[0]) {
      const std::string_view path(card.image);
      const auto badge = path.substr(path.find_last_of('/') + 1);
      if (last_badge == badge) { card = {}; continue; }
      last_badge = badge;
    }
    age = 0;
  }
  age += std::clamp(dt, 0.f, .1f);
  if (age >= 3.f) { card = {}; return; }
  s.fade = std::min({1.f, age / .16f, (3.f - age) / .3f});
  const auto ink = look::InkOf(s);
  constexpr const char* labels[] = {"AWARD EARNED", "UNLOCKED", "PROMOTED", "DOG TAGS TAKEN"};
  const float x = 880 + 24 * (1 - s.fade), y = 132;
  s.Box(x, y, 334, 74, s.Color(10, 14, 16, 226));
  s.Box(x, y, 334, 2, ink.orange);
  s.Box(x + 8, y + 9, 76, 56, s.Color(255, 255, 255, 14));
  if (card.kind == Reward::Dogtags) {
    for (int i = 0; i < 2; ++i) {
      const float left = x + 19 + i * 10, top = y + 20 + i * 10;
      s.list->AddRectFilled(s.At(left, top), s.At(left + 43, top + 23), i ? ink.white : ink.orange, 6 * s.scale);
      s.list->AddCircleFilled(s.At(left + 6, top + 11), 2 * s.scale, s.Color(20, 23, 25));
      for (int j = 0; j < 3; ++j) s.Box(left + 13, top + 6 + j * 5, j == 2 ? 14 : 23, 2, s.Color(40, 45, 47));
    }
  } else if (!Picture(s, card.image, x + 10, y + 10, 72, 54)) {
    // The console font doesn't include general-purpose symbol glyphs.
    if (card.kind == Reward::Unlock) {
      s.Box(x + 32, y + 33, 28, 20, ink.orange);
      s.list->AddCircle(s.At(x + 46, y + 31), 9 * s.scale, ink.orange, 24, 4 * s.scale);
      s.Box(x + 50, y + 27, 8, 6, s.Color(30, 32, 34));
      s.Box(x + 44, y + 39, 4, 8, s.Color(30, 32, 34));
    } else {
      for (float top : {y + 20, y + 30, y + 40}) {
        s.list->AddLine(s.At(x + 30, top + 8), s.At(x + 46, top), ink.orange, 4 * s.scale);
        s.list->AddLine(s.At(x + 46, top), s.At(x + 62, top + 8), ink.orange, 4 * s.scale);
      }
    }
  }
  look::Fit(s, x + 96, y + 13, 225, std::string(labels[card.kind]) +
            (card.detail[0] ? "   " + std::string(card.detail) : ""), 14, ink.orange);
  look::Fit(s, x + 96, y + 34, 225, card.title, 21, ink.white);
}

struct MinimapAtlasView {
  ImTextureData* texture = nullptr;
  int scale = 1, texture_w = 1, texture_h = 1;
};

MinimapAtlasView MinimapAtlas(bool conquest) {
  static ImTextureData* texture = nullptr;
  static icons::Palette painted{};
  static bool painted_conquest = false;
  static int scale = 2;
  const icons::Palette colors = icons::Colors();
  if (!texture || painted != colors || painted_conquest != conquest) {
    icons::Picture picture = icons::Draw(icons::Atlas::kUpdate3, scale, colors, conquest);
    if (!texture) {
      texture = IM_NEW(ImTextureData)();
      texture->Create(ImTextureFormat_RGBA32, int(picture.width), int(picture.height));
      texture->UseColors = true;
      ImGui::RegisterUserTexture(texture);
    }
    // The atlas stores blue, green, red, alpha. ImGui wants red, green, blue, alpha.
    for (size_t i = 0; i + 3 < picture.pixels.size(); i += 4) {
      texture->Pixels[i] = picture.pixels[i + 2];
      texture->Pixels[i + 1] = picture.pixels[i + 1];
      texture->Pixels[i + 2] = picture.pixels[i];
      texture->Pixels[i + 3] = picture.pixels[i + 3];
    }
    ImTextureDataQueueUpload(texture, 0, 0, int(picture.width), int(picture.height));
    painted = colors;
    painted_conquest = conquest;
  }
  return {texture, scale, texture ? texture->Width : 1, texture ? texture->Height : 1};
}

void TacticalViewport(const Pen& p, float vx, float vy, float vw, float vh, const UiBridge::Tactical& tac,
                      int& own_flags, int& foe_flags, int& free_flags) {
  const Stage& s = p.s;
  s.Box(vx, vy, vw, vh, s.Color(16, 16, 16, 255));
  s.list->AddRect(s.At(vx, vy), s.At(vx + vw, vy + vh), s.Color(255, 255, 255, 34), 0, 0, 1.2f * s.scale);
  for (int i = 1; i < 10; ++i) {
    const float gx = vx + vw * float(i) / 10.f, gy = vy + vh * float(i) / 10.f;
    s.Box(gx, vy, 1, vh, s.Color(255, 255, 255, i == 5 ? 20 : 10));
    s.Box(vx, gy, vw, 1, s.Color(255, 255, 255, i == 5 ? 20 : 10));
  }
  if (tac.valid) {
    auto& bridge = GetUiBridge();
    char level[sizeof(bridge.loading_level)]{};
    while (bridge.loading_lock.test_and_set(std::memory_order_acquire)) {}
    std::memcpy(level, bridge.loading_level, sizeof(level));
    bridge.loading_lock.clear(std::memory_order_release);
    std::string id(level);
    for (char& c : id) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    const bool converted = id.starts_with("bf2_") || id.starts_with("bf3_") ||
                           id.starts_with("bf1943_") || id.starts_with("bfbc1_");
    const auto* map = converted ? game_images::Find("levels/" + id + "/ui/minimaptexture", false) : nullptr;
    // Converted overviews are 2048 metres wide. One pixel per metre, both
    // axes reversed. Use the same projection for every overlay and direction.
    // Lock that frame so walking players cannot slide the picture.
    const float min_x = map ? -1024.f : tac.min_x, max_x = map ? 1024.f : tac.max_x;
    const float min_z = map ? -1024.f : tac.min_z, max_z = map ? 1024.f : tac.max_z;
    const float cx = (min_x + max_x) * .5f, cz = (min_z + max_z) * .5f;
    const float scale = std::min(vw / std::max(max_x - min_x, 600.f),
                                 vh / std::max(max_z - min_z, 480.f));
    const auto px = [&](float wx) { return vx + vw * .5f + (cx - wx) * scale; };
    const auto py = [&](float wz) { return vy + vh * .5f + (cz - wz) * scale; };
    s.list->PushClipRect(s.At(vx, vy), s.At(vx + vw, vy + vh), true);
    if (map) s.list->AddImage(map->texture->GetTexRef(), s.At(px(1024), py(1024)), s.At(px(-1024), py(-1024)));
    const auto atlas = MinimapAtlas(tac.rush ? false : true);
    const auto blit = [&](std::string_view name, float wx, float wz, float heading, float size) {
      if (!atlas.texture) return;
      icons::Cell cell{};
      if (!icons::FindCell(icons::Atlas::kUpdate3, name, cell)) return;
      const float u0 = float(cell.x) * atlas.scale / float(atlas.texture_w);
      const float v0 = float(cell.y) * atlas.scale / float(atlas.texture_h);
      const float u1 = float(cell.x + cell.w) * atlas.scale / float(atlas.texture_w);
      const float v1 = float(cell.y + cell.h) * atlas.scale / float(atlas.texture_h);
      const float cx = px(wx), cy = py(wz), half = size * 0.5f;
      const float c = std::cos(heading), sn = std::sin(heading);
      const auto corner = [&](float lx, float ly) {
        return s.At(cx + lx * c - ly * sn, cy + lx * sn + ly * c);
      };
      s.list->AddImageQuad(atlas.texture->GetTexRef(), corner(-half, -half), corner(half, -half), corner(half, half),
                           corner(-half, half), ImVec2(u0, v0), ImVec2(u1, v0), ImVec2(u1, v1), ImVec2(u0, v1));
    };
    const auto ride_name = [](uint8_t kind, uint8_t side) -> std::string_view {
      switch (kind) {
        case 1: return side == 1 ? "TankSquad" : side == 3 ? "TankEnemy" : side ? "TankFriendly" : "TankNeutral";
        case 2: return side == 1 ? "CarSquad" : side == 3 ? "CarEnemy" : side ? "CarFriendly" : "CarNeutral";
        case 3: return side == 1 ? "BoatSquad" : side == 3 ? "BoatEnemy" : side ? "BoatFriendly" : "BoatNeutral";
        case 4: return side == 1 ? "HeliSquad" : side == 3 ? "HeliEnemy" : side ? "HeliFriendly" : "HeliNeutral";
        case 5: return side == 1 ? "AirplaneSquad" : side == 3 ? "AirplaneEnemy" : side ? "AirplaneFriendly" : "AirplaneNeutral";
        case 6: return side == 1 ? "UAVSquad" : side == 3 ? "UAVEnemy" : side ? "UAVFriendly" : "UAVNeutral";
        default: return "Stationary";
      }
    };
    const auto soldier_name = [](uint8_t side) -> std::string_view {
      return side == 4 ? "LocalPlayer" : side == 1 ? "SquadMember" : side == 3 ? "EnemyPlayer" : "FriendlyPlayer";
    };
    for (int i = 0; i < tac.ride_count; ++i) {
      const auto& ride = tac.rides[i];
      blit(ride_name(ride.kind, ride.side), ride.x, ride.z, ride.heading, ride.kind ? 18.f : 16.f);
    }
    for (int i = 0; i < tac.ally_count; ++i) {
      const auto& mate = tac.allies[i];
      blit(soldier_name(mate.side), mate.x, mate.z, mate.heading, 14.f);
    }
    // A stopped HUD update (e.g. opening a menu) must not leave stale enemy markers.
    const bool fresh = std::chrono::steady_clock::now() - tac.sampled < std::chrono::milliseconds(150);
    for (int i = 0; fresh && i < tac.spotted_count; ++i) {
      const auto& target = tac.spotted[i];
      blit(soldier_name(target.side), target.x, target.z, target.heading, 14.f);
    }
    for (int i = 0; i < tac.flags; ++i) {
      const auto& flag = tac.flag[i];
      if (!flag.owner) ++free_flags;
      else if (tac.team && flag.owner == tac.team) ++own_flags;
      else ++foe_flags;
      const float fx = px(flag.x), fy = py(flag.z);
      std::string_view icon = "ConquestFlagNeutral";
      if (tac.rush) icon = flag.owner == tac.team ? "FocusPointDefend" : "FocusPointAttack";
      else if (flag.owner && tac.team && flag.owner == tac.team) icon = "ConquestFlagFriendly";
      else if (flag.owner) icon = "ConquestFlagEnemy";
      blit(icon, flag.x, flag.z, 0.f, tac.rush ? 20.f : 18.f);
      const std::string letter(1, flag.letter ? flag.letter : char('A' + i));
      const float lw = s.Width(letter, 12);
      s.Write(fx - lw * 0.5f, fy - 7.5f, letter, 12, s.Color(255, 255, 255, 245));
    }
    if (tac.player) {
      if (tac.player_kind) blit(ride_name(tac.player_kind, tac.player_side), tac.x, tac.z, tac.heading, 18.f);
      else blit("LocalPlayer", tac.x, tac.z, tac.heading, 16.f);
    }
    s.list->PopClipRect();
  } else {
    const std::string none = "WAITING FOR MAP DATA";
    s.Write(vx + (vw - s.Width(none, 18)) * 0.5f, vy + vh * 0.5f - 10, none, 18, p.faint);
  }
}

void BigMap(const Pen& p, const Hud& hud, const UiBridge::Tactical& tac) {
  const Stage& s = p.s;
  s.Box(0, 0, 1280, 720, s.Color(3, 3, 3, 112));
  constexpr float x = 268, y = 100, w = 744, h = 520;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 238));
  s.Box(x, y, w, 3, p.orange);
  s.Box(x, y, 4, h, p.orange);
  const std::string name = hud.map_name[0] ? FieldText(hud.map_name) : std::string("MAP");
  const std::string_view mode(hud.mode_id);
  std::string mode_name = mode == "squadrush"   ? FieldText("@MP_LOADING_GAME_MODE_SQGR")
                          : mode == "goldrush"  ? FieldText("@MP_LOADING_GAME_MODE_GR")
                          : mode == "tdm"       ? FieldText("@MP_LOADING_GAME_MODE_TDM")
                          : mode == "conquest"  ? FieldText("@MP_LOADING_GAME_MODE_CQ")
                          : mode == "onslaught" ? FieldText("@MAINMENU_COOP")
                          : mode.empty()        ? std::string("CONQUEST")
                                                : MenuText(mode);
  s.Write(x + 26, y + 15, "TACTICAL MAP", 13, p.orange);
  look::Fit(s, x + 26, y + 34, w - 280, Upper(name), 23, p.white);
  look::Fit(s, x + w - 256, y + 18, 230, Upper(mode_name), 15, p.orange, 'r');
  if (hud.conquest && !hud.rush) {
    const std::string own = Upper(MenuText(hud.team[0])) + "  " + std::to_string(std::max(hud.tickets[0], 0));
    const std::string foe = Upper(MenuText(hud.team[1])) + "  " + std::to_string(std::max(hud.tickets[1], 0));
    const float foe_w = s.Width(foe, 15), own_w = s.Width(own, 15);
    s.Write(x + w - 26 - foe_w, y + 42, foe, 15, p.foe);
    s.Write(x + w - 26 - foe_w - 14 - own_w, y + 42, own, 15, p.own);
  }
  if (hud.rush) {
    const int side = hud.attacking ? 0 : 1;
    const auto text = "ATTACKER TICKETS   " + std::to_string(std::max(hud.tickets[side], 0));
    look::Fit(s, x + w - 256, y + 42, 230, text, 14, hud.attacking ? p.own : p.foe, 'r');
  }
  const float vx = x + 18, vy = y + 70, vw = w - 36, vh = h - 126;
  int own_flags = 0, foe_flags = 0, free_flags = 0;
  TacticalViewport(p, vx, vy, vw, vh, tac, own_flags, foe_flags, free_flags);
  const float fy = y + h - 43;
  s.Box(x + 24, fy - 8, w - 48, 1, s.Color(255, 255, 255, 28));
  const std::string key = Upper(keybinds::DisplayName(keybinds::FirstKey("bfbc2_fkey_bigmap")));
  const float key_w = keybinds::FirstKey("bfbc2_fkey_bigmap").empty() ? 0.f : look::KeyWidth(s, key);
  if (key_w > 0) look::KeyCap(s, x + 24, fy, key);
  s.Write(x + 24 + key_w + (key_w > 0 ? 9 : 0), fy + 5, "CLOSE MAP", 14, p.grey);
  const auto legend = [&](float right, const std::string& label, int count, ImU32 color) {
    const std::string text = label + "  " + std::to_string(count);
    const float tw = s.Width(text, 14);
    s.Write(right - tw, fy + 5, text, 14, p.white);
    s.Box(right - tw - 14, fy + 8, 7, 7, color);
    return tw + 28;
  };
  if (tac.flags && hud.conquest && !hud.rush) {
    float right = x + w - 24;
    right -= legend(right, "NEUTRAL", free_flags, p.Of(p.colors.flag_free));
    right -= legend(right, "ENEMY FLAGS", foe_flags, p.Of(p.colors.flag_enemy));
    legend(right, "OUR FLAGS", own_flags, p.Of(p.colors.flag_own));
  }
}

void SmoothFades(Hud& hud, float dt) {
  static Hud last;
  static Smooth notice, revived, order, mission, score;
  const auto fade = [dt](Smooth& smooth, bool there, bool other, float& value, const auto& keep) {
    // Something new begins its own fade; what has left the game's movie fades on with its last words.
    if (there && other) smooth.shown = std::min(smooth.shown, 0.25f);
    const bool visible = smooth.Step(there ? value : 0, dt);
    if (!there && visible) keep();
    value = visible ? smooth.shown : 0;
  };
  fade(notice, hud.notice[0] && hud.notice_fade > 0.02f, !Same(hud.notice, last.notice), hud.notice_fade,
       [&] { std::memcpy(hud.notice, last.notice, sizeof(hud.notice)); });
  fade(revived, hud.revived[0] && hud.revived_fade > 0.02f, !Same(hud.revived, last.revived), hud.revived_fade,
       [&] { std::memcpy(hud.revived, last.revived, sizeof(hud.revived)); });
  fade(order, hud.order && hud.order_fade > 0.02f, hud.order != last.order, hud.order_fade, [&] { hud.order = last.order; });
  fade(mission, hud.mission[0] && hud.mission_fade > 0.02f, !Same(hud.mission, last.mission), hud.mission_fade, [&] {
    std::memcpy(hud.mission, last.mission, sizeof(hud.mission));
    hud.mission_done = last.mission_done;
  });
  // The points count up while they show: only their fade is made smooth.
  fade(score, hud.score[0] && hud.score_fade > 0.02f, false, hud.score_fade,
       [&] { std::memcpy(hud.score, last.score, sizeof(hud.score)); });
  last = hud;
}

}  // namespace

void DrawPauseOverview(const Stage& stage, std::string_view map_name, std::string_view mode_name,
                       const UiBridge::Tactical& tactical) {
  const Pen p(stage, icons::Colors());
  const Stage& s = p.s;
  // Cover the game's own map area on the right (its map starts at 524 in stage units), out to the window's edges.
  const ImGuiIO& io = ImGui::GetIO();
  s.list->AddRectFilled(ImVec2(s.At(520, 0).x, 0), io.DisplaySize, s.Color(8, 8, 8, 252));
  constexpr float x = 544, y = 48, w = 696, h = 624;
  s.Box(x, y, w, h, s.Color(10, 10, 10, 255));
  s.Box(x, y, w, 3, p.orange);
  s.Box(x, y, 4, h, p.orange);
  s.Write(x + 24, y + 14, "OVERVIEW", 13, p.orange);
  look::Fit(s, x + 24, y + 32, w - 240, Upper(std::string(map_name)), 25, p.white);
  look::Fit(s, x + w - 24 - 200, y + 20, 200, Upper(std::string(mode_name)), 14, p.orange, 'r');
  const float vx = x + 20, vy = y + 76, vw = w - 40, vh = h - 138;
  int own_flags = 0, foe_flags = 0, free_flags = 0;
  TacticalViewport(p, vx, vy, vw, vh, tactical, own_flags, foe_flags, free_flags);
  const float fy = y + h - 44;
  s.Box(x + 20, fy - 8, w - 40, 1, s.Color(255, 255, 255, 28));
  s.Write(x + 24, fy + 5, "FULL MAP", 14, p.grey);
  const auto legend = [&](float right, const std::string& label, int count, ImU32 color) {
    const std::string text = label + "  " + std::to_string(count);
    const float tw = s.Width(text, 14);
    s.Write(right - tw, fy + 5, text, 14, p.white);
    s.Box(right - tw - 14, fy + 8, 7, 7, color);
    return tw + 28;
  };
  if (tactical.flags && !tactical.rush) {
    float right = x + w - 24;
    right -= legend(right, "NEUTRAL", free_flags, p.Of(p.colors.flag_free));
    right -= legend(right, "ENEMY FLAGS", foe_flags, p.Of(p.colors.flag_enemy));
    legend(right, "OUR FLAGS", own_flags, p.Of(p.colors.flag_own));
  }
}

void DrawHud(ImGuiIO& io, bool menus) {
  UiBridge& bridge = GetUiBridge();
  bridge.hud_on = REXCVAR_GET(bfbc2_hud);
  const float size = float(std::clamp(REXCVAR_GET(bfbc2_prompt_size), 0.6, 1.6));
  bridge.prompt_size = size;
  bridge.sight_color = crosshair::SightColor();
  icons::Update(bridge.hud_on, bridge.conquest, bridge.sight_color);
  if (!bridge.hud_on.load() || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  while (bridge.hud_lock.test_and_set(std::memory_order_acquire)) {}
  const bool match = bridge.hud_up.load() && !menus, more = bridge.extra_up.load();
  static Hud hud;
  static UiBridge::Extra extra;
  UiBridge::Tactical tactical{};
  const bool big_map = match && bridge.big_map.load(std::memory_order_relaxed);
  if (match) hud = bridge.hud;
  if (more) extra = bridge.extra;
  const UiBridge::Sight sight = bridge.sight;
  bridge.hud_lock.clear(std::memory_order_release);
  if (big_map) {
    while (bridge.tactical_lock.test_and_set(std::memory_order_acquire)) {}
    tactical = bridge.tactical;
    bridge.tactical_lock.clear(std::memory_order_release);
  }
  game_font::Update(*io.Fonts);
  const Pen pen(StageOf(ImGui::GetBackgroundDrawList(), io.DisplaySize, 1), icons::Colors());
  if (!menus) crosshair::Draw(pen.s, sight, bridge.sight_hits, bridge.sight_kills, bridge.campaign);
  if (match) {
    SmoothFades(hud, io.DeltaTime);
    RewardCard(pen.s, bridge.rewards, io.DeltaTime);
    if ((hud.map || (hud.hardcore && (hud.conquest || hud.rush)))) Map(pen, hud);
    if (hud.deathmatch) Deathmatch(pen, hud);
    if (hud.timer[0]) Timer(pen, hud);
    if (hud.vehicle.shown) Vehicle(pen, hud);
    if (hud.mate_count || hud.looking) Squad(pen, hud);
    if (hud.ammo) Ammunition(pen, hud);
    if (hud.killed) Killer(pen, hud);
    if (hud.hint_fade > 0.02f) Hints(pen, hud, size);
    if (hud.lock > 0) Lock(pen, hud, size);
    Messages(pen, hud, size);
    if (hud.feed_count || hud.own_count) Kills(pen, hud, size);
    if (hud.score[0] && hud.score_fade > 0.02f) Points(pen, hud, size);
    if (hud.prompt[0] && hud.prompt_fade > 0.02f) Prompt(pen, hud, io.DeltaTime, size);
    if (big_map) BigMap(pen, hud, tactical);
  }
  if (!more) return;
  if (!menus) {
    if (extra.meter_fade > 0.02f) Meter(pen, extra);
    if (extra.gadgets && extra.gadgets_fade > 0.02f) Gadgets(pen, extra);
    Names(pen, extra);
    if (extra.subtitle_fade > 0.02f) Subtitles(pen, extra);
    if (extra.paused > 0.01f) Paused(pen.s, extra.paused, io.DisplaySize);
  }
  if (extra.note[0] && extra.note_fade > 0.02f) Note(StageOf(ImGui::GetForegroundDrawList(), io.DisplaySize, 1), extra);
}

}  // namespace bfbc2
