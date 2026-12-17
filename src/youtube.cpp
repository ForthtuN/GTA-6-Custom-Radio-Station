// youtube.cpp  --  YouTube / YouTube Music playlists for the Custom station (see youtube.hpp).
#include "youtube.hpp"
#include "json_lite.hpp"
#include "server_music.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace fm {
namespace {

using json::Json;
using json::JsonParser;

LogFn g_log = nullptr;
YtConfig g_cfg;
std::wstring g_tools, g_cache;
std::atomic<bool> g_ready{false};
std::atomic<bool> g_quit{false};
std::thread g_setup, g_cacher;
std::mutex g_mu;
std::condition_variable g_cv;
int g_cache_mb=2048; // cache policy, pins and queues are protected by g_mu
bool g_prune=false, g_deferred_prune=false;
std::map<std::string,int> g_pinned;
std::deque<std::string> g_queue;              // songs waiting to be cached
std::string g_downloading;                    // the song being cached right now
std::string g_playback;                       // reserved by the single foreground player
unsigned long long g_playback_active_since = 0; // grace starts when this ID's cache job actually starts
std::atomic<bool> g_cancel_download{false};  // only set for the active ID under g_mu
std::multimap<std::string,HANDLE> g_retiring_streams; // terminated, but not yet confirmed empty
// Preload: when a YouTube source starts playing, save many of its upcoming songs (a song count or
// a size, never more than the cache holds), then return to the usual few songs ahead. Songs
// already saved count. Runs once per source until the source or the preload settings change.
struct Preload {
    int mode=0, songs=50, mb=500;                 // mode: 0 off, 1 songs, 2 size
    std::string source;                           // the source being preloaded
    std::vector<std::string> ids;                 // its upcoming songs, in play order
    size_t pos=0;                                 // the next one to check
    int count=0;                                  // songs ready so far
    unsigned long long bytes=0;                   // their size
    bool done=true;
    unsigned gen=0;                               // bumped when the job restarts
    std::set<std::string> failed;                 // couldn't be saved: skipped this session
} g_pre;                                          // protected by g_mu
// Links added while running (yt_add), read by the setup thread after the ones from youtube.txt.
struct AddJob {
    std::string url;
    std::function<void(std::vector<YtTrack>, std::string)> done;
    bool retry_tools=false;
};
std::mutex g_add_mu;
std::condition_variable g_add_cv;
std::deque<AddJob> g_add;
std::atomic<bool> g_started{false};

#define L(...) do { if (g_log) g_log(__VA_ARGS__); } while (0)

std::string narrow(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring widen(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }
std::wstring q(const std::wstring& s) { return L"\"" + s + L"\""; }

// ---- processes ------------------------------------------------------------------------------
HANDLE open_nul()
{
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    const HANDLE h = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                                 OPEN_EXISTING, 0, nullptr);
    return h == INVALID_HANDLE_VALUE ? nullptr : h;
}

// Starts cmd hidden with the given standard handles (inheritable ones). Only these handles are
// passed on, so two tools started at the same time never hold each other's pipes open. With a job,
// the process (and what it starts) joins it before it runs.
HANDLE start_hidden(const std::wstring& cmd, HANDLE in, HANDLE out, HANDLE err, HANDLE job = nullptr,
                    DWORD priority = BELOW_NORMAL_PRIORITY_CLASS)
{
    HANDLE list[3];
    DWORD n = 0;
    for (HANDLE h : {in, out, err})
        if (h && std::find(list, list + n, h) == list + n) list[n++] = h;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> mem(size);
    auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(mem.data());
    if (!InitializeProcThreadAttributeList(attrs, 1, 0, &size)) return nullptr;
    if (n && !UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, list, n * sizeof(HANDLE), nullptr, nullptr)) {
        DeleteProcThreadAttributeList(attrs);
        return nullptr;
    }
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = in;
    si.StartupInfo.hStdOutput = out;
    si.StartupInfo.hStdError = err;
    si.lpAttributeList = attrs;
    PROCESS_INFORMATION pi{};
    std::wstring c = cmd;
    // Serialize the actual process launch with shutdown, not just the caller's
    // preliminary check. No decoder or downloader starts after the gate closes.
    std::lock_guard<std::mutex> launch(g_mu);
    if (g_quit) {
        DeleteProcThreadAttributeList(attrs);
        return nullptr;
    }
    const BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, n ? TRUE : FALSE,
                                   CREATE_NO_WINDOW | priority | CREATE_SUSPENDED |
                                       EXTENDED_STARTUPINFO_PRESENT,
                                   nullptr, g_tools.c_str(), &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(attrs);
    if (!ok) return nullptr;
    if ((job && !AssignProcessToJobObject(job, pi.hProcess)) ||
        ResumeThread(pi.hThread) == (DWORD)-1) {
        TerminateProcess(pi.hProcess, 1);
        // The process is still suspended, so it cannot have spawned descendants.
        // Confirm this failed launch is gone before releasing its handles.
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return nullptr;
    }
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

// Starts cmd hidden with stdout on a pipe; returns the process and the pipe's read end.
bool spawn(const std::wstring& cmd, HANDLE& proc, HANDLE& out_read, HANDLE job = nullptr)
{
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd = nullptr, wr = nullptr;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = open_nul();
    const HANDLE p = start_hidden(cmd, nullptr, wr, nul, job);
    CloseHandle(wr);
    if (nul) CloseHandle(nul);
    if (!p) { CloseHandle(rd); return false; }
    proc = p;
    out_read = rd;
    return true;
}

bool job_empty(HANDLE job)
{
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    return QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof info, nullptr) &&
           info.ActiveProcesses == 0;
}

// g_mu held. Reap jobs only after Windows reports no associated processes.
bool retiring_stream_active(const std::string& id)
{
    bool active = false;
    for (auto it = g_retiring_streams.begin(); it != g_retiring_streams.end();) {
        if (job_empty(it->second)) {
            CloseHandle(it->second);
            it = g_retiring_streams.erase(it);
        } else {
            active |= it->first == id;
            ++it;
        }
    }
    return active;
}

// Never block playback/station switching on a Windows process teardown. Keep the
// job handle and ID reserved instead, so neither the cache nor streaming can overlap.
void retire_stream_job(HANDLE job, const std::string& id)
{
    const BOOL terminated = TerminateJobObject(job, 0);
    const DWORD terminate_error = terminated ? ERROR_SUCCESS : GetLastError();
    if (!terminated)
        L("youtube: stream process-tree termination failed (%lu)", terminate_error);
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_quit || job_empty(job)) {
        CloseHandle(job);
    } else {
        retiring_stream_active(id);
        g_retiring_streams.emplace(id, job);
    }
}

