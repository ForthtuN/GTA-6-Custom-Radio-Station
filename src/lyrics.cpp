// lyrics.cpp  --  synced lyrics from LRCLIB (https://lrclib.net), cached under <data>\lyrics\.
// No account or key is needed: GET /api/get (exact match) with a /api/search fallback. Only synced
// (LRC) answers are used; a song without synced lyrics is remembered as such.
#include "lyrics.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>

#include "json_lite.hpp"

namespace fm {
namespace {

std::string trim(const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && (unsigned char)s[a] <= ' ') ++a;
    while (b > a && (unsigned char)s[b - 1] <= ' ') --b;
    return s.substr(a, b - a);
}

std::wstring widen_utf8(const std::string& s)
{
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string url_enc(const std::string& s)
{
    static const char* hex = "0123456789ABCDEF";
    std::string o;
    o.reserve(s.size() * 3);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            o += (char)c;
        } else {
            o += '%';
            o += hex[c >> 4];
            o += hex[c & 15];
        }
    }
    return o;
}

std::string hash_hex(const std::string& s)
{
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ull;
    }
    char b[17];
    snprintf(b, sizeof b, "%016llX", (unsigned long long)h);
    return b;
}

// [mm:ss], [mm:ss.xx], [mm:ss.xxx] or [h:mm:ss.xx]
bool parse_stamp(const std::string& tag, double& t)
{
    const std::string s = trim(tag);
    if (s.empty()) return false;
    double parts[3] = {};
    int n = 0;
    size_t pos = 0;
    while (n < 3) {
        const size_t colon = s.find(':', pos);
        const std::string piece = colon == std::string::npos ? s.substr(pos) : s.substr(pos, colon - pos);
        if (piece.empty()) return false;
        const size_t dot = piece.find('.');
        const std::string ip = dot == std::string::npos ? piece : piece.substr(0, dot);
        const std::string fp = dot == std::string::npos ? std::string() : piece.substr(dot + 1);
        if (ip.empty() || ip.find_first_not_of("0123456789") != std::string::npos) return false;
        if (!fp.empty() && fp.find_first_not_of("0123456789") != std::string::npos) return false;
        parts[n++] = atof(piece.c_str());
        if (colon == std::string::npos) break;
        pos = colon + 1;
    }
    if (n == 2) t = parts[0] * 60 + parts[1];
    else if (n == 3) t = parts[0] * 3600 + parts[1] * 60 + parts[2];
    else return false;
    return true;
}

std::string strip_enhanced(const std::string& s)
{
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '<') {
            const size_t close = s.find('>', i);
            if (close != std::string::npos) {
                double t = 0;
                if (parse_stamp(s.substr(i + 1, close - i - 1), t)) { i = close + 1; continue; }
            }
        }
        o += s[i++];
    }
    return o;
}

std::vector<LyricLine> parse_lrc(const std::string& text)
{
    std::vector<LyricLine> out;
    int offset_ms = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t nl = text.find('\n', start);
        if (nl == std::string::npos) nl = text.size();
        std::string line = text.substr(start, nl - start);
        start = nl == text.size() ? text.size() + 1 : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() >= 3 && (unsigned char)line[0] == 0xEF && (unsigned char)line[1] == 0xBB &&
            (unsigned char)line[2] == 0xBF)
            line.erase(0, 3);
        std::vector<double> times;
        size_t i = 0;
        for (;;) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
            if (i >= line.size() || line[i] != '[') break;
            const size_t close = line.find(']', i);
            if (close == std::string::npos) break;
            const std::string tag = line.substr(i + 1, close - i - 1);
            double t = 0;
            if (parse_stamp(tag, t)) {
                times.push_back(t);
            } else {
                std::string low = tag;
                for (char& c : low) c = (char)tolower((unsigned char)c);
                if (low.rfind("offset:", 0) == 0) offset_ms = atoi(tag.c_str() + 7);
            }
            i = close + 1;
        }
        if (times.empty()) continue;
        const std::string txt = trim(strip_enhanced(line.substr(i)));
        const double shift = offset_ms / 1000.0;
        for (double t : times) out.push_back({t - shift, txt});
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.t < b.t; });
    return out;
}

