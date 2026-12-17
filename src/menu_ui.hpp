#pragma once
#include "menu_settings.hpp"
#include "menu_settings_layout.hpp"
#include <functional>
namespace fm::menu {
enum class AudioPath { game, starting, fallback, compatibility };
using LocalMove = std::function<std::string()>; // bound to the file selected for confirmation
struct SettingEdit {
    const Field* field;
    std::string before, after;
};
struct Actions {
    std::function<std::string(const std::vector<SettingEdit>&)> save_batch;
    std::function<bool(std::map<std::string, std::string> &)> load;
    std::function<std::string(const Field &, const std::string &, const std::string &)> save; // empty = success
    std::function<std::string()> folder, add, paste;
    std::function<std::vector<std::pair<std::string,std::string>>()> local_files; // relative path, file name
    std::function<LocalMove(const std::string&)> prepare_local_move;
    std::function<std::vector<std::pair<std::string, std::string>>()> links; // URL, label
    std::function<std::string(const std::string &)> remove, link_status, retry;
    std::function<AudioPath()> audio;
    std::function<bool()> spotify_capture_failed, apple_capture_failed, xbox_prompts;
    // A pad binding's button names. xbox: 1 = Xbox names, 0 = PlayStation, -1 = the controller in use.
    std::function<std::string(const std::string &, int xbox)> pad_label;
};
enum class Footer { rows, reset, inline_reset, minus, plus };
constexpr bool on_stepper(Footer f) { return f == Footer::minus || f == Footer::plus; }
enum class Widget { none, toggle_off, toggle_on, slider, choice };
struct RowWidget {
    Widget kind=Widget::none;
    float position=-1;
    unsigned long long glide_at=0;
    float glide_from=0;
    int choice=0, choices=0;
    bool operator==(const RowWidget&) const = default;
};
struct View {
    bool visible = false, stepper = false, system_cursor = false;
    bool show_default = false, slider_default = false, xbox = false, recording_controller = false;
    bool recording_key=false,text_entry=false,services_sections=false,advanced_scope=false;
    Footer footer = Footer::rows;
    std::string title, description, note, defaults, detail, message, value, hint;
    std::vector<std::string> rows, values, controller_values;
    bool paired_controls = false, editor = false, volume_sections = false;
    std::vector<std::string> tabs;
    int active_tab = 0;
    unsigned generation=0;
    unsigned long long opened_at = 0, page_at = 0, exit_at = 0;
    bool exit_scene = false;
    bool operator==(const View &) const = default;
    std::vector<bool> restart;
    std::vector<RowWidget> widgets;
    int selected = 0, first = 0, total = 0;
    float mx = -1, my = -1;
};
constexpr int page_size = 8;
// Shared design coordinates for scene construction and hit testing.
constexpr float panel_x = 0, panel_y = 0, panel_w = 1, panel_h = 1;
constexpr float list_x = stock::left/3840, list_w = .488f, row_inset=stock::inset/3840;
constexpr float info_x = stock::info_left/3840, info_right = .972f;
constexpr float row_y = stock::list_top/2160, row_h = .0632f, section_h = .068f;
constexpr float title_y = (stock::top+(stock::title_h-stock::heading_em)/2)/2160;
constexpr float tabs_y=stock::tab_top/2160, tab_height=stock::tab_h/2160;
constexpr float info_heading_y=(stock::list_top-(stock::subheader_h+stock::heading_em)/2)/2160;
constexpr float footer_y = .942f;
constexpr float choice_value_x = .282f, choice_index_x = .406f, number_x = .432f;
constexpr float keyboard_x = .333f, controller_x = .430f, value_x = .346f, restart_x = .453f;
constexpr bool volume_section(int page,bool advanced,const std::string &group) {
    return page==4 && !advanced && group=="Playback & volume";
}
enum class Shape : unsigned char { rect, tab, active_tab, selected, capsule, pill_outline, rule, switch_track, switch_part };
enum class Face : unsigned char { automatic, small, body, heading, tab, compact_heading, prompt_key, prompt_ps, prompt_xbox, trailing_body, full_row, choice_label };
// Trailing values and affordances share a 2.5%-of-row inset.
constexpr float trailing_start=.439f, trailing_end=list_x+list_w-.014f;
constexpr float text_right(float x,float y,Face face=Face::automatic) {
    if(face==Face::full_row) return trailing_end;
    if(face==Face::choice_label) return choice_value_x-.008f;
    if (x==trailing_start && y>=row_y && y<.83f) return trailing_end;
    if (y>=footer_y) return x<.57f ? .57f : .985f;
    if (x>=info_x) return info_right;
    if (x==choice_value_x) return choice_index_x-.004f;
    if (x==keyboard_x) return controller_x-.008f;
    if (x==value_x) return restart_x-.007f;
    if (y>=row_y && y<.83f && x==list_x+row_inset) return keyboard_x-.012f;
    if (y>=row_y && y<.83f && x>.33f) return list_x+list_w-.004f;
    return 1.f-list_x;
}
constexpr int font_role(float y,Face face=Face::automatic) {
    if (face==Face::trailing_body || face==Face::full_row || face==Face::choice_label) return int(Face::body)-1;
    if (face!=Face::automatic) return int(face)-1;
    return y==title_y || y==info_heading_y ? 2 : (y>=row_y && y<.83f) ? 1 : 0;
}
struct Area {
    float x, y, w, h;
    bool contains(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};
// Scene commands cross processes before their final pixel size is known. Keep
// the stock 128x64 switch on one device scale instead of stretching the thumb.
inline Area viewport_shape(Area a,Shape &kind,float w,float h) {
    if (kind!=Shape::switch_track && kind!=Shape::switch_part) return a;
    kind=kind==Shape::switch_track ? Shape::pill_outline : Shape::capsule;
    if (w<=0 || h<=0) return a;
    const float unit=std::min(w/3840.f,h/2160.f);
    const auto sx=3840.f*unit/w, sy=2160.f*unit/h;
    const float left=.455f;
    return {left+(a.x-left)*sx,a.y+(a.h-a.h*sy)*.5f,a.w*sx,a.h*sy};
}
constexpr Area row_area(int slot,bool volume_sections=false,int first=0) {
    return {list_x,row_y+row_h*slot+(volume_sections && first==0 && slot>=2 ? section_h : 0.f),list_w,row_h-.0014f};
}
constexpr Area choice_arrow(Area row,bool right) { return {right ? .481f : .457f,row.y,.023f,row.h}; }
inline const stock::Tab* stock_tab(std::string_view s) {
    for(const auto& item:stock::tabs) if(item.group==s || item.title==s)return &item;
    return nullptr;
}
inline std::string short_tab(const std::string &s) {
    auto item=stock_tab(s);
    return item ? std::string(item->title) : s;
}
// Advanced can omit categories. Accumulate only the visible shards.
// The slot after the last one is the anchor for the right shoulder prompt.
inline Area tab_area(int slot,const std::vector<std::string>& groups={}) {
    float x=stock::left+stock::prompt+stock::gutter;
    const int count=groups.empty() ? int(std::size(stock::tabs)) : int(groups.size());
    for(int i=0;i<count;++i) {
        const auto* item=groups.empty() ? &stock::tabs[i] : stock_tab(groups[i]);
        const float advance=item ? item->advance : 200.f;
        const float width=advance+2*stock::pad+stock::tab_h*stock::slope;
        if(i==slot)return {x/3840,tabs_y,width/3840,tab_height};
        x+=width;
    }
    return {(x+stock::gutter)/3840,tabs_y,stock::prompt/3840,tab_height};
}
constexpr Area list_scrollbar{.508f,.161f,.012f,.59f};
constexpr Area minus_button{list_x,.131f,.060f,.041f}, plus_button{.401f,.131f,.060f,.041f};
constexpr float inline_min=.330f, inline_max=.422f;
constexpr float hint_y=.954f;
constexpr Area slider_default_button{.414f,hint_y-.006f,.158f,.040f},
    editor_default_button{.316f,hint_y-.006f,.110f,.040f};
struct Menu {
    friend class NativePane;
    Actions act;
    void open();
    void close(); // immediate: window failure, focus loss, or input overflow
    void dismiss();
    void back();
    void move(int);
    void scroll(int);
    void wheel(int lines,float x,float y,unsigned long long now=0,bool allow_edit=true);
    bool same_viewport(unsigned id,int top) const {
        return id==generation && top==first_visible((int)rows().size());
    }
    void choose();
    void click(float, float, unsigned long long now = 0);
    void pointer_down(float, float, unsigned long long now = 0);
    void pointer_up(float, float, unsigned long long now = 0);
    void cancel_drag() { dragging = false; pressed = {}; }
    void hover(float, float, unsigned long long now = 0);
    void change(int);
    void flush_slider(unsigned long long now=0);
    bool switch_tab(int);
    void type(const std::string &);
    void type_from_keyboard(const std::string &s) {
        type(s);
        if (keyboard_text_entry()) { index = 0; footer = Footer::rows; }
    }
    void erase();
    void captured(const std::string &);
    bool visible() const { return page != 0; }
    bool editing() const { return page == 5; }
    bool keyboard_text_entry() const { return editing() && spec && (spec->kind == "text" || spec->kind == "color"); }
    bool adjusting_slider() const;
    bool reset_selected_slider();
    void reveal_tab(unsigned long long now);
    bool capturing() const { return capture; }
    std::string capture_kind() const { return spec ? spec->kind : ""; }
    View view(unsigned long long now = 0) const;
    View presentation(unsigned long long now) const;
    bool transitioning(unsigned long long now) const;
    std::string message;
    float mx = -1, my = -1;

