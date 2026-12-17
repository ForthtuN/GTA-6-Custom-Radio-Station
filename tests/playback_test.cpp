// Tests the real decoder and worker. Replace the waveOut endpoint (CI need not have speakers)
// and have a server's song cache "download" a local WAV; no external players or downloaders are started.
#include "../src/radio_engine.hpp"
#include "../src/server_music.hpp"
#include <windows.h>
#include <mmsystem.h>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <array>
#include <cstdarg>
#include <cstring>
#include "fake_youtube_tools.inc"

namespace {
DWORD rate_hz, frame_size;
std::atomic<void (*)(DWORD, DWORD)> on_test_write{nullptr};
MMRESULT test_open(HWAVEOUT* dev, UINT, LPCWAVEFORMATEX fmt, DWORD_PTR, DWORD_PTR, DWORD) {
    rate_hz = fmt->nSamplesPerSec;
    frame_size = fmt->nBlockAlign;
    *dev = reinterpret_cast<HWAVEOUT>(1);
    return MMSYSERR_NOERROR;
}
MMRESULT test_device(HWAVEOUT) { return MMSYSERR_NOERROR; }
MMRESULT test_header(HWAVEOUT, WAVEHDR*, UINT) { return MMSYSERR_NOERROR; }
MMRESULT test_write(HWAVEOUT, WAVEHDR* hdr, UINT) {
    Sleep(hdr->dwBufferLength * 1000 / (rate_hz * frame_size));
    hdr->dwFlags |= WHDR_DONE;
    if (auto callback = on_test_write.load())
        callback(rate_hz, hdr->dwBufferLength / frame_size);
    return MMSYSERR_NOERROR;
}
}
namespace fm {
SongCache fixture_plex("plex-"), fixture_subsonic("subsonic-");
SongCache* test_server_songs(const std::string& id) {
    for (SongCache* c : {&fixture_plex, &fixture_subsonic}) if (c->owns(id)) return c;
    return nullptr;
}
// Trace the actual successful PcmProcess::start calls (including jobs killed
// before the fake child could write a marker). Still exercise the real decoder
// launch, pipe, cancellation and job retirement implementation.
struct DecoderLaunch {
    std::string input;
    double offset;
    bool page;
    bool background;
};
std::mutex decoder_trace_mu;
std::vector<DecoderLaunch> decoder_trace;
struct TracedPcmProcess : PcmProcess {
    bool start(const std::string& input, double offset, bool page, bool background = false) {
        const bool ok = PcmProcess::start(input, offset, page, background);
        if (ok) {
            std::lock_guard<std::mutex> lk(decoder_trace_mu);
            decoder_trace.push_back({input, offset, page, background});
        }
        return ok;
    }
};
void clear_decoder_trace() {
    std::lock_guard<std::mutex> lk(decoder_trace_mu);
    decoder_trace.clear();
}
std::vector<DecoderLaunch> read_decoder_trace() {
    std::lock_guard<std::mutex> lk(decoder_trace_mu);
    return decoder_trace;
}
}
#define server_songs test_server_songs
#define PcmProcess TracedPcmProcess
#define waveOutOpen test_open
#define waveOutClose test_device
#define waveOutPause test_device
#define waveOutRestart test_device
#define waveOutReset test_device
#define waveOutPrepareHeader test_header
#define waveOutUnprepareHeader test_header
#define waveOutWrite test_write
#include "../src/radio_engine.cpp"
#undef PcmProcess

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
void silent(const char*, ...) {}
bool ordered_prefetch_window() {
    std::vector<fm::YtTrack> tracks(5);
    for (size_t i = 0; i < tracks.size(); ++i) tracks[i].id = std::to_string(i);
    const std::vector<size_t> order{4, 2, 0, 3, 1};
    return fm::ordered_lookahead(tracks, order, 0) == std::vector<std::string>{"2", "0", "3"} &&
           fm::ordered_lookahead(tracks, order, 2) == std::vector<std::string>{"3", "1"} &&
           fm::ordered_lookahead(tracks, order, 4).empty();
}
void write_silence(const fs::path& path) {
    std::ofstream f(path, std::ios::binary);
    auto u16 = [&](uint16_t n) { f.write(reinterpret_cast<const char*>(&n), 2); };
    auto u32 = [&](uint32_t n) { f.write(reinterpret_cast<const char*>(&n), 4); };
    constexpr uint32_t rate = 22050, bytes = rate * 2 * 12;
    f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16);
    u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    f.write("data", 4); u32(bytes); f << std::string(bytes, '\0');
}
struct Fixture {
    fm::RadioEngine engine;
    explicit Fixture(const std::vector<std::wstring>& files) {
        engine.start(silent, {{L"Local",""}, {L"Offline Spotify","",false,1},
                              {L"Offline playlist","fixture",true}}, files, false, 0, 0);
        engine.set_radio_clock(true);
        engine.set_clock_running(true);
        engine.heartbeat();
        engine.set_playing(true);
    }
    ~Fixture() { engine.stop(); }
    void pump(std::chrono::milliseconds ms) {
        auto until = std::chrono::steady_clock::now() + ms;
        do { engine.heartbeat(); Sleep(10); } while (std::chrono::steady_clock::now() < until);
    }
    template<class P> bool until(P accepts) {
        auto deadline = std::chrono::steady_clock::now() + 2500ms;
        do {
            if (accepts(engine.now_playing())) return true;
            pump(10ms);
        } while (std::chrono::steady_clock::now() < deadline);
        auto n = engine.now_playing();
        std::cerr << " (observed " << n.title << " at " << n.pos_s << " s)";
        return false;
    }
    bool hear(const char* title, double after = 0) {
        return until([&](const fm::NowPlaying& n) { return n.title == title && n.pos_s >= after && n.len_s > 0; });
    }
};
#define CHECK(expr) do { if (!(expr)) { std::cerr << " FAIL line " << __LINE__ << ": " #expr << '\n'; return false; } } while (0)
bool refresh(const std::vector<std::wstring>& files, bool ready) {
    Fixture f(files);
    CHECK(f.hear("A", 0.1));
    f.engine.next_track(); CHECK(f.hear("B"));
    f.engine.set_tracks(2, ready ? std::vector<fm::YtTrack>{{"fixture","Fixture","",12}}
                                : std::vector<fm::YtTrack>{});
    CHECK(f.engine.track_list_state(2) == (ready ? 1 : 2));
    f.pump(150ms); f.engine.next_track();
    CHECK(f.hear("C"));
    return true;
}
bool remove_current(const std::vector<std::wstring>& files, const std::wstring& added, int scenario) {
    Fixture f(files);
    CHECK(f.hear("A", 0.1));
    if (scenario == 1) {
        f.engine.next_track(); CHECK(f.hear("B"));
        // Later old entries vanished too: prefer the old round's wrapped A to the new 0.
        f.engine.set_files({added, files[0]});
    } else {
        f.engine.set_files({files[1], files[2]});
        if (scenario == 2) {
            // A is still playing but no longer in the list. Inserting a file must not skip B.
            f.pump(160ms); f.engine.set_files({added, files[1], files[2]});
        }
    }
    f.pump(160ms); f.engine.next_track();
    CHECK(f.hear(scenario == 1 ? "A" : "B"));
    return true;
}
bool remote_refresh(const std::vector<std::wstring>& files, const std::string& server) {
    Fixture f(files);
    CHECK(f.hear("A", 0.1));
    std::vector<fm::YtTrack> list = {{server + "a","Remote A","",12}, {server + "b","Remote B","",12}};
    f.engine.set_tracks(2, list);
    f.engine.prev_station();
    CHECK(f.hear("Remote A"));
    int other = f.engine.add_station({L"Other playlist","fixture2",true});
    CHECK(other == 3);
    f.engine.set_tracks(other, {});
    f.engine.next_track(); CHECK(f.hear("Remote B"));
    f.engine.set_tracks(2, {{server + "c","Remote C","",12}});
    f.engine.next_track(); CHECK(f.hear("Remote C"));
    return true;
}
// Songs the server can't give are passed over, and seeking works in the ones it can.
bool server_trouble(const std::vector<std::wstring>& files) {
    Fixture f(files);
    f.engine.set_tracks(2, {{"subsonic-a","Remote A","Band",12}, {"subsonic-broken","Broken","",12}, {"subsonic-b","Remote B","",12}});
    f.engine.prev_station();
    CHECK(f.hear("Remote A", 0.1));
    CHECK(f.engine.now_playing().artist == "Band" && f.engine.now_playing().len_s == 12);
    f.engine.seek_by(5000); CHECK(f.hear("Remote A", 4.5));
    f.engine.next_track(); CHECK(f.hear("Remote B"));
    f.engine.set_tracks(2, {{"subsonic-broken","Broken","",12}});
    f.engine.next_track(); f.pump(300ms);
    f.engine.next_station(); CHECK(f.hear("A"));   // nothing playable there: other sources still work
    return true;
}
bool clock_off(const std::vector<std::wstring>& files, bool spotify) {
    Fixture f(files);
    f.engine.set_radio_clock(false);
    CHECK(f.hear("A", 0.1));
    f.engine.next_track(); CHECK(f.hear("B"));
    f.engine.seek_by(3200); CHECK(f.hear("B", 3.0));
    const double before = f.engine.now_playing().pos_s;
    if (spotify) {
        f.engine.next_station();
        CHECK(f.until([](const fm::NowPlaying& n) { return n.len_s == 0; }));
    } else {
        f.engine.set_tracks(2, {{"plex-x","Remote X","",12}});
        f.engine.prev_station(); CHECK(f.hear("Remote X"));
    }
    f.pump(950ms);
    if (spotify) f.engine.prev_station(); else f.engine.next_station();
    CHECK(f.hear("B"));
    double moved = f.engine.now_playing().pos_s - before;
    CHECK(moved >= -0.10 && moved < 0.50);
    f.engine.next_track(); CHECK(f.hear("C"));
    return true;
}
bool playlist_selection(const std::vector<std::wstring>& files) {
    Fixture f(files);
    f.engine.set_radio_clock(false);
    CHECK(f.hear("A", 0.1));
    CHECK(!f.engine.playlist_snapshot());
    f.engine.set_tracks(2, {{"plex-a","Remote A","Artist A",12},
                            {"plex-b","Remote B","Artist B",12},
                            {"plex-c","Remote C","Artist C",12}});
    CHECK(f.engine.select_station(2));
    CHECK(f.hear("Remote A", 0.1));
    std::shared_ptr<const fm::PlaylistSnapshot> first;
    CHECK(f.until([&](const fm::NowPlaying&) {
        first = f.engine.playlist_snapshot();
        return first && first->current == 0;
    }));
    CHECK(first->station == 2 && first->entries.size() == 3);
    CHECK(first->entries[2].title == "Remote C" &&
          first->entries[2].artist == "Artist C" && first->entries[2].duration == 12);
    CHECK(f.engine.playlist_snapshot() == first);
    CHECK(!f.engine.select_playlist_track(first->revision, 3));
    CHECK(f.engine.select_playlist_track(first->revision, 2));
    CHECK(!f.engine.select_playlist_track(first->revision, 0));
    CHECK(f.hear("Remote C", 0.1));
    auto third = f.engine.playlist_snapshot();
    CHECK(third && third->current == 2 && third->revision != first->revision);
    CHECK(first->current == 0); // immutable retained view
    f.engine.set_shuffle(true);
    std::shared_ptr<const fm::PlaylistSnapshot> shuffled;
    CHECK(f.until([&](const fm::NowPlaying&) {
        shuffled = f.engine.playlist_snapshot();
        return shuffled && shuffled->revision != third->revision;
    }));
    CHECK(shuffled->entries.size() == 3 && shuffled->current < 3);
    CHECK(shuffled->entries[shuffled->current].title == "Remote C");
    const size_t target = shuffled->current == 0 ? 1 : 0;
    const auto title = shuffled->entries[target].title;
    CHECK(f.engine.select_playlist_track(shuffled->revision, target));
    CHECK(f.hear(title.c_str(), 0.1));
    auto chosen = f.engine.playlist_snapshot();
    CHECK(chosen && chosen->current == target && chosen->entries.size() == 3);
    for (size_t i = 0; i < 3; ++i)
        CHECK(chosen->entries[i].title == shuffled->entries[i].title);
    f.engine.set_tracks(2, {{"plex-d","Remote D","",12}});
    CHECK(!f.engine.select_playlist_track(chosen->revision, 0));
    CHECK(!f.engine.playlist_snapshot());
    CHECK(f.engine.select_station(1));
    CHECK(!f.engine.playlist_snapshot());
    return true;
}
bool detour(const std::vector<std::wstring>& files, bool pause, bool cross_end) {
    Fixture f(files);
    CHECK(f.hear("A", 0.15));
    if (cross_end) { f.engine.seek_by(10700); CHECK(f.hear("A", 10.7)); }
    const auto before = f.engine.now_playing().pos_s;
    f.engine.next_station();
    CHECK(f.until([](const fm::NowPlaying& n) { return n.len_s == 0; }));
    if (pause) f.engine.set_clock_running(false);
    f.pump(cross_end ? 1900ms : 1300ms);
    f.engine.set_clock_running(true);
    f.engine.prev_station();
    if (cross_end) { CHECK(f.hear("B")); CHECK(f.engine.now_playing().pos_s > 0.25); }
    else {
        // Check the first restored position, not where the song eventually gets to.
        CHECK(f.hear("A"));
        double moved = f.engine.now_playing().pos_s - before;
        std::cout << " detour progress=" << moved << " s";
        CHECK(pause ? moved < 0.50 : moved >= 1.0 && moved < 2.0);
    }
    return true;
}
bool active_source_handoff(const fs::path& root) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    fake_youtube::H parent, descendant;
    CHECK(tools.active_tree(parent, descendant));
    const std::string id = fake_youtube::id;
    const std::string page = "https://www.youtube.com/watch?v=" + id;
    int16_t out[4]{};
    using fm::PcmReadStatus;
    {
        fm::YtSource source(id, page, true, 12);
        CHECK(source.await && source.ok);
        // Use the real source's wait clock and the same cancellation contract as
        // the radio worker, without depending on CI scheduling within the grace.
        source.await_ms = GetTickCount64();
        auto r = source.read_chunk(out, 2, {});
        CHECK(r.status == PcmReadStatus::again && r.frames == 0);
        bool station_changed = true;
        source.await_ms = GetTickCount64() - fm::kYtHandoffGraceMs;
        r = source.read_chunk(out, 2, [&] { return station_changed; });
        CHECK(r.status == PcmReadStatus::cancelled && r.frames == 0 && source.await);
        CHECK(tools.no_stream() && WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT);
    }
    // Re-select the same station: the old source released its reservation, and
    // the still-running transfer must be handed off before PCM can arrive.
    fm::YtSource source(id, page, true, 12);
    CHECK(source.await && source.ok);
    source.await_ms = GetTickCount64() - fm::kYtHandoffGraceMs;
    fm::PcmReadResult r{};
    CHECK(fake_youtube::until([&] {
        r = source.read_chunk(out, 2, {});
        return r.status != PcmReadStatus::again;
    }));
    CHECK(r.status == PcmReadStatus::data && r.frames == 2 && out[0] == 1234);
    CHECK(!source.await && source.is_page);
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(descendant.h, 250) == WAIT_OBJECT_0);
    CHECK(fake_youtube::until([&] { return !tools.no_stream(); }));
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
// Switch from the real worker's first remote-source publication, after the
// cache claim and before the first read. No scheduling race with the grace.
std::atomic<fm::RadioEngine*> switch_engine{nullptr};
std::atomic<bool> switched{false};
void switch_log(const char* fmt, ...) {
    if (std::strcmp(fmt, "custom-radio: [%s] %s") != 0) return;
    va_list args;
    va_start(args, fmt);
    const char* station = va_arg(args, const char*);
    const bool remote = std::strcmp(station, "Offline playlist") == 0;
    va_end(args);
    if (!remote) return;
    auto* engine = switch_engine.load();
    if (engine && engine->station_index() == 2) {
        switched = engine->select_station(0);
    }
}
bool station_switch_handoff(const fs::path& root, const std::vector<std::wstring>& files) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    fake_youtube::H parent, descendant;
    CHECK(tools.active_tree(parent, descendant));
    fm::RadioEngine engine;
    struct Stop {
        fm::RadioEngine& engine;
        ~Stop() { switch_engine = nullptr; engine.stop(); }
    } stop{engine};
    switched = false;
    switch_engine = &engine;
    engine.start(switch_log, {{L"Local",""}, {L"Offline Spotify","",false,1},
                              {L"Offline playlist","fixture",true}}, files, false, 0, 0);
    engine.set_tracks(2, {{fake_youtube::id,"Active transfer","",12}});
    engine.set_clock_running(true);
    engine.heartbeat();
    engine.set_playing(true);
    CHECK(engine.select_station(2));
    CHECK(fake_youtube::until([&] {
        engine.heartbeat();
        return switched.load() && engine.station_index() == 0 &&
            engine.now_playing().title == "A" && engine.now_playing().pos_s > 0.1;
    }));
    CHECK(tools.no_stream());
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(descendant.h, 0) == WAIT_TIMEOUT);
    return true;
}
bool queued_cache_promotion(const fs::path& root) {
    constexpr char old_id[] = "OldVid00001";
    constexpr char filler_id[] = "FillVid0001";
    constexpr char next_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, old_id));
    fake_youtube::H old_process, old_child, next_process, next_child;
    CHECK(tools.active_tree(old_id, old_process, old_child));

    // Both are queued behind an active older download. The selected ID starts second.
    fm::yt_prefetch({filler_id});
    fm::yt_prefetch({next_id});
    CHECK(fm::yt_downloading(filler_id) && fm::yt_downloading(next_id));
    CHECK(tools.cache_pid(L"FillVid0001") == 0 && tools.cache_pid(L"NextVid0001") == 0);
    {
        std::ofstream expected(tools.tools / L"expect-retired.txt");
        expected << old_id;
        CHECK(expected.good());
    }
    {
        std::ofstream earlier(tools.tools / L"expect-priority.txt");
        earlier << filler_id;
        CHECK(earlier.good());
    }

    const std::string page = "https://www.youtube.com/watch?v=" + std::string(next_id);
    fm::YtSource source(next_id, page, true, 12);
    CHECK(source.ok && source.await);
    CHECK(fm::yt_downloading(next_id) && fm::yt_downloading(filler_id));
    int16_t out[4]{};
    auto r = source.read_chunk(out, 2, {});
    CHECK(r.status == fm::PcmReadStatus::again && r.frames == 0);

    // The playback grace is elapsed deterministically. This requests retirement of
    // OldVid00001 while NextVid0001 remains queued and reserved for foreground.
    source.await_ms = GetTickCount64() - fm::kYtHandoffGraceMs;
    r = source.read_chunk(out, 2, {});
    CHECK(r.status == fm::PcmReadStatus::again && r.frames == 0);
    CHECK(fake_youtube::until([&] {
        return tools.cache_pid(L"NextVid0001") != 0 &&
            tools.grandchild_pid(L"NextVid0001") != 0;
    }));
    CHECK(WaitForSingleObject(old_process.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(old_child.h, 250) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(next_process.h = OpenProcess(SYNCHRONIZE, FALSE,
          tools.cache_pid(L"NextVid0001")), 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(next_child.h = OpenProcess(SYNCHRONIZE, FALSE,
          tools.grandchild_pid(L"NextVid0001")), 0) == WAIT_TIMEOUT);
    // While the promoted ID is actively downloading, handoff must keep waiting
    // rather than applying the original queue-wait grace to this new job.
    r = source.read_chunk(out, 2, {});
    CHECK(r.status == fm::PcmReadStatus::again && r.frames == 0);
    std::ofstream(tools.tools / fake_youtube::finish_flag(L"NextVid0001")).put('x');
    CHECK(fs::exists(tools.tools / L"priority.ok"));
    CHECK(!fs::exists(tools.tools / L"priority.flag"));
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    CHECK(tools.cache_pid(L"FillVid0001") == 0);

    // The promoted downloader must be allowed to finish; handoff waits for its
    // completed cache file and then the real YtSource starts local-file decoding.
    CHECK(fake_youtube::until([&] {
        r = source.read_chunk(out, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2 && out[0] == 1234);
    CHECK(!source.await && !source.is_page);
    CHECK(WaitForSingleObject(next_process.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(next_child.h, 250) == WAIT_OBJECT_0);
    CHECK(!fs::exists(tools.tools / L"priority.flag"));
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
bool queued_station_change_cancels(const fs::path& root, const std::vector<std::wstring>& files) {
    constexpr char old_id[] = "OldVid00001";
    constexpr char filler_id[] = "FillVid0001";
    constexpr char next_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, old_id));
    fake_youtube::H old_process, old_child;
    CHECK(tools.active_tree(old_id, old_process, old_child));
    fm::yt_prefetch({filler_id});
    fm::yt_prefetch({next_id});
    CHECK(fm::yt_downloading(next_id));

    fm::RadioEngine engine;
    struct Stop {
        fm::RadioEngine& engine;
        ~Stop() { switch_engine = nullptr; engine.stop(); }
    } stop{engine};
    switched = false;
    switch_engine = &engine;
    engine.start(switch_log, {{L"Local",""}, {L"Offline Spotify","",false,1},
                              {L"Offline playlist","fixture",true}}, files, false, 0, 0);
    engine.set_tracks(2, {{next_id,"Queued next song","",12}});
    engine.set_clock_running(true);
    engine.heartbeat();
    engine.set_playing(true);
    CHECK(engine.select_station(2));
    CHECK(fake_youtube::until([&] {
        engine.heartbeat();
        return switched.load() && engine.station_index() == 0 &&
            engine.now_playing().title == "A" && engine.now_playing().pos_s > 0.1;
    }));
    // The real worker has switched back to local playback while the selected
    // YouTube source was waiting on its queued cache reservation.
    CHECK(WaitForSingleObject(old_process.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(old_child.h, 250) == WAIT_OBJECT_0);
    CHECK(tools.stream_pid(L"NextVid0001") == 0);
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
bool priority_prefetch_preempts_background(const fs::path& root) {
    constexpr char active_id[] = "OldVid00001";
    constexpr char foreground_id[] = "NowVid00001";
    constexpr char target_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, active_id));
    fake_youtube::H active, child, target, target_child;
    CHECK(tools.active_tree(active_id, active, child));
    // Reserve a different foreground song. The active downloader is background work.
    CHECK(!fm::yt_claim_playback(foreground_id));
    {
        std::ofstream expected(tools.tools / L"expect-retired.txt");
        expected << active_id;
        CHECK(expected.good());
    }
    fm::yt_prefetch({target_id}, true);
    CHECK(fm::yt_downloading(target_id));
    CHECK(fake_youtube::until([&] {
        return tools.cache_pid(L"NextVid0001") && tools.grandchild_pid(L"NextVid0001");
    }));
    CHECK(WaitForSingleObject(active.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(child.h, 250) == WAIT_OBJECT_0);
    target.h = OpenProcess(SYNCHRONIZE, FALSE, tools.cache_pid(L"NextVid0001"));
    target_child.h = OpenProcess(SYNCHRONIZE, FALSE, tools.grandchild_pid(L"NextVid0001"));
    CHECK(target.h && target_child.h);
    CHECK(WaitForSingleObject(target.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(target_child.h, 0) == WAIT_TIMEOUT);
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    std::ofstream(tools.tools / fake_youtube::finish_flag(L"NextVid0001")).put('x');
    std::wstring cached;
    CHECK(fake_youtube::until([&] {
        return !fm::yt_cache_active(target_id) && fm::yt_cached(target_id, cached);
    }));
    CHECK(WaitForSingleObject(target.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(target_child.h, 250) == WAIT_OBJECT_0);
    return true;
}
bool preload_respects_foreground(const fs::path& root) {
    constexpr char seed[] = "SeedVid0001";
    constexpr char current[] = "NowVid00001";
    constexpr char background[] = "BulkVid0001";
    constexpr char next[] = "sc-123456789012";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, seed));
    std::ofstream(tools.tools / fake_youtube::finish_flag(L"SeedVid0001")).put('x');
    std::wstring cached;
    CHECK(fake_youtube::until([&] { return !fm::yt_cache_active(seed) && fm::yt_cached(seed, cached); }));
    CHECK(!fm::yt_claim_playback(current));
    fm::yt_set_preload(1, 3, 500);
    fm::yt_preload("Preload fixture", {current, background, next});
    CHECK(fake_youtube::until([&] {
        return tools.cache_pid(L"BulkVid0001") && tools.grandchild_pid(L"BulkVid0001");
    }));
    CHECK(!tools.cache_pid(L"NowVid00001"));
    fake_youtube::H parent, child;
    CHECK(tools.active_tree(background, parent, child));
    fm::yt_prefetch({next}, true);
    CHECK(fake_youtube::until([&] { return tools.cache_pid(L"sc-123456789012") && tools.grandchild_pid(L"sc-123456789012"); }));
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(child.h, 250) == WAIT_OBJECT_0);
    CHECK(!tools.cache_pid(L"NowVid00001"));
    std::ofstream(tools.tools / fake_youtube::finish_flag(L"sc-123456789012")).put('x');
    CHECK(fake_youtube::until([&] { return !fm::yt_cache_active(next) && fm::yt_cached(next, cached); }));
    fm::yt_set_preload(0, 3, 500);
    fm::yt_release_playback(current, false);
    return true;
}
bool priority_prefetch_preserves_current_song(const fs::path& root) {
    constexpr char current_id[] = "NowVid00001";
    constexpr char target_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, current_id));
    fake_youtube::H current, child;
    CHECK(tools.active_tree(current_id, current, child));
    // The active cache belongs to the current foreground song and must continue.
    CHECK(fm::yt_claim_playback(current_id));
    fm::yt_prefetch({target_id}, true);
    CHECK(fm::yt_downloading(target_id));
    Sleep(150);
    CHECK(WaitForSingleObject(current.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(child.h, 0) == WAIT_TIMEOUT);
    CHECK(tools.cache_pid(L"NextVid0001") == 0);
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
bool priority_prefetch_skips_cached_target(const fs::path& root) {
    constexpr char active_id[] = "OldVid00001";
    constexpr char target_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, active_id));
    fake_youtube::H active, child;
    CHECK(tools.active_tree(active_id, active, child));
    {
        std::ofstream cached(root / L"cache" / L"NextVid0001.m4a", std::ios::binary);
        cached.put('x');
        CHECK(cached.good());
    }
    std::wstring path;
    CHECK(fm::yt_cached(target_id, path));
    fm::yt_prefetch({target_id}, true);
    CHECK(!fm::yt_downloading(target_id));
    // A cache hit must not cancel unrelated background work.
    Sleep(150);
    CHECK(WaitForSingleObject(active.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(child.h, 0) == WAIT_TIMEOUT);
    CHECK(tools.cache_pid(L"NextVid0001") == 0);
    return true;
}
bool queued_handoff_deadline_fails_closed(const fs::path& root) {
    constexpr char old_id[] = "OldVid00001";
    constexpr char filler_id[] = "FillVid0001";
    constexpr char next_id[] = "NextVid0001";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, old_id));
    fake_youtube::H old_process, old_child;
    CHECK(tools.active_tree(old_id, old_process, old_child));
    if (tools.runner_in_job()) {
        std::cout << "[job diagnostic] test runner is already in an outer job; "
                     "grandchild IsProcessInJob result is inconclusive\n";
    } else {
        const bool child_in_job = tools.grandchild_in_job(L"OldVid00001");
        std::cout << "[job diagnostic] test runner in any job=0, cache grandchild in any job="
                  << (child_in_job ? 1 : 0) << '\n';
        CHECK(child_in_job);
    }
    fm::yt_prefetch({filler_id});
    fm::yt_prefetch({next_id});
    fm::YtSource source(next_id, "https://www.youtube.com/watch?v=" + std::string(next_id), true, 12);
    CHECK(source.ok && source.await);
    source.await_ms = GetTickCount64() - fm::kYtHandoffDeadlineMs;
    int16_t out[4]{};
    const auto r = source.read_chunk(out, 2, {});
    CHECK(r.status == fm::PcmReadStatus::failed && r.frames == 0);
    CHECK(!fm::yt_downloading(next_id)); // deadline atomically removes the queued reservation
    CHECK(tools.stream_pid(L"NextVid0001") == 0);
    // Let the older process finish naturally after the failed foreground wait.
    // The removed target must never be picked up by the cache worker afterward.
    std::ofstream(tools.tools / fake_youtube::finish_flag(L"OldVid00001")).put('x');
    CHECK(fake_youtube::until([&] { return !fm::yt_cache_active(old_id); }));
    CHECK(WaitForSingleObject(old_process.h, 0) == WAIT_OBJECT_0);
    // TerminateJobObject can reduce ActiveProcesses to zero before Windows
    // finishes signaling retained descendant process handles.
    CHECK(WaitForSingleObject(old_child.h, 250) == WAIT_OBJECT_0);
    Sleep(100);
    CHECK(tools.cache_pid(L"NextVid0001") == 0);
    CHECK(tools.stream_pid(L"NextVid0001") == 0);
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
bool queued_cache_grace_falls_back_to_stream(const fs::path& root) {
    constexpr char old_id[] = "OldVid00001";
    constexpr char target_id[] = "ActiveVid01";
    fake_youtube::Fixture tools;
    CHECK(tools.start(root, old_id));
    fake_youtube::H old_process, old_child, target_process, target_child;
    CHECK(tools.active_tree(old_id, old_process, old_child));
    {
        std::ofstream expected(tools.tools / L"expect-retired.txt");
        expected << old_id;
        CHECK(expected.good());
    }
    fm::yt_prefetch({target_id});
    fm::YtSource source(target_id, "https://www.youtube.com/watch?v=" + std::string(target_id), true, 12);
    CHECK(source.ok && source.await);
    int16_t out[4]{};
    CHECK(fake_youtube::until([&] {
        return tools.cache_pid(L"ActiveVid01") && tools.grandchild_pid(L"ActiveVid01");
    }));
    target_process.h = OpenProcess(SYNCHRONIZE, FALSE, tools.cache_pid(L"ActiveVid01"));
    target_child.h = OpenProcess(SYNCHRONIZE, FALSE, tools.grandchild_pid(L"ActiveVid01"));
    CHECK(target_process.h && target_child.h);
    CHECK(WaitForSingleObject(old_process.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(old_child.h, 250) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(target_process.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(target_child.h, 0) == WAIT_TIMEOUT);

    // The target's own cache grace begins when its worker actually starts.
    // After that grace, it must retire the cache job before starting page streaming.
    {
        std::ofstream expected(tools.tools / L"expect-retired.txt", std::ios::trunc);
        expected << target_id;
        CHECK(expected.good());
    }
    Sleep(static_cast<DWORD>(fm::kYtHandoffGraceMs + 50));
    auto r = source.read_chunk(out, 2, {});
    CHECK(r.status == fm::PcmReadStatus::again && r.frames == 0);
    CHECK(fake_youtube::until([&] {
        r = source.read_chunk(out, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2 && out[0] == 1234);
    CHECK(source.is_page && !source.await);
    CHECK(WaitForSingleObject(target_process.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(target_child.h, 250) == WAIT_OBJECT_0);
    CHECK(tools.stream_pid(L"ActiveVid01") != 0);
    CHECK(!fm::yt_downloading(target_id));
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    return true;
}
bool stream_retirement(const fs::path& root) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    fake_youtube::H cache, descendant, first, second, third;
    CHECK(tools.active_tree(cache, descendant));
    std::ofstream(tools.tools / L"hold-stream.flag").put('x');
    const std::string id = fake_youtube::id;
    const std::string page = "https://www.youtube.com/watch?v=" + id;
    int16_t out[4]{};
    auto read = [&](fm::YtSource& source) {
        fm::PcmReadResult r{};
        return fake_youtube::until([&] {
            r = source.read_chunk(out, 2, {});
            return r.status != fm::PcmReadStatus::again;
        }) && r.status == fm::PcmReadStatus::data && r.frames == 2 && out[0] == 1234;
    };
    auto capture = [&](fake_youtube::H& handle, DWORD previous) {
        DWORD pid = 0;
        if (!fake_youtube::until([&] {
            pid = fake_youtube::read_pid(tools.tools / L"stream.pid");
            return pid && pid != previous;
        })) return DWORD{0};
        handle.h = OpenProcess(SYNCHRONIZE, FALSE, pid);
        return handle.h && WaitForSingleObject(handle.h, 0) == WAIT_TIMEOUT ? pid : DWORD{0};
    };
    DWORD second_pid = 0;
    {
        fm::YtSource source(id, page, true, 12);
        CHECK(source.await);
        source.await_ms = GetTickCount64() - fm::kYtHandoffGraceMs;
        CHECK(read(source));
        const DWORD first_pid = capture(first, 0);
        CHECK(first_pid && source.pos == 2);
        CHECK(source.seek(0) && source.await && source.pos == 0);
        CHECK(read(source));
        second_pid = capture(second, first_pid);
        CHECK(second_pid && WaitForSingleObject(first.h, 0) == WAIT_OBJECT_0);
        CHECK(!fs::exists(tools.tools / L"overlap.flag"));
        // Stop without recaching, so revisit exercises stream retirement directly.
        source.received = false;
    }
    fm::YtSource revisit(id, page, true, 12);
    CHECK(read(revisit));
    CHECK(capture(third, second_pid));
    CHECK(WaitForSingleObject(second.h, 0) == WAIT_OBJECT_0);
    CHECK(!fs::exists(tools.tools / L"overlap.flag"));
    revisit.received = false;
    return true;
}
bool cached_completion(const fs::path& root) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    fake_youtube::H parent, descendant;
    CHECK(tools.active_tree(parent, descendant));
    const std::string id = fake_youtube::id;
    fm::YtSource source(id, "https://www.youtube.com/watch?v=" + id, true, 12);
    CHECK(source.await);
    std::ofstream(tools.tools / L"finish-cache.flag").put('x');
    CHECK(fake_youtube::until([&] { return !fm::yt_cache_active(id); }));
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(descendant.h, 250) == WAIT_OBJECT_0);
    int16_t out[4]{};
    fm::PcmReadResult r{};
    CHECK(fake_youtube::until([&] {
        r = source.read_chunk(out, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2 && out[0] == 1234);
    CHECK(!source.is_page && tools.no_stream());
    return true;
}

bool finish_fixture_cache(fake_youtube::Fixture& tools) {
    std::ofstream(tools.tools / L"finish-cache.flag").put('x');
    std::wstring path;
    return fake_youtube::until([&] {
        return !fm::yt_cache_active(fake_youtube::id) && fm::yt_cached(fake_youtube::id, path);
    });
}

bool cached_initial_seek(const fs::path& root) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    CHECK(finish_fixture_cache(tools));
    fm::clear_decoder_trace();
    const fm::YtTrack track{fake_youtube::id, "Cached", "", 12};
    int16_t pcm[4]{};
    // Selection, multiple seeks, a zero-frame poll and cancellation all precede
    // the first actual read. None should create a decoder.
    {
        auto source = fm::open_youtube(track);
        CHECK(source && source->rate == 48000);
        CHECK(fm::read_decoder_trace().empty());
        CHECK(source->seek(48000 * 2));
        CHECK(source->seek(48000 * 4 + 19));
        CHECK(source->read_chunk(pcm, 0, {}).frames == 0);
        CHECK(source->read_chunk(pcm, 2, [] { return true; }).status == fm::PcmReadStatus::cancelled);
        CHECK(fm::read_decoder_trace().empty());
    }
    // Re-select the cached source and read at the final requested offset.
    auto source = fm::open_youtube(track);
    CHECK(source && source->seek(48000 * 2) && source->seek(48000 * 4 + 19));
    fm::PcmReadResult r{};
    CHECK(fake_youtube::until([&] {
        r = source->read_chunk(pcm, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2 && pcm[0] == 1234);
    const auto launches = fm::read_decoder_trace();
    CHECK(launches.size() == 1 && !launches[0].page && !launches[0].background);
    CHECK(launches[0].offset == (48000 * 4 + 19) / 48000.0);
    std::wstring cached;
    CHECK(fm::yt_cached(track.id, cached) && launches[0].input == fm::narrow(cached));
    source.reset();
    fm::clear_decoder_trace();
    // A normal track start also has exactly one decoder launch, at zero.
    source = fm::open_youtube(track);
    CHECK(source && fm::read_decoder_trace().empty());
    CHECK(fake_youtube::until([&] {
        r = source->read_chunk(pcm, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2);
    const auto normal = fm::read_decoder_trace();
    CHECK(normal.size() == 1 && !normal[0].page && normal[0].offset == 0.0);
    CHECK(tools.no_stream());
    return true;
}

// Drive the actual worker across a station detour without wall-clock timing
// assumptions. The mock output switches after exactly one remote PCM batch.
// The virtual clock is enabled but frozen, so the exact memo offset is known.
std::atomic<fm::RadioEngine*> clock_engine{nullptr};
std::atomic<unsigned> clock_publications{0}, clock_writes{0};
std::atomic<DWORD> initial_frames{0};
std::atomic<bool> clock_switch_ok{true};
void clock_log(const char* fmt, ...) {
    if (std::strcmp(fmt, "custom-radio: [%s] %s") != 0) return;
    va_list args;
    va_start(args, fmt);
    const bool remote = std::strcmp(va_arg(args, const char*), "Clock playlist") == 0;
    va_end(args);
    if (remote && clock_publications.fetch_add(1) == 0)
        if (auto* engine = clock_engine.load()) engine->seek_by(4000);
}
void clock_write(DWORD rate, DWORD frames) {
    auto* engine = clock_engine.load();
    if (!engine || engine->station_index() != 1 || rate != 48000 || !frames) return;
    const unsigned n = clock_writes.fetch_add(1);
    if (n == 0) initial_frames = frames;
    if (n < 2 && !engine->select_station(0)) clock_switch_ok = false;
}
bool cached_clock_reentry(const fs::path& root, const std::vector<std::wstring>& files) {
    fake_youtube::Fixture tools;
    CHECK(tools.start(root));
    CHECK(finish_fixture_cache(tools));
    fm::clear_decoder_trace();
    fm::RadioEngine engine;
    struct Stop {
        fm::RadioEngine& engine;
        ~Stop() { engine.stop(); on_test_write = nullptr; clock_engine = nullptr; }
    } stop{engine};
    clock_publications = 0;
    clock_writes = 0;
    initial_frames = 0;
    clock_switch_ok = true;
    clock_engine = &engine;
    on_test_write = clock_write;
    engine.start(clock_log, {{L"Local",""}, {L"Clock playlist","fixture",true}}, files, false, 0, 0);
    engine.set_tracks(1, {{fake_youtube::id, "Clock cached", "", 12}});
    engine.set_radio_clock(true);
    engine.set_clock_running(false);
    engine.heartbeat();
    engine.set_playing(true);
    CHECK(engine.select_station(1));
    auto returned_to_local = [&](unsigned count) {
        return fake_youtube::until([&] {
            engine.heartbeat();
            return clock_writes.load() == count && engine.station_index() == 0 &&
                engine.now_playing().title == "A";
        });
    };
    CHECK(returned_to_local(1));
    CHECK(clock_switch_ok && initial_frames.load() > 0);
    auto launches = fm::read_decoder_trace();
    CHECK(launches.size() == 1 && !launches[0].page && launches[0].offset == 4.0);
    CHECK(engine.select_station(1));
    CHECK(returned_to_local(2));
    launches = fm::read_decoder_trace();
    CHECK(clock_switch_ok && clock_publications.load() == 2);
    CHECK(launches.size() == 2 && !launches[1].page && launches[1].input == launches[0].input);
    // Memo uses double seconds, then converts back to whole PCM frames.
    CHECK(std::fabs(launches[1].offset - (4.0 + initial_frames.load() / 48000.0)) <= 1.01 / 48000.0);
    CHECK(tools.no_stream());
    return true;
}
}
int wmain(int argc, wchar_t** argv) {
    if (const int code = fake_youtube::dispatch(argc, argv); code >= 0) return code;
    if (argc != 2 || !fs::create_directories(argv[1])) {
        std::cerr << "Supply a fresh fixture directory.\n"; return 2;
    }
    fs::path root = argv[1];
    std::vector<std::wstring> files;
    for (auto name : {L"A.wav", L"B.wav", L"C.wav"}) {
        write_silence(root / name); files.push_back((root / name).wstring());
    }
    auto added = (root / L"0.wav").wstring(); write_silence(added);
    const auto download = [&](const std::string& id, const std::wstring& to) -> std::string {
        std::error_code ec;
        return id.ends_with("broken") || !fs::copy_file(files[0], to, ec) ? "" : ".wav";
    };
    fm::fixture_plex.start(silent, (root / L"plex").wstring(), 256, download);
    fm::fixture_subsonic.start(silent, (root / L"subsonic").wstring(), 256, download);
    int failures = 0;
    auto run = [&](const char* name, bool pass) {
        std::cout << ' ' << name << (pass ? ": PASS\n" : ": FAIL\n"); failures += !pass;
    };
    run("unrelated playlist ready", refresh(files, true));
    run("ordered prefetch window bounded and no wrap", ordered_prefetch_window());
    run("unrelated playlist empty", refresh(files, false));
    run("removed current", remove_current(files, added, 0));
    run("removed current and successors, wrap old order", remove_current(files, added, 1));
    run("two updates while removed track still plays", remove_current(files, added, 2));
    run("Spotify detour", detour(files, false, false));
    run("paused Spotify detour", detour(files, true, false));
    run("Spotify detour across track end", detour(files, false, true));
    run("current versus unrelated remote playlist refresh", remote_refresh(files, "plex-"));
    run("the same with Subsonic", remote_refresh(files, "subsonic-"));
    run("Subsonic songs that can't be had", server_trouble(files));
    run("clock Off, Spotify detour holds position and order", clock_off(files, true));
    run("clock Off, library detour holds position and order", clock_off(files, false));
    run("playlist direct selection, immutable revisions and shuffled order", playlist_selection(files));
    run("active YouTube source cancellation and handoff", active_source_handoff(root / L"active-youtube"));
    run("station switch while cache source awaits transfer", station_switch_handoff(root / L"switch-youtube", files));
    run("queued YouTube ID promoted ahead of older cache work", queued_cache_promotion(root / L"queued-youtube"));
    run("station change cancels while queued YouTube ID awaits cache", queued_station_change_cancels(root / L"queued-cancel-youtube", files));
    run("priority prefetch preempts background cache during foreground playback", priority_prefetch_preempts_background(root / L"priority-preempt-youtube"));
    run("priority prefetch preserves current song cache transfer", priority_prefetch_preserves_current_song(root / L"priority-preserve-youtube"));
    run("priority prefetch skips an already cached target", priority_prefetch_skips_cached_target(root / L"priority-cached-youtube"));
    run("queued handoff deadline fails closed without streaming or later cache start", queued_handoff_deadline_fails_closed(root / L"queued-deadline-youtube"));
    run("queued target grace expires before same-ID stream fallback", queued_cache_grace_falls_back_to_stream(root / L"queued-stream-fallback-youtube"));
    run("page backward seek and stop/revisit retire previous downloader", stream_retirement(root / L"retire-youtube"));
    run("active cache completes into local playback", cached_completion(root / L"complete-youtube"));
    run("cached selection coalesces initial seeks and cancellation launches nothing", cached_initial_seek(root / L"initial-seek-youtube"));
    run("cached radio clock reentry restores exact memo with one decoder launch", cached_clock_reentry(root / L"clock-seek-youtube", files));
    run("bulk preload yields to priority SoundCloud prefetch and caches its track", preload_respects_foreground(root / L"bulk-preload"));
    fm::fixture_plex.stop();
    fm::fixture_subsonic.stop();
    return failures ? 1 : 0;
}
