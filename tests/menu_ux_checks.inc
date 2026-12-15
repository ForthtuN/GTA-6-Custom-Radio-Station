#include "../src/menu_draw.hpp"
#include "../src/menu_surface.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string_view>

static bool focus_row(Menu &m, const std::string &name) {
    m.move(-1000);
    for (;;) {
        auto v = m.view();
        auto it = std::find(v.rows.begin(), v.rows.end(), name);
        if (it != v.rows.end()) {
            m.move((int)(it - v.rows.begin()) - (v.selected - v.first));
            return true;
        }
        if (v.first + page_size >= v.total)
            return false;
        m.move(page_size);
    }
}
static bool select_category(Menu &m,std::string_view group) {
    const auto v=m.view();
    for (int i=0;i<(int)v.tabs.size();++i) {
        if (v.tabs[i]!=group) continue;
        const auto a=tab_area(i,v.tabs);
        m.click(a.x+.015f,a.y+.012f);
        return m.view().title==group;
    }
    return false;
}
static bool open_advanced(Menu &m) {
    return select_category(m,"Advanced settings");
}
static bool browse_settings(Menu &m,std::string_view group,bool advanced=false) {
    m.open();
    if (!advanced) return select_category(m,group);
    if (!open_advanced(m) || !focus_row(m,std::string(group))) return false;
    m.choose();
    return m.view().title==group;
}
static int direct_settings_flow() {
    Menu m;
    bool xbox=false;
    int opened=0, added=0, removed=0, retried=0, scanned=0, deleted=0;
    bool fail_delete=true;
    const std::string track="Nested\\First song.flac";
    m.act.local_files=[&]{++scanned;return deleted ? std::vector<std::pair<std::string,std::string>>{} :
        std::vector<std::pair<std::string,std::string>>{{track,"First song.flac"}};};
    m.act.prepare_local_move=[&](const std::string& path)->LocalMove {
        if (path!=track) return {};
        return [&]() -> std::string {
            if (fail_delete) return "Could not move the file.";
            ++deleted; return {};
        };
    };
    m.act.link_status=[&](const auto &){return retried ? "Checking" : "Failed";};
    m.act.retry=[&](const auto &){++retried;return "Checking again";};
    m.act.load=[](auto &){return true;};
    m.act.folder=[&]{++opened; return "Opened";};
    m.act.links=[] { return std::vector<std::pair<std::string,std::string>>{{"https://youtu.be/example","Example"}}; };
    m.act.add=[&]{++added; return "Added";};
    m.act.remove=[&](const auto &){++removed; return "Removed";};
    m.act.xbox_prompts=[&]{return xbox;};
    auto painted=[&](const std::string &token,float lo,float hi) {
        bool shown=false;
        paint(m.view(),[](auto...){},[&](float,float y,const std::string& text,unsigned,Face){
            shown|=text.find(token)!=std::string::npos && y>=lo && y<=hi;
        });
        return shown;
    };
    auto glyph=[&](const char *key,Face face,float lo,float hi) {
        bool shown=false;
        paint(m.view(),[](auto...){},[&](float,float y,const std::string& text,unsigned,Face f){
            shown|=y>=lo && y<=hi && f==face && text==key && prompt_file(f,text)!=nullptr;
        }); return shown;
    };
    m.open();
    T(m.view().title=="Playback & volume" && m.view().active_tab==0 && m.view().tabs.size()==6);
    T(glyph("L1",Face::prompt_ps,tabs_y,.11f) && glyph("R1",Face::prompt_ps,tabs_y,.11f));
    T(glyph("Cross",Face::prompt_ps,footer_y,1) && glyph("Circle",Face::prompt_ps,footer_y,1));
    T(painted("FortuN Enhanced Radio",0,tabs_y));
    T(glyph("Square",Face::prompt_ps,hint_y,1));
    int restore_hints=0;
    paint(m.view(),[](auto...){},[&](float x,float y,const std::string& text,unsigned,Face f){
        if(!slider_default_button.contains(x,y))return;
        if((f==Face::prompt_key && text=="R") || (f==Face::prompt_ps && text=="Square") ||
           (f==Face::small && text=="Restore default"))++restore_hints;
    });
    T(restore_hints==3 && slider_default_button.x<.45f);
    T(glyph("WASD",Face::prompt_key,footer_y,1) && glyph("Esc",Face::prompt_key,footer_y,1));
    T(glyph("Enter",Face::prompt_key,footer_y,1) && glyph("Tab",Face::prompt_key,footer_y,1));
    T(!painted("< Back",footer_y,1) && !painted("Close",footer_y,1));
    xbox=true;
    T(glyph("X",Face::prompt_xbox,hint_y,1));
    T(glyph("LB",Face::prompt_xbox,tabs_y,.11f) && glyph("RB",Face::prompt_xbox,tabs_y,.11f));
    T(glyph("A",Face::prompt_xbox,footer_y,1) && glyph("B",Face::prompt_xbox,footer_y,1) && !painted("Circle",footer_y,1));
    T(prompt_file(Face::prompt_ps,"Create")==nullptr && prompt_file(Face::prompt_key,"B")==nullptr);
    m.switch_tab(1);
    T(m.view().title=="Music sources" && focus_row(m,"Local Files"));
    m.choose(); T(m.view().title=="Local Files" && scanned==1);
    m.choose(); T(opened==1 && m.view().title=="Local Files");
    T(focus_row(m,"Refresh list"));m.choose();T(scanned==2);
    T(focus_row(m,"First song.flac") && m.view().detail==track);m.choose();
    T(m.view().title=="Delete local file?" && m.view().detail==track && m.view().selected==0);
    m.choose();T(m.view().title=="Local Files" && deleted==0 && scanned==2);
    m.choose();m.move(1);m.choose();T(m.view().title=="Local Files" && deleted==0 && m.message=="Could not move the file.");
    fail_delete=false;m.choose();m.move(1);m.choose();T(m.view().title=="Local Files" && deleted==1 && scanned==4);
    T(m.view().note=="No playable files found in the music folder.");
    m.back(); T(m.view().title=="Music sources");
    T(focus_row(m,"YouTube Links"));
    T(m.view().note.find("public or unlisted")!=std::string::npos);
    m.choose();
    T(m.view().note.find("Private links")!=std::string::npos);
    T(m.view().title=="YouTube Links" && glyph("B",Face::prompt_xbox,footer_y,1));
    m.choose(); T(added==1);
    T(focus_row(m,"Example")); m.choose();
    T(focus_row(m,"Retry link")); m.choose(); T(retried==1 && m.view().values.back()=="Checking");
    m.choose(); T(!focus_row(m,"Retry link")); T(focus_row(m,"Keep link"));
    m.choose(); T(removed==0); // confirmation starts on Keep link
    T(focus_row(m,"Example")); m.choose();
    T(focus_row(m,"Remove link")); m.choose();
    T(removed==1);
    m.back(); T(m.view().title=="Music sources");
    T(select_category(m,"Controls") && focus_row(m,"Play / pause"));
    m.choose(); T(focus_row(m,"Controller")); m.choose();
    T(m.capturing() && glyph("RMB",Face::prompt_key,footer_y,1) && glyph("Esc",Face::prompt_key,footer_y,1) && !glyph("B",Face::prompt_xbox,footer_y,1));
    m.back(); T(!m.capturing());
    m.back(); m.back(); m.back(); T(!m.visible());
    std::cout << "Direct Settings, Sources actions, permanent hints and adaptive Xbox/PlayStation prompts passed.\n";
    return 0;
}
static int inline_slider_flow() {
    Menu m;
    int writes=0;
    std::string saved="75";
    bool fail=false;
    m.act.load=[](auto &data){data["volume"]="75"; return true;};
    m.act.save=[&](const Field &f,const auto &before,const auto &after) -> std::string {
        if (fail || f.key!="volume" || before!=saved) return "Test save denied.";
        ++writes; saved=after; return {};
    };
    m.open();
    T(focus_row(m,"Volume") && m.adjusting_slider());
    m.choose(); // Enter/Cross don't open a second screen for a percentage slider.
    T(!m.editing() && m.view().values[0]=="75%");
    m.change(-1); m.change(-1); m.change(1);
    T(!m.editing() && m.view().values[0]=="74%" && writes==0);
    m.flush_slider(1);
    T(writes==0);
    m.flush_slider();
    T(writes==1 && saved=="74");
    const auto row=row_area(0,true);
    const float y=row.y+row.h/2, lo=inline_min, hi=inline_max;
    m.pointer_down(lo,y);
    T(m.view().values[0]=="0%" && !m.adjusting_slider() && writes==1);
    m.hover(hi,y);
    T(m.view().values[0]=="100%" && writes==1);
    m.cancel_drag(); m.pointer_up(hi,y);
    T(m.view().values[0]=="74%" && writes==1);
    m.pointer_down(lo,y); m.pointer_up((lo+hi)/2,y);
    T(!m.editing() && m.view().values[0]=="50%" && writes==2);
    m.click(.031f,y);
    T(!m.editing() && writes==2); // a row label is not a slider position
    fail=true; m.change(1); m.flush_slider();
    T(!m.editing() && m.view().values[0]=="50%" && writes==2 && m.message=="Volume: Test save denied.");
    fail=false; m.change(1);
    m.click(slider_default_button.x+.02f,slider_default_button.y+.02f);
    T(!m.editing() && m.view().values[0]=="90%" && saved=="90" && writes==3);
    m.move(-1); // Up at the top reaches Restore default
    T(m.view().footer==Footer::inline_reset);
    m.choose(); T(m.adjusting_slider() && writes==3);
    m.change(1); m.back();
    T(saved=="91" && writes==4);
    std::cout << "Inline slider: row adjustment, batched key/pad save, drag release, capture loss and failed-save recovery passed.\n";
    return 0;
}
static int wheel_flow() {
    Menu m; int saves=0;
    std::map<std::string,std::string> values{{"volume","71"},{"shuffle","0"},{"now_playing","1"}};
    m.act.load=[&](auto& data){data=values;return true;};
    m.act.save=[&](const Field& f,const auto&,const auto& after)->std::string{
        ++saves;values[f.key]=after;return {};
    };
    m.open();
    m.wheel(1,list_x+.02f,row_y+.02f);
    T(m.view().selected==1 && !saves);
    m.wheel(-1,.383f,row_y+.02f,0,false); // stale packet cannot mutate settings
    T(m.view().selected==0 && !saves && m.view().values[0]=="71%");
    m.wheel(-2,.383f,row_y+.02f);m.wheel(1,.383f,row_y+.02f);
    T(!saves && m.view().values[0]=="72%");
    m.flush_slider();T(saves==1 && values["volume"]=="72");
    auto y=row_area(2,true).y+.02f;
    m.wheel(-3,.47f,y);m.wheel(-2,.47f,y);
    T(saves==2 && values["shuffle"]=="1" && m.view().selected==2);
    m.wheel(1,.42f,y);T(saves==3 && values["shuffle"]=="0");
    T(select_category(m,"Wheel & appearance") && focus_row(m,"Now Playing"));
    auto v=m.view();y=row_area(v.selected-v.first).y+.02f;
    m.wheel(-1,.46f,y);T(values["now_playing"]=="2");
    m.wheel(2,.46f,y);T(values["now_playing"]=="0" && saves==5);
    T(select_category(m,"Controls"));
    m.wheel(1,.455f,row_y+.02f);T(m.view().first==1 && !m.capturing() && saves==5);
    std::cout<<"Wheel: label scroll, stale input, slider batching, directional on/off, cycling and bindings passed.\n";
    return 0;
}
static int footer_and_slider_flow() {
    Menu m;
    int writes = 0;
    std::string saved;
    m.act.load = [](auto &) { return true; };
    m.act.save = [&](const Field &, const auto &, const auto &after) -> std::string {
        ++writes;
        saved = after;
        return {};
    };
    m.open();
    auto focus_mark = [&](Area expected) {
        int marks = 0;
        bool right = false;
        paint(m.view(), [&](float x, float y, float w, float h, unsigned color,Shape shape) {
            if ((color==focus_fill && h==.040f) || (shape==Shape::selected && y>=row_y)) {
                ++marks;
                right |= x == expected.x && y == expected.y && h == expected.h;
            }
        }, [](auto...) {});
        return marks == 1 && right;
    };
    T(select_category(m,"World radios"));
    T(focus_row(m, "Genre filter")); m.choose();
    T(focus_row(m, "Specific genre...")); m.choose();
    m.move(-1);
    T(m.view().selected==0 && focus_mark(row_area(0)));
    for(int i=1;i<=page_size+2;++i){
        m.move(1);
        T(m.view().selected==i && m.view().first==std::max(0,i-page_size+1));
        T(focus_mark(row_area(i-m.view().first)) && writes==0);
    }
    m.move(-1);
    T(m.view().first==3 && focus_mark(row_area(6)));
    m.move(-1000);
    m.move(page_size-1);m.change(1);
    T(m.view().selected==page_size && m.view().first==1 && focus_mark(row_area(7)));
    m.move(-1000);m.wheel(1,.03f,row_y+.02f);
    T(m.view().first==1 && m.view().selected==1 && focus_mark(row_area(0)));
    m.wheel(-1,.03f,row_y+.02f);
    T(m.view().first==0 && m.view().selected==0 && writes==0);
    m.back(); // cancellation is a shortcut, not a focusable footer action
    T(focus_row(m, "Any taste") && focus_row(m, "Off") && focus_row(m, "Specific genre..."));
    m.back();
    T(!m.editing() && writes == 0);
    T(focus_row(m,"Custom Radio chance") && m.adjusting_slider());
    m.change(27);
    T(!m.editing() && m.view().values[m.view().selected-m.view().first]=="37%" && writes==0);
    m.flush_slider();
    T(writes==1 && saved=="37" && m.message.find("restart")==std::string::npos);
    // Old Back coordinates do nothing; right-click/Escape/controller Back uses Menu::back().
    const auto a=slider_default_button;
    m.pointer_down(a.x+.01f,a.y+.01f);
    m.pointer_up(.97f,footer_y+.018f);
    T(m.view().title=="World radios" && writes==1);
    m.pointer_down(a.x+.01f,a.y+.01f); m.cancel_drag();
    m.pointer_up(a.x+.01f,a.y+.01f);
    T(m.view().title=="World radios" && writes==1);
    m.click(.97f,footer_y+.018f);
    T(m.view().title=="World radios" && writes==1);
    m.back(); T(!m.visible());
    std::cout << "Footer focus: continuous controller scrolling, visible focus and mouse release/capture passed.\n";
    return 0;
}
static int settings_flow() {
    Menu m;
    std::map<std::string, std::string> disk{{"volume", "92"}, {"level_mode", "TRACK"}};
    std::string failure;
    int saves = 0;
    m.act.load = [&](auto &data) {
        data = disk;
        return true;
    };
    m.act.save = [&](const Field &f, auto &before, auto &after) -> std::string {
        if (!failure.empty())
            return failure;
        if ((disk.count(f.key) ? disk[f.key] : f.def) != before)
            return "Conflict";
        ++saves;
        disk[f.key] = after;
        return {};
    };
    m.act.paste = [] { return "Text from clipboard"; };
    auto painted = [&](const std::string &t) {
        bool found = false;
        paint(m.view(), [](auto...) {}, [&](float, float, const std::string &s, unsigned) { found |= s == t; });
        return found;
    };
    auto click_row = [&](int i) { m.click(.37f, row_y + (i + .5f) * row_h); };
    m.open();
    T(m.view().title=="Playback & volume");
    const auto hover_row=row_area(2,true);
    m.hover(.31f,hover_row.y+.02f);
    T(m.view().selected==2);
    m.move(-1);
    m.hover(.31f,hover_row.y+.02f);
    T(m.view().selected==1);
    auto paint_cursor = [&](bool native) {
        auto v = m.view();
        v.system_cursor = native;
        bool drew_dot = false;
        paint(v, [&](float, float, float, float, unsigned color) { drew_dot |= color == cursor_color; }, [](auto...) {});
        return drew_dot;
    };
    T(paint_cursor(false) && !paint_cursor(true));
    T(focus_row(m, "Shuffle"));
    T(painted("On")); // visible beside the label, before opening an editor
    int pos = m.view().selected;
    m.choose();
    T(!m.editing() && saves == 1 && disk["shuffle"] == "0" && painted("Off"));
    T(m.view().selected == pos);
    failure = "Storage is read-only";
    m.choose();
    T(m.message == "Shuffle: "+failure && saves == 1 && painted("Off") && m.view().selected == pos);
    failure.clear();
    T(focus_row(m, "Volume") && painted("92%"));
    pos = m.view().selected;
    m.change(1);
    m.change(1);
    T(!m.editing() && disk["volume"] == "92" && painted("94%"));
    m.flush_slider();
    T(!m.editing() && disk["volume"] == "94" && m.view().selected == pos);
    // Click the exact +/- buttons returned by paint, not memorised coordinates.
    auto step_button = [&](const std::string &label) {
        float x = -1, y = -1;
        paint(
            m.view(), [](auto...) {},
            [&](float left, float top, const std::string &s, unsigned) {
                if (s == label) {
                    x = left + .002f;
                    y = top + .003f;
                }
            });
        if (x < 0)
            return false;
        m.click(x, y);
        return true;
    };
    T(!focus_row(m, "Station activation mode"));
    T(!focus_row(m, "Silence the original station"));
    T(open_advanced(m));
    T(focus_row(m, "Playback & volume")); m.choose();
    T(focus_row(m, "Loudness mode") && m.view().note.find("next track")!=std::string::npos);
    m.choose();
    T(painted("Per track") && painted("Per album"));
    T(m.view().selected == 0);
    m.move(1);
    m.back();
    T(disk["level_mode"] == "TRACK");
    m.choose();
    click_row(1);
    T(!m.editing() && disk["level_mode"] == "album" && m.message.find("restart") == std::string::npos);
    m.back();
    T(focus_row(m, "Music sources"));
    m.choose();
    T(focus_row(m, "YouTube cache size"));
    const auto cache_row=m.view().selected-m.view().first;
    T(!m.adjusting_slider() && m.view().widgets[cache_row].kind!=Widget::slider);
    m.choose();
    T(m.view().rows==std::vector<std::string>({"Off","1 GiB","2 GiB","4 GiB","8 GiB","16 GiB","Custom..."}));
    T(m.view().selected==2 && !m.view().stepper);
    T(focus_row(m,"Custom...")); m.choose();
    T(m.view().stepper && m.view().footer == Footer::rows);
    m.move(-1);
    T(m.view().footer == Footer::minus);
    auto painted_focus = [&](Area expected) {
        bool focused = false;
        paint(m.view(), [&](float x,float y,float,float,unsigned color) {
            if (x == expected.x && y == expected.y && color == focus_fill) focused = true;
        }, [](auto...) {});
        return focused;
    };
    T(painted_focus(minus_button));
    m.choose();
    T(m.view().footer == Footer::minus && painted("1792 MiB"));
    m.change(1);
    T(m.view().footer == Footer::plus && painted_focus(plus_button));
    m.choose();
    T(m.view().footer == Footer::plus && painted("2048 MiB") && !disk.count("youtube_cache_mb"));
    m.move(1);
    T(m.view().footer == Footer::rows && m.view().selected == 0);
    T(step_button("+") && painted("2304 MiB"));
    T(focus_row(m, "Step size"));
    m.choose();
    T(step_button("+") && painted("2305 MiB"));
    m.choose();
    T(disk["youtube_cache_mb"] == "2305");
    m.choose();
    T(m.view().selected==6 && m.view().values[6]=="2305 MiB"); m.choose();
    m.type("4097");
    m.choose();
    T(!m.editing() && disk["youtube_cache_mb"] == "4097");
    m.choose(); m.choose(); m.type("3000"); m.back(); // cancel exact entry
    T(!m.editing() && m.view().rows.size()==7 && m.view().selected==6 && disk["youtube_cache_mb"]=="4097");
    T(focus_row(m,"Off")); m.choose(); T(disk["youtube_cache_mb"]=="0");
    m.back(); // Advanced categories
    T(m.view().title=="Advanced settings"); // hub is already a regular tab
    T(select_category(m,"World radios"));
    T(focus_row(m, "Genre filter"));
    m.choose();
    T(focus_row(m, "Specific genre..."));
    m.choose();
    T(!painted("Next page") && !painted("Previous page"));
    m.click(.86f,footer_y+.01f);T(m.view().first==0);
    m.move(page_size);
    T(m.view().first==1 && m.view().selected==page_size && !painted("Previous page"));
    T(focus_row(m, "Classic rock"));
    m.choose();
    T(disk["world_genre"] == "classic_rock");
    T(!focus_row(m, "Custom Radio chance"));
    T(focus_row(m, "Genre filter")); m.choose();
    T(focus_row(m, "Any taste")); m.choose();
    T(disk["world_genre"] == "any" && focus_row(m, "Custom Radio chance"));
    T(select_category(m,"Controls"));
    T(focus_row(m, "Play / pause"));
    {
        const auto v = m.view();
        const size_t slot = v.selected - v.first;
        T(v.paired_controls && painted("Keyboard") && painted("Controller"));
        T(v.values.at(slot) == "PAUSE" && v.controller_values.at(slot) == "Unassigned");
    }
    pos = m.view().selected;
    m.choose();
    T(focus_row(m, "Keyboard") && focus_row(m, "Controller"));
    T(focus_row(m, "Keyboard"));
    m.choose();
    T(m.capturing() && painted("Esc or right-click: stop recording without changing the shortcut."));
    m.back();
    T(m.editing() && !m.capturing() && !disk.count("key_pause"));
    T(focus_row(m, "Record again"));
    m.choose();
    m.captured("F7");
    T(m.editing() && !m.capturing() && painted("F7"));
    m.choose();
    T(!m.editing() && disk["key_pause"] == "F7" && !disk.count("pad_pause"));
    T(focus_row(m, "Keyboard"));
    m.choose();
    m.back(); // stop recording without leaving the editor
    m.click(editor_default_button.x + .01f, editor_default_button.y + .01f);
    T(m.editing() && painted("PAUSE") && disk["key_pause"] == "F7");
    T(focus_row(m, "Unassign"));
    m.choose();
    T(m.editing() && painted("Unassigned") && disk["key_pause"] == "F7");
    m.back();
    T(focus_row(m, "Keyboard"));
    m.back();
    T(m.view().title == "Controls" && m.view().selected == pos);
    T(select_category(m,"Wheel & appearance"));
    T(focus_row(m, "Station name"));
    m.choose();
    m.type("FM\xc3\xa9");
    m.erase();
    m.choose();
    T(disk["station_name"] == "FM");
    m.choose();
    T(focus_row(m, "On-screen keyboard"));
    m.change(-1); // Space -> Backspace
    m.choose();
    T(painted("F"));
    m.change(-1); // Backspace -> Clear
    m.choose();
    T(focus_row(m, "Save"));
    m.choose();
    T(m.editing() && !m.message.empty() && disk["station_name"] == "FM");
    m.back(); // Esc / Circle or right-click discards the unsaved draft
    T(!m.editing() && disk["station_name"] == "FM");
    m.choose();
    T(focus_row(m, "Paste text"));
    m.choose();
    T(focus_row(m, "On-screen keyboard"));
    m.change(1); // Space -> A
    m.choose();
    T(painted("Text from clipboardA"));
    T(focus_row(m, "Save"));
    m.choose();
    T(!m.editing() && disk["station_name"] == "Text from clipboardA");
    std::cout << "Settings UX: visible values, toggles, choice picker, exact entry, non-percent steppers, text entry, "
                 "shortcut capture/reset/unassign, restart feedback, position, cancel and failed-save retry passed.\n";
    return 0;
}