bool http_get(const std::wstring& url, std::string& body, unsigned long& status)
{
    status = 0;
    URL_COMPONENTS uc{sizeof uc};
    wchar_t host[256] = {}, path[4096] = {}, extra[4096] = {};
    uc.lpszHostName = host; uc.dwHostNameLength = (DWORD)std::size(host);
    uc.lpszUrlPath = path; uc.dwUrlPathLength = (DWORD)std::size(path);
    uc.lpszExtraInfo = extra; uc.dwExtraInfoLength = (DWORD)std::size(extra);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return false;
    const std::wstring target = std::wstring(path) + extra;
    HINTERNET ses = WinHttpOpen(L"GTA6CustomRadio-Lyrics/1.9.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr,
                                nullptr, 0);
    if (!ses) ses = WinHttpOpen(L"GTA6CustomRadio-Lyrics/1.9.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, nullptr, nullptr, 0);
    if (!ses) return false;
    WinHttpSetTimeouts(ses, 5000, 8000, 15000, 30000);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", target.c_str(), nullptr, nullptr, nullptr,
                                             uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                        : nullptr;
    bool ok = false;
    if (req) {
        const wchar_t* hdr = L"Accept: application/json\r\n"
                             L"User-Agent: GTA6CustomRadio/1.9.1 (lyrics; https://github.com/kunaiss/GTA-6-Custom-Radio-Station)\r\n";
        if (WinHttpSendRequest(req, hdr, (DWORD)-1L, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr)) {
            DWORD sz = sizeof status;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz,
                                nullptr);
            if (status == 200) {
                std::vector<char> buf(1 << 15);
                bool good = true;
                for (;;) {
                    DWORD got = 0;
                    if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) { good = false; break; }
                    if (!got) break;
                    body.append(buf.data(), got);
                    if (body.size() > (4u << 20)) { good = false; break; }
                }
                ok = good;
            }
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return ok;
}

std::string make_key(const std::string& title, const std::string& artist, double len_s)
{
    std::string k = title;
    k += '\x1f';
    k += artist;
    k += '\x1f';
    if (len_s > 0) k += std::to_string((int)std::llround(len_s));
    return k;
}

} // namespace

void Lyrics::start(LogFn log, const std::wstring& data_dir)
{
    stop();
    log_ = log;
    dir_ = data_dir;
    quit_ = false;
    thread_ = std::thread([this] { worker(); });
}

void Lyrics::stop()
{
    if (!thread_.joinable()) return;
    {
        std::lock_guard<std::mutex> lk(mu_);
        quit_ = true;
    }
    cv_.notify_all();
    thread_.join();
    std::lock_guard<std::mutex> lk(mu_);
    quit_ = false;
    pending_ = in_flight_ = false;
    want_key_.clear();
    lines_.reset();
    lines_key_.clear();
    mem_.clear();
    retry_at_.clear();
}

bool Lyrics::fetch(const Request& r, std::string& lrc, bool& found)
{
    found = false;
    auto is_instrumental = [](const json::Json& item) {
        const json::Json* v = item.get("instrumental");
        return v && v->kind == json::Json::Bool && v->num != 0;
    };
    // 1 = found, 0 = not found (or no synced lyrics), -1 = failed (try again later)
    auto query = [&](const std::string& url, bool search) -> int {
        std::string body;
        unsigned long status = 0;
        if (!http_get(widen_utf8(url), body, status)) return -1;
        if (status == 404) return 0;
        if (status != 200) return -1;
        json::Json root;
        json::JsonParser ps{body.data(), body.data() + body.size()};
        if (!ps.value(root)) return -1;
        if (search) {
            if (root.kind != json::Json::Arr) return 0;
            const json::Json* best = nullptr;
            double best_delta = 1e9;
            for (const auto& item : root.arr) {
                const std::string sy = item.s("syncedLyrics");
                if (sy.empty() || is_instrumental(item)) continue;
                double delta = 0;
                if (r.len > 0) {
                    delta = std::fabs(item.n("duration") - r.len);
                    if (delta > 15.0) continue;
                }
                if (!best || delta < best_delta) { best = &item; best_delta = delta; }
            }
            if (!best) return 0;
            lrc = best->s("syncedLyrics");
            found = !lrc.empty();
            return found ? 1 : 0;
        }
        const std::string sy = root.s("syncedLyrics");
        if (!sy.empty()) {
            lrc = sy;
            found = true;
            return 1;
        }
        return 0;
    };

    int res = -1;
    if (!r.artist.empty()) {
        std::string url = "https://lrclib.net/api/get?artist_name=" + url_enc(r.artist) +
                          "&track_name=" + url_enc(r.title);
        if (r.len > 0) url += "&duration=" + std::to_string((int)std::llround(r.len));
        res = query(url, false);
    }
    if (res <= 0) {
        std::string url = "https://lrclib.net/api/search?";
        if (!r.artist.empty())
            url += "artist_name=" + url_enc(r.artist) + "&track_name=" + url_enc(r.title);
        else
            url += "q=" + url_enc(r.title);
        const int sres = query(url, true);
        if (sres >= 0) res = sres;
    }
    return res >= 0;
}

