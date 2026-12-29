// The crosshairs on foot, the hit marker and the arrows of damage, drawn in the player's own style. How far they open,
// when they show and where they aim is the game's (its hud_crosshair movie, read in bfbc2_game_hud.cpp); scopes and
// vehicles keep the game's sights, drawn sharply (bfbc2_sight_atlas.cpp).
#include "bfbc2_crosshair.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

#include <imgui.h>

#include <rex/cvar.h>

#include "bfbc2_icons.h"

REXCVAR_DEFINE_STRING(bfbc2_crosshair, "classic", "BFBC2", "Crosshair on foot: classic, t, angled, circle, corners, chevron or dot");
REXCVAR_DEFINE_STRING(bfbc2_crosshair_shotgun, "circle", "BFBC2", "Crosshair of shotguns: circle, or same as the other weapons");
REXCVAR_DEFINE_STRING(bfbc2_crosshair_color, "F2F2EE", "BFBC2", "Colour of the crosshair (RRGGBB)");
REXCVAR_DEFINE_DOUBLE(bfbc2_crosshair_opacity, 0.9, "BFBC2", "How solid the crosshair is, 0.2 to 1");
REXCVAR_DEFINE_DOUBLE(bfbc2_crosshair_size, 1.0, "BFBC2", "Length of the crosshair's lines; 1 is the game's own");
REXCVAR_DEFINE_DOUBLE(bfbc2_crosshair_width, 2.0, "BFBC2", "Width of the crosshair's lines, in pixels of a 720p picture");
REXCVAR_DEFINE_BOOL(bfbc2_crosshair_outline, true, "BFBC2", "A dark edge around the crosshair and the hit marker");
REXCVAR_DEFINE_BOOL(bfbc2_crosshair_dot, false, "BFBC2", "A dot in the middle of the crosshair");
REXCVAR_DEFINE_BOOL(bfbc2_crosshair_moves, true, "BFBC2", "The crosshair opens as the shots spread");
REXCVAR_DEFINE_STRING(bfbc2_crosshair_reddot_color, "FF4632", "BFBC2", "Colour of the dot in a red dot sight (RRGGBB)");
REXCVAR_DEFINE_STRING(bfbc2_hitmarker, "cross", "BFBC2", "Hit marker: cross, slim, arrows, circle, dot or off");
REXCVAR_DEFINE_STRING(bfbc2_hitmarker_color, "F2F2EE", "BFBC2", "Colour of the hit marker (RRGGBB)");
REXCVAR_DEFINE_BOOL(bfbc2_hitmarker_kills_campaign, false, "BFBC2", "The hit marker shows kills in the campaign too; multiplayer always does");
REXCVAR_DEFINE_STRING(bfbc2_hitmarker_kill_color, "EC543A", "BFBC2", "Colour of the hit marker for a kill (RRGGBB)");
REXCVAR_DEFINE_DOUBLE(bfbc2_hitmarker_size, 1.0, "BFBC2", "Size of the hit marker; 1 is the game's own");
REXCVAR_DEFINE_DOUBLE(bfbc2_hitmarker_time, 0.25, "BFBC2", "How long the hit marker stays, in seconds");
REXCVAR_DEFINE_BOOL(bfbc2_sight_own_color, false, "BFBC2", "Vehicles' sights in one colour of your own; off: the game's");
REXCVAR_DEFINE_STRING(bfbc2_sight_color, "8CF09A", "BFBC2", "Colour of the vehicles' sights (RRGGBB)");

