// spotify.hpp  --  Spotify (desktop app or web player) as a music source on Custom.
//
// Spotify plays its own audio; the mod controls it through Windows' media controls (the same
// ones the keyboard media keys and the volume pop-up use) and sets the player's volume through
// Windows' per-app volume mixer. No Spotify account access, API key or Premium is involved.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "spotify_selection.hpp"

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct SpotifyConfig {
    std::string player = "auto";   // Spotify: auto | app | browser
    bool launch = true;            // start the Spotify app if no player is open
    std::string apple_player = "auto";   // Apple Music: auto | app | browser | window
    bool apple_launch = true;
    bool tidal_launch = true;            // start the TIDAL app if no player is open
};

struct SpotifyState {
    bool desktop_app = false;      // the selected session belongs to a capturable desktop app (Spotify, Apple Music or TIDAL)
    bool found = false;            // a player session is open
    bool playing = false;
    std::string title, artist;
    double pos_s = 0, len_s = 0;
    unsigned song_id = 0;          // changes with every new song
    int target = 0;                // which app this state belongs to (1 Spotify, 2 Apple Music, 3 TIDAL)
    bool repeat = false;           // the player repeats the song playing for Custom (issue #57)
    std::shared_ptr<const std::vector<uint8_t>> art;   // the song's cover picture from Windows' media controls, if any
};

void spotify_start(LogFn log, const SpotifyConfig& cfg);
void spotify_stop();
void spotify_window_closed(); // ask the controller or helper to release its mixer leases
void spotify_set_available(bool spotify, bool apple, bool tidal);
// Is the streaming app installed on this PC? (1 = Spotify, 3 = TIDAL.) The menu and startup use
// this to hide a source that can never play. Tests swap in a stub with set_app_installed_probe.
bool streaming_app_installed(int target);
void set_app_installed_probe(bool (*probe)(int target)); // nullptr restores the real check
void spotify_set_preferences(const std::string& player, bool launch);
void spotify_set_tidal_launch(bool launch);  // live TIDAL "open if closed" edit (applies to the next activation)
void spotify_set_apple_preferences(const std::string& player, bool launch);

// Called by the engine while a music source is Custom's source.
// Which app is Custom's source: 0 = none (the last one is paused, volume restored), 1 = Spotify,
// 2 = Apple Music (app or music.apple.com), 3 = TIDAL (app or listen.tidal.com).
void spotify_set_active(int target);
void spotify_set_playing(bool playing);   // pause / resume with the game, radio, car
void spotify_next();
void spotify_prev();
void spotify_seek_by(int ms);
void spotify_set_shuffle(bool on);
// Repeat the song playing in the app `times` more times (0 = until spotify_repeat(false) or a new
// song). The controller takes the player back to the song's start just before it ends (Spotify
// ignores Windows' repeat-one request). spotify_state().repeat says while it lasts.
void spotify_repeat(bool on, int times = 0);
void spotify_set_volume(float v);         // 0..1, the player's volume in the Windows mixer
SpotifyState spotify_state();

} // namespace fm
