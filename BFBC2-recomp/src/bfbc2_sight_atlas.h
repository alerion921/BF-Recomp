#pragma once

#include <array>
#include <cstdint>

#include "bfbc2_icon_atlas.h"

namespace bfbc2::sights {

// The game's atlas for the scopes' and vehicles' sights: Update 3's with Vietnam's, and the disc's. Same parts, same places.
inline constexpr std::array<uint64_t, 2> kHashes = {0x31E8C370F1FD2A99ull, 0x8E49E6F24BB0D088ull};

// It with every part drawn anew at the same place, `scale` times as large. color: of the parts that the game has in
// green, or null for its own; the rest is white and gets the game's colour as before.
icons::Picture Draw(int scale, const icons::Rgb* color);

}  // namespace bfbc2::sights