static int setting_description_flow() {
    Menu m;
    m.act.load = [](auto &) { return true; };
    m.act.save = [](const Field &, const auto &, const auto &) -> std::string {
        throw std::logic_error("Reading a description must never save settings.");
    };
    auto draws = [&](std::string_view expected) {
        std::string description;
        paint(m.view(), [](auto...) {}, [&](float x, float y, const std::string &s, unsigned) {
            if (x == info_x && y > info_heading_y && y < .66f) {
                if (!description.empty()) description += " ";
                description += s;
            }
        });
        return description.starts_with(expected);
    };
    auto browse = [&](const char *g,bool adv=false){return browse_settings(m,g,adv);};
    T(browse("Playback & volume"));
    T(focus_row(m, "Volume"));
    T(draws("Adjust the volume of Custom Radio. With game audio, a built-in station at 100% is about as loud as Custom Radio at 90%. This varies by song. Default: 90%."));
    m.move(1);
    T(draws("Adjust the volume of built-in stations only."));
    T(m.view().defaults=="Default: 100%." && m.view().note.find("Media slider")!=std::string::npos);
    m.hover(.25f, row_area(0).y + .01f);
    T(draws("Adjust the volume of Custom Radio."));
    m.choose();
    T(!m.editing() && draws("Adjust the volume of Custom Radio."));

    T(browse("World radios"));
    T(focus_row(m, "Genre filter")); m.choose();
    T(focus_row(m, "Specific genre...")); m.choose();
    T(draws("Choose which cars and places can play Custom Radio."));
    std::vector<std::string> lines;
    paint(m.view(),[](auto...){},[&](float x,float y,const std::string &text,unsigned){
        if(x==info_x && y>info_heading_y)lines.push_back(text);
    });
    for(const auto& line:lines)T(line.find('\n')==std::string::npos);
    T(std::find(lines.begin(),lines.end(),"Off: Only you can tune in.")!=lines.end());

    T(browse("Controls"));
    T(focus_row(m, "Play / pause"));
    T(draws("Pause or resume playback while tuned to Custom Radio."));
    T(m.view().defaults=="Default: keyboard PAUSE. controller Unassigned.");
    m.choose(); T(focus_row(m, "Controller"));
    T(draws("Pause or resume playback while tuned to Custom Radio."));
    m.choose();
    T(m.capturing() && draws("Pause or resume playback while tuned to Custom Radio."));
    T(m.view().defaults=="Default: Unassigned.");

    T(browse("Music sources", true));
    T(focus_row(m, "YouTube cache size"));
    T(draws("Set how much disk space YouTube can use to save music."));
    m.choose();
    T(!m.view().stepper && m.view().defaults=="Default: 2 GiB.");
    T(focus_row(m,"Custom...")); m.choose();
    T(m.view().stepper && draws("Set how much disk space YouTube can use to save music."));
    T(m.view().defaults=="Default: 2048 MiB." && m.view().note.find("Set to 0")!=std::string::npos);
    std::cout << "Setting descriptions, documented calibration and defaults render on focus and during editing.\n";
    return 0;
}