// The cache worker owns this job and parent handle. Wait off the audio thread
// for both empty job accounting and the parent process's actual exit signal.
// Global shutdown may abandon confirmation because no new playback can start.
void finish_cache_job(HANDLE job, HANDLE proc)
{
    const BOOL terminated = TerminateJobObject(job, 1);
    const DWORD terminate_error = terminated ? ERROR_SUCCESS : GetLastError();
    if (!terminated)
        L("youtube: cache process-tree termination failed (%lu); retaining download reservation", terminate_error);
    bool noted = false;
    const auto t0 = GetTickCount64();
    while (!g_quit) {
        if (job_empty(job) && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) return;
        if (!noted && GetTickCount64() - t0 >= kYtHandoffDeadlineMs) {
            L("youtube: cache process exit not confirmed; keeping download reserved");
            noted = true;
        }
        Sleep(10);
    }
}

// Runs cmd and returns its stdout (and exit code). Gives up after timeout_ms.
bool run(const std::wstring& cmd, std::string& out, DWORD timeout_ms, DWORD* code = nullptr,
         const std::atomic<bool>* cancel = nullptr)
{
    // Cache cancellation must also end yt-dlp's children before handing off to streaming.
    struct Job {
        HANDLE h = nullptr;
        ~Job() { if (h) CloseHandle(h); }
    } job;
    if (cancel) {
        job.h = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
        li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job.h || !SetInformationJobObject(job.h, JobObjectExtendedLimitInformation, &li, sizeof li))
            return false;
        if (*cancel) return false;
    }
    HANDLE proc, rd;
    out.clear();
    // A failed spawn never resumes a process. start_hidden() confirms any created
    // suspended process is gone before returning, so there is no job tree to retire.
    if (!spawn(cmd, proc, rd, job.h)) return false;
    const ULONGLONG t0 = GetTickCount64();
    char buf[65536];
    for (;;) {
        if (GetTickCount64() - t0 > timeout_ms || g_quit || (cancel && *cancel)) {
            // finish_cache_job owns cache-job termination and waits for zero job
            // accounting and parent exit before the worker releases the ID reservation.
            if (!job.h) TerminateProcess(proc, 1);
            break;
        }
        DWORD avail = 0;
        if (!PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr)) break;   // writer closed
        if (avail) {
            DWORD n = 0;
            if (!ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) || !n) break;
            out.append(buf, n);
            continue;
        }
        if (WaitForSingleObject(proc, 20) == WAIT_OBJECT_0) {
            // Drain what is left.
            DWORD n = 0;
            while (PeekNamedPipe(rd, nullptr, 0, nullptr, &avail, nullptr) && avail &&
                   ReadFile(rd, buf, std::min<DWORD>(avail, sizeof buf), &n, nullptr) && n)
                out.append(buf, n);
            break;
        }
    }
    DWORD c = 1;
    if (job.h) {
        const auto deadline = GetTickCount64() + 2000;
        while (!g_quit && !*cancel && GetTickCount64() < deadline &&
               WaitForSingleObject(proc, 10) == WAIT_TIMEOUT) {}
    } else {
        WaitForSingleObject(proc, 2000);
    }
    GetExitCodeProcess(proc, &c);
    if (job.h) finish_cache_job(job.h, proc);
    if (code) *code = c;
    CloseHandle(rd);
    CloseHandle(proc);
    return true;
}

// YouTube's titles in the language of Windows: without it YouTube answers in English and shows a translated
// title where the uploader gave one, so German videos came with English titles (issue #81).
std::wstring youtube_lang_arg()
{
    static const std::wstring arg = [] {
        wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
        if (!LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), name, LOCALE_NAME_MAX_LENGTH, 0))
            return std::wstring();
        std::wstring tag = name;   // "de-DE", "zh-TW", ...
        std::wstring lang = tag.substr(0, tag.find(L'-'));
        if (lang == L"zh") lang = (tag == L"zh-TW" || tag == L"zh-HK" || tag == L"zh-MO") ? L"zh-Hant" : L"zh-Hans";
        if (lang.empty() || lang == L"en" || lang.size() > 8 ||
            lang.find_first_not_of(L"abcdefghijklmnopqrstuvwxyzHantHans-") != std::wstring::npos)
            return std::wstring();   // English is YouTube's default anyway
        return L" --extractor-args " + q(L"youtube:lang=" + lang);
    }();
    return arg;
}

std::wstring ytdlp_cmd(const std::wstring& args)
{
    return q(g_tools + L"\\yt-dlp.exe") + L" --no-config --no-warnings --js-runtimes " +
           q(L"deno:" + g_tools + L"\\deno.exe") + L" --ffmpeg-location " + q(g_tools) + youtube_lang_arg() + L" " + args;
}

