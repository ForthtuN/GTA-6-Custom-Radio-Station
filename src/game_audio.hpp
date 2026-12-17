// game_audio.hpp  --  Custom heard through the game's own sound engine.
//
// With the copied station's songs kept (silence_clone=0), the game plays real songs on Custom: in the
// car, from portable speakers, anywhere. The game decodes every song through the Xbox audio chip's
// interface (xapu.dll, emulated by the runner): XApuEnqueueCommand(PROCESS) turns one Opus packet into
// 20 ms of PCM in the game's buffer, and XApuDequeueResult hands the finished result back. Some runners
// (vodka, LARP_AUDIO_ASYNC) decode on their own threads after the enqueue returns, so this module
// fingerprints each packet at enqueue time and changes the decoded sound only when the game dequeues it,
// which works whether the runner decodes synchronously or not. A stream whose packets
// belong to the song Custom is playing right now (found by packet fingerprints, research index
// custom-index.lsix, and the song's length, which the game reports per station) gets your music written
// over the decoded sound, before the game places it in the world. Distance, direction, walls, rooms and the
// car's own sound then come from the game, exactly as for its stations.
#pragma once

#include "radio_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

namespace fm {

// Loads the fingerprint index and wraps the decoder import. False (and logs why) if it can't.
bool game_audio_install(LogFn log, const std::wstring& index_path);
void game_audio_uninstall();
bool game_audio_installed();

// The stations whose current song length is checked (Custom's song must not match any of them).
size_t game_audio_station_count();
uint32_t game_audio_station_hash(size_t i);
// Song lengths in seconds (0 = none), from AUDIO::_GET_CURRENT_TRACK_DURATION, every game tick.
void game_audio_set_lengths(float custom, const float* stations, size_t n);
// Long show: the station whose show is Custom's hidden track (0 = none), recognized by the existing packet classifier.
void game_audio_set_long_show(uint32_t station_hash);

// Set the telemetry/reset boundary when a new song starts. The limiter state never leaks across tracks.
void game_feed_set_track(const char* title);
// Your music, from the radio engine's worker: interleaved stereo at `rate`; track_gain is an optional
// per-frame Leveler envelope kept in float until the final game-feed limiter, avoiding early int16 clipping.
void game_feed_push(const int16_t* stereo, size_t frames, unsigned rate, float gain, const float* track_gain = nullptr);
// Extra loudness for everything fed to the game (dB); one final peak limiter protects the boosted signal.
void game_feed_set_boost_db(float db);
// Song change / skip: streams drop what they have not played yet and go straight to the new audio.
void game_feed_flush();
// Maximum deficit in 48 kHz frames across active Custom streams, relative to their
// individual refill targets; 0 means enough PCM, -1 means no active reader.
long long game_feed_needed();
// Music buffered past where the game last read it, while that was under 10 s ago; -1 otherwise. Between
// two of the game's streams (it switched Custom's song) the player holds at this, so nothing is skipped.
long long game_feed_hand_depth();
// The feed is a live source (Spotify recorded as it plays): the game reads it further behind.
void game_feed_set_live(bool on);
// Custom is heard right now (your car on Custom, or a speaker near you): its DJ voice is silenced.
void game_audio_set_custom_playing(bool on);
// True if a Custom stream got your music within the last `ms` milliseconds.
bool game_audio_custom_heard(unsigned ms);
// For the log: streams replaced and packets of Custom's song that went through unchanged.
void game_audio_stats(long long* replaced, long long* missed);

} // namespace fm
