// Real anonymous pipe and decoder process, without ffmpeg or network access.
#include "../src/youtube.hpp"
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <string>
#include "fake_youtube_tools.inc"

namespace fm {
struct PcmProcessTestAccess {
    static void attach(PcmProcess& pcm, HANDLE pipe, HANDLE process) {
        pcm.pipe_ = pipe;
        pcm.proc_ = process;
    }
    static void clock(PcmProcess& pcm, unsigned long long (*clock)(), bool page, bool background) {
        pcm.watchdog_clock_ = clock;
        pcm.page_input_ = page;
        pcm.background_ = background;
    }
    static DWORD priority(const PcmProcess& pcm) {
        return GetPriorityClass(static_cast<HANDLE>(pcm.proc_));
    }
};
}

namespace {
using fm::PcmReadStatus;
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value) CloseHandle(value); }
    Handle() = default;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    HANDLE release() { HANDLE h = value; value = nullptr; return h; }
};

constexpr std::array<unsigned char, 8> bytes{0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88};
bool write_bytes(HANDLE pipe, const unsigned char* data, DWORD size) {
    DWORD written = 0;
    return WriteFile(pipe, data, size, &written, nullptr) && written == size;
}
bool wait_event(HANDLE event) {
    return WaitForSingleObject(event, 5000) == WAIT_OBJECT_0;
}
HANDLE parse_handle(const wchar_t* s) {
    return reinterpret_cast<HANDLE>(static_cast<uintptr_t>(std::wcstoull(s, nullptr, 10)));
}
std::wstring handle_arg(HANDLE h) {
    return std::to_wstring(reinterpret_cast<uintptr_t>(h));
}
int writer(HANDLE pipe, HANDLE ready, HANDLE proceed, bool truncated) {
    if (!write_bytes(pipe, bytes.data(), 1) || !SetEvent(ready) || !wait_event(proceed)) return 3;
    if (!write_bytes(pipe, bytes.data() + 1, truncated ? 2 : 7)) return 4;
    CloseHandle(pipe);
    return 0;
}