// ---- downloads ------------------------------------------------------------------------------
bool download(const std::wstring& url, const std::wstring& file)
{
    URL_COMPONENTS uc{sizeof uc};
    wchar_t host[256], path[4096];
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 4096;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    HINTERNET ses = WinHttpOpen(L"GTA6CustomRadio/1.2", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (!ses) ses = WinHttpOpen(L"GTA6CustomRadio/1.2", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!ses) return false;
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, nullptr, nullptr, nullptr,
                                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0) : nullptr;
    bool ok = false;
    if (req && WinHttpSendRequest(req, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
        DWORD status = 0, sz = sizeof status;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
        if (status == 200) {
            const std::wstring tmp = file + L".download";
            if (FILE* f = _wfopen(tmp.c_str(), L"wb")) {
                std::vector<char> buf(1 << 16);
                unsigned long long total = 0, next_log = 20ull << 20;
                ok = true;
                for (;;) {
                    DWORD got = 0;
                    if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) { ok = false; break; }
                    if (!got) break;
                    fwrite(buf.data(), 1, got, f);
                    total += got;
                    if (total >= next_log) { L("youtube: ... %llu MB", total >> 20); next_log += 20ull << 20; }
                    if (g_quit) { ok = false; break; }
                }
                fclose(f);
                if (ok) ok = MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
                if (!ok) DeleteFileW(tmp.c_str());
            }
        } else {
            L("youtube: download failed (HTTP %lu)", status);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

bool find_file(const std::wstring& dir, const std::wstring& name, std::wstring& found, int depth = 0)
{
    if (depth > 4) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    do {
        const std::wstring n = fd.cFileName;
        if (n == L"." || n == L"..") continue;
        const std::wstring full = dir + L"\\" + n;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ok = find_file(full, name, found, depth + 1);
        else if (_wcsicmp(n.c_str(), name.c_str()) == 0) { found = full; ok = true; }
    } while (!ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

void remove_tree(const std::wstring& dir)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..") continue;
            const std::wstring full = dir + L"\\" + n;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(full);
            else DeleteFileW(full.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir.c_str());
}

// Downloads a zip and takes one exe out of it (Windows' own tar.exe unpacks zips).
bool fetch_from_zip(const std::wstring& url, const std::wstring& exe, const char* what)
{
    const std::wstring zip = g_tools + L"\\" + exe + L".zip";
    const std::wstring tmp = g_tools + L"\\unpack-" + exe;
    L("youtube: downloading %s ...", what);
    if (!download(url, zip)) { L("youtube: could not download %s", what); return false; }
    remove_tree(tmp);
    CreateDirectoryW(tmp.c_str(), nullptr);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::string out;
    DWORD code = 1;
    run(q(std::wstring(sys) + L"\\tar.exe") + L" -xf " + q(zip) + L" -C " + q(tmp), out, 600000, &code);
    std::wstring found;
    bool ok = find_file(tmp, exe, found) &&
              MoveFileExW(found.c_str(), (g_tools + L"\\" + exe).c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED);
    remove_tree(tmp);
    DeleteFileW(zip.c_str());
    L(ok ? "youtube: %s ready" : "youtube: could not unpack %s", what);
    return ok;
}

bool ensure_tools()
{
    CreateDirectoryW(g_tools.c_str(), nullptr);
    const bool had_ytdlp = exists(g_tools + L"\\yt-dlp.exe");
    bool ok = true;
    if (!had_ytdlp || !exists(g_tools + L"\\deno.exe") || !exists(g_tools + L"\\ffmpeg.exe")) {
        if (!g_cfg.auto_download) {
            L("youtube: yt-dlp.exe, deno.exe and ffmpeg.exe are needed in %s (auto download is off)",
              narrow(g_tools).c_str());
            return false;
        }
        L("youtube: first use: downloading the tools YouTube needs (about 150 MB, once)");
    }
    if (!had_ytdlp) {
        L("youtube: downloading yt-dlp ...");
        ok &= download(L"https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe", g_tools + L"\\yt-dlp.exe");
        L(ok ? "youtube: yt-dlp ready" : "youtube: could not download yt-dlp");
    }
    if (ok && !exists(g_tools + L"\\deno.exe"))
        ok &= fetch_from_zip(L"https://github.com/denoland/deno/releases/latest/download/deno-x86_64-pc-windows-msvc.zip",
                             L"deno.exe", "deno");
    if (ok && !exists(g_tools + L"\\ffmpeg.exe"))
        ok &= fetch_from_zip(L"https://github.com/yt-dlp/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip",
                             L"ffmpeg.exe", "ffmpeg");
    if (ok && had_ytdlp && g_cfg.auto_update) {
        std::string out;
        run(q(g_tools + L"\\yt-dlp.exe") + L" -U", out, 120000);
        if (out.find("Updated yt-dlp") != std::string::npos) L("youtube: yt-dlp updated");
    }
    return ok;
}

bool all_digits(const std::string& s) { return !s.empty() && s.find_first_not_of("0123456789") == std::string::npos; }

// A SoundCloud entry: its "sc-" id (from its id, or the number in an api.soundcloud.com/tracks/ link);
// empty when it isn't one, or has no track number.
bool soundcloud_entry(const Json& j)
{
    const std::string key = j.s("ie_key").empty() ? j.s("extractor_key") : j.s("ie_key");
    return key.rfind("Soundcloud", 0) == 0 || j.s("url").find("soundcloud.com") != std::string::npos ||
           j.s("webpage_url").find("soundcloud.com") != std::string::npos;
}
std::string soundcloud_id(const Json& j)
{
    std::string n = j.s("id");
    if (!all_digits(n)) {
        const std::string u = j.s("url");
        const size_t at = u.find("/tracks/");
        n = at == std::string::npos ? std::string() : u.substr(at + 8, u.find_first_not_of("0123456789", at + 8) - (at + 8));
    }
    return all_digits(n) ? "sc-" + n : std::string();
}

YtTrack track_from(const Json& j)
{
    YtTrack t;
    t.id = soundcloud_entry(j) ? soundcloud_id(j) : j.s("id");
    t.title = j.s("title");
    t.duration = j.n("duration");
    if (!std::isfinite(t.duration) || t.duration < 0) t.duration = 0;
    std::string a = j.s("artist");
    if (a.empty()) a = j.s("channel");
    if (a.empty()) a = j.s("uploader");
    const std::string topic = " - Topic";
    if (a.size() > topic.size() && a.compare(a.size() - topic.size(), topic.size(), topic) == 0) a.resize(a.size() - topic.size());
    t.artist = a;
    // "Artist - Title" in the title of a normal upload: split it when the channel isn't the artist.
    const size_t sep = t.title.find(" - ");
    if (sep != std::string::npos && j.s("artist").empty() && j.s("channel").find(" - Topic") == std::string::npos) {
        t.artist = t.title.substr(0, sep);
        t.title = t.title.substr(sep + 3);
    }
    for (auto* s : {&t.title, &t.artist})
        for (auto& c : *s)
            if (c == '~') c = '-';
    return t;
}

bool valid_video_id(const std::string& id)
{
    return id.size() == 11 &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos;
}

bool valid_track_title(const std::string& title)
{
    const auto first = title.find_first_not_of(" \t\r\n\v\f");
    if (first == std::string::npos) return false;
    const auto last = title.find_last_not_of(" \t\r\n\v\f");
    const auto trimmed = title.substr(first, last - first + 1);
    return trimmed != "[Deleted video]" && trimmed != "[Private video]" &&
           trimmed != "[Unavailable video]";
}

bool valid_remote_id(const std::string& id) { return valid_video_id(id) || (soundcloud_track(id) && id.size() <= 24); }

std::vector<YtTrack> list(const std::string& url, std::string* name = nullptr, bool full = false)
{
    std::vector<YtTrack> out;
    std::string json;
    DWORD code = 1;
    // full: every song's own page too (slow). A SoundCloud set lists only track numbers without it.
    run(ytdlp_cmd((full ? L"-i -J " : L"--flat-playlist -J ") + q(widen(url))), json, full ? 900000 : 180000, &code);
    Json root;
    JsonParser ps{json.data(), json.data() + json.size()};
    if (json.empty() || !ps.value(root) || root.kind != Json::Obj) return out;
    if (name) *name = root.s("title");
    bool untitled = false;
    auto add = [&](const Json& e) {
        if (e.kind != Json::Obj) return;
        YtTrack t = track_from(e);
        if (!valid_remote_id(t.id)) return;
        if (soundcloud_track(t.id)) {
            untitled = untitled || t.title.empty();
            if (t.title.empty() || valid_track_title(t.title)) out.push_back(std::move(t));
        } else if (valid_video_id(t.id) && valid_track_title(e.s("title")) && valid_track_title(t.title)) {
            out.push_back(std::move(t));
        }
    };
    if (const Json* entries = root.get("entries"); entries && entries->kind == Json::Arr) {
        for (const Json& e : entries->arr) {
            add(e);
        }
    } else {
        add(root);
    }
    if (untitled && !full && !g_quit) {
        L("youtube: SoundCloud only gave track numbers for %s; reading each song's name (takes a while for a big set)",
          url.c_str());
        std::string full_name;
        auto named = list(url, &full_name, true);
        if (!named.empty()) {
            if (name && !full_name.empty()) *name = full_name;
            return named;
        }
    }
    return out;
}

// ---- disk cache -----------------------------------------------------------------------------
// Lookup and pruning must agree on what constitutes a completed YouTube audio file.
std::string cache_file_id(const WIN32_FIND_DATAW& fd)
{
    if (fd.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) return {};
    const auto n = narrow(fd.cFileName);
    const auto dot = n.find('.');
    if (dot == std::string::npos || !valid_remote_id(n.substr(0, dot))) return {};
    auto ext = n.substr(dot + 1);
    for (char& c : ext) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    if (ext != "webm" && ext != "m4a" && ext != "mp4" && ext != "opus" &&
        ext != "ogg" && ext != "mp3" && ext != "aac") return {};
    return n.substr(0, dot);
}

// g_mu held. First ID in a priority request comes first; existing active/reserved work
// is never duplicated. Background requests do not displace foreground lookahead.
void enqueue_cache(const std::vector<std::string>& ids, bool priority)
{
    if (!g_ready || !g_cache_mb || g_quit) return;
    std::string first_priority;
    if (priority) {
        for (const auto& id : ids) {
            if (!valid_remote_id(id) || id == g_playback) continue;
            if (id == g_downloading) { first_priority = id; break; }
            std::wstring cached;
            if (!yt_cached(id, cached)) { first_priority = id; break; }
        }
    }
    auto add = [&](const std::string& id) {
        if (!valid_remote_id(id) || id == g_downloading || id == g_playback) return;
        std::wstring cached;
        if (yt_cached(id, cached)) {
            g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
            return;
        }
        auto it = std::find(g_queue.begin(), g_queue.end(), id);
        if (priority) {
            if (it != g_queue.end()) g_queue.erase(it);
            g_queue.push_front(id);
            if (g_queue.size() > 4) g_queue.pop_back();
        } else if (it == g_queue.end() && g_queue.size() < 4) {
            g_queue.push_back(id);
        }
    };
    if (priority) {
        // Normalize nearest-first before reversing. Duplicates or an oversized
        // request must not displace a nearer candidate or the reserved song.
        std::vector<std::string> ordered;
        const bool reserved_queued = !g_playback.empty() &&
            std::find(g_queue.begin(), g_queue.end(), g_playback) != g_queue.end();
        const size_t limit = reserved_queued ? 3 : 4;
        for (const auto& id : ids) {
            if (!valid_remote_id(id) || id == g_playback || id == g_downloading) continue;
            std::wstring cached;
            if (yt_cached(id, cached)) {
                g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
                continue;
            }
            if (std::find(ordered.begin(), ordered.end(), id) == ordered.end())
                ordered.push_back(id);
            if (ordered.size() == limit) break;
        }
        if (reserved_queued)
            g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), g_playback), g_queue.end());
        for (auto it = ordered.rbegin(); it != ordered.rend(); ++it) add(*it);
        if (reserved_queued) {
            g_queue.push_front(g_playback);
            if (g_queue.size() > 4) g_queue.pop_back();
        }
    }
    else for (const auto& id : ids) add(id);
    // Let foreground lookahead preempt an older background download. Preserve the
    // current song's own cache transfer and an already-running download of the target.
    if (!first_priority.empty() && !g_downloading.empty() &&
        g_downloading != g_playback && g_downloading != first_priority)
        g_cancel_download = true;
    g_cv.notify_one();
}

void prune_cache()
{
    struct F { std::wstring path; std::string id; unsigned long long size; FILETIME used; };
    std::vector<F> files;
    unsigned long long total = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_cache + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        // Delete only completed YouTube audio, never partial downloads or unrelated user files.
        const auto id = cache_file_id(fd);
        if (id.empty()) continue;
        const unsigned long long sz = (unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow;
        files.push_back({g_cache + L"\\" + fd.cFileName, id, sz, fd.ftLastWriteTime});
        total += sz;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(files.begin(), files.end(), [](const F& a, const F& b) { return CompareFileTime(&a.used, &b.used) < 0; });
    for (const F& f : files) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_quit || !g_cache_mb || total <= ((unsigned long long)g_cache_mb << 20)) break;
        if (g_pinned.count(f.id)) { g_deferred_prune=true; continue; }
        if (DeleteFileW(f.path.c_str())) total -= f.size;
    }
}

