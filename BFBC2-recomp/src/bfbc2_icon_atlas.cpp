// The game's icons for the small map and the world (flags, bombs, soldiers, vehicles, kits, orders), drawn anew in the
// look of the PC menus: flat shapes with a dark edge in the player's colours. Every icon stays at its place in the
// atlas, so the game shows them where and when it always did. Nothing of the game's pictures is used.
#include "bfbc2_icon_atlas.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <string_view>

namespace bfbc2::icons {
namespace {

#include "bfbc2_icon_atlas.inl"

struct V {
  float x, y;
};
constexpr Rgb kDark{10, 10, 10}, kWhite{242, 242, 238};
constexpr float kEdge = 1.25f;  // the dark edge's width, in the atlas' own pixels

// ---- Distances to shapes, below zero inside. Units: the atlas' own pixels, from the icon's middle, y down.

float Circle(V p, V c, float r) { return std::hypot(p.x - c.x, p.y - c.y) - r; }
float Box(V p, V c, float hw, float hh, float round = 0) {
  const float x = std::abs(p.x - c.x) - hw + round, y = std::abs(p.y - c.y) - hh + round;
  return std::hypot(std::max(x, 0.f), std::max(y, 0.f)) + std::min(std::max(x, y), 0.f) - round;
}
float Diamond(V p, V c, float half) { return (std::abs(p.x - c.x) + std::abs(p.y - c.y) - half) * 0.70711f; }
// A square without its corners' points.
float Cut(V p, V c, float half, float corner) {
  const float x = std::abs(p.x - c.x), y = std::abs(p.y - c.y);
  return std::max({x - half, y - half, (x + y - 2 * half + corner) * 0.70711f});
}
float Line(V p, V a, V b, float half) {
  const V d{b.x - a.x, b.y - a.y}, q{p.x - a.x, p.y - a.y};
  const float t = std::clamp((q.x * d.x + q.y * d.y) / (d.x * d.x + d.y * d.y), 0.f, 1.f);
  return std::hypot(q.x - d.x * t, q.y - d.y * t) - half;
}
float Polygon(V p, std::initializer_list<V> points) {
  const V* v = points.begin();
  const size_t n = points.size();
  float d = 1e9f;
  bool in = false;
  for (size_t i = 0, j = n - 1; i < n; j = i++) {
    d = std::min(d, Line(p, v[i], v[j], 0));
    if ((v[i].y > p.y) != (v[j].y > p.y) &&
        p.x < (v[j].x - v[i].x) * (p.y - v[i].y) / (v[j].y - v[i].y) + v[i].x) {
      in = !in;
    }
  }
  return in ? -d : d;
}
V Turn(V p, float degrees) {
  const float a = degrees * 0.0174533f, c = std::cos(a), s = std::sin(a);
  return {p.x * c + p.y * s, p.y * c - p.x * s};
}
float Any(std::initializer_list<float> d) { return std::min(d); }

// ---- One icon

class Canvas {
 public:
  Canvas(const Cell& cell, int scale) : w_(cell.w * scale), h_(cell.h * scale), s_(float(scale)), rgba_(size_t(w_) * h_ * 4) {}

  template <class Alpha>
  void Shade(Rgb color, Alpha alpha) {  // alpha of a place
    for (int y = 0; y < h_; ++y) {
      for (int x = 0; x < w_; ++x) {
        const float a = std::clamp(alpha(Place(x, y)), 0.f, 1.f);
        if (a <= 0) continue;
        float* to = &rgba_[(size_t(y) * w_ + x) * 4];
        const float c[3] = {color.r / 255.f, color.g / 255.f, color.b / 255.f};
        for (int i = 0; i < 3; ++i) to[i] = c[i] * a + to[i] * (1 - a);
        to[3] = a + to[3] * (1 - a);
      }
    }
  }
  template <class Shape>
  void Fill(Shape shape, Rgb color, float alpha = 1) {
    Shade(color, [&](V p) { return std::clamp(0.5f - shape(p) * s_, 0.f, 1.f) * alpha; });
  }
  // With the dark edge around it.
  template <class Shape>
  void Solid(Shape shape, Rgb color, float alpha = 1) {
    Fill([&](V p) { return shape(p) - kEdge; }, kDark, 0.85f * alpha);
    Fill(shape, color, alpha);
  }
  template <class Shape>
  void Ring(Shape shape, float width, Rgb color, float alpha = 1) {  // the shape's border, inwards
    Solid([&](V p) { return std::abs(shape(p) + width * 0.5f) - width * 0.5f; }, color, alpha);
  }
  // What a letter or number of the game's stands on: a dark plate with a coloured border.
  template <class Shape>
  void Plate(Shape shape, float border, Rgb color) {
    const auto part = [](uint8_t c) { return uint8_t(12 + c * 0.22f); };
    Fill([&](V p) { return shape(p) - kEdge; }, kDark, 0.85f);
    Fill(shape, {part(color.r), part(color.g), part(color.b)}, 0.8f);
    Fill([&](V p) { return std::abs(shape(p) + border * 0.5f) - border * 0.5f; }, color);
  }

