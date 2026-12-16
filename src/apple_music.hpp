// apple_music.hpp  --  Apple Music-specific integration (Store app / iTunes identification,
// mixer process names, capture process ranking, Store app launch, metadata cleanup, and
// UI Automation window-mode control).
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct AppleWindowState {
    bool found = false;
    bool playing = false;
    std::string title, artist;
    double pos_s = 0, len_s = 0;
    unsigned song_id = 0;
};

struct AppleWindowHost {
    std::function<void(float volume, bool unmute)> set_mixer;
    std::function<void()> release_mixer;
    std::function<void(bool play)> smtc_play_pause;
};

enum class AppleWindowCmd { next, prev, shuffle };

void apple_music_init(LogFn log);
void apple_music_tick();

bool apple_is_app(const std::wstring& aumid);
std::vector<std::wstring> apple_mixer_names();
bool apple_is_capture_exe(const wchar_t* exe);
int apple_capture_exe_rank(const wchar_t* exe);
void apple_launch_app();
void apple_clean_artist(std::wstring& artist);
bool apple_seek_uia(double target_s, double len_s);

// Window-mode controller (apple_music_player=window): reads and steers AppleMusic.exe via UIA.
struct AppleWindowController {
    bool active = false;
    AppleWindowState state;
    bool have = false, has_song = false, known_play = false;
    double last_pos_s = 0;
    unsigned long long next_poll = 0, next_press = 0, vol_check_at = 0;
    int pending = -1, presses = 0;
    float applied_vol = -1.f;
    bool last_want = false, first = true, unmute_next = true;
    std::wstring key;
    unsigned song_id = 0;
    double base_pos = 0;
    unsigned long long base_tick = 0;
    bool logged_missing = false, said_shuffle = false;
};

bool apple_window_running();
void apple_window_leave(AppleWindowController& ctl, const AppleWindowHost& host);
void apple_window_step(AppleWindowController& ctl, bool want_play, float volume, int seek_ms,
                       const std::vector<AppleWindowCmd>& cmds, const AppleWindowHost& host);

} // namespace fm