static int stock_settings_layout() {
    Menu m;
    m.act.load = [](auto &) { return true; };
    m.open();
    T(focus_row(m, "Volume"));
    bool full_screen = false, left_list = false, right_help = false;
    paint(m.view(), [&](float x, float y, float w, float h, unsigned) {
        full_screen |= x == 0 && y == 0 && w == 1 && h == 1;
    }, [&](float x, float y, const std::string &s, unsigned) {
        left_list |= s == "Volume" && x < .55f && y >= row_y;
        right_help |= s.starts_with("Adjust the volume of Custom Radio") && x > .55f;
    });
    T(full_screen && left_list && right_help);
    const auto before = m.view();
    const auto hidden_row = row_area(2,before.volume_sections,before.first);
    m.pointer_down(hidden_row.x+.02f,hidden_row.y+.02f,before.page_at+10);
    m.pointer_up(hidden_row.x+.02f,hidden_row.y+.02f,before.page_at+500);
    T(m.view().selected == before.selected && m.view().title == before.title);
    T(fit_text("WWWWWWWWWWWW",10,[](const auto &s){return (float)s.size();})=="WWWWWWW...");
    T(m.view().active_tab == 0 && m.view().tabs.size() == 6);
    const auto tabs=m.view().tabs;
    T(tab_area(2,tabs).w<tab_area(3,tabs).w && tab_area(6,tabs).x<info_x);
    int centered=0;
    paint(m.view(),[](auto...){},[&](float x,float y,const std::string &text,unsigned c,Face face){
        if(face!=Face::tab || centered>=int(tabs.size()))return;
        const auto area=tab_area(centered,tabs);
        if(text==short_tab(tabs[centered]) && x==area.x+area.w/2 && y==area.y+area.h/2 &&
           c==(centered ? stock::label_off : stock::label_on))++centered;
    });
    T(centered==6);
    for(int i=1;i<=6;++i) {
        const int slot=i%6;
        const auto a=tab_area(slot,tabs);
        m.click(a.x+a.w/2,a.y+a.h/2);
        T(m.view().title==tabs[slot]);
    }
    std::cout<<"Decoded Settings: six centered content-width tabs with matching mouse targets.\n";
    auto a = tab_area(1);
    m.hover(a.x + .01f, a.y + .01f);
    T(m.view().title == "Playback & volume");
    m.click(a.x + .01f, a.y + .01f);
    T(m.view().active_tab == 1 && m.view().title == "Music sources" && m.view().selected == 0);
    T(m.switch_tab(-1) && m.view().title == "Playback & volume");
    T(m.switch_tab(-1) && m.view().title == "Advanced settings");
    m.back();
    T(!m.visible() && !m.switch_tab(1));
    m.open();

    T(stock_gradient(1, 0) == gradient[0] && stock_gradient(0, 1) == gradient[3]);
    T(row_offset(0) < 0 && row_offset(1) == 0);
    View v = m.view();
    int rows_drawn_early = 0, rows_drawn_later = 0, ops = 0;
    auto row = [&](float x, float y) { return x == list_x+row_inset && y >= row_y && y < .74f; };
    paint(v, [](auto...) {}, [&](float x, float y, const std::string &, unsigned) {
        rows_drawn_early += row(x,y);
    }, {300, row_delay+1});
    paint(v, [&](auto...) { ++ops; }, [&](float x, float y, const std::string &, unsigned) {
        rows_drawn_later += row(x,y); ++ops;
    });
    T(rows_drawn_early == 1 && rows_drawn_later == v.total && ops <= fm::surface::draw_capacity);
    std::cout << "Stock Settings: full-screen gradient, two columns, clickable tabs, staggered rows and shared hit areas.\n";
    return 0;
}

