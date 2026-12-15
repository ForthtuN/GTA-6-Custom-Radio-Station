// Included by offline test executables. Copies of the test executable stand in
// for yt-dlp and ffmpeg; no actual media tools or network access are required.
namespace fake_youtube {
namespace fs = std::filesystem;
constexpr char id[] = "ActiveVid01";
constexpr wchar_t wid[] = L"ActiveVid01";
constexpr DWORD wait_ms = 5000;
struct H {
    HANDLE h = nullptr;
    ~H() { if (h) CloseHandle(h); }
    H() = default;
    H(const H&) = delete;
    H& operator=(const H&) = delete;
};
inline fs::path executable() {
    wchar_t p[32768]{};
    DWORD n = GetModuleFileNameW(nullptr, p, 32768);
    return n && n < 32768 ? fs::path(std::wstring(p, n)) : fs::path{};
}
inline bool write_pid(const fs::path& path, DWORD pid) {
    std::ofstream out(path);
    out << pid << '\n';
    return bool(out);
}
inline DWORD read_pid(const fs::path& path) {
    std::ifstream in(path);
    DWORD pid = 0;
    in >> pid;
    return pid;
}
template<class P> bool until(P predicate, DWORD ms = wait_ms) {
    const auto start = GetTickCount64();
    do {
        if (predicate()) return true;
        Sleep(5);
    } while (GetTickCount64() - start < ms);
    return false;
}
inline bool pcm() {
    std::array<int16_t, 4096> samples{};
    samples.fill(1234);
    DWORD n = 0;
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), samples.data(), sizeof samples, &n, nullptr)
        && n == sizeof samples;
}
// Return -1 in the main test process, otherwise return the fake tool's exit code.
inline int dispatch(int argc, wchar_t** argv) {
    if (argc == 2 && std::wstring(argv[1]) == L"--cache-grandchild") {
        if (!write_pid(L"grandchild.pid", GetCurrentProcessId())) return 10;
        Sleep(15000); // safety bound if job cleanup is broken
        return 0;
    }
    const auto exe = executable();
    const auto name = exe.filename().wstring();
    if (name == L"ffmpeg.exe") return pcm() ? 0 : 11;
    if (name != L"yt-dlp.exe") return -1;
    bool stream = false;
    for (int i = 1; i + 1 < argc; ++i)
        if (std::wstring(argv[i]) == L"-o" && std::wstring(argv[i+1]) == L"-") stream = true;
    if (stream) {
        // Check the old cache tree at the point the replacement downloader actually starts.
        for (auto file : {L"cache.pid", L"grandchild.pid"}) {
            const DWORD pid = read_pid(file);
            if (!pid) return 13;
            H process;
            process.h = OpenProcess(SYNCHRONIZE, FALSE, pid);
            if (process.h && WaitForSingleObject(process.h, 0) != WAIT_OBJECT_0) {
                std::ofstream(L"overlap.flag").put('x');
                return 14;
            }
        }
        // In the retirement test keep each stream alive and retain its identity
        // until its successor has checked that the predecessor has exited.
        if (fs::exists(L"hold-stream.flag")) {
            const DWORD previous = read_pid(L"stream.pid");
            if (previous) {
                H process;
                process.h = OpenProcess(SYNCHRONIZE, FALSE, previous);
                if (!process.h || WaitForSingleObject(process.h, 0) != WAIT_OBJECT_0) {
                    std::ofstream(L"overlap.flag").put('x');
                    return 18;
                }
            }
            if (!write_pid(L"stream.pid", GetCurrentProcessId())) return 12;
            Sleep(15000);
            return 0;
        }
        return write_pid(L"stream.pid", GetCurrentProcessId()) ? 0 : 12;
    }
    // Real cache worker starts this process; leave its descendant alive until cancelled.
    if (!write_pid(L"cache.pid", GetCurrentProcessId())) return 15;
    auto cmd = L"\"" + exe.wstring() + L"\" --cache-grandchild";
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) return 16;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (until([] { return fs::exists(L"finish-cache.flag"); }, 15000)) {
        std::ofstream file(fs::path(L"..") / L"cache" / L"ActiveVid01.m4a", std::ios::binary);
        file.put('x');
        return file ? 0 : 19;
    }
    return 17;
}
struct Fixture {
    fs::path root, tools;
    bool started = false;
    ~Fixture() {
        if (started) fm::yt_stop();
        std::error_code ec;
        if (!root.empty()) fs::remove_all(root, ec);
    }
    static void log(const char*, ...) {}
    bool start(const fs::path& directory) {
        root = directory;
        tools = root / L"tools";
        std::error_code ec;
        if (!fs::create_directories(tools, ec) || ec) return false;
        for (auto name : {L"yt-dlp.exe", L"ffmpeg.exe", L"deno.exe"})
            if (!fs::copy_file(executable(), tools / name, ec) || ec) return false;
        fm::yt_start(log, {root.wstring(), false, false, 16}, {}, {});
        started = true;
        if (!until([] { return fm::yt_tools_ready(); })) return false;
        fm::yt_prefetch({id});
        return until([&] {
            return read_pid(tools / L"cache.pid") && read_pid(tools / L"grandchild.pid");
        });
    }
    bool active_tree(H& parent, H& descendant) const {
        parent.h = OpenProcess(SYNCHRONIZE, FALSE, read_pid(tools / L"cache.pid"));
        descendant.h = OpenProcess(SYNCHRONIZE, FALSE, read_pid(tools / L"grandchild.pid"));
        return parent.h && descendant.h && WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT &&
            WaitForSingleObject(descendant.h, 0) == WAIT_TIMEOUT;
    }
    bool no_stream() const { return !fs::exists(tools / L"stream.pid"); }
};
}
