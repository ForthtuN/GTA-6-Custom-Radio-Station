#include "menu_native.hpp"
#include "menu_theme.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <string_view>
namespace fm::menu {
static const std::string youtube_access =
    "Videos and playlists must be public or unlisted. Private links won't play.";
static const char *groups[] = {"Playback & volume", "Music sources", "World radios", "Wheel & appearance", "Controls"};
struct Binding {
    const char *label, *key, *pad;
    Tier tier;
};
static constexpr Binding bindings[] = {
    {"Play / pause", "key_pause", "pad_pause", Tier::regular},
    {"Next track", "key_next_track", "pad_next_track", Tier::regular},
    {"Previous track", "key_prev_track", "pad_prev_track", Tier::regular},
    {"Volume up", "key_vol_up", "pad_vol_up", Tier::regular},
    {"Volume down", "key_vol_down", "pad_vol_down", Tier::regular},
    {"Next source", "key_next_source", "pad_next_source", Tier::regular},
    {"Previous source", "key_prev_source", "pad_prev_source", Tier::regular},
    {"Toggle Custom", "key_toggle", "pad_toggle", Tier::advanced},
    {"Shuffle", "key_shuffle", "pad_shuffle", Tier::advanced},
    {"Repeat song", "key_repeat", "pad_repeat", Tier::advanced},
    {"Seek forward", "key_scrub_fwd", "", Tier::advanced},
    {"Seek back", "key_scrub_back", "", Tier::advanced},
    {"Wheel volume up", "", "pad_wheel_vol_up", Tier::advanced},
    {"Wheel volume down", "", "pad_wheel_vol_down", Tier::advanced},
    {"Next source (wheel)", "", "pad_wheel_source", Tier::advanced},
    {"Next song (wheel)", "", "pad_wheel_next_track", Tier::advanced},
    {"Previous song (wheel)", "", "pad_wheel_prev_track", Tier::advanced},
};
static constexpr int playback_tab=0, sources_tab=1, advanced_tab=5;
static constexpr char advanced_title[]="Advanced settings";
static constexpr std::string_view alphabet =
    " ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.+!#{}[]:/,~|\"()";
static constexpr int clear_key = (int)alphabet.size(), backspace_key = clear_key + 1;
static std::string picker_label(int i) {
    if (i == 0) return "Space";
    if (i == clear_key) return "Clear";
    if (i == backspace_key) return "Backspace";
    return std::string(1, alphabet[i]);
}
static std::vector<std::string> split(const std::string &s) {
    std::vector<std::string> v;
    std::istringstream in(s);
    std::string t;
    while (std::getline(in, t, '|'))
        v.push_back(t);
    return v;
}
static bool numeric(const Field &f) { return f.kind == "int" || f.kind == "float"; }
static bool cache_size(const Field &f) { return f.key=="youtube_cache_mb"; }
// The preload size is bounded by the cache, not by its catalog range: use the editor.
static bool inline_number(const Field &f) {
    return numeric(f) && !cache_size(f) && f.key!="youtube_preload_mb" && f.high>f.low;
}
static constexpr const char *cache_values[]{"0","1024","2048","4096","8192","16384"};
static constexpr const char *cache_labels[]{"Off","1 GiB","2 GiB","4 GiB","8 GiB","16 GiB","Custom..."};
static int cache_preset(const std::string &value) {
    for (int i=0;i<(int)std::size(cache_values);++i)
        if (value==cache_values[i]) return i;
    return (int)std::size(cache_values);
}
static constexpr int ordinary_cache_mib = 16 * 1024;
static std::string cache_warning(const Field &f, const std::string &value) {
    if (!cache_size(f) || !valid(f,value) || std::atoi(value.c_str()) <= ordinary_cache_mib)
        return {};
    return "Warning: This can use more than 16 GiB. Check your free space before saving.";
}
static std::string number(double n);
static std::string effective_number(const Field &f,const std::string &value) {
    if (f.key!="music_boost" && f.key!="spotify_boost" && f.key!="apple_music_boost" &&
        f.key!="scrub_step_seconds" && f.key!="volume_step" &&
        f.key!="level_target" && f.key!="now_playing_seconds" &&
        f.key!="pause_hold_seconds" && f.key!="repeat_hold_seconds" && f.key!="source_hold_seconds") return value;
    char *end=nullptr;
    const double n=std::strtod(value.c_str(),&end);
    if (end==value.c_str() || *end) return value;
    if (n<f.low) return number(f.low);
    if (n>f.high) return number(f.high);
    return value;
}
static bool shortcut(const Field &f) { return f.kind == "key" || f.kind == "pad"; }
static std::string restart_notice(const Field &f) {
    if (f.key == "controls_preset") return "Saved. Restart the game to use the new controls.";
    return "Saved. Takes effect after restart.";
}
static std::string number(double n) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(6) << n;
    auto s = out.str();
    s.erase(s.find_last_not_of('0') + 1);
    if (s.back() == '.')
        s.pop_back();
    return s == "-0" ? "0" : s;
}
static std::string unit(const Field &f) {
    const auto &k = f.key;
    if (k == "volume" || k == "game_radio_volume" || k == "world_share" || k == "volume_step")
        return "%";
    if (k == "music_boost" || k == "spotify_boost" || k == "apple_music_boost")
        return " dB";
    if (k == "outside_range" || k == "radio_range")
        return " m";
    if (k == "scrub_step_seconds" || k == "vol_bar_seconds" || k == "now_playing_seconds" ||
        k == "pause_hold_seconds" || k == "repeat_hold_seconds" || k == "source_hold_seconds")
        return " s";
    if (k == "youtube_cache_mb" || k == "youtube_preload_mb")
        return " MiB";
    if (k == "level_target")
        return " LUFS";
    return "";
}
static bool percent(const Field &f) { return f.kind == "int" && unit(f) == "%"; }
bool Menu::stepper_editor() const { return editing() && spec && numeric(*spec); }
bool Menu::default_action() const { return editing() && spec && spec->kind != "choice" && !capture; }
const Field *Menu::inline_field(bool require_focus) const {
    if (page!=4 || !loaded || capture || dragging || (require_focus && footer!=Footer::rows)) return nullptr;
    const auto r=rows();
    if (index<0 || index>=(int)r.size()) return nullptr;
    const auto f=field(r[index].id);
    return f && inline_number(*f) ? f : nullptr;
}
bool Menu::adjusting_slider() const { return inline_field()!=nullptr; }
std::string Menu::numeric_value(const Field &f) const {
    if (dragging && pressed.kind==Target::inline_slider && pressed.id==f.key) return drag_value;
    if (pending_slider==&f) return pending_value;
    return effective_number(f,setting(f));
}
float Menu::switch_position(const Field &f,bool on,unsigned long long now) const {
    const float end=on ? 1.f : 0.f;
    const auto it=switches.find(&f);
    if (!now || it==switches.end()) return end;
    const auto &motion=it->second;
    const float t=now<=motion.at ? 0.f : std::min(1.f,float(now-motion.at)/150.f);
    return motion.from+(end-motion.from)*quad_out(t);
}
void Menu::write_inline(const Field &f,const std::string &v) {
    const auto &before=setting(f);
    if (v==effective_number(f,before)) return;
    message=act.save(f,before,v);
    if (!message.empty()) {
        failed_inline=&f;
        inline_error=message=f.label+": "+message;
        return;
    }
    if (failed_inline==&f) { failed_inline=nullptr; inline_error.clear(); }
    if (f.kind=="bool") {
        const auto now=GetTickCount64();
        const auto from=switch_position(f,before=="1",now);
        switches[&f]={now,from}; // Reversing a moving switch starts at its visible position.
    }
    data[f.key]=v;
    reload_after(f);
    if (f.restart) message=restart_notice(f);
}
void Menu::flush_slider(unsigned long long now) {
    if (!pending_slider || (now && now<slider_due)) return;
    const auto f=pending_slider;
    pending_slider=nullptr;
    write_inline(*f,pending_value);
}
static std::string inline_position(const Field &f,float x) {
    const auto pos=std::clamp((x-inline_min)/(inline_max-inline_min),0.f,1.f);
    const double v=f.low+pos*(f.high-f.low);
    // Round floats to a usable increment instead of persisting noisy pointer samples.
    const double quantum=f.kind=="int" ? 1.0 : .1;
    return number(std::clamp(std::round(v/quantum)*quantum,f.low,f.high));
}
static double step(const Field &f) {
    const auto &k = f.key;
    if (k == "youtube_cache_mb")
        return 256;
    if (k == "youtube_preload_mb")
        return 50;
    if (k == "youtube_preload_songs")
        return 5;
    if (k == "volume" || k == "game_radio_volume" || k == "world_share" || k == "song_max_chars" ||
        k == "outside_range" || k == "radio_range")
        return 5;
    if (k == "outside_volume" || k == "radio_volume" || k == "car_muffle")
        return .05;
    if (k == "bar_height")
        return .0005;
    if (k == "bar_text")
        return .001;
    if (f.kind == "float" && f.high == 1)
        return .005;
    if (k == "vol_bar_seconds")
        return .5;
    return 1;
}
static double increment(const Field &f, bool fine) {
    if (!fine)
        return step(f);
    if (f.kind == "int")
        return 1;
    if (f.high > 1)
        return .1;
    return step(f) >= .05 ? .01 : .0001;
}
static std::string choice_name(std::string s) {
    for (auto &c : s)
        c = (char)std::tolower((unsigned char)c);
    if (s == "wheel")
        return "Radio wheel";
    if (s == "radio_off")
        return "When game radio is off";
    if (s == "auto")
        return "Automatic";
    if (s == "playstation")
        return "PlayStation";
    if (s == "xbox")
        return "Xbox";
    if (s == "app")
        return "Desktop app";
    if (s == "browser")
        return "Web player";
    if (s == "window")
        return "App window";
    if (s == "track")
        return "Per track";
    if (s == "album")
        return "Per album";
    for (const auto &[token, name] :
         {std::pair{"hip_hop", "hip-hop"}, {"hiphop", "hip-hop"}, {"edm", "EDM"}, {"rnb", "R&B"}})
        if (auto i = s.find(token); i != s.npos)
            s.replace(i, std::char_traits<char>::length(token), name);
    std::replace(s.begin(), s.end(), '_', ' ');
    if (!s.empty())
        s[0] = (char)std::toupper((unsigned char)s[0]);
    return s;
}
static std::string named_choice(const Field &f, const std::string &s) {
    if (f.key == "controls_preset") {
        const auto v = upper(s);
        if (v == "AUTO") return "Automatic";
        if (v == "XBOX") return "Xbox";
        if (v == "DUALSENSE") return "DualSense";
    }
    if (f.key == "now_playing") {
        if (s == "0") return "Off";
        if (s == "1") return "On radio changes";
        if (s == "2") return "Every song";
    }
    return choice_name(s);
}
static std::string shown(const Field &f, const std::string &s) {
    if (s.empty())
        return shortcut(f) ? "Unassigned" : "(empty)";
    if (f.kind == "key") {
        if (auto name=key_name(key_code(upper(s))); !name.empty()) return name;
    }
    if (f.kind == "bool")
        return s == "1" ? "On" : s == "0" ? "Off" : s;
    if (f.key == "world_genre") {
        if (upper(s) == "ANY") return "Any taste";
        if (upper(s) == "NONE") return "Off";
    }
    if (f.kind == "choice")
        return named_choice(f, s);
    return numeric(f) ? s + unit(f) : s;
}
const std::string &Menu::setting(const Field &f) const {
    auto it = data.find(f.key);
    return it == data.end() ? f.def : it->second;
}
bool Menu::show_field(const Field &f, Tier tier) const {
    if (f.tier != tier || f.tier == Tier::ini) return false;
    auto get = [&](const char *name) -> const std::string & { return setting(*field(name)); };
    if (f.key == "spotify_auto_car" || f.key == "spotify_keep_pause" || f.key == "spotify_exit_y")
        return get("spotify") == "1" && audio_path() != AudioPath::game && upper(get("mode")) == "WHEEL";
    if (f.key == "world_genre" || f.key == "world_share" || f.key == "music_boost") {
        if (audio_path() != AudioPath::game) return false;
        if (f.key == "world_share") return upper(get("world_genre")) == "ANY";
    }
    if (f.key == "level_target" || f.key == "level_mode") return get("level_songs") == "1";
    if (f.key == "spotify_player" || f.key == "spotify_launch" || f.key == "spotify_boost") {
        if (get("spotify") != "1") return false;
        if (f.key == "spotify_launch") return upper(get("spotify_player")) != "BROWSER";
        if (f.key == "spotify_boost") return audio_path() == AudioPath::game && upper(get("spotify_player")) != "BROWSER"
            && !opened_without_spotify_capture;
    }
    if (f.key == "hide_uninstalled") return get("spotify") == "1" || get("tidal") == "1";
    if (f.key == "apple_music_player" || f.key == "apple_music_launch" || f.key == "apple_music_boost") {
        if (get("apple_music") != "1") return false;
        if (f.key == "apple_music_launch") return upper(get("apple_music_player")) != "BROWSER";
        if (f.key == "apple_music_boost") return audio_path() == AudioPath::game && upper(get("apple_music_player")) != "BROWSER"
            && !opened_without_apple_capture;
    }
    if (f.key == "pad_wheel_vol_up" || f.key == "pad_wheel_vol_down" || f.key == "volume_step")
        return get("wheel_volume") == "1";
    if (f.key == "key_toggle" || f.key == "pad_toggle") return upper(get("mode")) != "RADIO_OFF";
    if (f.key.starts_with("youtube_preload")) {
        if (std::atoi(get("youtube_cache_mb").c_str()) <= 0) return false;
        if (f.key == "youtube_preload_songs") return upper(get("youtube_preload")) == "SONGS";
        if (f.key == "youtube_preload_mb") return upper(get("youtube_preload")) == "SIZE";
    }
    // A controls preset owns every shortcut; the rows show its bindings until Custom is chosen.
    if (shortcut(f) && preset_active() && preset_binding(f.key)) return false;
    return true;
}
bool Menu::preset_active() const {
    return controls_preset(setting(*field("controls_preset"))) != nullptr;
}
int Menu::binding_names() const {
    const auto *p = controls_preset(setting(*field("controls_preset")));
    return !p ? -1 : p->name == "xbox" ? 1 : p->name == "dualsense" ? 0 : -1;
}
bool Menu::binding_xbox() const {
    const int names = binding_names();
    return names >= 0 ? names == 1 : act.xbox_prompts && act.xbox_prompts();
}
void Menu::reload_after(const Field &f) {
    // Choosing a preset replaces every binding the rows show; reread them all. A smaller
    // cache can lower the preload size with it.
    if ((f.key != "controls_preset" && f.key != "youtube_cache_mb") || !act.load) return;
    std::map<std::string, std::string> fresh;
    if (act.load(fresh)) data = std::move(fresh);
}
std::string Menu::display(const Field &f,const std::string &value) const {
    if (f.kind=="pad" && !value.empty() && act.pad_label) {
        auto name=act.pad_label(value,binding_names());
        if (!name.empty()) return name;
    }
    return shown(f,value);
}
void Menu::go(int p, int selected) {
    if (p!=local_confirm) local_move={}; // release the selected file on Keep, Back, or close
    leaving = {};
    switches.clear();
    page = p;
    ++generation;
    top_row=std::max(0,selected-page_size+1);
    page_at = GetTickCount64();
    index = selected;
    capture = false;
    cancel_drag();
    footer = Footer::rows;
}
void Menu::open() {
    flush_slider();
    failed_inline=nullptr; inline_error.clear();
    opened_at = GetTickCount64();
    data.clear();
    advanced = specific_genre = false;
    // Audio state changes asynchronously. Don't let a retry insert or remove
    // an option under the cursor mid-session. Reopening refreshes capabilities.
    opened_audio = act.audio ? act.audio() : AudioPath::game;
    opened_without_spotify_capture = act.spotify_capture_failed && act.spotify_capture_failed();
    opened_without_apple_capture = act.apple_capture_failed && act.apple_capture_failed();
    group=groups[playback_tab];
    category_index=playback_tab;
    go(4);
    loaded = act.load(data);
    message = loaded ? "" : "Could not load your settings. Close and reopen this menu.";
}
void Menu::close() {
    flush_slider();
    go(0);
    local_rows.clear();
    message.clear();
}
void Menu::dismiss() {
    if (!visible()) return;
    cancel_drag();
    flush_slider();
    auto last = view(GetTickCount64());
    close();
    last.exit_at = GetTickCount64();
    last.exit_scene = true;
    leaving = std::move(last);
}
bool Menu::transitioning(unsigned long long now) const {
    return leaving.exit_at && now >= leaving.exit_at && now-leaving.exit_at < (leaving.exit_scene ? exit_ms : tab_exit_ms);
}
void Menu::reveal_tab(unsigned long long now) {
    if (page!=4 || !leaving.exit_at || leaving.exit_scene) return;
    leaving={}; // Navigation refers to the incoming tab, not the fading rows underneath.
    page_at=now>=500 ? now-500 : 0;
}
View Menu::presentation(unsigned long long now) const {
    return transitioning(now) ? leaving : view(now);
}
std::vector<std::string> Menu::categories(bool advanced_only) const {
    std::vector<std::string> result;
    for (auto g : groups)
        if (!advanced_only || std::any_of(fields().begin(), fields().end(), [&](const Field &f) {
                return f.group == g && show_field(f, Tier::advanced);
            })) result.emplace_back(g);
    if (!advanced_only) result.emplace_back(advanced_title);
    return result;
}
void Menu::select_tab(const std::string &id, int selected) {
    if (group == id && page == 4) return;
    cancel_drag();
    flush_slider();
    auto last = page == 4 ? view(GetTickCount64()) : View{};
    group = id;
    category_index = selected;
    message.clear();
    go(4);
    if (last.visible) {
        last.exit_at = page_at;
        page_at += tab_exit_ms;
        leaving = std::move(last);
    }
}
bool Menu::switch_tab(int dir) {
    if (page != 4) return false;
    const auto cats = categories(advanced);
    if (!cats.empty()) {
        const int i = (category_index + dir + (int)cats.size()) % (int)cats.size();
        select_tab(cats[i], i);
    }
    return true;
}
void Menu::refresh_local_files() {
    local_rows.clear();
    local_rows.push_back({"Open Music Folder","@folder",{},false,{}});
    local_rows.push_back({"Refresh list","@refresh",{},false,{}});
    if (act.local_files) for (auto &[path,name]:act.local_files())
        local_rows.push_back({std::move(name),std::move(path),{},false,{}});
}
Menu::Rows Menu::rows() const {
    Rows result;
    if (page==local_list) {result.snapshot=&local_rows; return result;}
    auto &r=result.generated;
    auto add = [&](std::string l, std::string id, std::string value = {}, bool restart = false, std::string pad = {}) {
        r.push_back({std::move(l), std::move(id), std::move(value), restart, std::move(pad)});
    };
    if (page == 2) {
        add("Add copied YouTube / SoundCloud link", "add");
        for (auto &l : act.links())
            add(l.second,l.first,act.link_status ? act.link_status(l.first) : "");
    }
    if (page == 9) {
        const int preset=cache_preset(original);
        for (int i=0;i<(int)std::size(cache_values);++i)
            add(cache_labels[i],cache_values[i],i==preset ? "Saved" : "");
        add(cache_labels[std::size(cache_values)],"@custom",preset==(int)std::size(cache_values) ? shown(*spec,original) : "");
    }
    if (page==4 && !advanced && group==advanced_title) {
        for (const auto &g : categories(true)) add(g,g);
        return result;
    }
    if (page == 4) {
        auto tier = advanced ? Tier::advanced : Tier::regular;
        if (!advanced && group==groups[sources_tab]) {
            add("Local Files","@files");
            add("YouTube Links","@links");
        }
        if (group == "Controls") {
            auto cell = [&](const Field *f) { return f && show_field(*f, tier) ? display(*f,setting(*f)) : "-"; };
            for (const auto &b : bindings) {
                if (b.tier != tier) continue;
                auto k = field(b.key), p = field(b.pad);
                if ((k && show_field(*k, tier)) || (p && show_field(*p, tier)))
                    add(b.label, "@" + std::string(b.key[0] ? b.key : b.pad), cell(k), false, cell(p));
            }
        }
        for (auto &f : fields())
            if (f.group == group && !shortcut(f) && show_field(f, tier))
                add(f.label, f.key, cache_size(f) && cache_preset(setting(f))<(int)std::size(cache_values)
                                      ? cache_labels[cache_preset(setting(f))]
                                      : display(f,numeric(f) ? numeric_value(f) : setting(f)), f.restart);
    }
    if (page == 8) {
        auto tier = advanced ? Tier::advanced : Tier::regular;
        if (auto f = field(binding_key); f && show_field(*f, tier))
            add("Keyboard", f->key, shown(*f, setting(*f)));
        if (auto f = field(binding_pad); f && show_field(*f, tier))
            add("Controller", f->key, display(*f,setting(*f)));
    }
    if (page == 5 && spec && !capture) {
        if (spec->kind == "choice") {
            if (spec->key == "world_genre" && !specific_genre) {
                add("Any taste", "any", upper(original) == "ANY" ? "Saved" : "");
                add("Off", "none", upper(original) == "NONE" ? "Saved" : "");
                add("Specific genre...", "@genre",
                    upper(original) != "ANY" && upper(original) != "NONE" ? shown(*spec, original) : "");
            } else {
                for (const auto &option : split(spec->choices)) {
                    if (spec->key == "world_genre" && (option == "any" || option == "none")) continue;
                    add(named_choice(*spec, option), option, upper(option) == upper(original) ? "Saved" : "");
                }
            }
        } else {
            add("Save", "save");
            if (shortcut(*spec)) {
                add("Record again", "record");
                add("Unassign", "clear");
            } else if (numeric(*spec)) {
                if (step(*spec) != increment(*spec, true))
                    add("Step size", "precision", number(increment(*spec, fine)) + unit(*spec));
            } else {
                add("On-screen keyboard", "char", "<  " + picker_label(character) + "  >");
                add("Paste text", "paste");
            }
        }
    }
    if (page == 6) {
        add("Keep link","keep");
        add("Remove link","remove");
        if (act.link_status && act.link_status(url)=="Failed") add("Retry link","retry");
    }
    if (page==local_confirm) {
        add("Keep file","keep");
        add("Delete file","delete");
    }
    return result;
}
int Menu::first_visible(int total) const {
    const int selected=std::clamp(index,0,std::max(0,total-1));
    return std::clamp(top_row,std::max(0,selected-page_size+1),
                      std::min(selected,std::max(0,total-page_size)));
}
void Menu::select_row(int next,int total) {
    index=std::clamp(next,0,std::max(0,total-1));
    top_row=first_visible(total);
    footer=Footer::rows;
}
void Menu::move(int d) {
    if(!d || capture || dragging)return;
    const int n=(int)rows().size();
    if(!n)return;
    if(d < -1 || d > 1){select_row(index+d,n);return;}
    if(stepper_editor() && (on_stepper(footer) ||
       (footer==Footer::rows && index==0 && d<0) || (footer!=Footer::rows && d>0))){
        if(on_stepper(footer))select_row(0,n);
        else footer=Footer::minus;
        return;
    }
    if(footer!=Footer::rows){
        select_row(index,n);
        return;
    }
    if(index+d>=0 && index+d<n){select_row(index+d,n);return;}
    // Reset remains reachable, but never interrupts navigation within a list.
    if(default_action())footer=Footer::reset;
    else if(const auto f=inline_field(false);f && percent(*f))footer=Footer::inline_reset;
}
void Menu::scroll(int d) {
    if(!d || capture || dragging)return;
    select_row(index+d,(int)rows().size());
}
void Menu::wheel(int lines,float x,float y,unsigned long long now,bool allow_edit) {
    if(!lines || capture || dragging || pressed.kind!=Target::none || !visible())return;
    lines=std::clamp(lines,-8,8);
    const auto list=rows();
    const int n=(int)list.size();
    if(!n)return;
    const int first=first_visible(n);
    const bool section=volume_section(page,advanced,group) ||
        (page==4 && !advanced && group==groups[sources_tab]);
    // Use this wheel packet's client coordinates, not the last hover event.
    // Scrolling over a label or empty space never activates a row or changes a value.
    if(allow_edit && loaded && page==4 && x>=choice_value_x && x<list_x+list_w){
        for(int i=0;i<page_size && first+i<n;++i){
            const auto row=row_area(i,section,first);
            if(!row.contains(x,y))continue;
            const auto* f=field(list[first+i].id);
            if(!f)break;
            const bool number_control=inline_number(*f) && x>=inline_min-.009f;
            const bool toggle=f->kind=="bool" && x>=.407f;
            const bool cycle=f->kind=="choice" && f->key!="world_genre";
            if(!toggle && !number_control && !cycle)break;
            if(list_age(stock_motion(now,opened_at,page_at),i)<=0.f)return;
            select_row(first+i,n);
            if(toggle){
                flush_slider();
                write_inline(*f,lines<0 ? "1" : "0");
            } else change(-lines);
            return;
        }
    }
    // Move the viewport by notches even when the pointer is over a middle row.
    top_row=std::clamp(first+lines,0,std::max(0,n-page_size));
    select_row(index+lines,n);
}
bool Menu::reset_selected_slider() {
    if (const auto f=inline_field(); f && percent(*f)) {
        activate_footer(Footer::inline_reset);
        return true;
    }
    return false;
}
void Menu::activate_footer(Footer target) {
    if (target==Footer::inline_reset) {
        if (const auto f=inline_field(false); f && percent(*f)) {
            if (pending_slider==f) pending_slider=nullptr;
            else flush_slider();
            message.clear();
            write_inline(*f,f->def);
            footer=Footer::rows;
        }
        return;
    }
    if (target == Footer::reset) {
        draft = spec->def;
        replace_input = true;
        index = 0;
        footer = Footer::rows;
        message.clear();
        return;
    }
}
void Menu::back() {
    cancel_drag();
    message.clear();
    flush_slider();
    if (capture) {
        capture = false;
        index = 0;
        footer = Footer::rows;
        return;
    }
    if (page==2 || page==local_list) {
        const bool files=page==local_list;
        select_tab(groups[sources_tab],sources_tab);
        index=files ? 0 : 1;
    } else if (page==local_confirm) {
        go(local_list,local_index);
    } else if (page == 6)
        go(2,link_index);
    else if (page == 9)
        go(editor_parent,field_index);
    else if (page == 5) {
        if (cache_size(*spec)) { go(9,(int)std::size(cache_values)); return; }
        if (specific_genre) {
            specific_genre = false;
            go(5, 2);
        } else
            go(editor_parent, field_index);
    } else if (page == 8)
        go(4, binding_index);
    else if (page==4) {
        if (advanced) {
            const int sub=category_index;
            advanced=false;
            select_tab(advanced_title,advanced_tab);
            index=sub;
        } else dismiss();
    }
}
void Menu::change(int d) {
    if (!d || capture || dragging)
        return;
    if (on_stepper(footer)) {
        footer = d < 0 ? Footer::minus : Footer::plus;
        return;
    }
    if (footer != Footer::rows) return;
    if (const auto f=inline_field()) {
        if (pending_slider && pending_slider!=f) flush_slider();
        const auto &visible=numeric_value(*f);
        const double value=std::strtod((valid(*f,visible) ? visible : f->def).c_str(),nullptr);
        const auto next=number(std::clamp(value+d*(percent(*f) ? 1.0 : step(*f)),f->low,f->high));
        if (next==visible) return;
        pending_slider=f;
        pending_value=next;
        slider_due=GetTickCount64()+190;
        message.clear();
        return;
    }
    if (page == 4) {
        auto r = rows();
        if (r.empty()) return;
        auto f = field(r[std::min(index, (int)r.size() - 1)].id);
        if (!loaded || !f || f->kind!="choice" || f->key=="world_genre") return;
        const auto opts=split(f->choices);
        if (opts.empty()) return;
        int at=-1;
        for (int i=0;i<(int)opts.size();++i) if (upper(opts[i])==upper(setting(*f))) { at=i; break; }
        const int n=(int)opts.size();
        const int next=at<0 ? (d<0 ? n-1 : 0) : (at+(d%n)+n)%n;
        write_inline(*f,opts[next]);
        return;
    }
    if (!editing() || !spec)
        return;
    if (spec->kind == "choice") {
        scroll(d);
        return;
    }
    if (numeric(*spec)) {
        adjust_number(d);
        index = 0;
    } else if (rows()[index].id == "char") {
        constexpr int n = backspace_key + 1;
        character = ((character + d) % n + n) % n;
    }
}
void Menu::adjust_number(int d) {
    const auto &start = valid(*spec, draft) ? draft : valid(*spec, original) ? original : spec->def;
    draft = number(std::clamp(std::strtod(start.c_str(), nullptr) +
        d * increment(*spec, fine), spec->low, spec->high));
    replace_input = true;
    message.clear();
}
void Menu::type(const std::string &s) {
    if (!editing() || !spec || capture || dragging || shortcut(*spec) || spec->kind == "choice" || s.empty())
        return;
    if ((!replace_input && draft.size() + s.size() > 1024) || s.size() > 1024 || s.find_first_of("\r\n") != s.npos) {
        message = "Enter a single line of up to 1024 bytes.";
        return;
    }
    if (replace_input)
        draft.clear();
    draft += s;
    if (numeric(*spec) || footer != Footer::rows) {
        index = 0;
        footer = Footer::rows;
    }
    replace_input = false;
    message.clear();
}
void Menu::erase() {
    if (!editing() || !spec || capture || dragging || shortcut(*spec) || spec->kind == "choice")
        return;
    replace_input = false;
    if (footer != Footer::rows) {
        index = 0;
        footer = Footer::rows;
    }
    if (!draft.empty()) {
        size_t p = draft.size() - 1;
        while (p && (static_cast<unsigned char>(draft[p]) & 0xc0) == 0x80)
            --p;
        draft.erase(p);
    }
    message.clear();
}
void Menu::captured(const std::string &v) {
    if (!capture)
        return;
    capture = false;
    index = 0;
    footer = Footer::rows;
    cancel_drag();
    if (!v.empty() && valid(*spec, v)) {
        draft = v;
        message = "Shortcut recorded. Select Save to keep it.";
    } else
        message = "Unsupported shortcut. Choose Record again.";
}
void Menu::save() {
    if (spec->tier == Tier::ini) return;
    if (spec->kind=="text") {
        const auto first=draft.find_first_not_of(" \t"), last=draft.find_last_not_of(" \t");
        draft=first==draft.npos ? "" : draft.substr(first,last-first+1);
    }
    if (!valid(*spec, draft)) {
        message = numeric(*spec) ? "Enter a number from " + number(spec->low) + " to " + number(spec->high) + unit(*spec) + "."
                  : spec->kind == "color"                        ? "Use six or eight hex digits, for example FD8AB4."
                  : spec->key == "custom_logo"                   ? "Enter a filename only, without a folder path."
                  : spec->key == "station_name" && draft.empty() ? "Enter a station name."
                                                                 : "Invalid value. Check the format and try again.";
        return;
    }
    if (draft != effective_number(*spec,original)) {
        auto err = act.save(*spec, original, draft);
        if (!err.empty()) {
            message = err;
            return;
        }
        data[spec->key] = draft;
        reload_after(*spec);
        message = spec->restart ? restart_notice(*spec) : "Saved.";
    } else
        message = "No changes.";
    specific_genre = false;
    go(editor_parent, field_index);
}
void Menu::start_edit(const Field &f, int parent) {
    flush_slider();
    if (f.kind == "bool") {
        write_inline(f,setting(f)=="1" ? "0" : "1");
        return;
    }
    spec = &f;
    editor_parent = parent;
    original = setting(f);
    draft = effective_number(f,original);
    field_index = index;
    specific_genre = false;
    replace_input = true;
    character = 0;
    fine = false;
    if (cache_size(f)) { go(9,cache_preset(original)); return; }
    go(5);
    if (f.kind == "choice") {
        if (f.key == "world_genre")
            index = upper(original) == "ANY" ? 0 : upper(original) == "NONE" ? 1 : 2;
        else {
            auto opts = split(f.choices);
            for (int i = 0; i < (int)opts.size(); ++i)
                if (upper(opts[i]) == upper(original)) { index = i; break; }
        }
    }
    capture = shortcut(f);
}
void Menu::choose() {
    if (!visible() || capture || dragging)
        return;
    pressed = {};
    if (on_stepper(footer)) {
        adjust_number(footer == Footer::minus ? -1 : 1);
        return;
    }
    if (footer != Footer::rows) {
        activate_footer(footer);
        return;
    }
    auto r = rows();
    if (r.empty()) return;
    index = std::min(index, (int)r.size() - 1);
    const auto &item = r[index];
    const auto &id = item.id;
    message.clear();
    if (page==local_list) {
        if (index==0) { if (act.folder) message=act.folder(); }
        else if (index==1) { refresh_local_files(); message="File list refreshed."; }
        else {
            local_move=act.prepare_local_move ? act.prepare_local_move(id) : LocalMove{};
            if (!local_move) {
                message="Could not identify this song. Refresh the list and select it again.";
                return;
            }
            local_path=id; local_index=index;
            go(local_confirm);
        }
    } else if (page==local_confirm) {
        if (id=="keep") {go(local_list,local_index); return;}
        message=local_move();
        refresh_local_files();
        go(local_list,std::min(local_index,(int)local_rows.size()-1));
        if (message.empty()) message="Moved to removed-music. Restore it from there if needed.";
    } else if (page==2) {
        if (id == "add")
            message = act.add();
        else {
            url = id;
            linkname = item.label;
            link_index=index;
            go(6);
        }
    } else if (page==6) {
        if (id=="remove") message=act.remove(url);
        if (id=="retry" && act.retry) message=act.retry(url);
        go(2,id=="remove" ? 0 : link_index);
    } else if (page==9) {
        if (id=="@custom") { draft=original; fine=false; replace_input=true; go(5); }
        else { draft=id; save(); }
    } else if (page==4 && !advanced && group==advanced_title) {
        advanced=true;
        select_tab(id,index);
    } else if (page==4 || page==8) {
        if (page==4) {
            if (id=="@files") { refresh_local_files(); go(local_list); return; }
            if (id=="@links") { go(2); return; }
        }
        if (!loaded) {
            message = "Reopen the menu to load settings first.";
            return;
        }
        if (page == 4 && !id.empty() && id[0] == '@') {
            for (const auto &b : bindings)
                if (id.substr(1) == (b.key[0] ? b.key : b.pad)) {
                    binding_title = b.label;
                    binding_key = b.key;
                    binding_pad = b.pad;
                    binding_index = index;
                    go(8);
                    return;
                }
        } else if (auto f = field(id)) {
            if (page!=4 || !percent(*f)) start_edit(*f, page);
        }
    } else if (page == 5 && spec) {
        if (spec->kind == "choice") {
            if (id == "@genre") {
                specific_genre = true;
                go(5);
                auto genres = rows();
                for (int i = 0; i < (int)genres.size(); ++i)
                    if (upper(genres[i].id) == upper(original)) { index = i; break; }
                return;
            }
            draft = id;
            save();
        } else if (id == "save")
            save();
        else if (id == "record") {
            capture = true;
            index = 0;
            footer = Footer::rows;
        } else if (id == "precision") {
            fine = !fine;
            index = 0;
        } else if (id == "clear") {
            draft.clear();
            replace_input = false;
            index = 0;
        } else if (id == "paste") {
            auto v = act.paste();
            if (v.size() <= 1024 && v.find_first_of("\r\n") == v.npos) {
                draft = v;
                replace_input = false;
                index = 0;
            } else
                message = "Paste a single line (up to 1024 bytes).";
        } else if (id == "char") {
            if (character < clear_key)
                type(std::string(1, alphabet[character]));
            else if (character == clear_key) {
                draft.clear();
                replace_input = false;
            } else
                erase();
        }
    }
}
View Menu::view(unsigned long long now) const {
    View v;
    v.visible = visible();
    if (!v.visible)
        return v;
    v.mx = mx;
    v.my = my;
    v.footer = footer;
    v.message = message.empty() ? inline_error : message;
    v.opened_at = opened_at;
    v.generation=generation;
    v.page_at = page_at;
    v.editor = editing();
    v.xbox=act.xbox_prompts && act.xbox_prompts();
    v.recording_controller=capture && spec && spec->kind=="pad";
    v.recording_key=capture && spec && spec->kind=="key";
    v.text_entry=keyboard_text_entry();
    v.advanced_scope=advanced;
    if (page == 4) {
        v.services_sections=!advanced && group==groups[sources_tab];
        v.volume_sections = volume_section(page,advanced,group);
        v.tabs = categories(advanced);
        v.active_tab = category_index;
    }
    static const char *titles[] = {"", "", "YouTube Links", "", "", "", "", "Advanced settings", ""};
    v.title = page == 4 ? group : page == 5 ? (specific_genre ? "Choose a genre" : spec->label)
              : page == 9 ? spec->label : page == 6 ? linkname : page == 8 ? binding_title
              : page == local_list ? "Local Files" : page == local_confirm ? "Delete local file?" : titles[page];
    v.detail=page==2 ? "Select a link to check its status, retry it or remove it."
             : page==4 && group==advanced_title ? "Choose a category for its advanced settings."
             : page==8 ? "Choose which device to rebind."
             : page==6 ? url : "";
    if (page==6 && act.link_status) {
        const auto status=act.link_status(url);
        if (status=="Failed") v.note="Could not play this link.\n\n"+youtube_access;
        else if (status=="No free slot") v.note="Remove an unused source and restart the game.";
        else v.note=status=="Ready" ? "Ready to play." : "Checking this link.";
    }
    if (page==4 && group=="World radios") {
        switch (audio_path()) {
        case AudioPath::starting: v.detail = "Game audio is starting. Reopen the menu to refresh."; break;
        case AudioPath::fallback: v.detail = "Game audio is unavailable. Music is playing separately."; break;
        case AudioPath::compatibility: v.detail = "Music is set to play separately from the game."; break;
        case AudioPath::game: break;
        }
    }
    auto r = rows();
    v.total = (int)r.size();
    v.selected = std::min(index, std::max(0, v.total - 1));
    v.first = first_visible(v.total);
    v.paired_controls = page == 4 && group == "Controls";
    if (page==local_list) {
        if (v.selected==0) v.description="Opens the music folder in File Explorer.";
        else if (v.selected==1) v.description="Rescans the music folder for added or removed files.";
        else {v.description="Select to manage this file."; v.detail=r[v.selected].id;}
        if (r.size()==2) v.note="No playable files found in the music folder.";
    } else if (page==local_confirm) {
        v.description="Moves this file out of the music library.";
        v.detail=local_path;
        v.note="To restore it, move it from removed-music back to the music folder.";
    }
    if (page==2 && !r.empty() && r[v.selected].id=="add") {
        v.description="Copy a video or playlist link, then select this option to add it.";
        v.note=youtube_access;
    } else if (page==2 && !r.empty()) {
        const auto &item=r[v.selected];
        v.description=item.value.empty() ? item.label : item.value+": "+item.label;
    }
    if ((page == 4 || page == 8) && !r.empty()) {
        const auto &id = r[v.selected].id;
        const bool binding = id.starts_with('@');
        if (id=="@files") v.description="Browse songs, remove a song or open the music folder.";
        if (id=="@links") {
            v.description="View, add or remove YouTube and YouTube Music links.";
            v.note=youtube_access;
        }
        if (auto f = field(binding ? id.substr(1) : id)) {
            v.description=f->description;
            v.note=f->note;
            if (effective_number(*f,setting(*f))!=setting(*f))
                v.note+=" Your saved value is outside the range. It stays saved until you change it.";
            v.defaults="Default: "+display(*f,f->def)+".";
            if (binding) {
                for (const auto &b : bindings) {
                    if (id.substr(1)!=(b.key[0] ? b.key : b.pad)) continue;
                    const auto k=field(b.key), p=field(b.pad);
                    v.defaults="Default:";
                    if (k) v.defaults+=" keyboard "+display(*k,k->def)+".";
                    if (p) v.defaults+=" controller "+display(*p,p->def)+".";
                    break;
                }
            }
            if (page == 4) {
                v.slider_default=loaded && !binding && percent(*f);
                v.detail = binding             ? "Select a device, record a shortcut, then select Save."
                           : f->kind == "bool" ? "Select to toggle. Saves immediately."
                           : cache_size(*f) ? "Select a preset or enter an exact size."
                           : numeric(*f) ? (percent(*f) ? "Drag or use A/D or D-pad Left/Right. Saves automatically."
                                                        : "Slider changes save automatically. Select for exact entry.")
                           : f->kind == "choice" ? (f->key=="world_genre" ? "Select to choose a genre." : "Click < or >, or use A/D or D-pad Left/Right. Select to see all options.")
                                                 : "Select to edit, then select Save.";
                if (!binding && (f->kind == "text" || r[v.selected].value.size() > (f->kind=="choice" ? 9u : 16u)))
                    v.value = "Saved: " + r[v.selected].value;
            }
        }
    }
    if (page==9) {
        v.description=spec->description; v.note=spec->note;
        v.editor=true;
        v.defaults="Default: "+std::string(cache_labels[cache_preset(spec->def)])+".";
        v.detail="Choose a preset to save it, or choose Custom for exact entry.";
    }
    if (page == 5) {
        const auto &f = *spec;
        v.description=f.description;
        v.note=f.note;
        v.defaults="Default: "+display(f,f.def)+".";
        v.show_default = default_action();
        v.detail = f.kind=="choice" ? "Choosing an option saves it." : "Select Save to keep your edit.";
        if (f.kind == "choice") {
            const auto &option = r[v.selected].id;
            if (f.key == "now_playing") {
                v.detail += option == "0" ? " Hide song notifications."
                           : option == "1" ? " Show when you turn on the radio, change stations or sources, or skip a song."
                                           : " Also show when a new song starts on Custom Radio.";
            } else if (f.key == "world_genre" && !specific_genre) {
                v.detail += option == "any" ? " Use the Custom Radio chance slider."
                            : option == "none" ? " Only you can tune in to Custom Radio."
                                              : " Pick a genre on the next screen.";
            }
            v.value = "Saved: " + shown(f, original);
        } else if (numeric(f)) {
            v.stepper = true;
            v.value = shown(f, draft);
            if (const auto warning=cache_warning(f,draft); !warning.empty()) v.note=warning;
            v.detail += "   |   " + number(f.low) + " to " + number(f.high) + unit(f);
            v.hint = "A/D or Left/Right: adjust    W / Up from Save: focus -/+";
        } else if (shortcut(f)) {
            v.value = display(f,draft);
            if (capture) v.hint="Esc or right-click: stop recording without changing the shortcut.";
            if (capture) v.detail = f.kind=="key" ? "Press a key, then select Save." : "Hold the buttons, release, then select Save.";
        } else {
            v.value = shown(f, draft);
            v.detail +=
                f.kind == "color" ? "   |   Enter RRGGBB or RRGGBBAA." : "   |   Type to replace, or paste text.";
            v.hint = r[v.selected].id == "char"
                         ? "D-pad Left/Right: pick a key. Select to enter it."
                         : "Type or Ctrl+V    Tab: move focus    Backspace: delete";
        }
        if (f.restart) v.detail += " Requires a game restart.";
    }
    for (int i = v.first; i < v.total && i < v.first + page_size; ++i) {
        v.rows.push_back(r[i].label);
        v.values.push_back(r[i].value);
        v.controller_values.push_back(r[i].controller);
        v.restart.push_back(r[i].restart);
        RowWidget widget;
        if (page == 4) {
            if (auto f=field(r[i].id)) {
                const auto &saved=numeric(*f) ? numeric_value(*f) : setting(*f);
                if (f->kind=="bool" && (saved=="0" || saved=="1")) {
                    widget.kind=saved=="1" ? Widget::toggle_on : Widget::toggle_off;
                    widget.position=switch_position(*f,saved=="1",now);
                    if (auto it=switches.find(f); it!=switches.end()) {
                        widget.glide_at=it->second.at;
                        widget.glide_from=it->second.from;
                    }
                } else if (inline_number(*f) && valid(*f,saved)) {
                    widget.kind=Widget::slider;
                    widget.position=(float)((std::strtod(saved.c_str(),nullptr)-f->low)/(f->high-f->low));
                } else if (f->kind=="choice") {
                    widget.kind=Widget::choice;
                    const auto opts=split(f->choices);
                    for (size_t j=0;j<opts.size();++j)
                        if (upper(saved)==upper(opts[j])) widget.choice=int(j)+1;
                    widget.choices=(int)opts.size();
                    if (f->key=="world_genre") widget.choices=0; // hierarchical picker, not a stepper
                }
            }
        }
        v.widgets.push_back(widget);
    }
    if (on_stepper(v.footer))
        v.hint = std::string("A/D or Left/Right: choose -/+    Enter / ")+(v.xbox ? "A" : "Cross")+": adjust    S / Down: Save";
    else if (v.footer != Footer::rows && !capture)
        v.hint = keyboard_text_entry() ? "Tab / Shift+Tab: move focus    Enter: select    Esc: cancel" :
                 "A/D or Left/Right: choose action    W/S or Up/Down: return";
    return v;
}
Menu::Target Menu::hit(float x, float y, unsigned long long now) const {
    if (!visible())
        return {};
    auto r = rows();
    const int n = (int)r.size();
    const int first = first_visible(n);
    for (int i = 0; first+i<n && i<page_size; ++i) {
        const auto a=row_area(i,volume_section(page,advanced,group) || (page==4 && !advanced && group==groups[sources_tab]),first);
        if (!a.contains(x,y) || list_age(stock_motion(now,opened_at,page_at),i)<=0) continue;
        const auto &id=r[first+i].id;
        const auto f=page==4 && loaded ? field(id) : nullptr;
        if (f && f->kind=="choice" && f->key!="world_genre") {
            if (choice_arrow(a,false).contains(x,y)) return {Target::choice_prev,first,first+i,id};
            if (choice_arrow(a,true).contains(x,y)) return {Target::choice_next,first,first+i,id};
        }
        return {f && inline_number(*f) && x>=inline_min-.009f && x<=inline_max+.008f
                    ? Target::inline_slider : Target::row,first,first+i,id};
    }
    if (page == 4) {
        auto cats = categories(advanced);
        for (size_t i = 0; i < cats.size(); ++i)
            if (tab_area((int)i,cats).contains(x, y)) return {Target::tab, 0, (int)i, cats[i]};
    }
    if (n>page_size && list_scrollbar.contains(x,y)) {
        const auto ratio=(y-list_scrollbar.y)/list_scrollbar.h;
        return {Target::scrollbar,first,std::clamp((int)(ratio*n),0,n-1)};
    }
    if (slider_default_button.contains(x,y))
        if (const auto f=inline_field(false); f && percent(*f))
            return {Target::action,first,index,{},Footer::inline_reset};
    if (default_action() && editor_default_button.contains(x,y))
        return {Target::action, first, 0, {}, Footer::reset};
    if (stepper_editor()) {
        if (minus_button.contains(x,y)) return {Target::minus,first};
        if (plus_button.contains(x,y)) return {Target::plus,first};
    }
    return {};
}
void Menu::focus(const Target &target) {
    switch (target.kind) {
    case Target::choice_prev: case Target::choice_next:
    case Target::inline_slider:
    case Target::row: index = target.index; footer = Footer::rows; break;
    case Target::action: footer = target.footer; break;
    default: return;
    }
}
void Menu::hover(float x, float y, unsigned long long now) {
    // A resting pointer must not take the highlight back from a gamepad or keyboard.
    if (x == mx && y == my)
        return;
    mx = x;
    my = y;
    if (dragging) drag_value=inline_position(*field(pressed.id),x);
    else if (!capture)
        focus(hit(x, y, now));
}
void Menu::click(float x, float y, unsigned long long now) {
    pointer_down(x, y, now);
    pointer_up(x, y, now);
}
void Menu::pointer_down(float x, float y, unsigned long long now) {
    mx = x;
    my = y;
    cancel_drag();
    pressed = hit(x, y, now);
    if (pressed.kind == Target::inline_slider) {
        focus(pressed);
        flush_slider();
        dragging=true;
        drag_value=inline_position(*field(pressed.id),x);
        message.clear();
    } else if (!capture)
        focus(pressed);
}
void Menu::pointer_up(float x, float y, unsigned long long now) {
    mx = x;
    my = y;
    if (dragging) {
        const auto f=field(pressed.id);
        if (f) write_inline(*f,inline_position(*f,x));
        cancel_drag();
        return;
    }
    if (pressed.kind == Target::none) return;
    auto target = pressed;
    pressed = {};
    // Recheck both the painted slot and its identity: rows can change during a press.
    if (target != hit(x, y, now)) return;
    focus(target);
    switch (target.kind) {
    case Target::choice_prev: change(-1); break;
    case Target::choice_next: change(1); break;
    case Target::row: choose(); break;
    case Target::tab: select_tab(target.id, target.index); break;
    case Target::scrollbar:
        top_row=std::max(0,target.index-page_size/2);
        select_row(target.index,(int)rows().size());
        break;
    case Target::action: activate_footer(target.footer); break;
    case Target::minus:
    case Target::plus:
        footer = Footer::rows;
        change(target.kind == Target::minus ? -1 : 1);
        break;
    default: break;
    }
}
} // namespace fm::menu
#include "menu_native.inc"