#define CHECK(expr) do { if (!(expr)) { std::cerr << "FAIL line " << __LINE__ << ": " #expr << '\n'; return false; } } while (0)
unsigned long long fake_now = 100;
unsigned long long fake_clock() { return fake_now; }
bool watchdog_case(bool page, bool midtrack, bool trickle, bool background = false) {
    Handle rd, wr, proc;
    CHECK(CreatePipe(&rd.value, &wr.value, nullptr, 0));
    // A real silent decoder remains alive while the test controls pipe bytes.
    // No self-process handle is used, so normal stop() can terminate it safely.
    const auto exe = fake_youtube::executable();
    auto cmd = L"\"" + exe.wstring() + L"\" --silent-decoder";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                         CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi));
    CloseHandle(pi.hThread);
    proc.value = pi.hProcess;
    fm::PcmProcess pcm;
    fm::PcmProcessTestAccess::attach(pcm, rd.release(), proc.release());
    fm::PcmProcessTestAccess::clock(pcm, fake_clock, page, background);
    fake_now = 100;
    int16_t out[2]{};
    if (midtrack) {
        // Consume more than half of the startup budget before the first
        // complete frame; the subsequent midtrack budget must start fresh.
        CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::again);
        const unsigned startup = page ? 10000 : 4000;
        for (unsigned elapsed = 500; elapsed <= startup * 3 / 4; elapsed += 500) {
            fake_now += 500;
            CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::again);
        }
        CHECK(write_bytes(wr.value, bytes.data(), 4));
        CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::data);
    }
    CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::again);
    const unsigned limit = background ? 60000 : midtrack ? 8000 : page ? 10000 : 4000;
    const unsigned step = background ? 1000 : 500;
    for (unsigned elapsed = step; elapsed < limit; elapsed += step) {
        fake_now += step;
        if (trickle && elapsed <= 1500)
            CHECK(write_bytes(wr.value, bytes.data(), 1));
        const auto r = pcm.read(out, 1, {});
        CHECK(r.status == PcmReadStatus::again && r.frames == 0);
        if (elapsed == 1000) {
            fake_now += 60000; // suspended polling must not consume or reset budget
            CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::again);
        }
    }
    fake_now += step;
    CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::failed);
    CHECK(write_bytes(wr.value, bytes.data(), 4));
    CHECK(pcm.read(out, 1, {}).status == PcmReadStatus::failed); // sticky
    CHECK(pcm.read(out, 1, [] { return true; }).status == PcmReadStatus::cancelled);
    return true;
}
bool scenario(bool truncated) {
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    Handle rd, wr, ready, proceed, child, thread;
    CHECK(CreatePipe(&rd.value, &wr.value, &sa, 0));
    CHECK(SetHandleInformation(rd.value, HANDLE_FLAG_INHERIT, 0));
    ready.value = CreateEventW(&sa, FALSE, FALSE, nullptr);
    proceed.value = CreateEventW(&sa, FALSE, FALSE, nullptr);
    CHECK(ready.value && proceed.value);
    wchar_t exe[32768];
    const DWORD len = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    CHECK(len > 0 && len < std::size(exe));
    std::wstring cmd = L"\"" + std::wstring(exe, len) + L"\" --writer " +
        handle_arg(wr.value) + L" " + handle_arg(ready.value) + L" " +
        handle_arg(proceed.value) + (truncated ? L" 1" : L" 0");
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                         nullptr, nullptr, &si, &pi));
    child.value = pi.hProcess;
    thread.value = pi.hThread;
    CloseHandle(wr.release()); // Only the child owns the write end now.
    // Keep a non-owning process handle for checking exit before PCM's destructor closes it.
    HANDLE process = child.value;
    fm::PcmProcess pcm;
    fm::PcmProcessTestAccess::attach(pcm, rd.release(), child.release());
    CHECK(wait_event(ready.value));

    int16_t out[4]{};
    auto started = GetTickCount64();
    auto result = pcm.read(out, 2, {});
    CHECK(result.frames == 0 && result.status == PcmReadStatus::again);
    CHECK(GetTickCount64() - started < 2000);

    // Cancellation must be checked inside the polling loop, not just at entry.
    unsigned polls = 0;
    started = GetTickCount64();
    result = pcm.read(out, 2, [&] { return ++polls >= 3; });
    CHECK(result.frames == 0 && result.status == PcmReadStatus::cancelled);
    CHECK(GetTickCount64() - started < 2000);

    CHECK(SetEvent(proceed.value));
    CHECK(WaitForSingleObject(process, 5000) == WAIT_OBJECT_0);
    DWORD exit_code = 1;
    CHECK(GetExitCodeProcess(process, &exit_code) && exit_code == 0);
    if (truncated) {
        result = pcm.read(out, 2, {});
        CHECK(result.frames == 0 && result.status == PcmReadStatus::failed);
    } else {
        // A 1+7 byte split must reconstruct both frames without dropping or duplicating bytes.
        // Request more than was written to also exercise a short read at clean EOF.
        int16_t final_samples[6]{};
        result = pcm.read(final_samples, 3, {});
        CHECK(result.frames == 2 && result.status == PcmReadStatus::eof);
        CHECK(std::memcmp(final_samples, bytes.data(), bytes.size()) == 0);
        result = pcm.read(out, 2, {});
        CHECK(result.frames == 0 && result.status == PcmReadStatus::eof);
    }
    pcm.stop();
    result = pcm.read(out, 2, {});
    CHECK(result.frames == 0 && result.status == PcmReadStatus::failed);
    return true;
}