namespace bfbc2::crosshair {
namespace {

using icons::Rgb;
using Sight = UiBridge::Sight;

struct Look {
  std::string style, shotgun, hit;
  Rgb color, red_dot, hit_color, kill_color, friendly, enemy;
  float opacity, size, width, hit_size, hit_time;
  bool outline, dot, moves, kills_campaign;
};

// The settings are texts: read ten times a second.
const Look& Now() {
  static Look look;
  static double read = -1;
  const double now = ImGui::GetTime();
  if (read >= 0 && now - read < 0.1 && now >= read) return look;
  read = now;
  const icons::Palette marks = icons::Colors();
  look.style = REXCVAR_GET(bfbc2_crosshair);
  look.shotgun = REXCVAR_GET(bfbc2_crosshair_shotgun);
  look.hit = REXCVAR_GET(bfbc2_hitmarker);
  look.color = icons::ColorOf(REXCVAR_GET(bfbc2_crosshair_color), {242, 242, 238});
  look.red_dot = icons::ColorOf(REXCVAR_GET(bfbc2_crosshair_reddot_color), {255, 70, 50});
  look.hit_color = icons::ColorOf(REXCVAR_GET(bfbc2_hitmarker_color), {242, 242, 238});
  look.kill_color = icons::ColorOf(REXCVAR_GET(bfbc2_hitmarker_kill_color), {236, 84, 58});
  look.friendly = marks.friendly;
  look.enemy = marks.enemy;
  look.opacity = float(std::clamp(REXCVAR_GET(bfbc2_crosshair_opacity), 0.2, 1.0));
  look.size = float(std::clamp(REXCVAR_GET(bfbc2_crosshair_size), 0.4, 2.5));
  look.width = float(std::clamp(REXCVAR_GET(bfbc2_crosshair_width), 1.0, 5.0));
  look.hit_size = float(std::clamp(REXCVAR_GET(bfbc2_hitmarker_size), 0.5, 2.5));
  look.hit_time = float(std::clamp(REXCVAR_GET(bfbc2_hitmarker_time), 0.1, 1.0));
  look.outline = REXCVAR_GET(bfbc2_crosshair_outline);
  look.dot = REXCVAR_GET(bfbc2_crosshair_dot);
  look.moves = REXCVAR_GET(bfbc2_crosshair_moves);
  look.kills_campaign = REXCVAR_GET(bfbc2_hitmarker_kills_campaign);
  return look;
}

// Draws around a middle, in stage units from there. Straight lines end on whole pixels, the same on both sides of the
// middle, so they stay sharp. Everything is drawn twice: first the dark edge, wider, then the lines.
class Brush {
 public:
  Brush(const Stage& s, float x, float y, Rgb color, float alpha, bool outline)
      : list_(s.list), scale_(s.scale), middle_(s.At(x, y)), color_(color), alpha_(std::clamp(alpha, 0.f, 1.f) * s.fade), outline_(outline) {
    middle_ = ImVec2(std::round(middle_.x), std::round(middle_.y));
  }

