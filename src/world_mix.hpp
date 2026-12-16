// world_mix.hpp  --  Custom in the world's station picks (passing cars, shops, bars, parked cars).
//
// The game gives every station a genre and picks stations for others by genre: a driver's taste
// (game+0x195F6C0) or a place's weighted genre list (game+0x7AF4E0); drivers with no taste, and the
// "any station" hash (game+0x9C9040), draw a random wheel station whatever its genre. A station suits a
// taste (game+0x7AF9A0) if it has the same genre or a sub-genre of it. wheel_inject.cpp gives Custom
// the genre from radio.ini (world_genre); this file applies world_genre=none / any to the game's picks.
#pragma once

#include "radio_engine.hpp"

#include <cstdint>

namespace fm {

// joaat("RADIO_GENRE_<name>"), case-insensitive.
uint32_t world_genre_hash(const char* name);

// What the mod does with the game's station picks for cars and places, from radio.ini:
//   world_genre=<a genre>  nothing: the game picks Custom by its genre (and at random, like any station)
//   world_genre=none       never: a pick that lands on Custom is picked again
//   world_genre=any        a share: picks landing on Custom are picked again, then share percent of the
//                          picks become Custom (a place that keeps asking keeps its answer)
// hooks: whether the mod may hook the game (wheel mode on). Hooks the game's three pickers when the
// mode needs them; safe to call again.
void world_mix_set_policy(LogFn log, const char* world_genre, int share, bool hooks);
// world_genre=any: separate chances for cars (a driver's taste, and the "any station" pick) and for
// places (shops, bars, clubs: a place's genre list). -1 = world_share for that one (issue #55).
void world_mix_set_shares(int cars, int places);
void world_mix_uninstall();

} // namespace fm
