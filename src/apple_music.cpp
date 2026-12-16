// apple_music.cpp  --  Apple Music-specific integration (see apple_music.hpp).
#include "apple_music.hpp"
#include "apple_uia.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cwctype>

namespace fm {
namespace {

LogFn g_log = nullptr;
#define L(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring lower(std::wstring s)
{
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

} // namespace

void apple_music_init(LogFn log)
{
    g_log = log;
    apple_uia_init(log);
}

void apple_music_tick() { apple_uia_tick(); }

bool apple_is_app(const std::wstring& aumid)
{
    const std::wstring a = lower(aumid);
    return a.find(L"applemusic") != std::wstring::npos || a.find(L"itunes") != std::wstring::npos;
}

std::vector<std::wstring> apple_mixer_names()
{
    // Microsoft Store Apple Music plays audio from AMPLibraryAgent.exe in a separate process tree.
    return {L"applemusic.exe", L"amplibraryagent.exe", L"itunes.exe"};
}

int apple_capture_exe_rank(const wchar_t* exe)
{
    if (!exe) return 0;
    if (!_wcsicmp(exe, L"AMPLibraryAgent.exe")) return 3;
    if (!_wcsicmp(exe, L"AppleMusic.exe")) return 2;
    if (!_wcsicmp(exe, L"iTunes.exe")) return 1;
    return 0;
}

bool apple_is_capture_exe(const wchar_t* exe) { return apple_capture_exe_rank(exe) > 0; }

void apple_launch_app()
{
    ShellExecuteW(nullptr, L"open", L"explorer.exe", L"shell:AppsFolder\\AppleInc.AppleMusicWin_nzyj5cx40ttqa!App",
                  nullptr, SW_SHOWMINNOACTIVE);
}

void apple_clean_artist(std::wstring& artist)
{
    // Apple Music puts "Artist \u2014 Album" in the artist line: keep the artist.
    const size_t d = artist.find(L" \u2014 ");
    if (d != std::wstring::npos) artist.resize(d);
}

bool apple_seek_uia(double target_s, double len_s) { return apple_uia_seek_any(target_s, len_s); }

bool apple_window_running() { return apple_uia_running(); }

void apple_window_leave(AppleWindowController& ctl, const AppleWindowHost& host)
{
    if (!ctl.active) return;
    if (ctl.have && ctl.known_play && ctl.state.playing) apple_uia_play_pause();
    if (host.release_mixer) host.release_mixer();
    apple_uia_reset();
    const unsigned id = ctl.song_id;
    ctl = AppleWindowController{};
    ctl.song_id = id;
}

void apple_window_step(AppleWindowController& ctl, bool want_play, float volume, int seek_ms,
                       const std::vector<AppleWindowCmd>& cmds, const AppleWindowHost& host)
{
    const ULONGLONG now = GetTickCount64();
    if (!ctl.active) {
        ctl.active = true;
        L("media: Apple Music: steering the app through its window");
    }
    AppleUiaState ua{};
    bool polled = false;
    if (now >= ctl.next_poll) {
        ctl.next_poll = now + 250;
        ctl.have = apple_uia_poll(ua);
        polled = true;
        if (ctl.have) {
            ctl.has_song = ua.has_song;
            ctl.known_play = ua.known_play;
            ctl.last_pos_s = ua.pos_s;
            ctl.state.playing = ua.playing;
            ctl.state.len_s = ua.len_s;
        }
    } else {
        ua.window = ctl.have;
        ua.has_song = ctl.has_song;
        ua.playing = ctl.state.playing;
        ua.known_play = ctl.known_play;
        ua.len_s = ctl.state.len_s;
        ua.pos_s = ctl.last_pos_s;
    }
    if (!ctl.have) {
        if (!ctl.logged_missing) {
            ctl.logged_missing = true;
            L("media: Apple Music is running but its player bar wasn't found yet (open the app's window once)");
        }
        ctl.state = AppleWindowState{};
        return;
    }
    ctl.logged_missing = false;

    for (const AppleWindowCmd c : cmds) {
        if (c == AppleWindowCmd::next) apple_uia_next();
        else if (c == AppleWindowCmd::prev) apple_uia_prev();
        else if (!ctl.said_shuffle) {
            ctl.said_shuffle = true;
            L("media: shuffle isn't available for the Apple Music app (use its own shuffle)");
        }
        ctl.next_poll = 0;
    }

    // Play / pause with the game, the car and the radio. Pressed until the app agrees (a few tries).
    if (ctl.first || want_play != ctl.last_want) {
        ctl.first = false;
        if (!want_play) {
            if (host.release_mixer) host.release_mixer();
            ctl.applied_vol = -1.f;
            ctl.unmute_next = true;
        }
        ctl.last_want = want_play;
        ctl.pending = want_play ? 1 : 0;
        ctl.presses = 0;
    }
    if (ctl.pending >= 0 && ua.has_song) {
        if (ua.known_play) {
            if (ua.playing == (ctl.pending == 1)) ctl.pending = -1;
            else if (now >= ctl.next_press && ctl.presses < 3) {
                apple_uia_play_pause();
                ++ctl.presses;
                ctl.next_press = now + 1500;
                ctl.next_poll = now + 400;
            }
        } else {
            // The button's name isn't English: use Windows' media controls for this one.
            if (host.smtc_play_pause) host.smtc_play_pause(ctl.pending == 1);
            ctl.pending = -1;
        }
    }

    // Scrubbing.
    if (seek_ms) {
        const double t = ctl.base_pos + (ua.playing ? (now - ctl.base_tick) / 1000.0 : 0) + seek_ms / 1000.0;
        if (ua.len_s > 0 && t >= ua.len_s) apple_uia_next();
        else if (!apple_uia_seek(std::max(0.0, t), ua.len_s)) L("media: couldn't move the Apple Music slider");
        ctl.next_poll = 0;
    }

    // Volume (checked periodically so new audio streams are turned down right away for game capture).
    const bool changed_v = std::fabs(volume - ctl.applied_vol) > 0.004f || ctl.unmute_next;
    if (want_play && (changed_v || now >= ctl.vol_check_at)) {
        ctl.applied_vol = volume;
        ctl.vol_check_at = now + 100;
        if (host.set_mixer) host.set_mixer(volume, ctl.unmute_next);
        ctl.unmute_next = false;
    }

    // Song info. The app shows whole seconds: run a smooth clock and resync when it drifts.
    if (polled) {
        const std::wstring key = ua.title + L"\n" + ua.artist;
        if (key != ctl.key) {
            ctl.key = key;
            ++ctl.song_id;
            ctl.base_pos = ua.pos_s;
            ctl.base_tick = now;
        }
        ctl.state.title = narrow(ua.title);
        ctl.state.artist = narrow(ua.artist);
        ctl.state.len_s = ua.len_s;
    }
    double pos = ctl.base_pos + (ua.playing ? (now - ctl.base_tick) / 1000.0 : 0);
    if (std::fabs(pos - ua.pos_s) > 1.5 || !ua.playing) {
        ctl.base_pos = pos = ua.pos_s;
        ctl.base_tick = now;
    }
    ctl.state.found = true;
    ctl.state.playing = ua.playing;
    ctl.state.pos_s = ctl.state.len_s > 0 ? std::clamp(pos, 0.0, ctl.state.len_s) : 0;
    ctl.state.song_id = ctl.song_id + 1000000; // never equal to the media-controls song ids
}

} // namespace fm