  template <class Shape>
  void Paint(Shape shape) {
    if (alpha_ < 0.01f) return;
    if (outline_) {
      grow_ = std::max(1.f, std::round(0.9f * scale_));
      ink_ = IM_COL32(8, 8, 8, int(170 * alpha_));
      shape();
    }
    grow_ = 0;
    ink_ = IM_COL32(color_.r, color_.g, color_.b, int(255 * alpha_));
    shape();
  }
  // A box from (x0, y0) to (x1, y1), its sides on whole pixels.
  void Box(float x0, float y0, float x1, float y1) const {
    const auto at = [this](float v) { return v < 0 ? -std::round(-v * scale_) : std::round(v * scale_); };
    list_->AddRectFilled(ImVec2(middle_.x + at(x0) - grow_, middle_.y + at(y0) - grow_), ImVec2(middle_.x + at(x1) + grow_, middle_.y + at(y1) + grow_), ink_);
  }
  // A line along the x or the y axis, `width` wide.
  void Across(float x0, float x1, float y, float width) const { Box(x0, y - Half(width), x1, y + Half(width)); }
  void Down(float y0, float y1, float x, float width) const { Box(x - Half(width), y0, x + Half(width), y1); }
  void Line(float x0, float y0, float x1, float y1, float width) const {
    const float dx = x1 - x0, dy = y1 - y0, l = std::max(std::hypot(dx, dy), 1e-4f), ex = dx / l * grow_, ey = dy / l * grow_;
    list_->AddLine(ImVec2(middle_.x + x0 * scale_ - ex, middle_.y + y0 * scale_ - ey), ImVec2(middle_.x + x1 * scale_ + ex, middle_.y + y1 * scale_ + ey), ink_,
                   width * scale_ + 2 * grow_);
  }
  void Ring(float r, float width) const { list_->AddCircle(middle_, r * scale_, ink_, 0, width * scale_ + 2 * grow_); }
  // from, to: in degrees, 0 to the right, 90 down.
  void Arc(float r, float from, float to, float width) const {
    if (to <= from) return;
    const float more = grow_ / std::max(r * scale_, 1.f);
    list_->PathArcTo(middle_, r * scale_, from * 0.0174533f - more, to * 0.0174533f + more);
    list_->PathStroke(ink_, 0, width * scale_ + 2 * grow_);
  }
  void Dot(float r) const { list_->AddCircleFilled(middle_, r * scale_ + grow_, ink_); }
  void Triangle(ImVec2 a, ImVec2 b, ImVec2 c) const {
    if (grow_ > 0) {
      const ImVec2 p[] = {At(a), At(b), At(c)};
      list_->AddPolyline(p, 3, ink_, ImDrawFlags_Closed, 2 * grow_);
    }
    list_->AddTriangleFilled(At(a), At(b), At(c), ink_);
  }

 private:
  float Half(float width) const { return std::max(1.f, std::round(width * scale_ * 0.5f)) / scale_; }
  ImVec2 At(ImVec2 p) const { return ImVec2(middle_.x + p.x * scale_, middle_.y + p.y * scale_); }