unsigned long long file_size(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    return (unsigned long long)a.nFileSizeHigh << 32 | a.nFileSizeLow;
}

// Marks a saved song as just used, so trimming the cache removes other songs first.
void touch(const std::wstring& path)
{
    HANDLE h = CreateFileW(path.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    SetFileTime(h, nullptr, nullptr, &now);
    CloseHandle(h);
}

// The most the preload may hold: its own target, and never more than 95% of the cache, so the
// songs it saves aren't trimmed away again. Called with g_mu held.
unsigned long long preload_limit()
{
    unsigned long long limit = ((unsigned long long)g_cache_mb << 20) / 20 * 19;
    if (g_pre.mode == 2) limit = std::min(limit, (unsigned long long)std::max(0, g_pre.mb) << 20);
    return limit;
}

bool preload_pending() // with g_mu held
{
    return g_pre.mode && !g_pre.done && g_cache_mb && g_ready && g_pre.pos < g_pre.ids.size();
}

void finish_preload(const char* why) // with g_mu held
{
    if (g_pre.done) return;
    g_pre.done = true;
    L("youtube: preload of %s finished (%s): %d song(s) ready, %.0f MiB; back to the usual few songs ahead",
      g_pre.source.c_str(), why, g_pre.count, g_pre.bytes / 1048576.0);
}

// The next preload song to download; empty when the preload is finished or another job wins.
// Counts the songs already saved on the way.
std::string next_preload()
{
    for (;;) {
        std::string id;
        unsigned gen;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_quit || !g_queue.empty() || g_prune || !preload_pending()) return {};
            id = g_pre.ids[g_pre.pos];
            gen = g_pre.gen;
        }
        std::wstring have;
        bool skip = !valid_remote_id(id) || server_songs(id);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            skip = skip || g_pre.failed.count(id);
        }
        const bool cached = !skip && yt_cached(id, have);
        if (cached) touch(have);
        const unsigned long long size = cached ? file_size(have) : 0;
        std::lock_guard<std::mutex> lk(g_mu);
        if (gen != g_pre.gen) continue;   // restarted meanwhile: look again
        if (g_quit || !g_queue.empty() || g_prune) return {};
        if (!cached && (id == g_playback || retiring_stream_active(id))) skip = true;
        if (!skip && !cached) {
            // Would the next song push the preload over its limit? Stop before it, unless
            // nothing is ready yet.
            if (g_pre.count && g_pre.bytes + (g_pre.bytes / g_pre.count) > preload_limit()) {
                finish_preload("size limit reached");
                return {};
            }
            g_downloading = id;
            g_cancel_download = false;
            return id;
        }
        ++g_pre.pos;
        if (cached) { ++g_pre.count; g_pre.bytes += size; }
        if (g_pre.mode == 1 && g_pre.count >= g_pre.songs) finish_preload("song count reached");
        else if (g_pre.bytes >= preload_limit()) finish_preload("size limit reached");
        else if (g_pre.pos >= g_pre.ids.size()) finish_preload("no more songs in the source");
    }
}