static int stock_reference_geometry() {
    T(list_x < .019f && title_y < .035f && tabs_y < .075f);
    T(info_x > .608f && info_x < .622f && info_heading_y < .184f);
    T(stock_gradient(1,0) == 0x915187ff && stock_gradient(0,1) == 0x432b4fff);
    Menu m;
    int changes=0;
    m.act.load=[](auto &data) { data["volume"]="71"; data["shuffle"]="0"; return true; };
    m.act.save=[&](const Field &f,const auto &before,const auto &after) -> std::string {
        if(f.key=="shuffle" && before=="0" && after=="1") { ++changes; return {}; }
        return "Unexpected write";
    };
    m.open();
    T(m.view().volume_sections && m.view().widgets[0].kind==Widget::slider);
    T(std::abs(m.view().widgets[0].position-.71f)<.001f && m.view().widgets[2].kind==Widget::toggle_off);
    auto toggle=row_area(2,true);
    T(toggle.y>row_area(2,false).y+.06f);
    m.move(2);
    const auto page_before=m.view();
    while (GetTickCount64()==page_before.page_at) Sleep(1); // Distinguish a replay on coarse Windows clocks.
    const auto toggle_before=GetTickCount64();
    m.click(.47f,toggle.y+.022f);
    T(changes==1 && m.view().widgets[2].kind==Widget::toggle_on);
    T(m.view().page_at==page_before.page_at && m.view().selected==page_before.selected);
    const auto toggle_after=GetTickCount64();
    const auto first=m.presentation(1), last=m.presentation(toggle_after+500);
    T(first.widgets[2].position==0.f && last.widgets[2].position==1.f);
    auto settled=first;
    settled.widgets[2].position=1.f;
    T(settled==last); // Every other part of the page remains stationary during the glide.
    bool saw_motion=false;
    for(auto t=toggle_before;t<=toggle_after+180;++t) {
        const float pos=m.presentation(t).widgets[2].position;
        if (pos>0.f && pos<1.f) { saw_motion=true; break; }
    }
    T(saw_motion);
    m.choose(); // rejected write must not animate towards Off
    T(changes==1 && m.message=="Shuffle: Unexpected write" && m.presentation(toggle_after+500).widgets[2].position==1.f);
    m.act.save=[](auto&&...) -> std::string { return {}; };
    const auto before_reverse=GetTickCount64();
    const auto min_start=m.presentation(before_reverse).widgets[2].position;
    m.choose();
    const auto after_reverse=GetTickCount64();
    // A rapid reversal starts somewhere on the outgoing curve, not at the opposite stop.
    const auto max_start=std::min(1.f,float(after_reverse-toggle_before)/150.f);
    const auto reversed=m.presentation(1).widgets[2].position;
    T(reversed>=min_start && reversed<=quad_out(max_start)+.0001f);
    T(m.presentation(after_reverse+500).widgets[2].position==0.f && m.view().page_at==page_before.page_at);
    std::cout << "Toggle motion: stationary page, per-switch glide, reversal and failed-save recovery passed.\n";
    bool selected=false, switch_ink=false, pink=false, heading=false;
    int tab_shapes=0, ops=0;
    paint(m.view(),[&](float x,float y,float,float,unsigned c,Shape shape) {
        ++ops;
        selected |= shape==Shape::selected && x==toggle.x && y==toggle.y && c==focus_fill;
        tab_shapes += shape==Shape::tab || shape==Shape::active_tab;
        pink |= c==accent && x>.34f && y<.38f;
    },[&](float x,float,const std::string &text,unsigned c,Face face) {
        ++ops;
        switch_ink |= x<.55f && text=="Shuffle" && c==focus_ink;
        heading |= text=="FortuN Enhanced Radio" && face==Face::heading;
    });
    T(selected && switch_ink && heading && tab_shapes==6 && ops<=fm::surface::draw_capacity);
    m.move(-100);
    paint(m.view(),[&](float x,float y,float,float,unsigned c,Shape) {
        pink |= c==accent && x>.34f && y<.38f;
    },[](auto...){});
    T(pink);
    T(select_category(m,"Controls") && m.view().total>page_size);
    m.click(list_scrollbar.x+.004f,list_scrollbar.y+list_scrollbar.h*.99f);
    T(m.view().first==m.view().total-page_size && m.view().selected==m.view().total-1 && changes==1);
    std::cout << "Stock reference: compact header, slanted tabs, white selection, inline widgets and clickable scroll track verified.\n";
    return 0;
}
template<class MenuType> static int stock_exit_flow() {
    MenuType m;
    if constexpr (requires { m.presentation(0); m.transitioning(0); m.dismiss(); }) {
        m.act.load = [](auto &) { return true; };
        m.open();
        T(m.switch_tab(1));
        const auto fading = m.presentation(GetTickCount64());
        T(fading.title == "Playback & volume" && fading.exit_at && !fading.exit_scene);
        T(m.transitioning(fading.exit_at + tab_exit_ms-1));
        T(!m.transitioning(fading.exit_at + tab_exit_ms));
        const auto arrived = m.presentation(fading.exit_at + tab_exit_ms);
        T(arrived.title == "Music sources" && arrived.page_at == fading.exit_at + tab_exit_ms);
        const auto midpoint = stock_motion(fading.exit_at+100,fading.opened_at,fading.page_at,fading.exit_at);
        T(midpoint.exit_alpha == 128);
        T(midpoint.page == stock_motion(fading.exit_at,fading.opened_at,fading.page_at,fading.exit_at).page);
        unsigned before_color=0, exit_color=0;
        auto color_of_volume = [&](unsigned &target) {
            return [&](float x,float,const std::string &s,unsigned c) {
                if (x < info_x && s=="Volume") target=c;
            };
        };
        paint(fading,[](auto...) {},color_of_volume(before_color),{300,500,255});
        paint(fading,[](auto...) {},color_of_volume(exit_color),{300,500,128});
        T(before_color == focus_ink && exit_color != before_color && exit_color);
        m.dismiss();
        const auto closing = m.presentation(GetTickCount64());
        T(!m.visible() && closing.visible && closing.exit_scene);
        T(m.transitioning(closing.exit_at+199) && !m.presentation(closing.exit_at+200).visible);
        m.open(); m.dismiss(); m.close();
        T(!m.presentation(GetTickCount64()).visible);
    } else {
        T(false && "Stock exit must keep outgoing content for the duration of the fade.");
    }
    std::cout << "Stock exit: 100 ms outgoing tab, 200 ms dismissal, frozen frame, and immediate abort verified.\n";
    return 0;
}
static int organized_settings_flow() {
    Menu m;
    AudioPath audio = AudioPath::game;
    bool spotify_capture_failed = false;
    std::map<std::string, std::string> disk{
        {"level_songs", "1"}, {"wheel_volume", "1"}, {"spotify", "1"}, {"spotify_player", "app"},
        {"key_next_track", "F4"}, {"pad_next_track", "R1+CROSS"}, {"silence_clone", "0"},
        {"outside_range", "63"}, {"unknown", "keep"}
    };
    m.act.audio = [&] { return audio; };
    m.act.spotify_capture_failed = [&] { return spotify_capture_failed; };
    m.act.load = [&](auto &v){ v = disk; return true; };
    m.act.save = [&](const Field &f, const std::string &before, const std::string &after) -> std::string {
        if (f.tier == Tier::ini || before != (disk.count(f.key) ? disk.at(f.key) : f.def))
            return "Wrong field or stale value";
        disk[f.key] = after;
        return {};
    };
    auto browse = [&](bool adv,std::string_view g){return browse_settings(m,g,adv);};

    // New v1.6.1 feature is editable but leaves the rest of the appearance setup alone.
    T(browse(false, "Wheel & appearance"));
    T(focus_row(m, "Now Playing"));
    m.choose();
    T((m.view().rows == std::vector<std::string>{"Off", "On radio changes", "Every song"}));
    T(m.view().selected == 1);
    m.move(1); m.choose();
    T(!m.editing() && disk.at("now_playing") == "2");

    T(browse(false, "Controls"));
    for (const char *label : {"Play / pause", "Next track", "Previous track",
                              "Volume up", "Volume down", "Next source", "Previous source"})
        T(focus_row(m, label));
    T(!focus_row(m, field("key_next_track")->label) && !focus_row(m, field("pad_next_track")->label));
    T(focus_row(m, "Next track"));
    auto v = m.view();
    auto slot = v.selected-v.first;
    T(v.paired_controls && v.values.at(slot) == "F4" && v.controller_values.at(slot) == "R1+CROSS");
    m.choose();
    T(focus_row(m, "Controller")); m.choose();
    T(m.capturing() && m.capture_kind() == "pad");
    m.captured("R1+TRIANGLE");
    T(focus_row(m, "Save")); m.choose();
    T(!m.editing() && disk.at("pad_next_track") == "R1+TRIANGLE" && disk.at("key_next_track") == "F4");
    m.back();
    T(m.view().rows[m.view().selected - m.view().first] == "Next track");

    T(focus_row(m, field("wheel_volume")->label)); m.choose();
    T(disk.at("wheel_volume") == "0");
    T(browse(true, "Controls"));
    for (const char *key : {"pad_wheel_vol_up", "pad_wheel_vol_down", "volume_step"})
        T(!focus_row(m, field(key)->label));
    T(browse(false, "Controls"));
    T(focus_row(m, field("wheel_volume")->label)); m.choose();
    T(disk.at("wheel_volume") == "1");

    T(browse(true, "Playback & volume"));
    T(focus_row(m, field("music_boost")->label));
    T(focus_row(m, field("level_mode")->label));
    T(focus_row(m, field("level_target")->label));
    T(browse(false, "Playback & volume"));
    T(focus_row(m, field("level_songs")->label)); m.choose();
    T(browse(true, "Playback & volume"));
    T(!focus_row(m, field("level_mode")->label));
    T(!focus_row(m, field("level_target")->label));

    T(browse(true, "Music sources"));
    T(focus_row(m, field("spotify_player")->label));
    T(focus_row(m, field("spotify_launch")->label));
    T(focus_row(m, field("spotify_boost")->label));
    spotify_capture_failed = true;
    // A runtime failure must not move focus from Boost onto a different action.
    T(m.view().rows.at(m.view().selected - m.view().first) == field("spotify_boost")->label);
    T(browse(true, "Music sources"));
    T(!focus_row(m, field("spotify_boost")->label));
    spotify_capture_failed = false;
    T(browse(true, "Music sources"));
    T(focus_row(m, field("spotify_boost")->label));
    disk["spotify_player"]="browser";
    T(browse(true, "Music sources"));
    T(!focus_row(m, field("spotify_boost")->label));
    T(!focus_row(m, field("spotify_launch")->label));
    disk["spotify_player"]="app";
    T(browse(false, "Music sources"));
    T(focus_row(m, field("spotify")->label)); m.choose();
    T(disk.at("spotify") == "0");
    T(browse(true, "Music sources"));
    T(!focus_row(m, field("spotify_player")->label));
    T(!focus_row(m, field("spotify_launch")->label));
    T(!focus_row(m, field("spotify_boost")->label));
    T(focus_row(m, field("youtube_cache_mb")->label));
    disk["spotify"]="1";
    disk["level_songs"]="1";

    for (auto path : {AudioPath::game, AudioPath::fallback, AudioPath::compatibility, AudioPath::starting}) {
        audio = path;
        for (bool advanced : {false, true})
            for (const auto *group : {"Playback & volume", "Music sources", "World radios", "Wheel & appearance", "Controls"}) {
                if (!browse(advanced, group)) continue;
                for (const auto &f : fields())
                    if (f.tier == Tier::ini)
                        T(!focus_row(m, f.label));
                if (path != AudioPath::game) {
                    for (const char *key : {"world_genre", "world_share", "music_boost", "spotify_boost"})
                        T(!focus_row(m, field(key)->label));
                }
            }
    }
    T(disk.at("silence_clone") == "0" && disk.at("outside_range") == "63" && disk.at("unknown") == "keep");
    std::cout << "Organized settings: INI-only isolation, stacked categories, conditional audio/source controls, "
                 "and independent keyboard/controller rebinding passed.\n";
    return 0;
}
