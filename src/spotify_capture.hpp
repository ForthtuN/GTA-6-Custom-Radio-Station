#pragma once
// Desktop media apps (Spotify, Apple Music, TIDAL) through the game's own sound: Windows records the app's
// audio (process loopback, Windows 10 2004+ / 11), its mixer volume is turned down to almost nothing
// so it isn't heard directly, and the recording, turned back up, goes into Custom's game feed like
// local music (car, speakers, direction, muffling, distance). Desktop apps only; browser players play directly.

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

// The app's mixer volume while it is recorded (-66 dB: not heard next to the game).
constexpr float kSpotifyQuietVolume = 0.0005f;

void spotcap_start(LogFn log);
void spotcap_stop();
// on: record the target app into the game feed now; gain: Custom's volume factor (0..1);
// target: 1 = Spotify, 2 = Apple Music, 3 = TIDAL.
void spotcap_set(bool on, float gain, int target = 1);
// True once a recording of the target app works (false: not available, app plays directly instead).
bool spotcap_ok(int target = 1);
// Extra loudness for Spotify / Apple Music through the game, in dB.
void spotcap_set_boost_db(float db);
void spotcap_set_apple_boost_db(float db);
// True if recording the target app was tried and doesn't work here: it then plays directly (full volume).
bool spotcap_failed(int target = 1);

} // namespace fm