  void Put(Picture& to, int x0, int y0, Rgb empty) const {
    for (int y = 0; y < h_; ++y) {
      for (int x = 0; x < w_; ++x) {
        const float* c = &rgba_[(size_t(y) * w_ + x) * 4];
        uint8_t* out = &to.pixels[(size_t(y0 + y) * to.width + size_t(x0 + x)) * 4];
        const float e[3] = {empty.b / 255.f, empty.g / 255.f, empty.r / 255.f};
        for (int i = 0; i < 3; ++i) {
          const float v = c[3] > 0.004f ? c[2 - i] / c[3] : e[i];
          out[i] = uint8_t(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f);
        }
        out[3] = uint8_t(std::clamp(c[3], 0.f, 1.f) * 255.f + 0.5f);
      }
    }
  }

 private:
  V Place(int x, int y) const { return {(x + 0.5f - w_ * 0.5f) / s_, (y + 0.5f - h_ * 0.5f) / s_}; }

  int w_, h_;
  float s_;
  std::vector<float> rgba_;  // times alpha
};

// ---- Shapes that several icons have

// An arrowhead with a notch, its point up.
float Arrow(V p, float half, float up, float down, float notch) {
  return Polygon(p, {{0, -up}, {half, down}, {0, down - notch}, {-half, down}});
}
float Cross(V p, float half, float thick) { return Any({Box(p, {}, half, thick), Box(p, {}, thick, half)}); }
float Wrench(V p, float size) {  // 1: 24 pixels long
  p = {p.x / size, p.y / size};
  p = Turn(p, -45);  // the head up and left
  const float head = std::max(Circle(p, {0, -7.5f}, 5.4f), -Box(p, {0, -12}, 1.9f, 5.2f));
  return Any({head, Box(p, {0, 3}, 2.1f, 8.6f, 1.6f)}) * size;
}
float Bolt(V p, float size) {
  p = {p.x / size, p.y / size};
  return Polygon(p, {{2.6f, -8}, {-4.4f, 1.2f}, {-0.6f, 1.2f}, {-2.6f, 8}, {4.4f, -1.6f}, {0.6f, -1.6f}}) * size;
}
float Sight(V p, float size) {
  p = {p.x / size, p.y / size};
  return Any({std::abs(Circle(p, {}, 4.9f)) - 0.95f, Box(p, {-5.6f, 0}, 2.4f, 0.85f), Box(p, {5.6f, 0}, 2.4f, 0.85f),
              Box(p, {0, -5.6f}, 0.85f, 2.4f), Box(p, {0, 5.6f}, 0.85f, 2.4f), Circle(p, {}, 1.1f)}) * size;
}
// Four corners of a square.
float Brackets(V p, float half, float arm, float width) {
  const V q{half - std::abs(p.x), half - std::abs(p.y)};
  return Any({Box(q, {arm * 0.5f, width * 0.5f}, arm * 0.5f, width * 0.5f), Box(q, {width * 0.5f, arm * 0.5f}, width * 0.5f, arm * 0.5f)});
}
float Pulse(V p) {
  return Any({Line(p, {-12, 0.5f}, {-6.5f, 0.5f}, 1.35f), Line(p, {-6.5f, 0.5f}, {-3, -7.5f}, 1.35f), Line(p, {-3, -7.5f}, {2.5f, 8}, 1.35f),
              Line(p, {2.5f, 8}, {5.5f, 0.5f}, 1.35f), Line(p, {5.5f, 0.5f}, {12, 0.5f}, 1.35f)});
}

void Vehicle(Canvas& c, std::string_view kind, Rgb color) {
  if (kind == "Tank") {
    c.Solid([](V p) { return Any({Box(p, {-5.1f, 2}, 1.8f, 8.4f, 0.6f), Box(p, {5.1f, 2}, 1.8f, 8.4f, 0.6f), Box(p, {0, 2.2f}, 4.4f, 7),
                                  Box(p, {0, -7.5f}, 1.1f, 5)}); }, color);
    c.Fill([](V p) { return std::abs(Circle(p, {0, 1.6f}, 3.9f)) - 0.55f; }, kDark, 0.9f);
  } else if (kind == "Car") {
    c.Solid([](V p) { return Any({Box(p, {}, 3.5f, 8.2f, 1.4f), Box(p, {-4.4f, -5}, 1.5f, 2.6f, 0.5f), Box(p, {4.4f, -5}, 1.5f, 2.6f, 0.5f),
                                  Box(p, {-4.4f, 5}, 1.5f, 2.6f, 0.5f), Box(p, {4.4f, 5}, 1.5f, 2.6f, 0.5f)}); }, color);
    c.Fill([](V p) { return Box(p, {0, -1.6f}, 2.5f, 1.5f, 0.4f); }, kDark, 0.9f);
  } else if (kind == "Boat") {
    c.Solid([](V p) { return Polygon(p, {{0, -10}, {3, -5.8f}, {4.4f, -1}, {4.2f, 8}, {-4.2f, 8}, {-4.4f, -1}, {-3, -5.8f}}); }, color);
    c.Fill([](V p) { return Box(p, {0, 2.6f}, 2.3f, 2.8f, 0.5f); }, kDark, 0.9f);
  } else if (kind == "Heli") {
    c.Solid([](V p) { return Any({Line(p, {-8, -9.5f}, {8, 5}, 0.9f), Line(p, {8, -9.5f}, {-8, 5}, 0.9f), Box(p, {0, -2.2f}, 2.6f, 5, 2.4f),
                                  Box(p, {0, 6}, 0.9f, 5.4f), Box(p, {0, 10.4f}, 3, 0.95f)}); }, color);
  } else if (kind == "Airplane") {
    // A top-down prop fighter. Broad tapered wings, a short engine
    // cowling and a distinct tail stay legible at minimap scale.
    c.Solid([](V p) {
      const V q{std::abs(p.x), p.y};
      return Any({Box(p, {0, -5}, 2.25f, 5.75f, 1.65f),
                  Box(p, {0, -10.5f}, 4.8f, 0.72f, 0.7f),
                  Polygon(q, {{-1, -5}, {9, -4.4f}, {12.4f, -3.3f}, {12.4f, -0.4f}, {2, 1.8f},
                              {1.15f, 7.2f}, {5.1f, 8.6f}, {5.1f, 10.6f}, {1, 10.1f}, {0.65f, 12}, {-1, 12}})});
    }, color);
    c.Fill([](V p) { return Box(p, {0, -2.6f}, 0.95f, 2.2f, 0.9f); }, kDark, 0.85f);
  } else {  // the UAV
    c.Solid([](V p) { return Polygon(p, {{0, -5}, {11.5f, 4}, {10.4f, 5.8f}, {2.6f, 2.2f}, {0, 4.6f}, {-2.6f, 2.2f}, {-10.4f, 5.8f}, {-11.5f, 4}}); }, color);
  }
}

// One icon by its name in the game's list. Returns the colour of the places without anything (what the filter mixes in).
Rgb Icon(Canvas& c, const Cell& cell, const Palette& colors, bool conquest, bool fighter_map) {
  const std::string_view name = cell.name;
  const int frame = cell.frame;
  const float t = float(frame);
  for (const std::string_view kind : {"Tank", "Car", "Boat", "Heli", "Airplane", "UAV"}) {
    if (!name.starts_with(kind) || name.starts_with("HeliTarget")) continue;
    std::string_view who = name.substr(kind.size());
    // The game's own atlas has these three the other way round.
    if (kind == "Airplane") who = who == "Enemy" ? "Friendly" : who == "Friendly" ? "Squad" : who == "Squad" ? "Enemy" : who;
    // Helicopter cells already have the correct team order. Keep the
    // native airplane permutation above exclusive to the original cells.
    if (kind == "Airplane" || (kind == "Heli" && fighter_map)) {
      Vehicle(c, "Airplane", who == "Friendly" ? colors.plane_friendly : who == "Enemy" ? colors.plane_enemy
                            : who == "Squad" ? colors.plane_squad : colors.plane_free);
      return kDark;
    }
    Vehicle(c, kind, who == "Friendly" ? colors.friendly : who == "Enemy" ? colors.enemy : who == "Squad" ? colors.squad : kWhite);
    return kDark;
  }
  const Rgb enemy_mark = conquest ? colors.flag_enemy : colors.bomb_attack, own_mark = conquest ? colors.flag_own : colors.bomb_defend;

  if (name == "ConquestFlagEnemy") {
    c.Plate([](V p) { return Diamond(p, {}, 17); }, 2.3f, enemy_mark);
  } else if (name == "ConquestFlagNeutral") {
    c.Plate([](V p) { return Diamond(p, {}, 17); }, 2.3f, colors.flag_free);
  } else if (name == "ConquestFlagFriendly") {
    c.Plate([](V p) { return Cut(p, {}, 12.5f, 3.5f); }, 2.3f, own_mark);
  } else if (name == "SP01PrimaryObjectiveLarge") {
    c.Plate([](V p) { return Diamond(p, {}, 13.6f); }, 2, enemy_mark);
  } else if (name == "FriendlyFlagAttacker" || name == "EnemyFlagAttacker") {
    const Rgb color = name[0] == 'F' ? colors.friendly : colors.enemy;
    c.Plate([](V p) { return Box(p, {}, 14, 8.6f, 1); }, 2, color);
    c.Fill([](V p) { return Box(p, {0, -5.6f}, 13, 2); }, color);
  } else if (name == "FriendlyPlayer" || name == "EnemyPlayer" || name == "NeutralPlayer" || name == "SquadMember") {
    c.Solid([](V p) { return Arrow(p, 5, 6.4f, 5.8f, 2.6f); },
            name[0] == 'F' ? colors.friendly : name[0] == 'E' ? colors.enemy : name[0] == 'S' ? colors.squad : kWhite);
  } else if (name == "LocalPlayer") {
    c.Solid([](V p) { return Arrow(p, 6, 7.8f, 6.6f, 3); }, kWhite);
  } else if (name == "LocalPlayerBigIcon") {
    c.Solid([](V p) { return Arrow(p, 9.8f, 13, 11, 5); }, kWhite);
  } else if (name == "StickOnBorderSpotedEnemy" || name == "StickOnBorderPrimaryObjective") {
    const bool spotted = name.ends_with("Enemy");
    const float k = spotted ? 0.85f : 1.f;
    c.Solid([k](V p) { return Any({Arrow({p.x, p.y + 3 * k}, 7 * k, 6.5f * k, 3 * k, 3 * k), Arrow({p.x, p.y - 5 * k}, 7 * k, 6.5f * k, 3 * k, 3 * k)}); },
            spotted ? colors.enemy : enemy_mark);
  } else if (name == "AmmoCrate") {
    c.Solid([](V p) {
      const V q{std::abs(p.x) < 3.1f ? p.x : std::abs(p.x) - 6.2f, p.y};
      return Polygon(q, {{0, -10.5f}, {1.5f, -7.6f}, {2.1f, -3.5f}, {2.1f, 9.5f}, {-2.1f, 9.5f}, {-2.1f, -3.5f}, {-1.5f, -7.6f}});
    }, kWhite);
    c.Fill([](V p) { return Box(p, {0, 6}, 8.4f, 0.55f); }, kDark, 0.8f);
  } else if (name == "C4") {
    c.Solid([](V p) {
      const V q{std::abs(p.x), std::abs(p.y)};
      return Any({std::abs(Circle(p, {}, 5)) - 1.15f, Line(q, {4.6f, 4.6f}, {7, 7}, 1.15f), Circle(p, {}, 1.6f)});
    }, kWhite);
  } else if (name == "Stationary") {
    c.Solid([](V p) { return Any({Box(p, {0, -5}, 1.1f, 6), Box(p, {0, 1.6f}, 3, 2.6f, 0.8f), Line(p, {-1, 3}, {-5.5f, 9}, 1), Line(p, {1, 3}, {5.5f, 9}, 1),
                                  Line(p, {0, 3}, {0, 9}, 0.9f)}); }, kWhite);
  } else if (name == "StationaryUAV") {
    c.Solid([](V p) { return Box(p, {}, 7.5f, 7.5f, 1.2f); }, kWhite);
    c.Fill([](V p) { return Polygon(p, {{0, 3.6f}, {5, -1}, {5, -3.4f}, {0, 0.4f}, {-5, -3.4f}, {-5, -1}}); }, kDark);
  } else if (name == "NeedMedic") {
    c.Solid([](V p) { return Cross(p, 9.6f, 3.3f); }, kWhite);
  } else if (name == "NeedRepair") {
    c.Solid([](V p) { return Wrench(p, 0.95f); }, kWhite);
  } else if (name == "KitSupport") {
    c.Solid([](V p) { return Cross(p, 6.6f, 2.3f); }, colors.squad);
  } else if (name == "KitDemolition") {
    c.Solid([](V p) { return Wrench(p, 0.66f); }, colors.squad);
  } else if (name == "KitRecon") {
    c.Solid([](V p) { return Sight(p, 0.95f); }, colors.squad);
  } else if (name == "KitAssault") {
    c.Solid([](V p) { return Bolt(p, 1); }, colors.squad);
  } else if (name == "Pickup") {
    c.Solid([](V p) { return Polygon(p, {{-11.5f, -7}, {12, -7}, {12, -1.6f}, {2.4f, -1.6f}, {1.6f, 2.6f}, {-3.4f, 2.6f}, {-5, 9}, {-11, 9}, {-8.4f, -1}, {-11.5f, -2.4f}}); }, kWhite);
    c.Fill([](V p) { return std::max(std::abs(Box(p, {-0.6f, 0.4f}, 1.7f, 1.2f, 0.5f)) - 0.3f, 0.f); }, kDark, 0.7f);
  } else if (name == "TaggedVehicle") {
    c.Solid([](V p) { return Brackets(p, 13, 7, 2.2f); }, colors.enemy);
  } else if (name == "RpgTargetLocked" || name == "RpgTargetLocking") {
    constexpr float kOuter[] = {1, 0.95f, 0.8f, 0.65f, 0.5f, 0.38f, 0.26f, 0.15f, 0.06f, 0};
    const float outer = name.ends_with("Locked") ? 1 : kOuter[std::clamp(frame, 0, 9)];
    if (outer > 0) c.Ring([](V p) { return Box(p, {}, 17.5f, 17.5f); }, 1.8f, colors.enemy, outer);
    c.Solid([](V p) { return Brackets(p, 13, 7, 2.2f); }, colors.enemy);
  } else if (name == "HeliTargetEnemy") {
    c.Ring([](V p) { return Diamond(p, {}, 20); }, 2.1f, colors.enemy);
    c.Solid([](V p) { const V q{std::abs(p.x), std::abs(p.y)}; return Line(q, {10.4f, 10.4f}, {14.2f, 14.2f}, 1.05f); }, colors.enemy);
  } else if (name == "HeliTargetFriendly") {
    c.Solid([](V p) {
      const V q{std::abs(p.x), std::abs(p.y)};
      return Any({std::abs(Box(p, {}, 14, 14) + 1) - 1, Line(q, {0, 0}, {13, 13}, 0.95f)});
    }, colors.friendly);
  } else if (name == "FocusPointAttack") {
    c.Solid([](V p) {  // four wedges that point at the middle
      const V q{(std::abs(p.x) - std::abs(p.y)) * 0.70711f, (std::abs(p.x) + std::abs(p.y)) * 0.70711f};
      return Polygon(q, {{0, 12}, {3.4f, 21.5f}, {-3.4f, 21.5f}});
    }, colors.enemy);
  } else if (name == "FocusPointDefend") {
    c.Solid([](V p) {  // four that point away from it
      const V q = std::abs(p.x) > std::abs(p.y) ? V{p.y, std::abs(p.x)} : V{p.x, std::abs(p.y)};
      return Polygon(q, {{0, 21}, {3.6f, 12}, {-3.6f, 12}});
    }, colors.friendly);
  } else if (name == "FlynnCrate") {
    c.Plate([](V p) { return Cut(p, {}, 11.5f, 2.5f); }, 2.2f, kWhite);
    c.Fill([](V p) { return Any({Box(p, {-4, 0}, 1, 10), Box(p, {4, 0}, 1, 10), Box(p, {}, 4, 1)}); }, kWhite);
  } else if (name == "Grenade") {
    c.Solid([](V p) {
      const V q{p.x, (p.y - 3.4f) * 0.88f};
      return Any({Circle(q, {}, 7), Box(p, {0.4f, -6.2f}, 3, 2.2f, 0.6f), Line(p, {2.6f, -8}, {8.6f, -5}, 1.05f), Line(p, {8.6f, -5}, {9.6f, 1.5f}, 1.05f),
                  std::abs(Circle(p, {-5.4f, -7.4f}, 2.3f)) - 0.7f});
    }, colors.enemy);
    c.Fill([](V p) { return Any({Box(p, {0, 3.4f}, 7, 0.5f), Box(p, {-2.4f, 3.4f}, 0.5f, 6.4f), Box(p, {2.4f, 3.4f}, 0.5f, 6.4f)}); }, kDark, 0.45f);
  } else if (name == "GrenadeArrow" || name == "TeamObjectArrow") {
    c.Solid([](V p) { return Arrow({p.x, p.y + 20.5f}, 6, 5.8f, 4.6f, 2); }, name[0] == 'G' ? colors.enemy : kWhite);
  } else if (name == "MPObjectiveArrow" || name == "SPObjectiveArrow" || name == "SP01ObjectiveArrow") {
    const float k = name == "SP01ObjectiveArrow" ? 0.72f : 1;
    c.Solid([k](V p) { return Polygon({p.x / k, (p.y + 49.5f) / k}, {{0, -7}, {12, 3.5f}, {12, 8.5f}, {0, -1.4f}, {-12, 8.5f}, {-12, 3.5f}}) * k; }, kWhite);
  } else if (name == "TeamObjectDeadSoldier" || name == "TeamObjectDeadSoldierSquad") {
    c.Solid([](V p) { return Pulse(p); }, name.ends_with("Squad") ? colors.squad : kWhite);
  } else if (name == "RadioOrderLetMeHeal") {
    c.Solid([](V p) { return Box(Turn(p, 45), {}, 11, 4.9f, 3.6f); }, kWhite);
    c.Fill([](V p) {
      const V q = Turn(p, 45), r{std::abs(q.x), std::abs(q.y)};
      return Any({Box(r, {4.6f, 0}, 0.45f, 4.9f), Circle(r, {1.6f, 1.6f}, 0.85f)});
    }, kDark, 0.85f);
  } else if (name == "RadioOrderRequestRide") {
    c.Solid([](V p) { return Any({Polygon(p, {{-1.5f, -11.5f}, {6, -3}, {-9, -3}}), Box(p, {-1.5f, 1.2f}, 2.6f, 5), Line(p, {-1.2f, 5.6f}, {5.4f, 9.4f}, 2.5f)}); }, kWhite);
  } else if (name.starts_with("Healthbar")) {
    const Rgb color = name.ends_with("White") ? kWhite : name.ends_with("Green") ? colors.squad : name.ends_with("Blue") ? colors.friendly : colors.enemy;
    if (name.starts_with("HealthbarBackground")) {
      c.Fill([](V p) { return Box(p, {}, 14.6f, 2.8f); }, kDark, 0.8f);
      c.Fill([](V p) { return Box(p, {}, 13, 1.3f); }, color, 0.28f);
    } else {
      c.Fill([](V p) { return Box(p, {}, 13, 1.3f); }, color);
      return color;
    }
  } else if (name == "SelectedSpawnPoint") {
    constexpr float kRing[] = {0.8f, 1, 1, 1, 1, 0.85f, 0.7f, 0.5f, 0.3f, 0}, kWide[] = {1.3f, 2, 2.6f, 2.4f, 2.1f, 1.9f, 1.7f, 1.4f, 1.2f, 1},
                    kDot[] = {0, 0, 0.1f, 0.15f, 0.3f, 0.5f, 0.6f, 0.75f, 0.9f, 1};
    const int i = std::clamp(frame, 0, 9);
    constexpr Rgb orange{240, 150, 30};
    c.Ring([](V p) { return Circle(p, {}, 11.6f); }, kWide[i], orange, kRing[i]);
    c.Solid([](V p) { return Circle(p, {}, 2.3f); }, orange, kDot[i]);
  } else if (name == "FocusPointAim" || name == "RadioOrderHighlight") {
    const bool aim = name[0] == 'F';
    for (int k = 0; k < 8; ++k) {
      float alpha = frame >= 9 ? 0.18f : frame == 8 ? (k == 7 ? 0.6f : 0.4f) : k > frame ? 0 : std::max(0.5f, 1 - 0.15f * float(frame - k));
      if (alpha <= 0) continue;
      const float turn = -45.f * float(k);
      c.Solid([&](V p) {
        const V q = Turn(p, -turn);
        if (!aim) return Polygon(q, {{0, -8.4f}, {3.3f, -17}, {-3.3f, -17}});
        return Any({Line(q, {0, -23.5f}, {6.4f, -17.1f}, 1.15f), Line(q, {0, -23.5f}, {-6.4f, -17.1f}, 1.15f)});
      }, kWhite, alpha);
    }
  } else if (name == "MotionRadarSweep" || name == "RadarSweepComponent") {
    // A wave that runs out: its front is sharp, behind it it fades.
    constexpr float kFront[] = {11, 13.4f, 15, 16.2f, 17.3f, 18.3f, 19, 19.6f, 19.9f, 20}, kAlpha[] = {1, 0.85f, 0.7f, 0.58f, 0.48f, 0.38f, 0.28f, 0.18f, 0.1f, 0.05f};
    const int i = std::clamp(int(t), 0, 9);
    const bool motion = name[0] == 'M';
    c.Shade(kWhite, [&](V p) {
      const float r = std::hypot(p.x, p.y), front = std::clamp((kFront[i] - r) * 2 + 0.5f, 0.f, 1.f);
      const float behind = std::clamp(1 - (kFront[i] - r) / 6.5f, 0.f, 1.f);
      const float sides = motion ? std::clamp(std::abs(p.y) / kFront[i] * 2 - 0.7f, 0.f, 1.f) : 1;
      return front * behind * behind * sides * kAlpha[i];
    });
    return kWhite;
  }
  return kDark;
}

}  // namespace

uint64_t Hash(Atlas atlas) {
  return atlas == Atlas::kUpdate3 ? 0xC9E04044605EACEDull : atlas == Atlas::kDisc ? 0xC752F57A3632F51Dull : 0x861F4633F32DFC81ull;
}

bool FindCell(Atlas atlas, std::string_view name, Cell& cell) {
  const auto find = [&](const auto& cells) {
    for (const Cell& one : cells) {
      if (one.name == name && one.frame == 0) {
        cell = one;
        return true;
      }
    }
    return false;
  };
  if (atlas == Atlas::kUpdate3) return find(kUpdate3);
  if (atlas == Atlas::kDisc) return find(kDisc);
  return find(kVietnam);
}

Picture Draw(Atlas atlas, int scale, const Palette& palette, bool conquest, bool fighter_map) {
  Picture picture;
  picture.width = (atlas == Atlas::kVietnam ? 256 : 1024) * scale;
  picture.height = (atlas == Atlas::kVietnam ? 1024 : atlas == Atlas::kDisc ? 512 : 256) * scale;
  picture.pixels.assign(size_t(picture.width) * picture.height * 4, 0);
  const auto draw = [&](const auto& cells) {
    for (const Cell& cell : cells) {
      Canvas canvas(cell, scale);
      const Rgb empty = Icon(canvas, cell, palette, conquest, fighter_map);
      canvas.Put(picture, cell.x * scale, cell.y * scale, empty);
    }
  };
  if (atlas == Atlas::kUpdate3) draw(kUpdate3);
  else if (atlas == Atlas::kDisc) draw(kDisc);
  else draw(kVietnam);
  return picture;
}

}  // namespace bfbc2::icons
