// Included by offline test executables. Copies of the test executable stand in
// for yt-dlp and ffmpeg; no actual media tools or network access are required.
#include <iterator>
namespace fake_youtube {
namespace fs = std::filesystem;
constexpr char id[] = "ActiveVid01";
constexpr wchar_t wid[] = L"ActiveVid01";
constexpr DWORD wait_ms = 5000;
inline std::wstring marker(const wchar_t* prefix, const std::wstring& id) {
    return std::wstring(prefix) + id + L".pid";
}
inline std::wstring finish_flag(const std::wstring& id) {
    return L"finish_" + id + L".flag";
}
inline std::wstring stream_marker(const std::wstring& id) {
    return L"stream_" + id + L".pid";
}
inline std::wstring cache_marker(const std::wstring& id) {
    return marker(L"cache_", id);
}
inline std::wstring grandchild_marker(const std::wstring& id) {
    return marker(L"grandchild_", id);
}
inline std::wstring grandchild_job_marker(const std::wstring& id) {
    return L"grandchild-in-job_" + id + L".txt";
}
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
inline std::wstring argument_video_id(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        constexpr wchar_t prefix[] = L"https://api.soundcloud.com/tracks/";
        if (arg.rfind(prefix, 0) == 0) return L"sc-" + arg.substr(sizeof(prefix)/sizeof(*prefix)-1);
        const auto at = arg.find(L"watch?v=");
        if (at != std::wstring::npos && at + 8 + 11 <= arg.size())
            return arg.substr(at + 8, 11);
    }
    return wid;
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
    if (argc == 3 && std::wstring(argv[1]) == L"--cache-grandchild") {
        const std::wstring id = argv[2];
        BOOL in_job = FALSE;
        if (!IsProcessInJob(GetCurrentProcess(), nullptr, &in_job)) return 9;
        {
            std::ofstream marker(grandchild_job_marker(id));
            marker << (in_job ? 1 : 0) << '\n';
            if (!marker) return 9;
        }
        if (!write_pid(grandchild_marker(id), GetCurrentProcessId())) return 10;
        if (id == wid && !write_pid(L"grandchild.pid", GetCurrentProcessId())) return 10;
        Sleep(15000); // safety bound if job cleanup is broken
        return 0;
    }
    const auto exe = executable();
    const auto name = exe.filename().wstring();
    if (name == L"ffmpeg.exe") {
        if (!pcm()) return 11;
        // Priority tests query the actual live decoder handle before stop().
        if (fs::exists(L"hold-decoder.flag")) Sleep(15000);
        return 0;
    }
    if (name != L"yt-dlp.exe") return -1;
    for (int i = 1; i < argc; ++i) {
        if (std::wstring(argv[i]) == L"--flat-playlist") {
            std::ifstream input(L"playlist.json", std::ios::binary);
            if (!input) return 22;
            const std::string json((std::istreambuf_iterator<char>(input)), {});
            DWORD written = 0;
            return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), json.data(),
                             static_cast<DWORD>(json.size()), &written, nullptr) &&
                   written == json.size() ? 0 : 23;
        }
    }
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
            if (process.h && WaitForSingleObject(process.h, 250) != WAIT_OBJECT_0) {
                std::ofstream(L"overlap.flag").put('x');
                return 14;
            }
        }
        // A queue-promotion regression must prove the old downloader's complete
        // process tree is gone before the selected queued ID starts.
        {
            std::ifstream expected(L"expect-retired.txt");
            std::string old_id_ascii;
            if (expected >> old_id_ascii) {
                const std::wstring old_id(old_id_ascii.begin(), old_id_ascii.end());
                for (const auto& file : {cache_marker(old_id), grandchild_marker(old_id)}) {
                    const DWORD pid = read_pid(file);
                    H process;
                    process.h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
                    if (!process.h || WaitForSingleObject(process.h, 250) != WAIT_OBJECT_0) {
                        std::ofstream(L"overlap.flag").put('x');
                        return 20;
                    }
                }
            }
        }
        // In the retirement test keep each stream alive and retain its identity
        // until its successor has checked that the predecessor has exited.
        if (fs::exists(L"hold-stream.flag")) {
            const DWORD previous = read_pid(L"stream.pid");
            if (previous) {
                H process;
                process.h = OpenProcess(SYNCHRONIZE, FALSE, previous);
                if (!process.h || WaitForSingleObject(process.h, 250) != WAIT_OBJECT_0) {
                    std::ofstream(L"overlap.flag").put('x');
                    return 18;
                }
            }
            if (!write_pid(L"stream.pid", GetCurrentProcessId()) ||
                !write_pid(stream_marker(argument_video_id(argc, argv)), GetCurrentProcessId())) return 12;
            Sleep(15000);
            return 0;
        }
        return write_pid(L"stream.pid", GetCurrentProcessId()) &&
            write_pid(stream_marker(argument_video_id(argc, argv)), GetCurrentProcessId()) ? 0 : 12;
    }
    // Real cache worker starts this process; leave its descendant alive until cancelled.
    const std::wstring id = argument_video_id(argc, argv);
    {
        std::ifstream expected(L"expect-retired.txt");
        std::string old_id_ascii;
        if (expected >> old_id_ascii) {
            const std::wstring old_id(old_id_ascii.begin(), old_id_ascii.end());
            for (const auto& file : {cache_marker(old_id), grandchild_marker(old_id)}) {
                const DWORD pid = read_pid(file);
                H process;
                process.h = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
                if (!process.h || WaitForSingleObject(process.h, 250) != WAIT_OBJECT_0) {
                    std::ofstream(L"overlap.flag").put('x');
                    return 20;
                }
            }
        }
        std::ifstream priority(L"expect-priority.txt");
        std::string earlier_ascii;
        if (priority >> earlier_ascii) {
            const std::wstring earlier(earlier_ascii.begin(), earlier_ascii.end());
            if (read_pid(cache_marker(earlier))) {
                std::ofstream(L"priority.flag").put('x');
                return 21;
            }
            std::ofstream(L"priority.ok").put('x');
        }
    }
    if (!write_pid(cache_marker(id), GetCurrentProcessId())) return 15;
    if (id == wid && !write_pid(L"cache.pid", GetCurrentProcessId())) return 15;
    auto cmd = L"\"" + exe.wstring() + L"\" --cache-grandchild " + id;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) return 16;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (until([&] {
        return fs::exists(finish_flag(id)) || (id == wid && fs::exists(L"finish-cache.flag"));
    }, 15000)) {
        std::ofstream file(fs::path(L"..") / L"cache" / (id + L".m4a"), std::ios::binary);
        file.put('x');
        return file ? 0 : 19;
    }
    return 17;
}
struct Fixture {
    fs::path root, tools;
    bool started = false;
    bool runner_in_any_job = false;
    ~Fixture() {
        if (started) fm::yt_stop();
        std::error_code ec;
        if (!root.empty()) fs::remove_all(root, ec);
    }
    static void log(const char*, ...) {}
    bool start(const fs::path& directory, const std::string& first_id = id) {
        root = directory;
        tools = root / L"tools";
        std::error_code ec;
        if (!fs::create_directories(tools, ec) || ec) return false;
        BOOL runner_in_job = FALSE;
        if (!IsProcessInJob(GetCurrentProcess(), nullptr, &runner_in_job)) return false;
        runner_in_any_job = runner_in_job != FALSE;
        for (auto name : {L"yt-dlp.exe", L"ffmpeg.exe", L"deno.exe"})
            if (!fs::copy_file(executable(), tools / name, ec) || ec) return false;
        fm::yt_start(log, {root.wstring(), false, false, 16}, {}, {});
        started = true;
        if (!until([] { return fm::yt_tools_ready(); })) return false;
        fm::yt_prefetch({first_id});
        return until([&] {
            const auto wide_id = std::wstring(first_id.begin(), first_id.end());
            return read_pid(tools / cache_marker(wide_id)) &&
                read_pid(tools / grandchild_marker(wide_id));
        });
    }
    bool active_tree(H& parent, H& descendant) const {
        return active_tree(std::string(id), parent, descendant);
    }
    bool active_tree(const std::string& video_id, H& parent, H& descendant) const {
        const std::wstring wide_id(video_id.begin(), video_id.end());
        parent.h = OpenProcess(SYNCHRONIZE, FALSE, cache_pid(wide_id));
        descendant.h = OpenProcess(SYNCHRONIZE, FALSE, grandchild_pid(wide_id));
        return parent.h && descendant.h && WaitForSingleObject(parent.h, 0) == WAIT_TIMEOUT &&
            WaitForSingleObject(descendant.h, 0) == WAIT_TIMEOUT;
    }
    bool no_stream() const { return !fs::exists(tools / L"stream.pid"); }
    DWORD cache_pid(const std::wstring& id) const { return read_pid(tools / cache_marker(id)); }
    DWORD grandchild_pid(const std::wstring& id) const { return read_pid(tools / grandchild_marker(id)); }
    DWORD stream_pid(const std::wstring& id) const { return read_pid(tools / stream_marker(id)); }
    bool grandchild_in_job(const std::wstring& id) const {
        std::ifstream marker(tools / grandchild_job_marker(id));
        int in_job = 0;
        return bool(marker >> in_job) && in_job == 1;
    }
    bool runner_in_job() const { return runner_in_any_job; }
};
}