bool cache_lookup() {
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH]{}, unique[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp);
    CHECK(len > 0 && len < MAX_PATH);
    CHECK(GetTempFileNameW(temp, L"crp", 0, unique));
    CHECK(DeleteFileW(unique));
    struct Scratch {
        fs::path root;
        bool started = false;
        ~Scratch() {
            if (started) fm::yt_stop();
            std::error_code ec;
            fs::remove_all(root, ec);
        }
    } scratch{unique};
    const auto cache = scratch.root / L"cache";
    CHECK(fs::create_directories(cache));
    auto put = [&](const wchar_t* name) {
        std::ofstream file(cache / name, std::ios::binary);
        file.put('x');
        return static_cast<bool>(file);
    };
    CHECK(put(L"GoodVideo01.M4A"));
    CHECK(put(L"sc-123456789012.m4a"));
    CHECK(put(L"sc-234567890123.m4a.part"));
    CHECK(put(L"CaseVideo01.webm"));
    CHECK(put(L"PartVideo01.m4a.part"));
    CHECK(put(L"PartVideo01.fragment.m4a"));
    CHECK(put(L"JunkVideo01.txt"));
    CHECK(put(L"JunkVideo01.jpg"));
    CHECK(fs::create_directory(cache / L"DirVideo001.m4a"));
    { std::ofstream empty(cache / L"EmptyVid001.m4a", std::ios::binary); CHECK(empty.good()); }

    // Cache init alone must never start network work (tools are not ready).
    fm::yt_cache_init(scratch.root.wstring(), 0);
    scratch.started = true;
    CHECK(!fm::yt_tools_ready());
    std::wstring path;
    CHECK(fm::yt_cached("GoodVideo01", path) && fs::path(path).filename() == L"GoodVideo01.M4A");
    CHECK(fm::yt_cached("CaseVideo01", path));
    CHECK(fm::yt_cached("sc-123456789012", path) && fs::path(path).filename() == L"sc-123456789012.m4a");
    CHECK(!fm::yt_cached("sc-234567890123", path));
    CHECK(!fm::yt_cached("sc-12345678901*", path));
    CHECK(fm::yt_page_url("sc-123456789012") == "https://api.soundcloud.com/tracks/123456789012");
    CHECK(!fm::yt_cached("caseVideo01", path));
    CHECK(!fm::yt_cached("GoodVideo0*", path));
    CHECK(!fm::yt_cached("GoodVideo0?", path));
    CHECK(!fm::yt_cached("../GoodVideo01", path));
    CHECK(!fm::yt_cached("PartVideo01", path));
    CHECK(!fm::yt_cached("JunkVideo01", path));
    CHECK(!fm::yt_cached("DirVideo001", path));
    CHECK(!fm::yt_cached("EmptyVid001", path));
    CHECK(!fm::yt_claim_playback("GoodVideo01")); // no active transfer, cached or not
    CHECK(!fm::yt_cache_active("GoodVideo01", true));
    fm::yt_release_playback("GoodVideo01", true);
    CHECK(!fm::yt_downloading("GoodVideo01") && !fm::yt_tools_ready());
    return true;
}
bool active_handoff() {
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH]{}, unique[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp);
    CHECK(len > 0 && len < MAX_PATH);
    CHECK(GetTempFileNameW(temp, L"crh", 0, unique));
    CHECK(DeleteFileW(unique));
    fake_youtube::Fixture fixture;
    CHECK(fixture.start(unique));
    fake_youtube::H parent, descendant;
    CHECK(fixture.active_tree(parent, descendant));
    const std::string id = fake_youtube::id;
    CHECK(fm::yt_claim_playback(id));
    CHECK(fm::yt_cache_active(id));
    std::wstring path;
    using fm::YtHandoff;
    CHECK(fm::yt_playback_handoff(id, 0, {}, path) == YtHandoff::waiting);
    CHECK(fm::yt_playback_handoff(id, fm::kYtHandoffGraceMs - 1, {}, path) == YtHandoff::waiting);
    // Cancellation before the grace expires must not launch or cancel the old cache transfer.
    CHECK(fm::yt_playback_handoff(id, 0, [] { return true; }, path) == YtHandoff::cancelled);
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT && fixture.no_stream());
    fm::yt_release_playback(id, false);
    CHECK(fm::yt_claim_playback(id));
    const auto start = GetTickCount64();
    // At the hard deadline the still-active transfer must fail closed, not stream.
    CHECK(fm::yt_playback_handoff(id, fm::kYtHandoffDeadlineMs, {}, path) == YtHandoff::failed);
    YtHandoff state = YtHandoff::waiting;
    CHECK(fake_youtube::until([&] {
        state = fm::yt_playback_handoff(id, fm::kYtHandoffGraceMs, {}, path);
        return state != YtHandoff::waiting;
    }));
    CHECK(state == YtHandoff::stream);
    CHECK(GetTickCount64() - start < fake_youtube::wait_ms);
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_OBJECT_0);
    // Job accounting can reach zero before a retained descendant handle signals.
    // The parent is explicitly confirmed by the cache worker before handoff.
    CHECK(WaitForSingleObject(descendant.h, 250) == WAIT_OBJECT_0);
    CHECK(!fm::yt_cache_active(id));
    fm::yt_prefetch({id, id}, true);
    CHECK(!fm::yt_downloading(id)); // reserved by foreground; no queued duplicate
    {
        std::ofstream hold(fixture.tools / L"hold-decoder.flag");
        hold.put('x');
        CHECK(hold.good());
    }
    fm::PcmProcess playback;
    CHECK(playback.start("https://www.youtube.com/watch?v=" + id, 0, true));
    CHECK(fm::PcmProcessTestAccess::priority(playback) == BELOW_NORMAL_PRIORITY_CLASS);
    int16_t out[4]{};
    fm::PcmReadResult r{};
    CHECK(fake_youtube::until([&] {
        r = playback.read(out, 2, {});
        return r.status != fm::PcmReadStatus::again;
    }));
    CHECK(r.status == fm::PcmReadStatus::data && r.frames == 2 && out[0] == 1234);
    CHECK(fake_youtube::until([&] { return !fixture.no_stream(); }));
    CHECK(!fs::exists(fixture.tools / L"overlap.flag"));
    playback.stop();
    fm::yt_release_playback(id, false);
    const auto local = (fixture.root / L"cache" / L"fixture.m4a").string();
    CHECK(playback.start(local, 1.0, false));
    CHECK(fm::PcmProcessTestAccess::priority(playback) == NORMAL_PRIORITY_CLASS);
    CHECK(playback.start(local, 0, false, true));
    CHECK(fm::PcmProcessTestAccess::priority(playback) == IDLE_PRIORITY_CLASS);
    return true;
}
bool playlist_metadata_and_lookahead() {
    namespace fs = std::filesystem;
    wchar_t temp[MAX_PATH]{}, unique[MAX_PATH]{};
    const DWORD len = GetTempPathW(MAX_PATH, temp);
    CHECK(len > 0 && len < MAX_PATH);
    CHECK(GetTempFileNameW(temp, L"crq", 0, unique));
    CHECK(DeleteFileW(unique));
    fake_youtube::Fixture fixture;
    CHECK(fixture.start(unique));
    const std::string current = fake_youtube::id;
    fake_youtube::H parent, descendant;
    CHECK(fixture.active_tree(parent, descendant));
    CHECK(fm::yt_claim_playback(current));
    {
        std::ofstream json(fixture.tools / L"playlist.json");
        json << R"json({"entries":[null,{"id":"BlankVid001","title":""},{"id":"WhiteVid001","title":" \t "},{"id":"PrivVideo01","title":"[Private video]"},{"id":"DelVideo001","title":"[Deleted video]"},{"id":"UnavVideo01","title":"[Unavailable video]"},{"id":"BadSplit001","title":"Artist - "},{"id":"bad","title":"Invalid ID"},{"id":"FirstVid001","title":"Unknown duration"},{"id":"SecondVid01","title":"Known duration","duration":123},{"id":"ThirdVid001","title":"Negative duration","duration":-10}]})json";
        CHECK(json.good());
    }
    // Callback publication uses release/acquire via the atomic; keep captured
    // state alive even on an early CHECK failure by owning it in the callback.
    struct Listed { std::vector<fm::YtTrack> tracks; std::atomic<bool> done{false}; };
    auto listed = std::make_shared<Listed>();
    fm::yt_add("https://www.youtube.com/playlist?list=fixture", [listed](auto tracks, auto) {
        listed->tracks = std::move(tracks);
        listed->done = true;
    });
    CHECK(fake_youtube::until([&] { return listed->done.load(); }));
    CHECK(listed->tracks.size() == 3);
    CHECK(listed->tracks[0].id == "FirstVid001" && listed->tracks[0].duration == 0);
    CHECK(listed->tracks[1].id == "SecondVid01" && listed->tracks[1].duration == 123);
    CHECK(listed->tracks[2].id == "ThirdVid001" && listed->tracks[2].duration == 0);
    const std::string a = "FirstVid001", b = "SecondVid01", c = "ThirdVid001",
        d = "FourthVid01", e = "FifthVid001";
    fm::yt_prefetch({e});
    fm::yt_prefetch({a,b,a,c,d,e}, true);
    CHECK(fm::yt_downloading(a) && fm::yt_downloading(b) &&
          fm::yt_downloading(c) && fm::yt_downloading(d));
    CHECK(!fm::yt_downloading(e));
    CHECK(fm::yt_cache_active(current));
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT);
    CHECK(WaitForSingleObject(descendant.h, 0) == WAIT_TIMEOUT);
    CHECK(!fixture.cache_pid(L"FirstVid001"));
    // Release the current transfer naturally, then inspect actual serial cache
    // starts in nearest-first order. No new process is allowed before old exit.
    {
        std::ofstream expected(fixture.tools / L"expect-retired.txt");
        expected << current;
        CHECK(expected.good());
    }
    std::ofstream(fixture.tools / fake_youtube::finish_flag(L"ActiveVid01")).put('x');
    CHECK(fake_youtube::until([&] { return fixture.cache_pid(L"FirstVid001") &&
        fixture.grandchild_pid(L"FirstVid001"); }));
    CHECK(!fixture.cache_pid(L"SecondVid01") && !fixture.cache_pid(L"ThirdVid001"));
    CHECK(WaitForSingleObject(parent.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(descendant.h, 250) == WAIT_OBJECT_0);
    CHECK(!fs::exists(fixture.tools / L"overlap.flag"));
    fake_youtube::H a_parent, a_child;
    CHECK(fixture.active_tree(a, a_parent, a_child));
    {
        std::ofstream expected(fixture.tools / L"expect-retired.txt", std::ios::trunc);
        expected << a;
        CHECK(expected.good());
    }
    std::ofstream(fixture.tools / fake_youtube::finish_flag(L"FirstVid001")).put('x');
    CHECK(fake_youtube::until([&] { return fixture.cache_pid(L"SecondVid01") &&
        fixture.grandchild_pid(L"SecondVid01"); }));
    CHECK(!fixture.cache_pid(L"ThirdVid001"));
    CHECK(!fs::exists(fixture.tools / L"overlap.flag"));
    CHECK(WaitForSingleObject(a_parent.h, 0) == WAIT_OBJECT_0);
    CHECK(WaitForSingleObject(a_child.h, 250) == WAIT_OBJECT_0);
    return true;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--silent-decoder") {
        Sleep(15000); // safety bound; normally stopped by fixture after injected timeout
        return 0;
    }
    if (const int code = fake_youtube::dispatch(argc, argv); code >= 0) return code;
    if (argc == 6 && std::wstring(argv[1]) == L"--writer")
        return writer(parse_handle(argv[2]), parse_handle(argv[3]), parse_handle(argv[4]),
                      std::wstring(argv[5]) == L"1");
    if (argc != 1) return 2;
    // If a regression reintroduces an unbounded blocking pipe read, fail instead of hanging CI.
    Handle watchdog;
    watchdog.value = CreateThread(nullptr, 0, [](void*) -> DWORD {
        Sleep(20000);
        std::cerr << "PCM regression watchdog expired\n";
        ExitProcess(1);
        return 1;
    }, nullptr, 0, nullptr);
    if (!watchdog.value) return 2;
    const bool good = scenario(false);
    const bool truncated = scenario(true);
    const bool cache = cache_lookup();
    const bool handoff = active_handoff();
    const bool lookahead = playlist_metadata_and_lookahead();
    const bool watchdogs = watchdog_case(false, false, true) &&
        watchdog_case(true, false, false) && watchdog_case(false, true, true) &&
        watchdog_case(true, true, false) && watchdog_case(false, false, false, true);
    std::cout << "PCM split/starvation/cancellation/EOF: " << (good ? "PASS" : "FAIL") << '\n';
    std::cout << "PCM incomplete tail: " << (truncated ? "PASS" : "FAIL") << '\n';
    std::cout << "YouTube cache lookup: " << (cache ? "PASS" : "FAIL") << '\n';
    std::cout << "Active cache process-tree handoff: " << (handoff ? "PASS" : "FAIL") << '\n';
    std::cout << "PCM active-poll watchdogs: " << (watchdogs ? "PASS" : "FAIL") << '\n';
    std::cout << "Playlist metadata and ordered lookahead: " << (lookahead ? "PASS" : "FAIL") << '\n';
    return good && truncated && cache && handoff && watchdogs && lookahead ? 0 : 1;
}
