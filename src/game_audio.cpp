// game_audio.cpp  --  see game_audio.hpp.
#include "game_audio.hpp"
#include "audio_dsp.hpp"
#include "wheel_probe.hpp"   // find_game_base

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <algorithm>
#include <unordered_map>
#include <utility>
#include <vector>

namespace fm {
namespace {

#include "station_table.inc"   // generated from the research catalog: audio.rpf offset -> station, song, length

// GTA VI 1.0.2.1: where xapu.dll!XApuEnqueueCommand's address is kept in the game's import table.
constexpr uintptr_t kEnqueueIatRva = 0x6794158;
// ... and xapu.dll!XApuDequeueResult's. The decoded sound is changed when the game collects it here: a
// runner may decode on its own threads after XApuEnqueueCommand returns (vodka's LARP_AUDIO_ASYNC), and
// then only a result the game dequeues is sure to hold the decoded packet.
constexpr uintptr_t kDequeueIatRva = 0x6794148;
constexpr uint32_t kActivate = 1, kDeactivate = 2, kProcess = 3, kReset = 5;
constexpr unsigned kRate = 48000;                  // the game's decode rate
constexpr size_t kRing = kRate * 8;                // 8 s of your music, stereo
constexpr uint64_t kLead = kRate * 35 / 100;       // a new stream starts this far behind the newest sample
constexpr uint64_t kTooOld = kRate * 4;            // a stream further behind than this jumps forward
// Keep normal playback responsive. Only after a real underrun do we build a larger cushion;
// repeated underruns grow it, while sustained clean playback slowly returns to kLead.
constexpr uint64_t kRecoveryLead = kRate * 45 / 100;
constexpr uint64_t kMaxRecoveryLead = kRate * 2;
constexpr uint64_t kStableRecoveryFrames = kRate * 30;
// Spotify through the game comes in live, exactly as fast as it plays, while the game decodes ahead of
// what you hear: a live source starts further behind so the game never reads past the newest sample.
constexpr uint64_t kLeadLive = kRate * 80 / 100;
std::atomic<bool> g_live{false};
constexpr float kSameLength = 0.2f;                // seconds
constexpr uint8_t kCustomSource = 1;               // Custom's songs come from radio_back_country

using EnqueueFn = HRESULT (*)(void* handle, const uint8_t* command, uint32_t* total);
using DequeueFn = HRESULT (*)(void* handle, uint8_t* result);

LogFn g_log = nullptr;
void** g_slot = nullptr;
std::atomic<EnqueueFn> g_next{nullptr};
void** g_dq_slot = nullptr;
std::atomic<DequeueFn> g_dq_next{nullptr};
std::atomic<bool> g_on{false};

// ---- fingerprints: crc32(previous packet) << 32 | crc32(packet) -> catalog item (1-based) ----
std::vector<std::pair<uint64_t, uint32_t>> g_index;
uint32_t g_crc[256];

void crc_init()
{
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc[i] = c;
    }
}

uint32_t crc32(const uint8_t* p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) c = g_crc[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// The DJ's own recordings (dj-index.lsix, made from the game's audio files by make_dj_index.py):
// 1 = Back Country's DJ lines at the end of songs. (2 was taken for song intros, but that part of the
// game's files is its horn and car alarm bank; the list no longer contains it.)
std::vector<std::pair<uint64_t, uint32_t>> g_dj_index;

uint32_t index_find(const std::vector<std::pair<uint64_t, uint32_t>>& index, uint64_t key)
{
    auto it = std::lower_bound(index.begin(), index.end(), std::make_pair(key, 0u));
    return it != index.end() && it->first == key ? it->second : 0;
}
uint32_t index_find(uint64_t key) { return index_find(g_index, key); }

uint32_t g_show_item = 0; // protected by g_st_mu

bool load_index(const std::wstring& path, std::vector<std::pair<uint64_t, uint32_t>>& g_index)
{
    FILE* f = _wfopen(path.c_str(), L"rb");
    if (!f) return false;
    static const char kMagic[8] = {'L', 'S', 'I', 'X', 1, 0, 0, 0};
    char hdr[12] = {};
    uint32_t n = 0;
    bool ok = fread(hdr, 1, 12, f) == 12 && memcmp(hdr, kMagic, 8) == 0;
    if (ok) {
        memcpy(&n, hdr + 8, 4);
        std::vector<uint8_t> raw((size_t)n * 12);
        ok = n > 0 && fread(raw.data(), 1, raw.size(), f) == raw.size();
        if (ok) {
            g_index.resize(n);
            for (uint32_t i = 0; i < n; ++i) {
                memcpy(&g_index[i].first, &raw[(size_t)i * 12], 8);
                memcpy(&g_index[i].second, &raw[(size_t)i * 12 + 8], 4);
            }
            if (!std::is_sorted(g_index.begin(), g_index.end())) std::sort(g_index.begin(), g_index.end());
        }
    }
    fclose(f);
    return ok;
}

// ---- song lengths ----
constexpr size_t kStations = sizeof(kStationHashes) / sizeof(kStationHashes[0]);
constexpr size_t kItems = sizeof(kCatalog) / sizeof(kCatalog[0]);
std::atomic<float> g_custom_len{0.0f};
std::atomic<float> g_station_len[kStations];

std::atomic<unsigned long long> g_custom_song_ms{0};   // when Custom's current song started (tick time)
std::atomic<bool> g_custom_playing{false};              // Custom is heard (your car or a speaker near you)
std::atomic<long long> g_dj_muted{0};

// Test builds: every packet that matches the DJ list goes to dj-matches.txt, so recordings that aren't the
// DJ (horn, siren, alarm) can be found and taken out of dj-index.lsix.
#ifndef GTA6CR_DJ_MATCH_LOG
#define GTA6CR_DJ_MATCH_LOG 0
#endif
FILE* g_match_file = nullptr;
long g_match_lines = 0;
constexpr long kMaxMatchLines = 200000;

void match_note(uint64_t stream_key, uint64_t key, uint32_t which, double into, const char* action)
{
    if (!g_match_file || g_match_lines >= kMaxMatchLines) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::fprintf(g_match_file, "%02d:%02d:%02d.%03d stream=%016llx key=%016llx kind=%s into=%.1f len=%.1f custom=%d %s\n",
                 t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, (unsigned long long)stream_key,
                 (unsigned long long)key, which == 1 ? "end" : "intro", into, g_custom_len.load(),
                 g_custom_playing.load() ? 1 : 0, action);
    ++g_match_lines;
    std::fflush(g_match_file);   // matches are rare now; keep each one even if the game is closed abruptly
}

// 0: not Custom's song. 1: Custom's song. 2: Custom's song, but a real station plays the very same song
// right now (Custom shares Back Country's songs), so the stream could be either.
int is_custom_song(float len)
{
    const float c = g_custom_len.load();
    // The game's length for the playing song is a little under the catalog's (about 0.05-0.1 s).
    const float dc = std::fabs(c - len);
    if (len <= 0 || c <= 0 || dc > kSameLength) return 0;
    int result = 1;
    for (size_t i = 0; i < kStations; ++i) {
        const float v = g_station_len[i].load();
        if (v <= 0) continue;
        if (std::fabs(v - c) < 0.02f) result = 2;            // the same song as Custom's, on a real station
        else if (std::fabs(v - len) <= dc) return 0;         // another station's song of nearly the same length
    }
    return result;
}

// ---- your music: a ring of stereo float at 48 kHz ----
std::mutex g_ring_mu;
// Lock order when combined: stream, producer, ring. Producer never takes stream.
std::mutex g_producer_mu;
std::vector<float> g_ring(kRing * 2);
uint64_t g_written = 0;            // frames written so far
uint64_t g_flush_at = 0;           // frame where the newest song / skip starts
std::atomic<unsigned long long> g_quiet_until{0};   // a skip / source change: its short gap isn't noted
// Where the game last read your music, and when (issue #30). Every few minutes the game ends the Back
// Country song Custom plays in and starts another, in a new stream: that stream carries on from here
// instead of jumping ahead, and the player holds still while no stream reads (see game_feed_hand_depth).
uint64_t g_hand_cursor = 0;
unsigned long long g_hand_ms = 0;
constexpr unsigned long long kHandKeepMs = 10000;   // a gap this long or longer: the music had moved on
unsigned g_in_rate = 0;
double g_in_pos = 1.0;             // resampler read position in g_work
std::vector<float> g_work;         // last 3 input frames, then the new ones (stereo)
std::vector<float> g_staged;       // reusable PCM batch, protected by g_producer_mu

// ---- decode streams ----
struct Stream {
    uint64_t generation = 0;
    unsigned lifecycle_calls = 0;    // lifecycle calls currently inside the underlying enqueue
    bool have_prev = false;
    uint32_t prev_crc = 0;
    bool custom = false;
    bool cursor_set = false;
    uint64_t cursor = 0;
    // Packets, matched and replaced ones (counters), the catalog item it plays, its channels.
    uint32_t packets = 0, matched = 0, replaced = 0, item = 0, ch = 0;
    bool dj = false;                 // silenced as Custom's DJ
    bool dj_noted = false;           // "left alone" logged once
    unsigned long long last_ms = 0;  // last packet
    bool ever_item = false;
    uint64_t short_frames = 0;       // frames in a row the music ran out (nothing new to play)
    bool refill = false;             // ran out: silent until some music is buffered again
    bool awaiting_flush_pcm = false; // intentional discontinuity, until first new PCM or quiet deadline
    uint64_t recovery_lead = 0;      // adaptive refill target; zero means normal lead
    uint64_t stable_frames = 0;      // clean playback toward reducing the recovery target
};
unsigned long long g_refill_note_ms = 0;
unsigned g_refills = 0;
std::mutex g_st_mu;
std::unordered_map<uint64_t, Stream> g_streams;   // key: connection handle ^ stream id
uint64_t g_generation = 0, g_ticket = 0; // protected by g_st_mu
std::atomic<uint64_t> g_hook_epoch{0};
std::atomic<unsigned long long> g_last_heard{0};
std::atomic<long long> g_replaced{0}, g_missed{0};

uint64_t stream_key(void* h, uint32_t stream) { return (uint64_t)(uintptr_t)h * 0x9E3779B97F4A7C15ull ^ stream; }

void reset_playback(Stream& s)
{
    s.cursor_set = false;
    s.cursor = 0;
    s.refill = false;
    s.awaiting_flush_pcm = false;
    s.recovery_lead = 0;
    s.stable_frames = 0;
    s.short_frames = 0;
}

void note_underrun(Stream& s, uint64_t normal_lead)
{
    s.stable_frames = 0;
    const uint64_t first = (std::max)(kRecoveryLead, normal_lead);
    if (s.recovery_lead < first) {
        s.recovery_lead = first;
    } else {
        s.recovery_lead = (std::min)(kMaxRecoveryLead, s.recovery_lead + s.recovery_lead / 2);
    }
}

void note_stable_playback(Stream& s, uint32_t frames, uint64_t normal_lead)
{
    if (s.recovery_lead <= normal_lead) {
        s.recovery_lead = 0;
        s.stable_frames = 0;
        return;
    }
    s.stable_frames += frames;
    if (s.stable_frames >= kStableRecoveryFrames) {
        s.stable_frames %= kStableRecoveryFrames;
        s.recovery_lead = (std::max)(normal_lead, s.recovery_lead * 3 / 4);
    }
}

// Lose the classification, not the count of lifecycle calls already in flight.
void invalidate(Stream& s)
{
    const unsigned lifecycle_calls = s.lifecycle_calls;
    s = Stream{};
    s.lifecycle_calls = lifecycle_calls;
    s.generation = ++g_generation;
}

bool seh_copy(void* dst, const void* src, size_t n)
{
    __try { memcpy(dst, src, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool seh_zero(void* dst, size_t n)
{
    __try { memset(dst, 0, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Writes `frames` of your music for this stream into the game's decoded buffer.
void fill(Stream& s, float* out, uint32_t frames, uint32_t ch)
{
    static thread_local std::vector<float> tmp;
    tmp.assign((size_t)frames * ch, 0.0f);
    {
        std::lock_guard<std::mutex> lk(g_ring_mu);
        const uint64_t w = g_written;
        const uint64_t lead = g_live.load() ? kLeadLive : kLead;
        const uint64_t refill_lead = (std::max)(lead, s.recovery_lead);
        if (!s.cursor_set || s.cursor > w) {
            // Carry only into a new stream after a genuine gap, not simultaneous readers.
            const unsigned long long now = GetTickCount64();
            const unsigned long long gap = g_hand_ms ? now - g_hand_ms : ~0ull;
            const bool carry = g_custom_playing.load() && !g_live.load() && gap >= 60 && gap < kHandKeepMs &&
                               g_hand_cursor >= g_flush_at && g_hand_cursor <= w && w - g_hand_cursor <= kTooOld;
            s.cursor = carry ? g_hand_cursor : (w > lead ? w - lead : 0);
            s.cursor_set = true;
            s.refill = false;
            if (carry && g_log) g_log("game-sound: the game switched Custom's song after a %llu ms gap; your music carries on", gap);
        } else if (w - s.cursor > kTooOld) {
            // Retain adaptive cushion on an existing stream; a handoff must not defeat recovery.
            s.cursor = w - refill_lead;
        }
        if (s.cursor < g_flush_at) s.cursor = g_flush_at;   // skipped: the old audio is not played out
        // After running out, wait for a real cushion before resuming. Half the normal lead (175 ms)
        // repeatedly restarted at the edge and caused another underrun almost immediately. The
        // adaptive target changes only after an underrun; normal playback still starts at its normal lead.
        if (s.refill && w - s.cursor >= refill_lead) s.refill = false;
        uint32_t i = 0;
        for (; !s.refill && i < frames && s.cursor < w; ++i, ++s.cursor) {
            const size_t k = (size_t)(s.cursor % kRing) * 2;
            if (ch == 2) { tmp[i * 2] = g_ring[k]; tmp[i * 2 + 1] = g_ring[k + 1]; }
            else tmp[i] = 0.5f * (g_ring[k] + g_ring[k + 1]);
        }
        if (i > 0 && !g_live.load() && g_custom_playing.load()) { g_hand_cursor = s.cursor; g_hand_ms = GetTickCount64(); }
        // The music ran out while Custom plays (the player fell behind): note gaps you'd hear.
        const bool intentional_gap = s.awaiting_flush_pcm && GetTickCount64() < g_quiet_until.load();
        if (i || !intentional_gap) s.awaiting_flush_pcm = false;
        if (i < frames && g_custom_playing.load() && !intentional_gap) {
            if (!s.refill) {
                s.refill = true;
                note_underrun(s, lead);
                ++g_refills;
                if (g_log && GetTickCount64() > g_quiet_until.load() && GetTickCount64() - g_refill_note_ms > 60000) {
                    g_refill_note_ms = GetTickCount64();
                    g_log("game-sound: Custom's sound ran short (%u time(s) so far)%s; refilling %.0f ms",
                          g_refills, g_live.load() ? " on a live source" : "",
                          s.recovery_lead / (double)kRate * 1000.0);
                }
            }
            s.short_frames += frames - i;
        } else if (i == frames && s.short_frames) {
            if (s.short_frames > kRate * 3 / 10 && g_log && GetTickCount64() > g_quiet_until.load())
                g_log("game-sound: Custom's sound ran out for %.1f s (the player fell behind)", s.short_frames / (double)kRate);
            s.short_frames = 0;
        }
        if (i == frames && !s.refill) note_stable_playback(s, frames, lead);
    }
    seh_copy(out, tmp.data(), tmp.size() * sizeof(float));
}

// A PROCESS command whose decoded sound is changed when the game dequeues its result.
struct Pending {
    uint64_t key = 0;        // stream_key(handle, stream)
    uint64_t generation = 0, ticket = 0;
    uint32_t stream = 0, sequence = 0, options = 0;
    uint64_t context = 0;
    bool custom = false, dj = false;
    uintptr_t in = 0, out = 0;
    uint32_t frames = 0, in_len = 0, out_len = 0;
};
std::unordered_map<void*, std::deque<Pending>> g_pending;   // by connection handle, in enqueue order
constexpr size_t kMaxPending = 1024;                        // per connection
std::atomic<long long> g_unmatched{0};

// Fingerprints one packet (the packet is the game's input, readable before it is decoded) and decides
// what happens to its decoded sound. Called with g_st_mu held.
void analyse(Stream& s, uint64_t skey, const uint8_t* c, uint32_t frames, uint32_t in_len, uintptr_t in_ptr, uint32_t out_len)
{
    uint8_t pkt[4096];
    if (in_ptr && in_len >= 24 && in_len <= sizeof pkt && seh_copy(pkt, (const void*)in_ptr, in_len)) {
        const uint32_t crc = crc32(pkt, in_len);
        if (s.have_prev) {
            if (const uint32_t item = index_find((uint64_t)s.prev_crc << 32 | crc); item >= 1 && item <= kItems) {
                // A stream plays one recording from start to end: once it is Custom's song, it stays so.
                // When a real station plays the same song too, the first stream found is Custom's.
                // Custom's songs come only from Back Country: another station's song of about the same length
                // (EOO, 204.32 s, against PICKUP_MAN, 204.38 s) is not Custom's, however close the lengths are.
                bool custom;
                const bool own = kCatalog[item - 1].station == kCustomSource || (g_show_item && item == g_show_item);
                const int m = own ? is_custom_song(kCatalog[item - 1].seconds) : 0;
                if (s.custom && s.item == item) custom = true;
                else if (m == 2) {
                    // Back Country plays the same song right now: it can only be Custom's with Custom tuned.
                    custom = g_custom_playing.load();
                    for (const auto& kv : g_streams)
                        if (&kv.second != &s && kv.second.custom && kv.second.item == item) { custom = false; break; }
                } else custom = m == 1;
                // Fallback: the game's track length for Custom can lag (the radio switched back on, a
                // load), and then nothing matched. While Custom is the radio you hear and no stream is
                // Custom's, a Back Country song (Custom's songs come from it) that the real Back Country
                // isn't playing right now is Custom's.
                const CatItem& ci = kCatalog[item - 1];
                if (!custom && !s.custom && ci.station == kCustomSource && !strcmp(ci.role, "music") &&
                    g_custom_playing.load() &&
                    std::fabs(g_station_len[kCustomSource].load() - ci.seconds) > kSameLength) {
                    const unsigned long long now = GetTickCount64();
                    bool other = false;
                    for (const auto& kv : g_streams)
                        if (&kv.second != &s && kv.second.custom && now - kv.second.last_ms < 1000) { other = true; break; }
                    if (!other) {
                        custom = true;
                        if (g_log) g_log("game-sound: recognized Custom's song by its station (the game's length for it lagged)");
                    }
                }
                if (custom != s.custom && g_log)
                    g_log("game-sound: a stream %s Custom's song (%s, %.1f s)", custom ? "plays" : "no longer plays",
                          kCatalog[item - 1].title, kCatalog[item - 1].seconds);
                s.custom = custom;
                s.item = item;
                s.ever_item = true;
                ++s.matched;
            }
        }
        // Custom's DJ: one of the DJ's own recordings while Custom is near you. Nothing else can match:
        // dialogue, people and other stations are different recordings. (A real Back Country radio right
        // next to Custom loses its DJ lines too: they are the same recordings.)
        if (s.have_prev && !s.custom && !s.ever_item && !g_dj_index.empty()) {
            const uint64_t key = (uint64_t)s.prev_crc << 32 | crc;
            if (const uint32_t which = index_find(g_dj_index, key)) {
                const unsigned long long now = GetTickCount64();
                const unsigned long long song_ms = g_custom_song_ms.load();
                const double into = song_ms ? (now - song_ms) / 1000.0 : -1.0;
                static std::atomic<int> s_dj_logs{300};
                const char* action = s.dj ? "muted" : "left";
                if (!s.dj) {
                    // The DJ list holds only the DJ's own lines, so a match while Custom is near is the DJ.
                    // (A window around the song's start and end was tried: the song's start time isn't
                    // known well enough, and it let real DJ lines through.)
                    if (g_custom_playing.load()) {
                        s.dj = true;
                        action = "muted";
                        ++g_dj_muted;
                        if (g_log && s_dj_logs.fetch_sub(1) > 0)
                            g_log("game-sound: silenced Custom's DJ (%s), %.1f s into Custom's song",
                                  which == 1 ? "end-of-song line" : "song intro", into);
                    } else if (!s.dj_noted && g_log && s_dj_logs.fetch_sub(1) > 0) {
                        s.dj_noted = true;
                        g_log("game-sound: the DJ's recording plays but Custom isn't near you; left alone");
                    }
                }
                match_note(skey, key, which, into, action);
            }
        }
        s.prev_crc = crc;
        s.have_prev = true;
    } else {
        s.have_prev = false;
    }

    s.last_ms = GetTickCount64();
    ++s.packets;
    if (frames) s.ch = out_len / (4 * frames) >= 2 ? 2 : 1;
}

// Changes one decoded packet: silence for the DJ, your music for Custom's song. Called with g_st_mu held.
void apply(const Pending& p, uint32_t frames, uint32_t out_len)
{
    auto it = g_streams.find(p.key);
    if (it == g_streams.end() || it->second.generation != p.generation) return;
    Stream& s = it->second;
    const uint32_t ch = out_len / (4 * frames);
    if (p.dj) {
        seh_zero(reinterpret_cast<void*>(p.out), out_len);
    }
    if (p.custom) {
        ++s.replaced;
        fill(s, reinterpret_cast<float*>(p.out), frames, ch);
        g_last_heard = GetTickCount64();
        ++g_replaced;
    }
}

HRESULT hooked_enqueue(void* h, const uint8_t* cmd, uint32_t* total)
{
    const EnqueueFn next = g_next.load();
    uint8_t c[64];
    // Lifecycle commands can be just the 24-byte packed CommandId.
    if (!g_on.load() || !cmd || !seh_copy(c, cmd, 24)) return next(h, cmd, total);
    uint32_t kind, stream, sequence, options;
    uint64_t context;
    memcpy(&kind, c, 4);
    memcpy(&stream, c + 4, 4);
    memcpy(&sequence, c + 8, 4);
    memcpy(&options, c + 12, 4);
    memcpy(&context, c + 16, 8);
    if (kind != kActivate && kind != kDeactivate && kind != kProcess && kind != kReset)
        return next(h, cmd, total);

    const uint64_t key = stream_key(h, stream);
    // Process: { id[24], pitch_ramp, target_pitch, first_frame, frame_count, input_length, input*, output_length, output* }
    uint32_t frames = 0, in_len = 0, out_len = 0;
    uintptr_t in_ptr = 0, out_ptr = 0;
    const bool process = kind == kProcess && seh_copy(c + 24, cmd + 24, 40);
    if (process) {
        memcpy(&frames, c + 36, 4);
        memcpy(&in_len, c + 40, 4);
        memcpy(&in_ptr, c + 44, 8);
        memcpy(&out_len, c + 52, 4);
        memcpy(&out_ptr, c + 56, 8);
    }

    // Decide before the packet is queued: a runner that decodes on its own threads may hand the result
    // to the game (on another thread) before XApuEnqueueCommand even returns.
    bool tracked = false;
    uint64_t ticket = 0, generation = 0, epoch = 0;
    {
        std::lock_guard<std::mutex> lk(g_st_mu);
        if (g_on.load()) {
            tracked = true;
            epoch = g_hook_epoch;
            Stream& s = g_streams[key];
            // Hook entry order need not be the runner's queue order. Discard old
            // classification at lifecycle boundaries and leave overlapping packets alone.
            if (!s.generation || !process) invalidate(s);
            generation = s.generation;
            if (kind != kProcess) {
                ++s.lifecycle_calls;
            } else if (process && !s.lifecycle_calls) {
                analyse(s, key, c, frames, in_len, in_ptr, out_len);
                if ((s.custom || s.dj) && out_ptr && frames) {
                    auto& q = g_pending[h];
                    if (q.size() < kMaxPending) {
                        ticket = ++g_ticket;
                        q.push_back(Pending{key, generation, ticket, stream, sequence, options,
                                            context, s.custom, s.dj, in_ptr, out_ptr, frames, in_len, out_len});
                    } else {
                        // Keep outstanding identities; losing one could make a reused id ambiguous.
                        invalidate(s);
                    }
                }
            }
        }
    }
    const HRESULT hr = next(h, cmd, total);
    if (tracked && (kind != kProcess || FAILED(hr))) {
        std::lock_guard<std::mutex> lk(g_st_mu);
        if (epoch != g_hook_epoch) return hr;
        auto sit = g_streams.find(key);
        if (sit != g_streams.end()) {
            Stream& s = sit->second;
            if (kind != kProcess) {
                --s.lifecycle_calls;
                invalidate(s);
                if (kind == kDeactivate && !s.lifecycle_calls && hr == S_OK)
                    g_streams.erase(sit);
            } else if (s.generation == generation) {
                // A rejected packet must not become part of the fingerprint history.
                invalidate(s);
            }
        }
        if (FAILED(hr) && ticket) {
            auto pit = g_pending.find(h);
            if (pit != g_pending.end()) {
                auto& q = pit->second;
                for (auto it = q.begin(); it != q.end(); ++it) {
                    if (it->ticket == ticket) { q.erase(it); break; }
                }
                if (q.empty()) g_pending.erase(pit);
            }
        }
    }
    return hr;
}

// XApuDequeueResult: the game collects one finished command. Its result starts with the command's id
// { kind, stream, sequence, options, context }; the decoded sound is in the game's buffer by now.
HRESULT hooked_dequeue(void* h, uint8_t* result)
{
    const DequeueFn next = g_dq_next.load();
    const uint64_t epoch = g_hook_epoch.load();
    const bool on = g_on.load();
    const HRESULT hr = next(h, result);
    if (hr != S_OK || !result || !on || !g_on.load()) return hr;
    // Packed Vodka ApuResult: 24-byte id, state, state_data, usec, HRESULT,
    // actual frames/length/output, pitch, input length/input.
    uint8_t r[80];
    if (!seh_copy(r, result, sizeof r)) return hr;
    uint32_t kind, stream, sequence, options, frames, out_len, in_len;
    uint64_t context;
    uintptr_t out, in;
    HRESULT error;
    memcpy(&kind, r, 4);
    memcpy(&stream, r + 4, 4);
    memcpy(&sequence, r + 8, 4);
    memcpy(&options, r + 12, 4);
    memcpy(&context, r + 16, 8);
    memcpy(&error, r + 44, 4);
    memcpy(&frames, r + 48, 4);
    memcpy(&out_len, r + 52, 4);
    memcpy(&out, r + 56, 8);
    memcpy(&in_len, r + 68, 4);
    memcpy(&in, r + 72, 8);

    std::lock_guard<std::mutex> lk(g_st_mu);
    if (!g_on.load() || epoch != g_hook_epoch.load()) return hr;
    if (error != S_OK && (kind == kProcess || kind == kActivate || kind == kDeactivate || kind == kReset)) {
        auto sit = g_streams.find(stream_key(h, stream));
        if (sit != g_streams.end()) invalidate(sit->second);
    }
    if (kind != kProcess) return hr;
    auto pit = g_pending.find(h);
    if (pit == g_pending.end() || pit->second.empty()) return hr;
    auto& q = pit->second;
    // Do not infer queue order from hook entry order. Match the complete echoed id.
    auto found = q.end();
    bool ambiguous = false;
    for (auto it = q.begin(); it != q.end(); ++it) {
        if (it->stream == stream && it->sequence == sequence && it->options == options && it->context == context) {
            if (found != q.end()) ambiguous = true;
            else found = it;
        }
    }
    if (found == q.end()) {
        ++g_unmatched;
        return hr;
    }
    if (ambiguous) {
        auto sit = g_streams.find(found->key);
        if (sit != g_streams.end()) invalidate(sit->second);
    } else if (error == S_OK && out && out == found->out && in == found->in &&
               in_len == found->in_len && frames && frames <= 5760 && frames <= found->frames &&
               out_len <= found->out_len &&
               (out_len == frames * 4u || out_len == frames * 8u)) {
        apply(*found, frames, out_len);
    }
    q.erase(found);
    if (q.empty()) g_pending.erase(pit);
    return hr;
}

bool readable(const void* p, size_t n, bool exec)
{
    MEMORY_BASIC_INFORMATION mbi{};
    if (!p || !VirtualQuery(p, &mbi, sizeof mbi) || mbi.State != MEM_COMMIT || (mbi.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    if (exec && !(mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    return static_cast<const uint8_t*>(p) + n <= static_cast<const uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
}

bool patch(void** slot, void* fn, void** old)
{
    DWORD prot = 0;
    if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &prot)) return false;
    *old = InterlockedExchangePointer(slot, fn);
    DWORD ignored = 0;
    VirtualProtect(slot, sizeof(void*), prot, &ignored);
    return true;
}

// One final, stereo-linked peak limiter for the game-feed path. Leveler supplies track gain as
// float samples and deliberately does not limit before this post-boost/post-resample stage.
PeakLimiter g_feed_limiter{kRate, 80.0f, 0.95f};
std::string g_feed_track = "unknown";                     // under g_producer_mu
unsigned long long g_feed_stats_ms = 0;                    // under g_producer_mu

void log_feed_limiter_stats(bool boundary = false)
{
    const LimiterStats s = g_feed_limiter.take_stats();
    if (!g_log || !s.frames || (boundary && s.max_reduction_db() < 0.1)) return;
    g_log("game-sound: limiter[feed] %s: max reduction %.2f dB, avg %.2f dB, limited %.1f%%, peak %.3f",
          g_feed_track.c_str(), s.max_reduction_db(), s.average_reduction_db(), s.limited_percent(),
          s.max_input_peak);
}

bool feed_stats_due(unsigned long long now)
{
    return now - g_feed_stats_ms >= 10000;
}

} // namespace

bool game_audio_install(LogFn log, const std::wstring& index_path)
{
    g_log = log;
    if (g_slot) return true;
    uint8_t* base = find_game_base();
    if (!base) { log("game-sound: the game was not found in memory"); return false; }
    auto** slot = reinterpret_cast<void**>(base + kEnqueueIatRva);
    if (!readable(slot, sizeof(void*), false) || !readable(*slot, 1, true)) {
        log("game-sound: the game's audio decoder import is not where expected (another game version?)");
        return false;
    }
    crc_init();
    if (!load_index(index_path, g_index)) {
        log("game-sound: fingerprint index %ls missing or unreadable", index_path.c_str());
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(g_producer_mu);
        g_work.assign(3 * 2, 0.0f);
        g_feed_limiter.reset();
        g_feed_track = "unknown";
        g_feed_stats_ms = GetTickCount64();
    }
    g_next = reinterpret_cast<EnqueueFn>(*slot);
    void* old = nullptr;
    if (!patch(slot, reinterpret_cast<void*>(&hooked_enqueue), &old)) {
        log("game-sound: cannot change the decoder import");
        return false;
    }
    g_slot = slot;
    auto** dq_slot = reinterpret_cast<void**>(base + kDequeueIatRva);
    if (readable(dq_slot, sizeof(void*), false) && readable(*dq_slot, 1, true)) {
        g_dq_next = reinterpret_cast<DequeueFn>(*dq_slot);
        if (patch(dq_slot, reinterpret_cast<void*>(&hooked_dequeue), &old)) g_dq_slot = dq_slot;
    }
    if (!g_dq_slot) {
        log("game-sound: cannot wrap the decoder's result import; Custom is not heard through the game");
        patch(g_slot, reinterpret_cast<void*>(g_next.load()), &old);
        g_slot = nullptr;
        return false;
    }
    // Both indexes and the optional match log must be ready before hooks analyse packets.
    g_dj_index.clear();
    {
        std::wstring dj = index_path;
        const size_t slash = dj.find_last_of(L"\\/");
        dj = (slash == std::wstring::npos ? std::wstring() : dj.substr(0, slash + 1)) + L"dj-index.lsix";
        if (load_index(dj, g_dj_index)) {
            log("game-sound: DJ silencer ready (%zu fingerprints of the DJ's own recordings)", g_dj_index.size());
#if GTA6CR_DJ_MATCH_LOG
            const std::wstring ml = dj.substr(0, dj.size() - wcslen(L"dj-index.lsix")) + L"dj-matches.txt";
            g_match_file = _wfopen(ml.c_str(), L"a");
            if (g_match_file) {
                std::fprintf(g_match_file, "# new session\n");
                std::fflush(g_match_file);
                log("game-sound: test build: sounds matching the DJ list are written to dj-matches.txt");
            }
#endif
        }
        else
            log("game-sound: dj-index.lsix missing; the DJ is not silenced");
    }
    g_on = true;
    log("game-sound: on (%zu fingerprints, %zu songs); Custom is heard through the game's own sound", g_index.size(), kItems);
    return true;
}

void game_audio_uninstall()
{
    g_on = false;
    {
        std::lock_guard<std::mutex> lk(g_st_mu);
        ++g_hook_epoch;
        g_streams.clear();
        g_pending.clear();
        { std::lock_guard<std::mutex> ring(g_ring_mu); g_hand_ms = 0; g_hand_cursor = 0; }
        if (g_match_file) { std::fclose(g_match_file); g_match_file = nullptr; }
    }
    if (g_slot) {
        void* old = nullptr;
        patch(g_slot, reinterpret_cast<void*>(g_next.load()), &old);
        g_slot = nullptr;
    }
    if (g_dq_slot) {
        void* old = nullptr;
        patch(g_dq_slot, reinterpret_cast<void*>(g_dq_next.load()), &old);
        g_dq_slot = nullptr;
    }
}

bool game_audio_installed() { return g_slot != nullptr; }

size_t game_audio_station_count() { return kStations; }
uint32_t game_audio_station_hash(size_t i) { return i < kStations ? kStationHashes[i] : 0; }

void game_audio_set_long_show(uint32_t station_hash)
{
    uint32_t item = 0;
    for (size_t st = 0; st < kStations && station_hash; ++st) {
        if (kStationHashes[st] != station_hash) continue;
        for (size_t i = 0; i < kItems; ++i)
            if (kCatalog[i].station == st && (!item || kCatalog[i].seconds > kCatalog[item - 1].seconds))
                item = (uint32_t)i + 1;
    }
    std::lock_guard<std::mutex> lk(g_st_mu);
    g_show_item = item;
    if (g_log && item) g_log("game-sound: long show: Custom's hidden track is a %.0f-minute show", kCatalog[item - 1].seconds / 60.0);
}

void game_audio_set_lengths(float custom, const float* stations, size_t n)
{
    if (std::fabs(custom - g_custom_len.load()) > 0.05f) g_custom_song_ms = GetTickCount64();
    g_custom_len = custom;
    for (size_t i = 0; i < kStations; ++i) g_station_len[i] = i < n ? stations[i] : 0.0f;
}

std::atomic<float> g_feed_boost{1.0f};

void game_feed_set_boost_db(float db) { g_feed_boost = std::pow(10.0f, std::clamp(db, -12.0f, 18.0f) / 20.0f); }

void game_feed_set_track(const char* title)
{
    std::lock_guard<std::mutex> producer(g_producer_mu);
    log_feed_limiter_stats(true);
    g_feed_track = title && *title ? title : "unknown";
    g_feed_limiter.reset();
    g_feed_stats_ms = GetTickCount64();
}

void game_feed_push(const int16_t* in, size_t frames, unsigned rate, float gain, const float* track_gain)
{
    if (!g_on.load() || !rate || !frames) return;
    std::lock_guard<std::mutex> producer(g_producer_mu);
    if (rate != g_in_rate) {
        g_in_rate = rate;
        g_in_pos = 1.0;
        g_work.assign(3 * 2, 0.0f);
    }
    const float k = gain / 32768.0f;
    const float boost = g_feed_boost.load();
    const size_t old = g_work.size() / 2;
    g_work.resize((old + frames) * 2);
    for (size_t f = 0; f < frames; ++f) {
        // Keep the Leveler's per-frame gain in float until after resampling. Converting a boosted,
        // un-limited Leveler result back to int16 here would clip before the final limiter can act.
        const float level = track_gain ? track_gain[f] : 1.0f;
        g_work[(old + f) * 2] = in[f * 2] * k * level;
        g_work[(old + f) * 2 + 1] = in[f * 2 + 1] * k * level;
    }
    const size_t total = g_work.size() / 2;
    const double step = (double)rate / kRate;
    g_staged.clear();
    // Cubic (Catmull-Rom) resampling to 48 kHz.
    while (g_in_pos + 2.0 < (double)total) {
        const size_t i = (size_t)g_in_pos;
        const float t = (float)(g_in_pos - (double)i);
        float out[2];
        for (int c = 0; c < 2; ++c) {
            const float y0 = g_work[(i - 1) * 2 + c], y1 = g_work[i * 2 + c], y2 = g_work[(i + 1) * 2 + c],
                        y3 = g_work[(i + 2) * 2 + c];
            const float a = -0.5f * y0 + 1.5f * y1 - 1.5f * y2 + 0.5f * y3;
            const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
            const float d = -0.5f * y0 + 0.5f * y2;
            out[c] = (((a * t + b) * t + d) * t + y1) * boost;
        }
        g_feed_limiter.process_frame(out[0], out[1]);
        const float ceiling = g_feed_limiter.ceiling();
        for (int c = 0; c < 2; ++c) g_staged.push_back(std::clamp(out[c], -ceiling, ceiling));
        g_in_pos += step;
    }
    // Keep the last 3 input frames for the next call.
    const size_t keep_from = total - 3;
    g_work.erase(g_work.begin(), g_work.begin() + keep_from * 2);
    g_in_pos -= (double)keep_from;

    const unsigned long long now = GetTickCount64();
    if (!g_feed_stats_ms) g_feed_stats_ms = now;
    if (feed_stats_due(now)) {
        log_feed_limiter_stats();
        g_feed_stats_ms = now;
    }

    // Publish the whole batch atomically to readers, with at most two copies.
    // For oversized batches retain the same tail as the old circular writes.
    const size_t produced = g_staged.size() / 2;
    if (produced) {
        const size_t kept = (std::min)(produced, kRing);
        const size_t skip = produced - kept;
        const float* src = g_staged.data() + skip * 2;
        std::lock_guard<std::mutex> ring(g_ring_mu);
        const size_t start = (size_t)((g_written + skip) % kRing);
        const size_t first = (std::min)(kept, kRing - start);
        memcpy(g_ring.data() + start * 2, src, first * 2 * sizeof(float));
        if (first < kept)
            memcpy(g_ring.data(), src + first * 2, (kept - first) * 2 * sizeof(float));
        g_written += produced;
    }
}

void game_audio_set_custom_playing(bool on) { g_custom_playing = on; }

void game_feed_set_live(bool on)
{
    if (g_live.exchange(on) == on) return;
    // Switched between a live source and the others: streams take their place again at the new lead.
    std::lock_guard<std::mutex> lk(g_st_mu);
    { std::lock_guard<std::mutex> ring(g_ring_mu); g_hand_ms = 0; g_hand_cursor = g_flush_at; }
    for (auto& kv : g_streams) reset_playback(kv.second);
}

void game_feed_flush()
{
    // Exclude reader completions and in-flight producer batches across the skip.
    std::lock_guard<std::mutex> streams(g_st_mu);
    std::lock_guard<std::mutex> producer(g_producer_mu);
    std::lock_guard<std::mutex> lk(g_ring_mu);
    g_flush_at = g_written;
    g_hand_cursor = g_flush_at;
    g_hand_ms = 0;
    for (auto& kv : g_streams) {
        auto& s = kv.second;
        const bool had_cursor = s.cursor_set;
        reset_playback(s);
        s.cursor = g_flush_at;
        s.cursor_set = had_cursor;
        s.awaiting_flush_pcm = true;
    }
    // The next push initializes fresh interpolation history, even at the same rate.
    // Keep the limiter envelope and user/track gain intact on seek.
    g_in_rate = 0;
    g_in_pos = 1.0;
    g_work.clear();
    g_staged.clear();
    g_quiet_until = GetTickCount64() + 4000;
}

long long game_feed_needed()
{
    // Lock order as in the packet hook: streams, then the ring.
    std::lock_guard<std::mutex> sl(g_st_mu);
    std::lock_guard<std::mutex> rl(g_ring_mu);
    const unsigned long long now = GetTickCount64();
    long long needed = -1;
    for (const auto& kv : g_streams) {
        const Stream& s = kv.second;
        if (!s.custom || !s.cursor_set || now - s.last_ms > 500) continue;
        const uint64_t from = s.cursor < g_flush_at ? g_flush_at : s.cursor;
        const long long d = g_written > from ? (long long)(g_written - from) : 0;
        const long long lead = g_live.load() ? kLeadLive : kLead;
        const long long target = (std::max)(48000LL * 7 / 10, (std::max)(lead, (long long)s.recovery_lead) + 2400);
        needed = (std::max)(needed, (std::max)(0LL, target - d));
    }
    return needed;
}

long long game_feed_hand_depth()
{
    std::lock_guard<std::mutex> rl(g_ring_mu);
    if (!g_custom_playing.load() || g_live.load() || !g_hand_ms || GetTickCount64() - g_hand_ms >= kHandKeepMs || g_hand_cursor > g_written || g_written - g_hand_cursor > kTooOld) return -1;
    const uint64_t from = g_hand_cursor < g_flush_at ? g_flush_at : g_hand_cursor;
    return g_written > from ? (long long)(g_written - from) : 0;
}

bool game_audio_custom_heard(unsigned ms)
{
    const unsigned long long t = g_last_heard.load();
    return t && GetTickCount64() - t < ms;
}

void game_audio_stats(long long* replaced, long long* missed)
{
    *replaced = g_replaced.load();
    *missed = g_missed.load();
}

} // namespace fm