void cacher()
{
    for (;;) {
        std::string id;
        bool preload = false;
        {
            std::unique_lock<std::mutex> lk(g_mu);
            g_cv.wait(lk, [] { return g_quit || g_prune || !g_queue.empty() || preload_pending(); });
            if (g_quit) return;
            if (g_prune) {
                g_prune=false; g_deferred_prune=false;
                lk.unlock(); prune_cache(); continue;
            }
            if (!g_queue.empty()) {   // the songs about to play come first
                id = g_queue.front();
                g_queue.pop_front();
                g_downloading = id;
                g_cancel_download = false;
                if (g_playback == id) g_playback_active_since = GetTickCount64();
            }
        }
        if (id.empty()) {
            id = next_preload();
            if (id.empty()) continue;
            preload = true;
        }
        std::wstring have;
        const bool already_cached = yt_cached(id, have);
        bool old_stream = false;
        if (!already_cached) {
            // Normally this completes immediately. A pathological old stream must
            // not block other prefetches or permit another downloader of this ID.
            const auto deadline = GetTickCount64() + kYtHandoffGraceMs;
            do {
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    old_stream = retiring_stream_active(id);
                }
                if (!old_stream || g_quit || g_cancel_download || GetTickCount64() >= deadline) break;
                Sleep(10);
            } while (true);
        }
        DWORD code = 1;
        const auto t0 = GetTickCount64();
        if (!already_cached && !old_stream && !g_quit && !g_cancel_download) {
            std::string out;
            run(ytdlp_cmd(L"-f bestaudio/best --no-playlist --no-mtime -o " + q(g_cache + L"\\" + widen(id) + L".%(ext)s") + L" " +
                          q(widen(yt_page_url(id)))),
                out, 600000, &code, &g_cancel_download);
        }
        {
            std::lock_guard<std::mutex> lk(g_mu);
            const bool interrupted = g_cancel_download || g_quit || old_stream;
            if (preload && !interrupted && !yt_cached(id, have)) {
                g_pre.failed.insert(id);
                if (g_pre.pos < g_pre.ids.size() && g_pre.ids[g_pre.pos] == id) ++g_pre.pos;
                if (!g_pre.done && g_pre.pos >= g_pre.ids.size()) finish_preload("no more songs in the source");
            }
            g_downloading.clear();
            g_cancel_download = false;
            if (g_playback == id) g_playback_active_since = 0;
        }
        if (!already_cached && yt_cached(id, have)) {
            L("youtube: saved %s%s in %.1f s (%.1f MiB)", id.c_str(), preload ? " (preload)" : "", (GetTickCount64()-t0)/1000.0, file_size(have)/1048576.0);
            prune_cache();
        } else if (!already_cached && !old_stream && code != 0) {
            L("youtube: cache transfer %s ended (exit %lu after %.1f s)",id.c_str(),(unsigned long)code,(GetTickCount64()-t0)/1000.0);
        }
    }
}

// The video id of a link to one video (watch?v=..., youtu.be/..., /shorts/...); empty for a playlist.
std::string single_video_id(const std::string& url)
{
    constexpr const char* sc = "https://api.soundcloud.com/tracks/";
    if (url.rfind(sc, 0) == 0) {
        const std::string id = "sc-" + url.substr(strlen(sc));
        return soundcloud_track(id) && valid_remote_id(id) ? id : std::string();
    }
    if (url.find("list=") != std::string::npos) return {};
    size_t at = std::string::npos;
    for (const char* k : {"?v=", "&v=", "youtu.be/", "/shorts/"})
        if (const size_t p = url.find(k); p != std::string::npos) { at = p + strlen(k); break; }
    if (at == std::string::npos || at + 11 > url.size()) return {};
    const std::string id = url.substr(at, 11);
    if (at + 11 < url.size() && std::string("&?#/").find(url[at + 11]) == std::string::npos) return {};
    return valid_video_id(id) ? id : std::string();
}

void setup(std::vector<std::string> urls, std::function<void(int, std::vector<YtTrack>)> on_list)
{
    auto activate_tools=[] {
        if (!ensure_tools()) return false;
        g_ready=true;
        return true;
    };
    bool tools=activate_tools();
    if (!tools) {
        L("youtube: the tools aren't available, so the YouTube playlists can't play (see the lines above)");
        for (size_t i = 0; i < urls.size(); ++i) on_list((int)i, {});
    } else {
        for (size_t i = 0; i < urls.size() && !g_quit; ++i) {
            L("youtube: reading %s", urls[i].c_str());
            auto tracks = list(urls[i]);
            L("youtube: %zu song(s) in %s", tracks.size(), urls[i].c_str());
            on_list((int)i, std::move(tracks));
        }
    }
    // Then the links added while the game runs.
    for (;;) {
        AddJob job;
        {
            std::unique_lock<std::mutex> lk(g_add_mu);
            g_add_cv.wait(lk, [] { return g_quit || !g_add.empty(); });
            if (g_quit) return;
            job = std::move(g_add.front());
            g_add.pop_front();
        }
        std::string name;
        std::vector<YtTrack> tracks;
        if (!tools && job.retry_tools) tools=activate_tools(); // only on an explicit retry
        if (tools) {
            // A link to one video: start downloading it now, while the link is read (YouTube makes every
            // download wait a few seconds first), so it's ready sooner when you switch to it.
            if (const std::string id = single_video_id(job.url); !id.empty()) yt_prefetch({id});
            L("youtube: reading added link %s", job.url.c_str());
            tracks = list(job.url, &name);
            L("youtube: %zu song(s) in %s", tracks.size(), job.url.c_str());
        }
        job.done(std::move(tracks), std::move(name));
    }
}

} // namespace

