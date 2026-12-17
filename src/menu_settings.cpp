#include "menu_settings.hpp"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
namespace fm::menu {
const std::vector<Field> &fields() {
    static const std::vector<Field> v = {
#include "menu_catalog.inc"
    };
    return v;
}
const Field *field(const std::string &k) {
    for (auto &f : fields())
        if (f.key == k)
            return &f;
    return nullptr;
}
std::string upper(std::string s) {
    for (auto &c : s)
        c = (char)toupper((unsigned char)c);
    return s;
}
static std::string lower(std::string s) {
    for (auto &c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}
static bool oneof(const std::string &s, const std::string &choices) {
    return !s.empty() && s.find('|') == s.npos && ("|" + choices + "|").find("|" + s + "|") != std::string::npos;
}
// The first spelling of a VK is the canonical capture/display token; later spellings are INI aliases.
static constexpr struct { int vk; const char *token; } named_keys[]{
    {VK_PRIOR,"PGUP"}, {VK_PRIOR,"PAGEUP"}, {VK_NEXT,"PGDN"}, {VK_NEXT,"PAGEDOWN"},
    {VK_HOME,"HOME"}, {VK_END,"END"}, {VK_PAUSE,"PAUSE"}, {VK_INSERT,"INSERT"}, {VK_DELETE,"DELETE"},
    {VK_ADD,"NUMPLUS"}, {VK_SUBTRACT,"NUMMINUS"}, {VK_OEM_4,"["}, {VK_OEM_6,"]"}, {VK_OEM_MINUS,"-"},
    {VK_OEM_PLUS,"="}, {VK_OEM_COMMA,","}, {VK_OEM_PERIOD,"."}, {VK_RETURN,"ENTER"}, {VK_TAB,"TAB"},
    {VK_ESCAPE,"ESC"}, {VK_SPACE,"SPACE"}, {VK_BACK,"BACKSPACE"}, {VK_LEFT,"LEFT"}, {VK_RIGHT,"RIGHT"},
    {VK_UP,"UP"}, {VK_DOWN,"DOWN"}, {VK_SHIFT,"SHIFT"}, {VK_CONTROL,"CTRL"}, {VK_MENU,"ALT"},
    {VK_LSHIFT,"LSHIFT"}, {VK_RSHIFT,"RSHIFT"}, {VK_LCONTROL,"LCTRL"}, {VK_RCONTROL,"RCTRL"},
    {VK_LMENU,"LALT"}, {VK_RMENU,"RALT"}, {VK_CAPITAL,"CAPSLOCK"}, {VK_NUMLOCK,"NUMLOCK"},
    {VK_SCROLL,"SCROLLLOCK"}, {VK_SNAPSHOT,"PRINTSCREEN"}
};
std::string key_name(int vk) {
    if (vk>=VK_F1 && vk<=VK_F24) return "F"+std::to_string(vk-VK_F1+1);
    if ((vk>='A' && vk<='Z') || (vk>='0' && vk<='9')) return std::string(1,(char)vk);
    for (auto k:named_keys) if (k.vk==vk) return k.token;
    return {};
}
int key_code(const std::string &s) { // uppercase INI token
    if (s.size()==1 && ((s[0]>='A' && s[0]<='Z') || (s[0]>='0' && s[0]<='9'))) return s[0];
    for (auto k:named_keys) if (s==k.token) return k.vk;
    const bool hex=s.starts_with("0X") && s.size()>=3 && s.size()<=4;
    if (!hex && (s.size()<2 || s[0]!='F' || s[1]=='0')) return 0;
    unsigned n=0;
    const auto end=s.data()+s.size();
    auto [p,err]=std::from_chars(s.data()+(hex ? 2 : 1),end,n,hex ? 16 : 10);
    if (err!=std::errc{} || p!=end || !n) return 0;
    return hex ? (int)n : n<=24 ? VK_F1+(int)n-1 : 0;
}
bool valid(const Field &f, const std::string &v) {
    if (v.size() > 1024 || std::any_of(v.begin(), v.end(), [](unsigned char c) { return c < 32 || c == 127; }) ||
        v.find(" ;") != v.npos)
        return false;
    if (f.kind == "text")
        return (f.key != "station_name" || v.find_first_not_of(" \t") != v.npos) &&
               (f.key != "custom_logo" || (v.find_first_of("\\/:") == v.npos && v != ".." && v != "."));
    if (f.kind == "bool")
        return v == "0" || v == "1";
    if (f.kind == "choice")
        return oneof(lower(v), f.choices);
    if (f.kind == "color") {
        auto h = v.substr(!v.empty() && v[0] == '#');
        return (h.size() == 6 || h.size() == 8) && h.find_first_not_of("0123456789abcdefABCDEF") == h.npos;
    }
    auto s = upper(v);
    if (f.kind == "pad") {
        if (s.empty())
            return true;
        size_t a = 0;
        do {
            auto b = s.find('+', a);
            if (!oneof(s.substr(a, b == s.npos ? b : b - a), "RB|LB|A|B|X|Y|UP|DOWN|LEFT|RIGHT|BACK|START|LS|RS|CROSS|"
                                                             "CIRCLE|SQUARE|TRIANGLE|L1|R1|CREATE|SHARE|OPTIONS|L3|R3"))
                return false;
            if (b == s.npos)
                break;
            a = b + 1;
        } while (true);
        return true;
    }
    if (f.kind == "key") return s.empty() || key_code(s)!=0;
    if (v.empty() || v.find_first_not_of(f.kind == "int" ? "-+0123456789" : "-+.0123456789") != v.npos)
        return false;
    char *end = nullptr;
    double x = strtod(v.c_str(), &end);
    return end != v.c_str() && *end == 0 && std::isfinite(x) && x >= f.low && x <= f.high;
}
struct Line {
    std::string key;
    size_t a = 0, b = 0;
};
static Line parse(const std::string &s) {
    auto a = s.rfind("\xef\xbb\xbf", 0) == 0 ? 3u : 0u;
    auto k = s.find_first_not_of(" \t", a);
    if (k == s.npos || s[k] == ';' || s[k] == '#')
        return {};
    auto eq = s.find('=', k);
    if (eq == s.npos)
        return {};
    auto end = s.find_last_not_of(" \t", eq - 1);
    if (end == s.npos || end < k)
        return {};
    size_t begin = eq + 1;
    auto comment = s.find(" ;", begin);
    auto stop = comment == s.npos ? s.size() : comment;
    while (begin < stop && (s[begin] == ' ' || s[begin] == '\t'))
        ++begin;
    while (stop > begin && (s[stop - 1] == ' ' || s[stop - 1] == '\t'))
        --stop;
    auto key = lower(s.substr(k, end - k + 1));
    // Match load_config's last-wins aliases without changing their spelling on disk.
    if (key == "key_next" || key == "key_prev" || key == "pad_next" || key == "pad_prev") key += "_source";
    else if (key == "key_skip") key = "key_next_track";
    else if (key == "pad_skip") key = "pad_next_track";
    return {std::move(key), begin, stop};
}
template <class Fn> static std::string lines(const std::string &s, Fn fn) {
    std::string o;
    size_t p = 0;
    while (p < s.size()) {
        auto n = s.find('\n', p);
        if (n == s.npos)
            n = s.size();
        size_t e = n;
        if (e > p && s[e - 1] == '\r')
            --e;
        std::string l = s.substr(p, e - p);
        size_t next = n + (n < s.size());
        if (fn(l))
            o += l + s.substr(e, next - e);
        p = next;
    }
    return o;
}
std::map<std::string, std::string> values(const std::string &s) {
    std::map<std::string, std::string> m;
    lines(s, [&](std::string &l) {
        auto t = parse(l);
        if (!t.key.empty())
            m[t.key] = l.substr(t.a, t.b - t.a);
        return false;
    });
    return m;
}
std::string edited(const std::string &s, const std::string &key, const std::string &v) {
    bool seen = false;
    auto o = lines(s, [&](std::string &l) {
        auto t = parse(l);
        if (t.key == key) {
            l.replace(t.a, t.b - t.a, v);
            seen = true;
        }
        return true;
    });
    if (!seen) {
        auto e = s.find('\n') == s.npos || s.find("\r\n") != s.npos ? "\r\n" : "\n";
        if (!o.empty() && o.back() != '\n')
            o += e;
        o += key + "=" + v + e;
    }
    return o;
}
std::string link_url(const std::string &line) {
    std::string l = line;
    if (l.rfind("\xef\xbb\xbf", 0) == 0)
        l.erase(0, 3);
    auto k = l.find_first_not_of(" \t");
    if (k == l.npos || l[k] == '#' || l[k] == ';')
        return {};
    auto h = l.find("http", k);
    if (h == l.npos)
        return {};
    auto end = l.find_first_of(" \t\r\n\"<>", h);
    auto url = l.substr(h, end - h);
    auto slash = url.find("://");
    if (slash == url.npos || !oneof(url.substr(0, slash), "https|http"))
        return {};
    auto a = slash + 3, b = url.find('/', a);
    if (b == url.npos || b + 1 == url.size() ||
        !oneof(lower(url.substr(a, b - a)),
               "youtube.com|www.youtube.com|music.youtube.com|m.youtube.com|youtu.be|www.youtu.be|"
               "soundcloud.com|www.soundcloud.com|m.soundcloud.com|on.soundcloud.com"))
        return {};
    if (url.find_first_of("\\\"'<>|") != url.npos ||
        std::any_of(url.begin(), url.end(), [](unsigned char c) { return c < 32; }))
        return {};
    return url;
}
std::string youtube_identity(const std::string &url) {
    if (url.empty() || link_url(url)!=url) return {};
    const auto start=url.find("://")+3, slash=url.find('/',start);
    const auto host=lower(url.substr(start,slash-start));
    const auto fragment=url.find('#',slash);
    const auto tail=url.substr(slash,fragment==url.npos ? url.npos : fragment-slash);
    const auto query=tail.find('?');
    const auto path=tail.substr(0,query);
    auto param=[&](const std::string &name) -> std::string {
        if (query==tail.npos) return {};
        for (auto i=query+1;i<tail.size();) {
            const auto end=tail.find('&',i);
            const auto part=tail.substr(i,end==tail.npos ? tail.npos : end-i);
            if (part.starts_with(name+"=")) return part.substr(name.size()+1);
            if (end==tail.npos) break;
            i=end+1;
        }
        return {};
    };
    auto id=[](const std::string &s){return !s.empty() && s.find_first_not_of(
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-")==s.npos;};
    // SoundCloud: an artist, track, set or likes page; the path names it (soundcloud.com/artist/sets/name).
    if (host.ends_with("soundcloud.com")) {
        auto p=lower(path);
        while (p.size()>1 && p.back()=='/') p.pop_back();
        if (p.size()<2) return {};
        return (host=="on.soundcloud.com" ? "https://on.soundcloud.com" : "https://soundcloud.com")+p;
    }
    const bool short_host=host=="youtu.be" || host=="www.youtu.be";
    const bool deep=path.starts_with("/shorts/") || path.starts_with("/embed/") || path.starts_with("/live/");
    if (!short_host && !deep && path!="/watch" && path!="/playlist") return {};
    const auto list=param("list");
    if (id(list)) return "https://www.youtube.com/playlist?list="+list;
    const auto video=short_host ? path.substr(1) : deep ? path.substr(path.find('/',1)+1) :
                     path=="/watch" ? param("v") : std::string{};
    return id(video) ? "https://youtu.be/"+video : std::string{};
}
std::string without_link(const std::string &s, const std::string &url) {
    if (url.empty()) return s;
    const auto identity=youtube_identity(url);
    auto bom = s.rfind("\xef\xbb\xbf", 0) == 0 ? 3u : 0u;
    return s.substr(0,bom)+lines(s.substr(bom),[&](std::string &line) {
        const auto saved=link_url(line.substr(0,line.find(" ;")));
        return saved!=url && (identity.empty() || saved.empty() || youtube_identity(saved)!=identity);
    });
}
bool read_file(const std::filesystem::path &p, std::string &s) {
    std::ifstream in(p, std::ios::binary);
    if (!in)
        return false;
    std::ostringstream out;
    out << in.rdbuf();
    if (in.bad())
        return false;
    s = out.str();
    return true;
}
bool replace_file(const std::filesystem::path &p, const std::string &old, const std::string &data, std::string &err) {
    if (old.find('\0') != old.npos || old.rfind("\xff\xfe", 0) == 0 || old.rfind("\xfe\xff", 0) == 0) {
        err = "Unsupported text encoding. File was not changed.";
        return false;
    }
    std::string current;
    if (!read_file(p, current) || current != old) {
        err = "File changed or is unreadable. Reopen the menu and try again.";
        return false;
    }
    auto tmp =
        p.wstring() + L".menu-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64());
    auto backup = p.wstring() + L".before-menu";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        err = "Could not create a temporary file.";
        return false;
    }
    DWORD n = 0;
    bool ok = data.size() <= MAXDWORD && WriteFile(f, data.data(), (DWORD)data.size(), &n, nullptr) &&
              n == data.size() && FlushFileBuffers(f);
    CloseHandle(f);
    if (ok)
        ok = read_file(p, current) && current == old;
    if (ok)
        ok = ReplaceFileW(p.c_str(), tmp.c_str(), backup.c_str(), 0, nullptr, nullptr) != 0;
    if (!ok) {
        DeleteFileW(tmp.c_str());
        err = "Save failed. Check file access or reopen after an external edit.";
        return false;
    }
    return true;
}
// Shuffle and Custom on/off stay yours under every preset: assign them any time. Repeat belongs to
// the preset: on the wheel (X / Square) and on the keyboard ([); the anytime controller repeat
// (pad_repeat) is only used with controls_preset=custom.
static bool kept_by_user(const std::string &key) {
    return key == "key_shuffle" || key == "pad_shuffle" || key == "key_toggle" || key == "pad_toggle";
}
const std::vector<std::string> &binding_keys() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> k;
        for (auto &f : fields())
            if ((f.kind == "key" || f.kind == "pad") && !kept_by_user(f.key))
                k.push_back(f.key);
        return k;
    }();
    return keys;
}
bool preset_binding(const std::string &key) {
    const auto &k = binding_keys();
    return std::find(k.begin(), k.end(), key) != k.end();
}
// Only the assigned actions are listed; every other binding key is unassigned in that preset.
// Controller presets are for the game's hold D-pad Left wheel: the left thumb holds LEFT, so no
// other D-pad direction is reachable, and the bumpers change stations on the open wheel. Wheel
// actions sit under the right thumb: Menu / Options and View / Create for songs (tap) and sources
// (hold), Y / B for volume, X / Square held for repeat, R3 held for play / pause. Repeat has its
// own button so it never shares R3 with play / pause. Never the D-pad, the
// bumpers, L3, or A / Cross (it turns the radio on and off on the open wheel); triggers stay the
// fixed seek controls.
// "Anytime" controller shortcuts stay unassigned: with the wheel closed they would fire while
// driving. Xbox and DualSense share one physical layout; DualSense uses PlayStation names.
const std::vector<ControlsPreset> &controls_presets() {
    static const std::vector<ControlsPreset> presets = [] {
        struct Assigned {
            const char *name;
            std::vector<std::pair<std::string, std::string>> set;
        };
        const std::vector<std::pair<std::string, std::string>> pad = {
            {"pad_wheel_next_track", "START"}, {"pad_wheel_prev_track", "BACK"}, {"pad_wheel_vol_up", "Y"},
            {"pad_wheel_vol_down", "B"}, {"pad_wheel_hold_next_source", "START"},
            {"pad_wheel_hold_prev_source", "BACK"}, {"pad_wheel_pause", "RS"}, {"pad_wheel_hold_repeat", "X"}};
        const std::vector<std::pair<std::string, std::string>> keys = {
            // Fits a 60% keyboard (no Pause, Home, End, Page or arrow keys) and stays clear of the
            // Vodka runner's keys. Songs on = / - and sources on . / , as GTA V's song and station keys.
            // Repeat on [, right of P (play / pause): a base-layer key on every 60% board.
            {"key_pause", "P"}, {"key_repeat", "["}, {"key_next_track", "="}, {"key_prev_track", "-"},
            {"key_vol_up", "0"}, {"key_vol_down", "9"}, {"key_scrub_fwd", "O"}, {"key_scrub_back", "U"},
            {"key_next_source", "."}, {"key_prev_source", ","}};
        auto both = pad;
        both.insert(both.end(), keys.begin(), keys.end());
        const Assigned assigned[] = {
            // auto: the keyboard keys and the controller wheel buttons together. The controls box
            // shows the device used last (and Xbox or PlayStation names for the controller in use).
            {"auto", both},
            {"xbox", pad},
            {"dualsense",
             {{"pad_wheel_next_track", "OPTIONS"}, {"pad_wheel_prev_track", "CREATE"}, {"pad_wheel_vol_up", "TRIANGLE"},
              {"pad_wheel_vol_down", "CIRCLE"}, {"pad_wheel_hold_next_source", "OPTIONS"},
              {"pad_wheel_hold_prev_source", "CREATE"}, {"pad_wheel_pause", "R3"},
              {"pad_wheel_hold_repeat", "SQUARE"}}},
            {"keyboard", keys},
        };
        std::vector<ControlsPreset> out;
        for (auto &a : assigned) {
            ControlsPreset p{a.name, {}};
            for (auto &key : binding_keys()) {
                std::string value;
                for (auto &kv : a.set)
                    if (kv.first == key)
                        value = kv.second;
                p.bindings.emplace_back(key, value);
            }
            out.push_back(std::move(p));
        }
        return out;
    }();
    return presets;
}
const ControlsPreset *controls_preset(const std::string &value) {
    auto v = lower(value);
    auto a = v.find_first_not_of(" \t");
    auto b = v.find_last_not_of(" \t");
    v = a == v.npos ? std::string{} : v.substr(a, b - a + 1);
    for (auto &p : controls_presets())
        if (p.name == v)
            return &p;
    return nullptr;
}
void apply_controls_preset(std::map<std::string, std::string> &values) {
    auto it = values.find("controls_preset");
    const auto *p = it == values.end() ? nullptr : controls_preset(it->second);
    if (!p)
        return;
    for (auto &kv : p->bindings)
        values[kv.first] = kv.second;
}
} // namespace fm::menu
