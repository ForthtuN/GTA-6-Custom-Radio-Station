// Real anonymous pipe and decoder process, without ffmpeg or network access.
#include "../src/youtube.hpp"
#include <windows.h>
#include <array>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace fm {
struct PcmProcessTestAccess {
    static void attach(PcmProcess& pcm, HANDLE pipe, HANDLE process) {
        pcm.pipe_ = pipe;
        pcm.proc_ = process;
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
}

int wmain(int argc, wchar_t** argv) {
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
    std::cout << "PCM split/starvation/cancellation/EOF: " << (good ? "PASS" : "FAIL") << '\n';
    std::cout << "PCM incomplete tail: " << (truncated ? "PASS" : "FAIL") << '\n';
    std::cout << "YouTube cache lookup: " << (cache ? "PASS" : "FAIL") << '\n';
    return good && truncated && cache ? 0 : 1;
}