bool Lyrics::load(const Request& r, std::shared_ptr<const std::vector<LyricLine>>& out)
{
    if (dir_.empty()) return false;
    const std::wstring dir = dir_ + L"\\lyrics";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring file = dir + L"\\" + widen_utf8(hash_hex(r.key)) + L".lrc";
    std::string lrc;
    if (GetFileAttributesW(file.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (FILE* f = _wfopen(file.c_str(), L"rb")) {
            fseek(f, 0, SEEK_END);
            const long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < (8 << 20)) {
                lrc.resize((size_t)n);
                lrc.resize((size_t)fread(lrc.data(), 1, (size_t)n, f));
            }
            fclose(f);
        }
        out = std::make_shared<const std::vector<LyricLine>>(parse_lrc(lrc));
        return true;
    }

    bool found = false;
    if (!fetch(r, lrc, found)) {
        if (log_) log_("lyrics: request failed for %s - %s (will retry)", r.artist.c_str(), r.title.c_str());
        return false;
    }
    const auto lines = parse_lrc(found ? lrc : std::string());
    if (log_) {
        if (!found)
            log_("lyrics: no synced lyrics for %s - %s", r.artist.c_str(), r.title.c_str());
        else
            log_("lyrics: %zu line(s) for %s - %s", lines.size(), r.artist.c_str(), r.title.c_str());
    }
    const std::wstring tmp = file + L".tmp";
    if (FILE* f = _wfopen(tmp.c_str(), L"wb")) {
        if (found) fwrite(lrc.data(), 1, lrc.size(), f);
        fclose(f);
        MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
    out = std::make_shared<const std::vector<LyricLine>>(lines);
    return true;
}

void Lyrics::worker()
{
    for (;;) {
        Request r;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait(lk, [&] { return quit_ || pending_; });
            if (quit_) break;
            r = want_;
            pending_ = false;
            in_flight_ = true;
        }
        std::shared_ptr<const std::vector<LyricLine>> lines;
        bool ok = true;
        if (auto it = mem_.find(r.key); it != mem_.end()) {
            lines = it->second;
        } else {
            ok = load(r, lines);
            if (ok) {
                mem_[r.key] = lines;
                if (mem_.size() > 8) mem_.clear();
            }
        }
        {
            std::lock_guard<std::mutex> lk(mu_);
            in_flight_ = false;
            if (ok) {
                if (want_key_ == r.key) {
                    lines_ = lines;
                    lines_key_ = r.key;
                }
                retry_at_.erase(r.key);
            } else {
                retry_at_[r.key] = GetTickCount64() + 30000;
            }
        }
    }
}

std::string Lyrics::tick(const std::string& title, const std::string& artist, double len_s, double pos_s)
{
    if (title.empty()) return {};
    const std::string key = make_key(title, artist, len_s);
    const unsigned long long now = GetTickCount64();
    std::shared_ptr<const std::vector<LyricLine>> lines;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (key != want_key_) {
            want_key_ = key;
            want_ = {key, title, artist, len_s};
            lines_.reset();
            lines_key_.clear();
            pending_ = true;
            cv_.notify_one();
        } else if (lines_key_ != key && !pending_ && !in_flight_) {
            const auto it = retry_at_.find(key);
            if (it == retry_at_.end() || now >= it->second) {
                pending_ = true;
                cv_.notify_one();
            }
        }
        if (lines_key_ == key && lines_) lines = lines_;
    }
    if (!lines) return {};
    const auto& v = *lines;
    size_t lo = 0, hi = v.size();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (v[mid].t <= pos_s) lo = mid + 1;
        else hi = mid;
    }
    return lo ? v[lo - 1].text : std::string();
}

} // namespace fm