  ImDrawList* list_;
  float scale_;
  ImVec2 middle_;
  Rgb color_;
  float alpha_, grow_ = 0;
  bool outline_;
  ImU32 ink_ = 0;
};

float DotSize(const Look& look) { return std::max(1.5f, look.width * 0.8f); }

// inner: from the middle to where the lines begin; length: the lines'.
void Lines(Brush& b, const Look& look, std::string_view style, float inner, float length) {
  const float w = look.width;
  inner = std::max(inner, 1.5f);
  length *= look.size;
  const float outer = inner + length;
  b.Paint([&] {
    if (style == "circle") {
      b.Ring(inner + 3.5f, w);
    } else if (style == "angled") {
      constexpr float k = 0.70711f;
      for (const auto& [x, y] : {ImVec2(-k, -k), ImVec2(k, -k), ImVec2(-k, k), ImVec2(k, k)}) b.Line(x * inner, y * inner, x * outer, y * outer, w);
    } else if (style == "corners") {
      const float at = inner + 2, arm = std::min(length * 0.6f, at);
      for (const float x : {-1.f, 1.f}) {
        for (const float y : {-1.f, 1.f}) {
          const float half = w * 0.5f, x1 = x * (at + half), y1 = y * (at + half);
          b.Box(std::min(x1, x1 - x * arm), std::min(y1, y1 - y * w), std::max(x1, x1 - x * arm), std::max(y1, y1 - y * w));
          b.Box(std::min(x1, x1 - x * w), std::min(y1, y1 - y * arm), std::max(x1, x1 - x * w), std::max(y1, y1 - y * arm));
        }
      }
    } else if (style == "chevron") {
      // Its point is where the shot goes; the lines beside it open.
      b.Line(0, 0, -length * 0.45f, length * 0.62f, w);
      b.Line(0, 0, length * 0.45f, length * 0.62f, w);
      const float from = std::max(inner, length * 0.45f + 4);
      b.Across(-from - length * 0.7f, -from, 0, w);
      b.Across(from, from + length * 0.7f, 0, w);
    } else if (style != "dot") {
      b.Across(-outer, -inner, 0, w);
      b.Across(inner, outer, 0, w);
      b.Down(inner, outer, 0, w);
      if (style != "t") b.Down(-outer, -inner, 0, w);
    }
  });
}

// The power tool, the medic's kit and the mortar: a bowl under the middle that fills.
void Tool(const Sight& sight, const Stage& s, const Look& look) {
  constexpr float r = 21, wide = 8;
  Brush back(s, 640, 360, {10, 10, 10}, 0.6f, false);
  back.Paint([&] { back.Arc(r, 0, 180, wide + 3); });
  Brush rest(s, 640, 360, {255, 255, 255}, 0.22f, false);
  rest.Paint([&] { rest.Arc(r, 4, 176, wide - 2); });
  if (sight.kind == Sight::kMortar) {
    const float part = std::clamp(sight.load, 0.f, 1.f);
    Brush fill(s, 640, 360, look.color, look.opacity, false);
    fill.Paint([&] {
      if (part <= 0.01f) return;
      fill.Arc(r, 4, 4 + 86 * part, wide - 2);
      fill.Arc(r, 176 - 86 * part, 176, wide - 2);
    });
    if (part > 0.01f) {
      // Where the shell comes down from: they fall one after another.
      const float run = float(std::fmod(ImGui::GetTime() * 1.6, 1.0));
      int i = 0;
      for (const auto& [x, y] : {ImVec2(-26.5f, -73.5f), ImVec2(0.5f, -83.5f), ImVec2(27.5f, -73.5f)}) {
        const float lit = 0.45f + 0.55f * std::max(0.f, 1 - 3 * std::abs(run - (0.2f + 0.3f * float(i++))));
        Brush mark(s, 640 + x, 360 + y, look.color, look.opacity * lit, look.outline);
        mark.Paint([&] {
          mark.Line(-15, -5, 0, 4, 2.4f);
          mark.Line(15, -5, 0, 4, 2.4f);
        });
      }
    }
    if (sight.load < 0) {
      Brush no(s, 640, 360, look.enemy, 1, look.outline);
      no.Paint([&] {
        no.Ring(34, 4);
        no.Line(-24, -24, 24, 24, 4);
      });
    }
    return;
  }
  if (sight.kind == Sight::kMedkit) {
    Brush cross(s, 640, 360, look.color, look.opacity, true);
    cross.Paint([&] {
      cross.Box(-6, -2, 6, 2);
      cross.Box(-2, -6, 2, 6);
    });
  }
  if (sight.arc_alpha < 0.02f) return;
  const Rgb green = icons::Colors().squad;
  Brush fill(s, 640, 360, sight.arc_change < 0 ? look.enemy : sight.arc_change > 0 ? green : look.color, sight.arc_alpha, false);
  fill.Paint([&] { fill.Arc(r, 176 - 172 * std::clamp(sight.arc, 0.f, 1.f), 176, wide - 2); });
}

void Cross(const Stage& s, const Sight& sight, const Look& look) {
  constexpr float x = 640, y = 360;
  Brush b(s, x, y, look.color, look.opacity * sight.alpha, look.outline);
  // The game's lines are 14 long, their middle at the spread.
  constexpr float kLength = 14;
  switch (sight.kind) {
    case Sight::kCross:
      Lines(b, look, look.style, (look.moves ? sight.spread : 14.f) - kLength / 2, kLength);
      break;
    case Sight::kRing:
      if (look.shotgun == "same") Lines(b, look, look.style, (look.moves ? sight.spread : 20.f) - kLength / 2, kLength);
      else b.Paint([&] { b.Ring((look.moves ? sight.spread : 28.f) * 1.0667f, look.width); });
      break;
    case Sight::kSmall:
      Lines(b, look, look.style, 4, 9);
      break;
    case Sight::kCruise:
    case Sight::kBomb: {
      // The target of a cruise missile (the game's cross) or a laser guided bomb (its dot), with the game's word for it.
      if (sight.kind == Sight::kCruise) Lines(b, look, "classic", 4, 9);
      Lines(b, look, "corners", 26, 14);
      if (sight.alpha < 0.02f) break;
      Stage words = s;
      words.fade *= sight.alpha;
      const std::string text = Upper(FieldText(sight.kind == Sight::kCruise ? "CRUISE" : "LASER BOMB"));
      const float w = words.Width(text, 15) + 18;
      words.Box(x - w * 0.5f, y - 62, w, 22, words.Color(10, 10, 10, 190));
      words.Box(x - w * 0.5f, y - 62, w, 2, look::InkOf(words).orange);
      words.Write(x - w * 0.5f + 9, y - 58.5f, text, 15, words.Color(240, 240, 236));
      break;
    }
    case Sight::kLadder: {
      // A grenade launcher: how far it falls, each mark farther.
      const float w = std::max(1.f, look.width * 0.75f);
      b.Paint([&] {
        b.Across(-18, -3, 0, look.width);
        b.Across(3, 18, 0, look.width);
        b.Down(3, 46, 0, w);
        b.Across(-13, 13, 13.5f, w);
        b.Across(-10, 10, 27.5f, w);
        b.Across(-7, 7, 45.5f, w);
      });
      break;
    }
    case Sight::kBrackets:
      b.Paint([&] {
        for (const float i : {-1.f, 1.f}) {
          for (const float j : {-1.f, 1.f}) {
            const float w = look.width;
            b.Box(std::min(i * 21, i * 32), std::min(j * 21, j * (21 + w)), std::max(i * 21, i * 32), std::max(j * 21, j * (21 + w)));
            b.Box(std::min(i * 21, i * (21 + w)), std::min(j * 21, j * 32), std::max(i * 21, i * (21 + w)), std::max(j * 21, j * 32));
          }
        }
      });
      break;
    case Sight::kRocket:
      b.Paint([&] {
        const float w = look.width * 1.6f;
        b.Across(-35, -9, 0, w);
        b.Across(9, 35, 0, w);
        b.Down(-35, -9, 0, w);
        b.Down(9, 35, 0, w);
      });
      break;
    case Sight::kTool:
    case Sight::kMedkit:
    case Sight::kMortar:
      if (sight.alpha > 0.02f) Tool(sight, s, look);
      break;
    default: break;
  }
  const bool lines = sight.kind == Sight::kCross || sight.kind == Sight::kRing || sight.kind == Sight::kSmall;
  const bool only_dot = lines && look.style == "dot" && (sight.kind != Sight::kRing || look.shotgun == "same");
  if (sight.dot || (lines && (look.dot || only_dot))) {
    // On an enemy or a friend the game colours the dot of what always has one.
    const Rgb color = !sight.dot ? look.color : sight.aim == 2 ? look.enemy : sight.aim == 1 ? look.friendly : look.color;
    Brush dot(s, x, y, color, look.opacity * (sight.dot ? sight.dot_alpha : sight.alpha), look.outline);
    dot.Paint([&] { dot.Dot(DotSize(look)); });
  }
  if (sight.red_dot) {
    // As the game places it.
    for (int i = 6; i > 0; --i) {
      Brush glow(s, x, y + 2.4f, look.red_dot, 0.07f, false);
      glow.Paint([&] { glow.Dot(1.4f + float(i) * 1.15f); });
    }
    Brush dot(s, x, y + 2.4f, look.red_dot, 1, false);
    dot.Paint([&] { dot.Dot(1.9f); });
    Brush heart(s, x, y + 2.4f, {255, 235, 230}, 0.75f, false);
    heart.Paint([&] { heart.Dot(0.8f); });
  }
  if (sight.friendly) {
    Brush sign(s, x, y, look.friendly, 0.95f, look.outline);
    sign.Paint([&] {
      sign.Ring(11, 2);
      sign.Line(-7, 7, 7, -7, 2);
    });
  }
}

// t: from the hit, 0 to 1.
void Hit(const Stage& s, float x, float y, const Look& look, bool kill, float t) {
  if (look.hit == "off" || t >= 1) return;
  const float size = look.hit_size * (1 + 0.18f * std::max(0.f, 1 - t * 5)) * (kill ? 1.12f : 1.f), alpha = t < 0.4f ? 1.f : 1 - (t - 0.4f) / 0.6f;
  Brush b(s, x, y, kill ? look.kill_color : look.hit_color, alpha, look.outline);
  constexpr float k = 0.70711f;
  constexpr ImVec2 kWays[] = {{-k, -k}, {k, -k}, {k, k}, {-k, k}};
  b.Paint([&] {
    if (look.hit == "circle") {
      b.Ring(13 * size, 2.2f);
    } else if (look.hit == "dot") {
      b.Dot(3.6f * size);
    } else if (look.hit == "arrows") {
      for (const ImVec2& w : kWays) {
        const ImVec2 tip(w.x * 8 * size, w.y * 8 * size), back(w.x * 18 * size, w.y * 18 * size), side(-w.y * 3.4f * size, w.x * 3.4f * size);
        b.Triangle(tip, ImVec2(back.x + side.x, back.y + side.y), ImVec2(back.x - side.x, back.y - side.y));
      }
    } else {
      const bool slim = look.hit == "slim";
      const float from = (slim ? 11.f : 7.f) * size, to = (slim ? 19.f : 18.f) * size, w = slim ? 1.4f : 2.4f;
      for (const ImVec2& way : kWays) b.Line(way.x * from, way.y * from, way.x * to, way.y * to, w);
    }
  });
}

// Where a hit came from: a bow around the middle, wider for a harder one.
void Blows(const Stage& s, const Sight& sight, const Look& look) {
  for (int i = 0; i < sight.blow_count; ++i) {
    const auto& blow = sight.blow[i];
    if (blow.fade < 0.02f) continue;
    const float r = blow.vehicle ? 92.f : 78.f, half = std::clamp(15 * blow.size, 10.f, 34.f), up = blow.turn - 90;
    const ImVec2 middle = s.At(640, 360);
    const Rgb c = look.enemy;
    const auto bow = [&](float from, float to, float width, ImU32 color) {
      s.list->PathArcTo(middle, r * s.scale, (up + from) * 0.0174533f, (up + to) * 0.0174533f);
      s.list->PathStroke(color, 0, width * s.scale);
    };
    const ImU32 dark = s.Color(8, 8, 8, int(130 * blow.fade));
    bow(-half - 1, half + 1, 9, dark);
    constexpr int kSteps = 14;  // it fades to its ends
    for (int k = 0; k < kSteps; ++k) {
      const float from = float(k) / kSteps * 2 - 1, to = float(k + 1) / kSteps * 2 - 1, off = std::abs(from + to) * 0.5f;
      bow(from * half, to * half, 6, s.Color(c.r, c.g, c.b, int(255 * (1 - off * off * 0.75f) * blow.fade)));
    }
    // The point outwards, to where it came from.
    const float a = up * 0.0174533f, x = std::cos(a), y = std::sin(a);
    const auto at = [&](float along, float aside) { return ImVec2(middle.x + (x * along - y * aside) * s.scale, middle.y + (y * along + x * aside) * s.scale); };
    s.list->AddTriangleFilled(at(r + 23, 0), at(r + 4.5f, -7.5f), at(r + 4.5f, 7.5f), dark);
    s.list->AddTriangleFilled(at(r + 19, 0), at(r + 4.5f, -5.5f), at(r + 4.5f, 5.5f), s.Color(c.r, c.g, c.b, int(255 * blow.fade)));
  }
}

}  // namespace

void Draw(const Stage& s, const Sight& sight, uint32_t hits, uint32_t kills, bool campaign) {
  static uint32_t seen_hits = 0, seen_kills = 0;
  static double hit_at = -10, kill_at = -10;
  const Look& look = Now();
  const double now = ImGui::GetTime();
  if (hits != seen_hits) hit_at = now;
  if (kills != seen_kills && (!campaign || look.kills_campaign)) kill_at = now;
  seen_hits = hits;
  seen_kills = kills;
  if (sight.up) Cross(s, sight, look);
  if (sight.blow_count) Blows(s, sight, look);
  // Without a crosshair too: through a sight, or when a grenade hits after the own soldier fell.
  const double kill_time = look.hit_time * 1.6;
  if (now - kill_at < kill_time) Hit(s, 640, 360, look, true, float((now - kill_at) / kill_time));
  else Hit(s, 640, 360, look, false, float((now - hit_at) / look.hit_time));
}

void Preview(const Stage& s, float x, float y, float w, float h) {
  const Look& look = Now();
  constexpr float gap = 4;
  constexpr int kPanes = 5;
  // Sky, grass, stone, sand and a dark room: how well it can be seen on each.
  constexpr Rgb kTop[kPanes] = {{150, 178, 200}, {74, 88, 52}, {120, 116, 108}, {188, 160, 116}, {30, 32, 36}},
                kLow[kPanes] = {{206, 214, 212}, {46, 56, 34}, {78, 76, 72}, {150, 120, 80}, {14, 15, 18}};
  constexpr const char* kNames[kPanes] = {"STANDING", "FIRING", "SHOTGUN", "HIT", "KILL"};
  const double now = ImGui::GetTime();
  const float each = (w - gap * float(kPanes - 1)) / float(kPanes);
  for (int i = 0; i < kPanes; ++i) {
    const float left = x + float(i) * (each + gap), cx = left + each * 0.5f, cy = y + h * 0.5f - 6;
    const ImU32 top = s.Color(kTop[i].r, kTop[i].g, kTop[i].b), low = s.Color(kLow[i].r, kLow[i].g, kLow[i].b);
    s.list->AddRectFilledMultiColor(s.At(left, y), s.At(left + each, y + h), top, top, low, low);
    s.Box(left, y + h - 20, each, 20, s.Color(10, 10, 10, 190));
    s.Write(cx - s.Width(kNames[i], 12) * 0.5f, y + h - 17.5f, kNames[i], 12, s.Color(226, 226, 222));
    s.list->PushClipRect(s.At(left, y), s.At(left + each, y + h - 20), true);
    // The stage's middle is moved to the pane's.
    Stage pane = s;
    pane.left += (cx - 640) * s.scale;
    pane.top += (cy - 360) * s.scale;
    Sight sight{};
    sight.up = true;
    sight.alpha = sight.dot_alpha = 1;
    sight.kind = i == 2 ? Sight::kRing : Sight::kCross;
    const float wave = 0.5f + 0.5f * std::sin(float(now) * 5);
    sight.spread = i == 1 ? 16 + 22 * wave : i == 2 ? 30.f : 15.f;
    Cross(pane, sight, look);
    if (i >= 3) {
      const double time = i == 4 ? look.hit_time * 1.6 : look.hit_time, turn = time + 0.55;
      Hit(pane, 640, 360, look, i == 4, float(std::fmod(now + (i == 4 ? 0.4 : 0), turn) / time));
    }
    s.list->PopClipRect();
  }
}

uint32_t SightColor() {
  if (!REXCVAR_GET(bfbc2_sight_own_color)) return 0;
  const Rgb c = icons::ColorOf(REXCVAR_GET(bfbc2_sight_color), {140, 240, 154});
  return 0x1000000u | uint32_t(c.r) << 16 | uint32_t(c.g) << 8 | c.b;
}

}  // namespace bfbc2::crosshair
