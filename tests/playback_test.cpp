// Tests the real decoder and worker. Replace the waveOut endpoint (CI need not have speakers)
// and resolve a fixture Plex ID to a local WAV; no external players or downloaders are started.
#include "../src/radio_engine.hpp"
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
    return MMSYSERR_NOERROR;
}
}
namespace fm {
std::wstring fixture_audio;
bool test_plex_cached(const std::string&, std::wstring& path) {
    path = fixture_audio;
    return true;
}
}
#define plex_cached test_plex_cached
#define waveOutOpen test_open
#define waveOutClose test_device
#define waveOutPause test_device
#define waveOutRestart test_device
#define waveOutReset test_device
#define waveOutPrepareHeader test_header
#define waveOutUnprepareHeader test_header
#define waveOutWrite test_write
#include "../src/radio_engine.cpp"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {
void silent(const char*, ...) {}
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
bool remote_refresh(const std::vector<std::wstring>& files) {
    Fixture f(files);
    CHECK(f.hear("A", 0.1));
    std::vector<fm::YtTrack> list = {{"plex-a","Remote A","",12}, {"plex-b","Remote B","",12}};
    f.engine.set_tracks(2, list);
    f.engine.prev_station();
    CHECK(f.hear("Remote A"));
    int other = f.engine.add_station({L"Other playlist","fixture2",true});
    CHECK(other == 3);
    f.engine.set_tracks(other, {});
    f.engine.next_track(); CHECK(f.hear("Remote B"));
    f.engine.set_tracks(2, {{"plex-c","Remote C","",12}});
    f.engine.next_track(); CHECK(f.hear("Remote C"));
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
    CHECK(WaitForSingleObject(descendant.h, 0) == WAIT_OBJECT_0);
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
    CHECK(WaitForSingleObject(descendant.h, 0) == WAIT_OBJECT_0);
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
    fm::fixture_audio = files[0];
    int failures = 0;
    auto run = [&](const char* name, bool pass) {
        std::cout << ' ' << name << (pass ? ": PASS\n" : ": FAIL\n"); failures += !pass;
    };
    run("unrelated playlist ready", refresh(files, true));
    run("unrelated playlist empty", refresh(files, false));
    run("removed current", remove_current(files, added, 0));
    run("removed current and successors, wrap old order", remove_current(files, added, 1));
    run("two updates while removed track still plays", remove_current(files, added, 2));
    run("Spotify detour", detour(files, false, false));
    run("paused Spotify detour", detour(files, true, false));
    run("Spotify detour across track end", detour(files, false, true));
    run("current versus unrelated remote playlist refresh", remote_refresh(files));
    run("clock Off, Spotify detour holds position and order", clock_off(files, true));
    run("clock Off, library detour holds position and order", clock_off(files, false));
    run("active YouTube source cancellation and handoff", active_source_handoff(root / L"active-youtube"));
    run("station switch while cache source awaits transfer", station_switch_handoff(root / L"switch-youtube", files));
    run("page backward seek and stop/revisit retire previous downloader", stream_retirement(root / L"retire-youtube"));
    run("active cache completes into local playback", cached_completion(root / L"complete-youtube"));
    return failures ? 1 : 0;
}