void yt_cache_init(const std::wstring& dir,int mb)
{
    if (g_cacher.joinable()) return; // called on the game thread
    g_cache=dir+L"\\cache";
    g_cache_mb=std::max(0,mb);
    g_quit=false;
    g_cacher=std::thread(cacher);
}

void yt_set_cache_limit(int mb)
{
    std::lock_guard<std::mutex> lk(g_mu);
    mb=std::max(0,mb);
    if (mb==g_cache_mb) return;
    g_cache_mb=mb;
    g_prune=mb>0; // Off stops new caching; keep finished files and let the current transfer finish.
    if (!mb) g_queue.clear();
    ++g_pre.gen; g_pre.pos=0; g_pre.count=0; g_pre.bytes=0;   // recount against the new limit
    g_cv.notify_all();
}

void yt_set_preload(int mode,int songs,int mb)
{
    std::lock_guard<std::mutex> lk(g_mu);
    mode=std::clamp(mode,0,2);
    if (mode==g_pre.mode && songs==g_pre.songs && mb==g_pre.mb) return;
    g_pre.mode=mode; g_pre.songs=std::max(1,songs); g_pre.mb=std::max(0,mb);
    // New settings: run again for the source playing now.
    g_pre.pos=0; g_pre.count=0; g_pre.bytes=0; ++g_pre.gen;
    g_pre.done=!mode || g_pre.ids.empty();
    if (!g_pre.done)
        L("youtube: preloading %s (%s)", g_pre.source.c_str(),
          mode==1 ? (std::to_string(g_pre.songs)+" songs").c_str() : (std::to_string(g_pre.mb)+" MiB").c_str());
    g_cv.notify_all();
}

void yt_preload(const std::string& source,const std::vector<std::string>& all)
{
    std::vector<std::string> upcoming;   // YouTube songs only: a music server (Plex, Subsonic) keeps its own cache
    upcoming.reserve(all.size());
    for (const auto& id : all)
        if (!id.empty() && !server_songs(id)) upcoming.push_back(id);
    std::lock_guard<std::mutex> lk(g_mu);
    if (source==g_pre.source) {
        if (g_pre.done) return;           // finished for this source: the usual few songs ahead
        g_pre.ids=upcoming;               // follow the play order; recount from the song playing now
        g_pre.pos=0; g_pre.count=0; g_pre.bytes=0; ++g_pre.gen;
        g_cv.notify_all();
        return;
    }
    g_pre.source=source;
    g_pre.ids=upcoming;
    g_pre.pos=0; g_pre.count=0; g_pre.bytes=0; ++g_pre.gen;
    g_pre.done=!g_pre.mode || !g_cache_mb || upcoming.empty();
    if (!g_pre.done)
        L("youtube: preloading %s (%s)", source.c_str(),
          g_pre.mode==1 ? (std::to_string(g_pre.songs)+" songs").c_str() : (std::to_string(g_pre.mb)+" MiB").c_str());
    g_cv.notify_all();
}

void yt_pin_cache(const std::string& id,bool pin)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (pin) ++g_pinned[id];
    else if (auto it=g_pinned.find(id);it!=g_pinned.end() && --it->second==0) {
        g_pinned.erase(it);
        if (g_deferred_prune && g_cache_mb) { g_prune=true; g_cv.notify_one(); }
    }
}

void yt_start(LogFn log, const YtConfig& cfg, std::vector<std::string> urls,
              std::function<void(int, std::vector<YtTrack>)> on_list)
{
    g_log = log;
    g_cfg = cfg;
    g_tools = cfg.dir + L"\\tools";
    yt_cache_init(cfg.dir,cfg.cache_mb);
    CreateDirectoryW(g_cache.c_str(), nullptr);
    g_quit = false;
    g_started = true;
    g_setup = std::thread(setup, std::move(urls), std::move(on_list));
}

bool yt_started() { return g_started; }

std::string yt_page_url(const std::string& id)
{
    if (soundcloud_track(id)) return "https://api.soundcloud.com/tracks/" + id.substr(3);
    return "https://www.youtube.com/watch?v=" + id;
}

void yt_add(const std::string& url, std::function<void(std::vector<YtTrack>, std::string)> done, bool retry_tools)
{
    {
        std::lock_guard<std::mutex> lk(g_add_mu);
        g_add.push_back({url,std::move(done),retry_tools});
    }
    g_add_cv.notify_all();
}

void yt_begin_stop()
{
    { std::lock_guard<std::mutex> lk(g_mu); g_quit=true; }
    g_cv.notify_all();
    {
        std::lock_guard<std::mutex> lk(g_add_mu);   // wake the setup thread waiting for added links
    }
    g_add_cv.notify_all();
}

void yt_stop()
{
    yt_begin_stop();
    if (g_setup.joinable()) g_setup.join();
    if (g_cacher.joinable()) g_cacher.join();
    g_ready=false;
    g_started=false;
    std::lock_guard<std::mutex> lk(g_mu);
    g_queue.clear(); g_playback.clear(); g_playback_active_since=0;
    g_downloading.clear(); g_cancel_download=false;
    for (const auto& entry : g_retiring_streams) CloseHandle(entry.second);
    g_retiring_streams.clear();
    g_prune=g_deferred_prune=false;
    g_pre.source.clear(); g_pre.ids.clear(); g_pre.done=true; ++g_pre.gen;
}

bool yt_tools_ready() { return g_ready; }