  private:
    struct Target {
        enum Kind { none, row, action, tab, minus, plus, scrollbar, inline_slider, choice_prev, choice_next } kind = none;
        int first = 0, index = 0;
        std::string id;
        Footer footer = Footer::rows;
        bool operator==(const Target &) const = default;
    } pressed;
    Target hit(float, float, unsigned long long now) const;
    void focus(const Target &);
    struct Row {
        std::string label, id, value;
        bool restart;
        std::string controller;
    };
    struct Rows {
        std::vector<Row> generated;
        const std::vector<Row>* snapshot=nullptr;
        const auto& items() const {return snapshot ? *snapshot : generated;}
        size_t size() const {return items().size();}
        bool empty() const {return items().empty();}
        const Row& operator[](size_t i) const {return items()[i];}
    };
    Rows rows() const;
    void refresh_local_files();
    static constexpr int local_list = 10, local_confirm = 11;
    std::vector<Row> local_rows;
    std::string local_path;
    LocalMove local_move;
    int local_index=0;
    const std::string &setting(const Field &) const;
    std::string display(const Field &,const std::string &) const;
    int first_visible(int total) const;
    void select_row(int next,int total);
    std::vector<std::string> categories(bool advanced_only) const;
    void select_tab(const std::string &, int);
    AudioPath audio_path() const { return opened_audio; }
    bool show_field(const Field &, Tier) const;
    bool preset_active() const;
    // Button names for the bindings: the xbox / dualsense preset's own (1 / 0), else -1 (the
    // controller in use), so a preset's rows read the way that preset is described.
    int binding_names() const;
    bool binding_xbox() const;
    void reload_after(const Field &);
    void start_edit(const Field &, int);
    void go(int, int selected = 0);
    void save();
    const Field *inline_field(bool require_focus=true) const;
    std::string numeric_value(const Field &) const;
    void write_inline(const Field &, const std::string &);
    struct SwitchMotion { unsigned long long at; float from; };
    std::map<const Field*, SwitchMotion> switches;
    float switch_position(const Field &, bool on, unsigned long long now) const;
    const Field *pending_slider=nullptr, *failed_inline=nullptr;
    std::string inline_error;
    unsigned long long slider_due=0;
    std::string pending_value, drag_value;
    bool stepper_editor() const;
    void adjust_number(int);
    bool default_action() const;
    void activate_footer(Footer);
    unsigned long long opened_at = 0, page_at = 0;
    View leaving;
    unsigned generation=0;
    int page = 0, index = 0, category_index = 0, field_index = 0, character = 0;
    int editor_parent = 4, binding_index = 0, link_index = 0;
    Footer footer = Footer::rows;
    int top_row = 0; // viewport, independent of the focused row
    bool dragging = false;
    bool loaded = false, capture = false, replace_input = true, fine = false;
    bool advanced = false, specific_genre = false;
    AudioPath opened_audio = AudioPath::game;
    bool opened_without_spotify_capture = false;
    bool opened_without_apple_capture = false;
    std::string group, url, linkname, draft, original;
    std::string binding_title, binding_key, binding_pad;
    const Field *spec = nullptr;
    std::map<std::string, std::string> data;
};
} // namespace fm::menu
