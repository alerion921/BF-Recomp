#include "bfbc2_hud_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#include <rex/cvar.h>

#include "bfbc2_game_font.h"
#include "bfbc2_menu_stage.h"
#include "bfbc2_ui_bridge.h"

REXCVAR_DEFINE_BOOL(bfbc2_hud, true, "BFBC2",
                    "Ammunition, squad and map in a match in the look of the PC menus; off: as the game draws them");

namespace bfbc2 {
namespace {

using Hud = UiBridge::Hud;

struct Pen : look::Ink {
  Stage s;
  ImU32 plate, own, foe, mate;
  explicit Pen(const Stage& stage)
      : look::Ink(look::InkOf(stage)), s(stage), plate(stage.Color(10, 10, 10, 176)), own(stage.Color(96, 190, 255)),
        foe(stage.Color(236, 84, 58)), mate(stage.Color(150, 214, 120)) {}
};

// The kit's sign, around its middle.
void Sign(const Pen& p, float x, float y, int kit, bool dead, ImU32 color) {
  ImDrawList* list = p.s.list;
  const auto at = [&](float dx, float dy) { return p.s.At(x + dx, y + dy); };
  const float line = 1.6f * p.s.scale;
  if (dead) {
    list->AddLine(at(-3.5f, -3.5f), at(3.5f, 3.5f), color, line);
    list->AddLine(at(-3.5f, 3.5f), at(3.5f, -3.5f), color, line);
  } else if (kit == 4) {  // medic: a cross
    p.s.Box(x - 1.6f, y - 5, 3.2f, 10, color);
    p.s.Box(x - 5, y - 1.6f, 10, 3.2f, color);
  } else if (kit == 2) {  // recon: a sight
    list->AddCircle(at(0, 0), 3.8f * p.s.scale, color, 0, line);
    list->AddLine(at(-6, 0), at(-2, 0), color, line);
    list->AddLine(at(2, 0), at(6, 0), color, line);
    list->AddLine(at(0, -6), at(0, -2), color, line);
    list->AddLine(at(0, 2), at(0, 6), color, line);
  } else if (kit == 1) {  // engineer: a spanner
    list->AddLine(at(-4, 4), at(2, -2), color, 2.4f * p.s.scale);
    list->PathArcTo(at(2.6f, -2.6f), 3 * p.s.scale, -0.1f, 4.8f);
    list->PathStroke(color, 0, 2 * p.s.scale);
  } else {  // assault: three rounds
    for (int i = -1; i < 2; ++i) {
      const float cx = x + float(i) * 3.8f;
      p.s.Box(cx - 1.2f, y - 2, 2.4f, 6.5f, color);
      list->AddTriangleFilled(p.s.At(cx, y - 5.5f), p.s.At(cx + 1.2f, y - 2), p.s.At(cx - 1.2f, y - 2), color);
    }
  }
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
  constexpr float x = 268, bottom = 648, row = 20;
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
    const bool dead = mate.kit < 0;
    const ImU32 color = dead ? s.Color(200, 200, 196, 110) : p.mate;
    s.Box(x, y, w, row - 1, p.plate);
    s.Box(x, y, 3, row - 1, dead ? s.Color(120, 120, 118, 160) : p.mate);
    Sign(p, x + 15, y + 9.5f, mate.kit, dead, color);
    s.Write(x + 27, y + 0.5f, mate.name, 15, dead ? color : p.white);
    if (mate.leader) {
      const float cx = x + w - 11, cy = y + 9.5f;
      s.list->AddTriangleFilled(s.At(cx, cy - 4), s.At(cx + 4, cy + 3), s.At(cx - 4, cy + 3), p.orange);
    }
  }
}

void Map(const Pen& p, const Hud& hud) {
  // The game's map with its frame; its picture is the game's.
  constexpr float x = 96, y = 473, w = 166, head = 32, bottom = 668, edge = 3;
  const Stage& s = p.s;
  const ImU32 frame = s.Color(10, 10, 10, 255);
  s.Box(x, y + head, edge, bottom - y - head, frame);
  s.Box(x + w - edge, y + head, edge, bottom - y - head, frame);
  s.Box(x, bottom - edge, w, edge, frame);
  if (!hud.conquest) {
    s.Box(x, y - 2, w, 2, p.orange);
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
    s.Write(place(tickets, 16), y + 14, tickets, 16, hud.tickets[side] < 10 ? s.Color(236, 84, 58, 120 + int(135 * blink)) : p.white);
  }
  const float middle = x + w * 0.5f;
  const auto of = [&](int team, int alpha) { return team == 2 ? s.Color(96, 190, 255, alpha) : team == 1 ? s.Color(236, 84, 58, alpha) : s.Color(226, 226, 222, alpha); };
  constexpr float gap = 15;
  for (int i = 0; i < hud.flags; ++i) {
    const float cx = middle + (float(i) - float(hud.flags - 1) * 0.5f) * gap, cy = y + 22;
    const int alpha = hud.flag_blinks[i] ? 70 + int(185 * blink) : 255;
    const ImVec2 a = s.At(cx, cy - 5.5f), b = s.At(cx + 5.5f, cy), c = s.At(cx, cy + 5.5f), d = s.At(cx - 5.5f, cy);
    if (hud.flag[i]) s.list->AddQuadFilled(a, b, c, d, of(hud.flag[i], alpha * 2 / 5));
    s.list->AddQuad(a, b, c, d, of(hud.flag[i], alpha), 1.5f * s.scale);
  }
  if (hud.capture) {
    // The flag that is taken or lost now.
    constexpr float bar = 70;
    s.Box(middle - bar * 0.5f, y + 8, bar, 4, s.Color(255, 255, 255, 50));
    s.Box(middle - bar * 0.5f, y + 8, bar * hud.capture_part, 4, hud.capture_own ? p.own : p.foe);
  }
}

}  // namespace

void DrawHud(ImGuiIO& io, bool menus) {
  UiBridge& bridge = GetUiBridge();
  bridge.hud_on = REXCVAR_GET(bfbc2_hud);
  if (!bridge.hud_up.load() || menus || !bridge.hud_on.load() || io.DisplaySize.x < 64 || io.DisplaySize.y < 64) return;
  while (bridge.hud_lock.test_and_set(std::memory_order_acquire)) {}
  const Hud hud = bridge.hud;
  bridge.hud_lock.clear(std::memory_order_release);
  game_font::Update(*io.Fonts);
  const Pen pen(StageOf(ImGui::GetBackgroundDrawList(), io.DisplaySize, 1));
  if (hud.map) Map(pen, hud);
  if (hud.mate_count || hud.looking) Squad(pen, hud);
  if (hud.ammo) Ammunition(pen, hud);
}

}  // namespace bfbc2
