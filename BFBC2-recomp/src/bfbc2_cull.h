#pragma once

#include <cstdint>

namespace bfbc2 {

// How small an object may be before it is left out (bfbc2_big_maps.cpp), for the search in the cull trees (bfbc2_cull.cpp).
struct SizeRule {
  float depth[4] = {};    // a place times this is its distance along the view
  float along = 1;        // the length of the first three of them
  float widest = 0;       // how much of the picture a metre covers at most, one metre away
  float other = 0;        // for objects that name no size
  float distance = 1;     // the player's setting

  // Whether a thing with this middle and radius is too small for the player's view and for every shadow map, whichever
  // way it is turned. False says nothing: the exact tests come later.
  bool TooSmall(const float* middle, float radius, float smallest, bool casts) const;
};
SizeRule MakeSizeRule(uint8_t* base, uint32_t owner);  // owner: of the list that the search fills

}  // namespace bfbc2