bool yt_cached(const std::string& id, std::wstring& path)
{
    if (SongCache* songs = server_songs(id)) return songs->cached(id, path);
    if (!valid_remote_id(id) || g_cache.empty()) return false;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((g_cache + L"\\" + widen(id) + L".*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = false;
    do {
        if (cache_file_id(fd) != id) continue; // YouTube IDs are case-sensitive even on NTFS
        if (fd.nFileSizeLow == 0 && fd.nFileSizeHigh == 0) continue;
        path = g_cache + L"\\" + fd.cFileName;
        ok = true;
    } while (!ok && FindNextFileW(h, &fd));
    FindClose(h);
    return ok;
}

bool yt_downloading(const std::string& id)
{
    if (SongCache* songs = server_songs(id)) return songs->downloading(id);
    if (!valid_remote_id(id) || !g_ready) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    return g_downloading == id || std::find(g_queue.begin(), g_queue.end(), id) != g_queue.end();
}

void yt_prefetch(const std::vector<std::string>& ids, bool priority)
{
    // A music server's songs (Plex, Subsonic) go to that server's cache; the rest are YouTube's.
    std::vector<std::pair<SongCache*, std::vector<std::string>>> servers;
    std::vector<std::string> youtube;
    for (const auto& id : ids) {
        SongCache* songs = server_songs(id);
        if (!songs) { youtube.push_back(id); continue; }
        auto it = std::find_if(servers.begin(), servers.end(), [&](const auto& s) { return s.first == songs; });
        if (it == servers.end()) it = servers.insert(servers.end(), {songs, {}});
        it->second.push_back(id);
    }
    for (const auto& [songs, list] : servers) songs->prefetch(list);
    std::lock_guard<std::mutex> lk(g_mu);
    enqueue_cache(youtube, priority);
}

bool yt_claim_playback(const std::string& id)
{
    if (!valid_remote_id(id)) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_quit) return false;
    g_playback = id;
    if (g_downloading == id) {
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
        g_playback_active_since = GetTickCount64();
        L("youtube: playback path: waiting for active cache prefetch");
        return true;
    }
    auto queued = std::find(g_queue.begin(), g_queue.end(), id);
    if (retiring_stream_active(id)) {
        if (queued != g_queue.end()) {
            g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
            g_queue.push_front(id);
            if (!g_downloading.empty()) g_cancel_download = true;
            g_cv.notify_one();
            L("youtube: playback path: queued cache promoted behind retiring stream");
        } else {
            L("youtube: playback path: waiting for previous stream exit");
        }
        g_playback_active_since = 0;
        return true;
    }
    std::wstring cached;
    if (yt_cached(id, cached)) {
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
        g_playback_active_since = 0;
        L("youtube: playback path: cache hit");
        return false;
    }
    queued = std::find(g_queue.begin(), g_queue.end(), id);
    if (queued != g_queue.end()) {
        // Promote the existing request instead of dropping it and starting a second
        // yt-dlp stream. The cache worker finishes its current process tree first.
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
        g_queue.push_front(id);
        g_playback_active_since = 0;
        if (!g_downloading.empty()) g_cancel_download = true;
        g_cv.notify_one();
        L("youtube: playback path: queued cache promoted to front");
        return true;
    }
    g_playback_active_since = 0;
    L("youtube: playback path: direct stream");
    return false;
}

bool yt_cache_active(const std::string& id, bool cancel)
{
    if (!valid_remote_id(id)) return false;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_downloading != id) return false;
    if (cancel && g_playback == id) g_cancel_download = true;
    return true;
}

void yt_release_playback(const std::string& id, bool cache_after)
{
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_playback != id) return;
    g_playback.clear();
    g_playback_active_since = 0;
    if (cache_after) enqueue_cache({id}, false);
}

YtHandoff yt_playback_handoff(const std::string& id, unsigned long long elapsed_ms,
                              const std::function<bool()>& cancelled, std::wstring& path)
{
    if (cancelled && cancelled()) return YtHandoff::cancelled;
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_quit || g_playback != id || (cancelled && cancelled())) return YtHandoff::cancelled;
    const bool retiring = retiring_stream_active(id);
    if (g_downloading == id || retiring) {
        const auto active_ms = g_playback_active_since
            ? GetTickCount64() - g_playback_active_since : 0;
        if (g_downloading == id &&
            (active_ms >= kYtHandoffGraceMs || elapsed_ms >= kYtHandoffDeadlineMs))
            g_cancel_download = true;
        // The same ID is still owned by a process tree; fail closed at the deadline.
        return elapsed_ms >= kYtHandoffDeadlineMs ? YtHandoff::failed : YtHandoff::waiting;
    }
    if (yt_cached(id, path)) {
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
        return YtHandoff::cached;
    }
    const bool queued = std::find(g_queue.begin(), g_queue.end(), id) != g_queue.end();
    if (queued) {
        if (elapsed_ms < kYtHandoffQueueDeadlineMs) return YtHandoff::waiting;
        // Cacher cannot pop while g_mu is held. Remove the request before permitting
        // a stream, otherwise it could start a cache downloader for the same ID later.
        g_queue.erase(std::remove(g_queue.begin(), g_queue.end(), id), g_queue.end());
        // The older background process should already be retiring. If it is still
        // active, fail closed instead of starting another network downloader beside it.
        return g_downloading.empty() ? YtHandoff::stream : YtHandoff::failed;
    }
    if (cancelled && cancelled()) return YtHandoff::cancelled;
    return YtHandoff::stream;
}

bool PcmProcess::start(const std::string& input, double start_seconds, bool is_page, bool background)
{
    if (g_quit) return false;
    const auto started = GetTickCount64();
    // Keep a local decoder alive until a replacement starts. A page-to-page
    // replacement must first stop and retire the old downloader.
    const std::string page_id = is_page ? single_video_id(input) : std::string();
    if (is_page) {
        if (!valid_remote_id(page_id) || download_) return false;
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_quit || g_playback != page_id || g_downloading == page_id ||
            retiring_stream_active(page_id)) return false;
    }
    // A job ends yt-dlp, ffmpeg and anything they started together when the song stops.
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) return false;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
    li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li)) {
        CloseHandle(job);
        return false;
    }
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE out_rd = nullptr, out_wr = nullptr, in_rd = nullptr, in_wr = nullptr;
    HANDLE nul = open_nul();
    auto cleanup = [&] {
        for (HANDLE h : {out_wr, in_rd, in_wr, nul})
            if (h) CloseHandle(h);
    };
    if (!CreatePipe(&out_rd, &out_wr, &sa, 1 << 20)) { cleanup(); if (job) CloseHandle(job); return false; }
    SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0);

    std::wstring cmd = q(g_tools + L"\\ffmpeg.exe") + L" -hide_banner -loglevel error -nostdin";
    std::wstring seek;
    if (start_seconds > 0) {
        wchar_t ss[32];
        swprintf(ss, 32, L" -ss %.3f", start_seconds);
        seek = ss;
    }
    if (!is_page) cmd += seek;
    HANDLE downloader = nullptr;
    if (is_page) {
        // yt-dlp downloads the song (the way YouTube accepts) and writes it into ffmpeg.
        if (CreatePipe(&in_rd, &in_wr, &sa, 1 << 20))
            downloader = start_hidden(ytdlp_cmd(L"-q -f bestaudio/best --no-playlist -o - " + q(widen(input))),
                                      nul, in_wr, nul, job);
        if (!downloader) {
            cleanup();
            CloseHandle(out_rd);
            retire_stream_job(job, page_id);
            return false;
        }
        cmd += L" -i pipe:0" + seek; // pipe input cannot seek; decode and discard instead
    } else {
        cmd += L" -i " + q(widen(input));
    }
    cmd += L" -vn -f s16le -ac 2 -ar 48000 pipe:1";
    const HANDLE ff = start_hidden(cmd, is_page ? in_rd : nul, out_wr, nul, job,
                                   background ? IDLE_PRIORITY_CLASS :
                                   is_page ? BELOW_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
    cleanup();
    if (!ff) {
        if (is_page) retire_stream_job(job, page_id);
        else CloseHandle(job); // start_hidden confirmed any failed suspended process is gone
        if (downloader) CloseHandle(downloader);
        CloseHandle(out_rd);
        return false;
    }
    stop();
    job_ = job;
    proc_ = ff;
    download_ = downloader;
    page_id_ = page_id;
    pipe_ = out_rd;
    stalled_ms_ = 0;
    last_poll_ms_ = 0;
    poll_clock_valid_ = false;
    received_pcm_ = false;
    watchdog_failed_ = false;
    decoder_done_ms_ = 0;
    tail_size_ = 0;
    started_ms_ = started;
    background_ = background;
    page_input_ = is_page;
    first_pcm_logged_ = false;
    return true;
}

