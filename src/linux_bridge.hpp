#pragma once
// Spotify on Linux (the game under Wine). Wine has neither Windows' media controls nor per-app sound
// recording, so a small program on the Linux side (bridge.py) does both: it steers Spotify over
// MPRIS and records its sound from PipeWire. The two sides share two plain files in
// plugins\gta6-custom-radio\linux-bridge, mapped into memory by both, so it works with the game cut off the network.
//
//   control.bin  wishes from the game, state from the bridge (BridgeControl)
//   sound.bin    Spotify's sound: BridgeSound, then a ring of 48 kHz stereo float frames
//
// Every field has one writer. The layout is fixed: bridge.py reads the same offsets.

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace fm {

constexpr uint32_t kBridgeMagic = 0x31425053;      // "SPB1"
constexpr uint32_t kBridgeFrames = 1u << 16;       // 1.36 s of sound
constexpr DWORD kBridgeStaleMs = 2000;             // no sign of life for this long: the bridge is gone

struct BridgeControl {
    uint32_t magic;
    // written by the game
    volatile uint32_t session;       // new for every start of the game
    volatile uint32_t game_beat;     // counts up while the game runs
    volatile uint32_t activation;    // SpotifySelection word: target, player, launch
    volatile uint32_t want_play;
    volatile int32_t seek_total_ms;  // sum of every scrub so far: the bridge acts on the difference
    volatile float volume;
    volatile uint32_t cmd_w;         // commands written so far
    volatile uint32_t cmds[16];
    volatile uint32_t closing;       // the game is going away
    uint32_t spare_game[7];
    // written by the bridge (offset 128)
    volatile uint32_t bridge_beat;   // counts up while the bridge runs
    volatile uint32_t state_seq;     // odd while the state below is being written
    uint32_t found, playing;
    uint32_t song_id;
    uint32_t spare_song;
    double pos_s, len_s;
    char title[256], artist[256];
    volatile uint32_t repeating;     // the song playing is being repeated for Custom
    uint32_t spare_bridge;
};
static_assert(offsetof(BridgeControl, cmds) == 32 && offsetof(BridgeControl, closing) == 96);
static_assert(offsetof(BridgeControl, song_id) == 144);
static_assert(offsetof(BridgeControl, bridge_beat) == 128 && offsetof(BridgeControl, pos_s) == 152);
static_assert(offsetof(BridgeControl, title) == 168 && offsetof(BridgeControl, repeating) == 680 && sizeof(BridgeControl) == 688);

struct BridgeSound {
    uint32_t magic, frames;
    volatile uint64_t written;       // frames written so far (never wraps)
    volatile uint32_t beat;          // counts up while the recorder runs, sound or silence
    uint32_t spare[11];
    float ring[kBridgeFrames * 2];
};
static_assert(offsetof(BridgeSound, written) == 8 && offsetof(BridgeSound, ring) == 64);

inline bool under_wine()
{
    static const bool wine = [] {
        const HMODULE nt = GetModuleHandleW(L"ntdll.dll");
        return nt && GetProcAddress(nt, "wine_get_version") != nullptr;
    }();
    return wine;
}

// One of the two shared files, next to the plugin. Created if missing, always `size` bytes long.
class BridgeFile {
public:
    BridgeFile() = default;
    BridgeFile(const BridgeFile&) = delete;
    BridgeFile& operator=(const BridgeFile&) = delete;
    ~BridgeFile() { close(); }
    void* open(const wchar_t* name, DWORD size)
    {
        close();
        HMODULE self = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&under_wine), &self);
        wchar_t path[MAX_PATH * 2] = {};
        GetModuleFileNameW(self, path, MAX_PATH * 2);
        std::wstring dir(path);
        dir.resize(dir.find_last_of(L"\\/") + 1);
        dir += L"gta6-custom-radio\\linux-bridge";
        CreateDirectoryW(dir.c_str(), nullptr);
        file_ = CreateFileW((dir + L"\\" + name).c_str(), GENERIC_READ | GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE) return nullptr;
        map_ = CreateFileMappingW(file_, nullptr, PAGE_READWRITE, 0, size, nullptr);   // grows the file to size
        if (map_) view_ = MapViewOfFile(map_, FILE_MAP_ALL_ACCESS, 0, 0, size);
        if (!view_) close();
        return view_;
    }
    void close()
    {
        if (view_) UnmapViewOfFile(view_);
        if (map_) CloseHandle(map_);
        if (file_ != INVALID_HANDLE_VALUE) CloseHandle(file_);
        view_ = nullptr;
        map_ = nullptr;
        file_ = INVALID_HANDLE_VALUE;
    }

private:
    HANDLE file_ = INVALID_HANDLE_VALUE, map_ = nullptr;
    void* view_ = nullptr;
};

} // namespace fm