PcmReadResult PcmProcess::read(int16_t* out, size_t frames, const std::function<bool()>& cancelled)
{
    if (cancelled && cancelled()) return {0, PcmReadStatus::cancelled};
    if (!pipe_) return {0, PcmReadStatus::failed};
    if (watchdog_failed_) return {0, PcmReadStatus::failed};
    if (!frames) return {0, PcmReadStatus::data};
    auto* p = reinterpret_cast<unsigned char*>(out);
    const size_t want = frames * 4;
    size_t got = tail_size_;
    std::memcpy(p, tail_, got);
    const auto now_at_start = GetTickCount64();
    const auto deadline = now_at_start + 50;
    // A long gap between observations is not proof of starvation (e.g. pause).
    // Preserve the previously observed budget, rather than resetting it on resume.
    auto observe = [&] {
        const auto now = watchdog_clock_ ? watchdog_clock_() : GetTickCount64();
        if (poll_clock_valid_ && now >= last_poll_ms_ && now - last_poll_ms_ <= 1000)
            stalled_ms_ += now - last_poll_ms_;
        last_poll_ms_ = now;
        poll_clock_valid_ = true;
    };
    observe();
    auto finish = [&](PcmReadStatus status) -> PcmReadResult {
        // A pipe can split a stereo s16 frame anywhere. Carry its unfinished bytes across polls.
        tail_size_ = got % 4;
        std::memcpy(tail_, p + got - tail_size_, tail_size_);
        if (got >= 4 && !background_ && !first_pcm_logged_) {
            first_pcm_logged_ = true;
            L("youtube: %s decoder produced first PCM after %llu ms",
              page_input_ ? "stream" : "cache", GetTickCount64() - started_ms_);
        }
        if (status == PcmReadStatus::eof && tail_size_) status = PcmReadStatus::failed;
        return {got / 4, status};
    };
    while (got < want) {
        if (cancelled && cancelled()) return finish(PcmReadStatus::cancelled);
        observe();
        DWORD avail = 0;
        if (!PeekNamedPipe((HANDLE)pipe_, nullptr, 0, nullptr, &avail, nullptr)) {
            const DWORD err = GetLastError();
            if (err != ERROR_BROKEN_PIPE && err != ERROR_PIPE_NOT_CONNECTED)
                return finish(PcmReadStatus::failed);
            avail = 0;
        }
        if (avail) {
            // Only this thread reads this pipe; a read of already available bytes cannot wait for more.
            DWORD n = 0;
            if (!ReadFile((HANDLE)pipe_, p + got, (DWORD)std::min<size_t>(avail, want - got), &n, nullptr) || !n)
                return finish(PcmReadStatus::failed);
            const auto prior_frames = got / 4;
            got += n;
            if (got / 4 > prior_frames) {
                received_pcm_ = true;
                stalled_ms_ = 0;
            }
        } else {
            const DWORD wait = WaitForSingleObject((HANDLE)proc_, 0);
            if (wait == WAIT_OBJECT_0) {
                // The producer may have written its last bytes between Peek and the process exit.
                if (PeekNamedPipe((HANDLE)pipe_, nullptr, 0, nullptr, &avail, nullptr) && avail) continue;
                DWORD code = 1;
                if (!GetExitCodeProcess((HANDLE)proc_, &code) || code != 0)
                    return finish(PcmReadStatus::failed);
                if (!download_) return finish(PcmReadStatus::eof);
                const DWORD download_wait = WaitForSingleObject((HANDLE)download_, 0);
                if (download_wait == WAIT_OBJECT_0)
                    return finish(GetExitCodeProcess((HANDLE)download_, &code) && code == 0
                                  ? PcmReadStatus::eof : PcmReadStatus::failed);
                if (download_wait != WAIT_TIMEOUT) return finish(PcmReadStatus::failed);
                // ffmpeg can finish just before yt-dlp exits. Don't treat an unverified
                // downloader exit as EOF, and don't wait indefinitely for its cleanup.
                const auto now = GetTickCount64();
                if (!decoder_done_ms_) decoder_done_ms_ = now;
                if (now - decoder_done_ms_ >= 2000) return finish(PcmReadStatus::failed);
            }
            else if (wait != WAIT_TIMEOUT) return finish(PcmReadStatus::failed);
            const auto now = GetTickCount64();
            // Idle-priority loudness measurement is not audible and may be
            // starved by the game for much longer than foreground decoding.
            const unsigned long long limit = background_ ? 60000 :
                received_pcm_ ? 8000 : page_input_ ? 10000 : 4000;
            if (stalled_ms_ >= limit) {
                watchdog_failed_ = true;
                L("youtube: %s decoder %s stalled for %llu ms of polling (limit %llu ms)",
                  page_input_ ? "stream" : "cache", received_pcm_ ? "midtrack" : "startup/seek",
                  stalled_ms_, limit);
                return finish(PcmReadStatus::failed);
            }
            if (now >= deadline) return finish(PcmReadStatus::again);
            Sleep(5);
        }
        if (got < want && GetTickCount64() >= deadline) return finish(PcmReadStatus::again);
    }
    return finish(PcmReadStatus::data);
}

void PcmProcess::stop()
{
    if (proc_) {
        TerminateProcess((HANDLE)proc_, 0);
        // Give the decoder a short chance to release a pinned cache file.
        WaitForSingleObject((HANDLE)proc_, 50);
        CloseHandle((HANDLE)proc_);
        proc_ = nullptr;
    }
    if (download_) { CloseHandle((HANDLE)download_); download_ = nullptr; }
    if (job_) {
        if (!page_id_.empty()) retire_stream_job((HANDLE)job_, page_id_);
        else CloseHandle((HANDLE)job_);
        job_ = nullptr;
    }
    page_id_.clear();
    if (pipe_) { CloseHandle((HANDLE)pipe_); pipe_ = nullptr; }
    stalled_ms_ = 0;
    last_poll_ms_ = 0;
    poll_clock_valid_ = false;
    received_pcm_ = false;
    watchdog_failed_ = false;
    decoder_done_ms_ = 0;
    started_ms_ = 0;
    background_ = false;
    page_input_ = false;
    tail_size_ = 0;
}

} // namespace fm
