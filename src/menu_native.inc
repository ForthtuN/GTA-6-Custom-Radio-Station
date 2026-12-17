// Included in menu_ui.cpp: share the model's formatting, units, defaults,
// field visibility, validation and exact numeric increments. No drawing here.
namespace fm::menu {
void NativePane::Library::load(Entries entries){
    cancel();
    const auto old=items.empty()?std::string{}:items[index].first;
    items=std::move(entries);
    index=std::clamp(index,0,std::max(0,int(items.size())-1));
    if(!old.empty()) for(int i=0;i<int(items.size());++i)
        if(items[i].first==old){index=i;break;}
}
// These two tabs are organized by where a control works, not by the INI
// field order. The layout must stay stable even if a dependency is off.
namespace {
constexpr int appearance_tab=3,controls_tab=4;
constexpr char wheel_section[]="Controller - Radio wheel";
constexpr char keyboard_section[]="Keyboard shortcuts";
constexpr char pad_section[]="Controller - Anytime";
constexpr char preset_section[]="Preset";
struct Placement {
    const char* key;
    int tab;
    const char* heading;
    const char* label;
    const char* wheel_key=nullptr;
};
constexpr Placement settings_order[]={
    {"controls_preset",controls_tab,preset_section,"Controls preset"},

    {"pad_wheel_next_track",controls_tab,wheel_section,"Next song"},
    {"pad_wheel_prev_track",controls_tab,wheel_section,"Previous song"},
    {"scrub_step_seconds",controls_tab,wheel_section,"Seek step (seconds)"},
    {"pad_wheel_source",controls_tab,wheel_section,"Next source"},
    {"pad_wheel_hold_next_source",controls_tab,wheel_section,"Next source (hold)"},
    {"pad_wheel_hold_prev_source",controls_tab,wheel_section,"Previous source (hold)"},
    {"source_hold_seconds",controls_tab,wheel_section,"Source hold (seconds)"},
    {"pad_wheel_pause",controls_tab,wheel_section,"Play / pause (hold)"},
    {"pause_hold_seconds",controls_tab,wheel_section,"Play / pause hold (seconds)"},
    {"pad_wheel_hold_repeat",controls_tab,wheel_section,"Repeat song (hold)"},
    {"repeat_hold_seconds",controls_tab,wheel_section,"Repeat hold (seconds)"},
    {"wheel_volume",controls_tab,wheel_section,"Wheel volume controls"},
    {"pad_wheel_vol_up",controls_tab,wheel_section,"Volume up"},
    {"pad_wheel_vol_down",controls_tab,wheel_section,"Volume down"},
    {"volume_step",controls_tab,wheel_section,"Volume step (%)"},

    {"key_pause",controls_tab,keyboard_section,"Play / pause"},
    {"key_next_track",controls_tab,keyboard_section,"Next song"},
    {"key_prev_track",controls_tab,keyboard_section,"Previous song"},
    {"key_next_source",controls_tab,keyboard_section,"Next source"},
    {"key_prev_source",controls_tab,keyboard_section,"Previous source"},
    {"key_vol_up",controls_tab,keyboard_section,"Volume up"},
    {"key_vol_down",controls_tab,keyboard_section,"Volume down"},
    {"key_scrub_fwd",controls_tab,keyboard_section,"Seek forward"},
    {"key_scrub_back",controls_tab,keyboard_section,"Rewind"},
    {"key_shuffle",controls_tab,keyboard_section,"Toggle shuffle"},
    {"key_repeat",controls_tab,keyboard_section,"Repeat song"},
    {"key_toggle",controls_tab,keyboard_section,"Toggle Custom Radio"},

    {"music_boost",advanced_tab,"Audio","Music boost"},
    {"level_mode",advanced_tab,"Audio","Loudness mode"},
    {"level_target",advanced_tab,"Audio","Target loudness"},
    {"now_playing_seconds",advanced_tab,"Playback","Now Playing time (ms)"},
    {"repeat_count",advanced_tab,"Playback","Repeat times (0 = until off)"},
    {"youtube_cache_mb",advanced_tab,"YouTube","Cache size (MiB)"},
    {"youtube_preload",advanced_tab,"YouTube","Preload"},
    {"youtube_preload_songs",advanced_tab,"YouTube","Preload songs"},
    {"youtube_preload_mb",advanced_tab,"YouTube","Preload size (MiB)"},
    {"spotify_player",advanced_tab,"Spotify","Player"},
    {"spotify_launch",advanced_tab,"Spotify","Open Spotify if closed"},
    {"spotify_boost",advanced_tab,"Spotify","Spotify boost"},
    {"apple_music_player",advanced_tab,"Apple Music","Player"},
    {"apple_music_launch",advanced_tab,"Apple Music","Open Apple Music if closed"},
    {"apple_music_boost",advanced_tab,"Apple Music","Apple Music boost"},
    {"tidal_launch",advanced_tab,"TIDAL","Open TIDAL if closed"},

    {"pad_pause",advanced_tab,pad_section,"Play / pause"},
    {"pad_next_track",advanced_tab,pad_section,"Next song","pad_wheel_next_track"},
    {"pad_prev_track",advanced_tab,pad_section,"Previous song","pad_wheel_prev_track"},
    {"pad_next_source",advanced_tab,pad_section,"Next source","pad_wheel_source"},
    {"pad_prev_source",advanced_tab,pad_section,"Previous source"},
    {"pad_vol_up",advanced_tab,pad_section,"Volume up","pad_wheel_vol_up"},
    {"pad_vol_down",advanced_tab,pad_section,"Volume down","pad_wheel_vol_down"},
    {"pad_shuffle",advanced_tab,pad_section,"Toggle shuffle"},
    {"pad_repeat",advanced_tab,pad_section,"Repeat song"},
    {"pad_toggle",advanced_tab,pad_section,"Toggle Custom Radio"},
};
// The stock meter uses Value for the handle AND its integer readout.
// Negative minima split the fill at zero and displace the handle. Keep
// physical units in the label/editor and send only a percentage to the game.
bool audio_meter(const Field& f){
    return f.key=="music_boost" || f.key=="level_target" || f.key=="spotify_boost" || f.key=="apple_music_boost";
}
constexpr int full_scale=100;
// Wheel hold times move in tenths of a second; Now Playing time in milliseconds.
bool hold_time(const Field& f){
    return f.key=="pause_hold_seconds" || f.key=="repeat_hold_seconds" || f.key=="source_hold_seconds";
}
int slider_scale(const Field& f){return f.key=="now_playing_seconds"?1000:hold_time(f)?10:1;}
const Placement* placement(const Field& f){
    for(const auto& p:settings_order)if(f.key==p.key)return &p;
    return nullptr;
}
// Use keycap names on screen, not the tokens stored in the settings file.
std::string keycap(const Field& f,std::string name){
    if(f.kind!="key" || name.size()<2 || name=="Unassigned" || name.starts_with("0x"))return name;
    static constexpr std::pair<const char*,const char*> keys[]={
        {"PGUP","Page Up"},{"PGDN","Page Down"},{"NUMPLUS","Numpad +"},{"NUMMINUS","Numpad -"},
        {"CAPSLOCK","Caps Lock"},{"NUMLOCK","Num Lock"},{"SCROLLLOCK","Scroll Lock"},
        {"PRINTSCREEN","Print Screen"},{"LSHIFT","Left Shift"},{"RSHIFT","Right Shift"},
        {"LCTRL","Left Ctrl"},{"RCTRL","Right Ctrl"},{"LALT","Left Alt"},{"RALT","Right Alt"}
    };
    for(auto [token,label]:keys)if(name==token)return label;
    for(size_t i=1;i<name.size();++i)name[i]=char(std::tolower((unsigned char)name[i]));
    return name;
}
std::string control_name(const Field& f){
    const auto p=placement(f);
    return p?std::string(p->heading)+": "+p->label:f.label;
}
} // namespace
void NativePane::layout(){
    if(!pages[0].empty())return;
    for(const auto& p:settings_order){
        if(auto f=field(p.key); f && f->tier!=Tier::ini)pages[p.tab].push_back(f);
    }
    for(const auto& f:fields()){
        if(f.tier==Tier::ini || placement(f))continue;
        int t=advanced_tab;
        if(f.tier!=Tier::advanced){
            t=0;
            while(t<advanced_tab && groups[t]!=f.group)++t;
        }
        // Prompt style controls the wheel legend, not a key binding.
        if(f.key=="button_names")t=appearance_tab;
        pages[t].push_back(&f);
    }
}
void NativePane::seed(){layout();refresh();}
void NativePane::open(const Actions& a){
    close();
    menu.act=a;
    menu.open();
    layout();
    current_tab=-1;
    status_due=0;
    status.clear();
    refresh();
}
void NativePane::cancel(){
    files.cancel(); links.cancel();
    page=Page::root;focus_id.clear();return_id.clear();
    ++edit_token;
    menu.spec=nullptr;
    menu.draft.clear();
    if(menu.visible())menu.go(4);
    menu.message.clear();
    feedback.clear();
    picker=0;fine=false;review=false;
}
void NativePane::close(){
    menu.close();
    cancel();
    files.load({});links.load({});
    rows.clear();
    current_tab=-1;
}
void NativePane::tab(unsigned t){
    if(!active() || t>=pages.size() || int(t)==current_tab)return;
    menu.flush_slider();
    cancel();
    current_tab=int(t);
    refresh();
}
// Use the same comparison for the prompt, native footer and actual write.
static bool differs_from_default(const Field& f,const std::string& value){
    if(value==f.def)return false;
    if(numeric(f) && valid(f,value))
        return std::strtod(value.c_str(),nullptr)!=std::strtod(f.def.c_str(),nullptr);
    if(shortcut(f) || f.kind=="choice" || f.kind=="color")return upper(value)!=upper(f.def);
    return true;
}
void NativePane::add(int t,const std::string& section,const std::string& id,
                     std::string label,std::string help,NativeRow::Kind kind,
                     int value,int max,bool enabled){
    if(!menu.loaded && active() && field(id))
        help="Could not load your settings. Close and reopen this menu.";
    const bool child=rows.size()>=roots;
    if((id==feedback || child) && !menu.message.empty())help=menu.message+"\n\n"+help;
    rows.push_back({id,upper(std::string(stock::tabs[t].title)),upper(section),std::move(label),
                    std::move(help),kind,value,std::max(1,max),enabled && active(),edit_token});
    auto& item=rows.back();
    if(child)item.flags|=NativeRow::child;
    if(id==focus_id)item.flags|=NativeRow::focus;
}
void NativePane::refresh(){
    rows.clear();
    roots=~0u;
    for(int t=0;t<=advanced_tab;++t){
        const auto begin=rows.size();
        bool modified=false;
        if(t==sources_tab){
            add(t,"Library","files.open","Local Files","Browse your songs, open the music folder or remove a song from your library.",NativeRow::action,0,1,true);
            add(t,"Library","links.open","YouTube Links","Add or remove YouTube and YouTube Music links, or retry a failed link.\n\n"+youtube_access,NativeRow::action,0,1,true);
        }
        for(const auto f:pages[t]){
            auto p=placement(*f);
            auto section=p?std::string(p->heading):short_tab(f->group);
            if(f->key=="volume" || f->key=="game_radio_volume")section="Volume";
            if(f->key=="button_names")section=short_tab(groups[appearance_tab]);
            auto label=p?std::string(p->label):f->label;
            if(f->key=="volume")label="Custom Radio";
            if(f->key=="game_radio_volume")label="Built-in stations";
            if(!label.empty())label[0]=(char)std::toupper((unsigned char)label[0]);
            const auto v=menu.numeric_value(*f);
            const auto display=keycap(*f,menu.display(*f,v));
            const bool enabled=menu.loaded && menu.show_field(*f,f->tier);
            // Keep the explanation, controls and default visually separate.
            const auto& key=f->key;
            auto value=[&](const char* id){return menu.setting(*field(id));};
            auto button=[&](const char* id){
                const auto& opt=*field(id);
                return menu.display(opt,menu.setting(opt));
            };
            std::string help=f->description;
            auto paragraph=[&](const std::string& text){
                if(!text.empty())help+="\n\n"+text;
            };
            const bool original_text=(key=="station_name" || key=="song_lines") && value("custom_text")=="0";
            if(enabled && !original_text)paragraph(f->note);
            if(key=="wheel_volume"){
                paragraph("Volume up: "+button("pad_wheel_vol_up")+
                    "\nVolume down: "+button("pad_wheel_vol_down")+
                    "\nStep: "+menu.numeric_value(*field("volume_step"))+"%");
            }else if(key=="scrub_step_seconds"){
                paragraph(menu.binding_xbox()?"RT: Fast-forward\nLT: Rewind":"R2: Fast-forward\nL2: Rewind");
            }else if(enabled && key=="world_genre"){
                paragraph("Applies the next time a station is chosen.");
            }else if(original_text){
                paragraph("Custom station text is off. The wheel will keep its original text.");
            }else if(enabled && shortcut(*f) && !key.starts_with("key_scrub_")){
                if(key.starts_with("pad_wheel_"))
                    paragraph("Assign the button only, not the one that opens the wheel.");
                else{
                    paragraph("Works without opening the wheel.");
                    if(p && p->wheel_key)help+="\nWheel shortcut: "+button(p->wheel_key);
                }
            }
            if(!enabled){
                if(shortcut(*f) && menu.preset_active() && preset_binding(key))
                    paragraph("Set Controls preset to Custom to change this.");
                else if(key.starts_with("pad_wheel_vol_") || key=="volume_step")
                    paragraph("Turn on \"Wheel volume controls\" first.");
                else if(key=="level_target" || key=="level_mode")
                    paragraph("Turn on \"Even out song volume\" in Playback.");
                else if(key.starts_with("spotify_") && value("spotify")!="1")
                    paragraph("Turn on Spotify in Sources.");
                else if(key.starts_with("spotify_") && upper(value("spotify_player"))=="BROWSER")
                    paragraph("Set Player to Automatic or Desktop app.");
                else if(key.starts_with("youtube_preload") && std::atoi(value("youtube_cache_mb").c_str())<=0)
                    paragraph("Turn on the cache first: set Cache size above 0.");
                else if(key=="youtube_preload_songs")
                    paragraph("Set Preload to Songs first.");
                else if(key=="youtube_preload_mb")
                    paragraph("Set Preload to Size first.");
                else if(key.starts_with("apple_music_") && value("apple_music")!="1")
                    paragraph("Turn on Apple Music in Sources.");
                else if(key.starts_with("apple_music_") && upper(value("apple_music_player"))=="BROWSER")
                    paragraph("Set Player to Automatic, Desktop app or App window.");
                else if(key=="key_toggle" || key=="pad_toggle")
                    paragraph("Custom Radio already plays when the car radio is off.");
                else if(menu.audio_path()!=AudioPath::game)
                    paragraph(menu.audio_path()==AudioPath::starting
                        ?"Game audio is starting. Reopen Settings in a moment."
                        :"Only available when music plays through the game.");
                else if(key=="world_share")
                    paragraph("Set the genre filter to Any taste first.");
                else if(key=="spotify_boost")
                    paragraph("The game could not get audio from the Spotify app.");
                else if(key=="apple_music_boost")
                    paragraph("The game could not get audio from the Apple Music app.");
            }
            int now=0,max=1,minimum=0,stride=1;
            auto kind=NativeRow::slider;
            if(f->kind=="bool"){
                now=v=="1";kind=NativeRow::toggle;
            }else if(f->kind=="choice"){
                kind=NativeRow::choice;
                auto choices=split(f->choices);
                max=int(choices.size())-1;
                for(int i=0;i<=max;++i)if(upper(v)==upper(choices[i]))now=i;
                label+=": "+display;
            }else if(numeric(*f)){
                const double x=std::strtod((valid(*f,v)?v:f->def).c_str(),nullptr);
                const bool duration=f->key=="now_playing_seconds";
                const int scale=slider_scale(*f);
                if(audio_meter(*f)){
                    max=full_scale;
                    auto position=[&](double val){
                        return std::clamp(int(std::round((val-f->low)*max/(f->high-f->low))),0,max);
                    };
                    now=position(x);
                    label+=std::string(": ")+(x>0?"+":"")+number(x)+unit(*f);
                    // The game shows a 0-100 scale next to the actual dB/LUFS value.
                    if(enabled)paragraph("Current: "+display+" ("+std::to_string(now)+"% on the slider)");
                    if(enabled && f->high>0 && x!=0)help+="\nNo boost: "+std::to_string(position(0))+"% (0 dB)";
                }else{
                    minimum=int(std::round(f->low*scale));
                    max=int(std::round(f->high*scale))-minimum;
                    now=std::clamp(int(std::round(x*scale))-minimum,0,max);
                    if(!p && !unit(*f).empty())label+=" ("+unit(*f)+")";
                }
                if(cache_size(*f)){
                    // Give ordinary caches useful pointer travel. Expand for
                    // larger saved limits, never clip or rewrite an exact size.
                    const auto& saved=menu.setting(*f);
                    int previous=valid(*f,saved)?std::atoi(saved.c_str()):0;
                    max=std::min(max,std::max(ordinary_cache_mib,((std::max(now,previous)+1023)/1024)*1024));
                    stride=256;
                    if(auto warning=cache_warning(*f,v); !warning.empty())help=warning+"\n\n"+help;
                    if(enabled)paragraph("Select for presets or an exact size.");
                }else if(f->key=="youtube_preload_mb"){
                    // Never past the cache: the slider ends at the cache size.
                    const int cache=std::atoi(menu.setting(*field("youtube_cache_mb")).c_str());
                    max=std::clamp(std::min(cache,ordinary_cache_mib)-minimum,1,max);
                    now=std::min(now,max);
                    stride=50;
                    if(enabled)paragraph("Current: "+display+" of "+std::to_string(cache)+" MiB cache"
                        "\nSelect to enter an exact size.");
                }else if(hold_time(*f)){
                    stride=5;   // half a second
                    if(enabled)paragraph("Current: "+display+"\nSelect to enter a time in seconds.");
                }else if(duration){
                    stride=100;
                    if(enabled)paragraph("Current: "+display+"\nSelect to enter a time in seconds.");
                }else if(enabled)help+="\nSelect to enter an exact value.";
                if(v!=menu.setting(*f) && menu.pending_slider!=f)
                    paragraph("The closest allowed value is shown. Your original setting has not changed.");
            }else{
                kind=NativeRow::action;
                label+=": "+display;
            }
            if(f->key=="controls_preset")paragraph("Restart the game after choosing a preset. Until then your current controls stay active.");
            else if(f->restart)paragraph("Restart the game for this change to take effect.");
            paragraph("Default: "+keycap(*f,menu.display(*f,f->def)));
            add(t,section,f->key,label,help,kind,now,max,enabled);
            if(menu.loaded && differs_from_default(*f,menu.pending_slider==f?menu.pending_value:menu.setting(*f))){
                modified=true;
                if(enabled)rows.back().flags|=NativeRow::reset;
            }
            if(numeric(*f))rows.back().flags|=NativeRow::exact;
            rows.back().minimum=minimum;
            rows.back().step=stride;
        }
        // Restore All belongs to the category, even when a library link is focused.
        if(modified)for(auto i=begin;i<rows.size();++i)rows[i].flags|=NativeRow::reset_all;
    }
    roots=unsigned(rows.size());
    if(page!=Page::root && current_tab>=0)context_rows();
}
void NativePane::action(std::string section,std::string id,std::string label,std::string help,bool enabled){
    add(current_tab,section,id,std::move(label),std::move(help),NativeRow::action,0,1,enabled);
}
void NativePane::navigate(Page next,std::string focus){
    page=next;focus_id=std::move(focus);++edit_token;
}
void NativePane::back(){
    if(page==Page::remove){files.cancel();links.cancel();navigate(Page::item,"item.remove");}
    else if(page==Page::item){
        auto& lib=youtube?links:files;
        navigate(Page::library,"entry."+std::to_string(lib.index));
    }else{
        auto id=return_id;
        cancel();navigate(Page::root,id);
    }
}
void NativePane::restore(const Field* f,std::string from){
    // A pending drag is superseded by a reset of that row/tab. Never write
    // its transient value first (especially when shrinking a disk cache).
    if(!f || menu.pending_slider==f)menu.pending_slider=nullptr;
    else menu.flush_slider();
    if(current_tab<0 || current_tab>advanced_tab)return;
    std::vector<SettingEdit> edits;
    // Under a preset the shortcut rows show the preset, not the file: reset the preset to
    // Custom and leave them. Your own shortcuts then reappear and can be reset in turn.
    const bool preset=menu.preset_active();
    for(const auto* entry:pages[current_tab]){
        if(preset && preset_binding(entry->key))continue;
        if((!f || entry==f) && differs_from_default(*entry,menu.setting(*entry)))
            edits.push_back({entry,menu.setting(*entry),entry->def});
    }
    std::string failure;
    if(!edits.empty()){
        failure=menu.act.save_batch ? menu.act.save_batch(edits) : "Settings unavailable.";
        if(failure.empty()){
            for(const auto& edit:edits){
                menu.data[edit.field->key]=edit.after;
                if(menu.failed_inline==edit.field){
                    menu.failed_inline=nullptr;
                    menu.inline_error.clear();
                }
            }
            for(const auto& edit:edits)menu.reload_after(*edit.field);
        }
    }
    cancel();navigate(Page::root,from);feedback=from;
    menu.message=!failure.empty()?"Could not restore defaults. "+failure:
        (f?"Default restored.":"Defaults restored for this tab.");
}
void NativePane::load_library(){
    auto& lib=youtube?links:files;
    lib.cancel();
    if(youtube && menu.act.links)lib.load(menu.act.links());
    if(!youtube && menu.act.local_files)lib.load(menu.act.local_files());
    status.clear();status_due=0;
}
// Bound the number of live native widgets. Overflow is navigable in both directions.
static constexpr int library_window=128;
void NativePane::context_rows(){
    if(page==Page::value){draft_rows();return;}
    auto& lib=youtube?links:files;
    const std::string title=youtube?"YouTube links":"Local files";
    if(page==Page::library){
        if(youtube)action(title,"links.add","Add copied link","Copy a YouTube video or playlist link, then select this option to add it.\n\n"+youtube_access);
        else action(title,"files.folder","Open music folder","Add songs to this folder, then refresh the list.");
        action(title,"refresh","Refresh list",youtube?"Check for new or removed links.":"Check for new or removed songs.");
        const int total=int(lib.items.size());
        const int start=lib.index/library_window*library_window;
        if(!total)action(title,"empty",youtube?"No links yet":"No music found",youtube?"Copy a video or playlist link, then choose Add copied link.\n\n"+youtube_access:"Open the music folder to add songs, then refresh the list.",false);
        if(start)action(title,"prev",youtube?"Previous links":"Previous songs","Go back to the previous part of the list.");
        for(int i=start;i<std::min(total,start+library_window);++i){
            const auto& [key,name]=lib.items[i];
            action(title,"entry."+std::to_string(i),name.empty()?key:name,
                std::to_string(i+1)+" / "+std::to_string(total)+"\n\n"+key+(youtube?"\n\nSelect to check the link or remove it.":"\n\nSelect to manage this song."));
        }
        if(start+library_window<total)action(title,"next",youtube?"More links":"More songs","Show the next part of the list.");
        return;
    }
    if(lib.items.empty())return;
    const auto& [key,name]=lib.items[lib.index];
    auto info=name.empty() || name==key ? key : name+"\n"+key;
    if(youtube && page!=Page::remove){
        if(status=="Failed")info+="\n\nCould not play this link.\n\n"+youtube_access;
        else if(status=="No free slot")info+="\n\nSource limit reached. Remove an unused source and restart the game.";
        else if(!status.empty())info+=status=="Ready"?"\n\nReady to play.":"\n\nChecking link...";
    }
    if(page==Page::remove){
        const std::string warning=info+(youtube?"\n\nRemove this link? Music already saved on disk will stay there.":"\n\nMove this song to removed-music? To restore it, move it back to the music folder.");
        action("Confirm removal","no","Cancel",warning);
        action("Confirm removal","yes",youtube?"Remove link":"Move song",warning);
    }else{
        action(title,"list","Return to list",info);
        if(youtube)action(title,"links.retry","Retry link",info,status=="Failed");
        action(title,"item.remove",youtube?"Remove link...":"Remove song...",info);
    }
}
void NativePane::library_event(const std::string& id){
    auto& lib=youtube?links:files;
    auto& a=menu.act;
    if(id=="list" || id=="no"){back();return;}
    if(id=="files.folder" && a.folder)menu.message=a.folder();
    if(id=="refresh" || id=="links.add"){
        if(id=="links.add" && a.add)menu.message=a.add();
        else menu.message="List refreshed.";
        load_library();
        navigate(Page::library,id);
    }
    if(id=="prev" || id=="next"){
        lib.index=(lib.index/library_window+(id=="next"?1:-1))*library_window;
        navigate(Page::library,"entry."+std::to_string(lib.index));
    }
    if(id.starts_with("entry.")){
        lib.index=std::stoi(id.substr(6)); // IDs are generated above, never filenames.
        status.clear();status_due=0;
        navigate(Page::item,"list");
    }
    if(lib.items.empty())return;
    auto key=lib.items[lib.index].first;
    if(id=="links.retry" && a.retry){menu.message=a.retry(key);status_due=0;}
    if(id=="item.remove"){
        if(!youtube && a.prepare_local_move)lib.move=a.prepare_local_move(key);
        if(youtube || lib.move)navigate(Page::remove,"no");
        else menu.message="This song is no longer available. Refresh the list.";
    }
    if(page==Page::remove && id=="yes"){
        auto move=std::move(lib.move);
        if(youtube && a.remove)menu.message=a.remove(key);
        else if(!youtube && move){
            menu.message=move();
            if(menu.message.empty())menu.message="Moved to removed-music.";
        }
        load_library();
        navigate(Page::library,lib.items.empty()?"refresh":"entry."+std::to_string(lib.index));
    }
}

void NativePane::select_edit(const Field& f){
    menu.flush_slider();
    cancel();return_id=f.key;
    menu.start_edit(f,4);
    if(cache_size(f))menu.go(5);
    menu.capture=false; // no input is consumed until Change is selected
    navigate(Page::value,shortcut(f)?"record":"save");
}
void NativePane::binding_rows(const Field& f){
    const bool pad=f.kind=="pad";
    const auto name=control_name(f);
    const auto current=keycap(f,menu.display(f,menu.original));
    const auto draft=keycap(f,menu.display(f,menu.draft));
    std::string detail="Current: "+current+"\nDefault: "+keycap(f,menu.display(f,f.def));
    if(menu.capturing()){
        detail=std::string(pad?"Release all buttons, then press and release the new button or combination.":
            "Release all keys, then press the new key.")+"\n\nPress Esc to cancel.\n\n"+detail;
        action(name,"listen",pad?"Press your buttons":"Press a key",detail);
    }else if(review){
        const bool clearing=menu.draft.empty();
        detail=(clearing?"Remove this shortcut?":"New: "+draft)+"\n"+detail;
        if(clearing)action(name,"cancel","Cancel",detail);
        action(name,"save",clearing?"Remove shortcut":"Save: "+draft,detail);
        if(!clearing){
            action(name,"record","Try again",detail);
            action(name,"cancel","Cancel",detail);
        }
    }else{
        detail=std::string(pad?"Choose a button or press several buttons together.":"Choose a new key for this action.")+"\n\n"+detail;
        action(name,"record",pad?"Change button":"Change key",detail);
        if(!menu.original.empty())action(name,"clear","Unassign",detail);
        action(name,"cancel","Cancel",detail);
    }
}
void NativePane::mark_input(){
    for(size_t i=roots;i<rows.size();++i){
        if(menu.capturing()){
            rows[i].flags|=NativeRow::recording;
            if(menu.spec->kind=="pad")rows[i].flags|=NativeRow::pad_capture;
        }
        if(typing())rows[i].flags|=NativeRow::typing;
    }
}
void NativePane::draft_rows(){
    const auto f=menu.spec;
    if(shortcut(*f)){binding_rows(*f);mark_input();return;}
    const std::string title=f->label;
    if(f->key=="station_name"){
        const auto& name=menu.draft;
        const auto detail="Type a new name, paste one, or pick characters with Character and Insert character.\n\nEnter: Save\nEsc: Cancel\nBackspace: Delete a character\n\nNew name: "+
            (name.empty()?std::string("(empty)"):name)+"\nCurrent: "+menu.original+"\nDefault: "+f->def;
        action(title,"save",name.empty()?"Enter a name":"Save: "+name,detail);
        // A controller can't type: pick characters one at a time, as the number fields do.
        add(current_tab,title,"picker","Character: "+picker_label(picker),detail,
            NativeRow::choice,picker,backspace_key,true);
        action(title,"append","Insert character",detail);
        action(title,"paste","Paste name",detail);
        action(title,"clear","Clear",detail);
        action(title,"cancel","Cancel",detail);
        mark_input();
        return;
    }
    auto detail="Type a number or use the controls below.\n\nRange: "+number(f->low)+" to "+
        number(f->high)+unit(*f)+"\nNew value: "+(menu.draft.empty()?std::string("Not set"):menu.draft+unit(*f))+
        "\nDefault: "+menu.display(*f,f->def)+"\n\nEnter: Save\nEsc: Cancel";
    if(auto warning=cache_warning(*f,menu.draft); !warning.empty())detail=warning+"\n\n"+detail;
    action(title,"save",menu.draft.empty()?"Enter a number":"Save: "+menu.display(*f,menu.draft),detail);
    action(title,"cancel","Cancel",detail);
    if(cache_size(*f)){
        const int preset=cache_preset(menu.draft);
        add(current_tab,title,"preset",std::string("Preset: ")+cache_labels[preset],
            detail,NativeRow::choice,preset,int(std::size(cache_values)),true);
    }
    if(numeric(*f)){
        add(current_tab,title,"fine","Fine adjustment",detail+"\n\nStep: "+number(increment(*f,fine))+unit(*f),NativeRow::toggle,fine,1,true);
        action(title,"less","Decrease",detail);
        action(title,"more","Increase",detail);
    }
    add(current_tab,title,"picker","Character: "+picker_label(picker),detail,
        NativeRow::choice,picker,backspace_key,true);
    action(title,"append","Insert character",detail);
    action(title,"paste","Paste",detail);
    action(title,"clear","Clear",detail);
    action(title,"default","Restore default",detail,!menu.capturing() &&
           (differs_from_default(*f,menu.setting(*f)) || differs_from_default(*f,menu.draft)));
    mark_input();
}
void NativePane::draft_event(const std::string& id,int value){
    auto f=menu.spec;
    if(!f)return;
    if(id=="record"){
        menu.capture=true;menu.replace_input=true;review=false;
        navigate(Page::value,"listen");return;
    }
    if(id=="clear" && shortcut(*f)){
        menu.draft.clear();review=true;navigate(Page::value,"cancel");return;
    }
    if(id=="cancel"){back();return;}
    if(id=="default"){restore(f,f->key);return;}
    if(id=="preset" && cache_size(*f)){
        menu.draft=value<int(std::size(cache_values))?cache_values[value]:menu.original;
        menu.replace_input=true;
    }
    if(id=="picker"){picker=value;menu.capture=false;}
    if(id=="append"){
        menu.capture=false;
        if(picker==clear_key){menu.draft.clear();menu.replace_input=false;}
        else if(picker==backspace_key)menu.erase();
        else menu.type(std::string(1,alphabet[picker]));
    }
    if(id=="paste" && menu.act.paste){
        auto s=menu.act.paste();
        if(s.empty() || s.size()>1024 || s.find_first_of("\r\n")!=s.npos)menu.message="Copy one line of text first.";
        else{menu.draft=s;menu.capture=false;menu.replace_input=false;}
    }
    if(id=="clear"){menu.draft.clear();menu.capture=false;menu.replace_input=false;}
    if(id=="fine"){menu.fine=fine=value!=0;}
    if(id=="more" || id=="less")menu.adjust_number(id=="more"?1:-1);
    if(id=="save" && !menu.capture){
        menu.save();
        if(!menu.editing()){
            const auto msg=menu.message;
            back();menu.message=msg;
            feedback=f->key;
        }
    }
}

bool NativePane::command(unsigned event,unsigned ix,uint32_t token){
    if(!active() || current_tab<0 || token!=edit_token)return false;
    if(event==7){
        if(page==Page::root)return false;
        menu.message.clear();
        if(page==Page::value && menu.capturing()){
            menu.capture=false;review=false;menu.draft=menu.original;navigate(Page::value,"record");
        }
        else back();
        refresh();return true;
    }
    if(page!=Page::root || !menu.loaded || ix>=roots)return false;
    const auto row=rows[ix];
    if(row.tab!=upper(std::string(stock::tabs[current_tab].title)))return false;
    const auto f=field(row.id);
    if(event==9 && (row.flags & NativeRow::reset_all)){
        restore(nullptr,row.id);
    }else if(event==8 && f && row.enabled && (row.flags & NativeRow::reset))restore(f,row.id);
    else if(event==6 && f && row.enabled && (row.flags & NativeRow::exact))select_edit(*f);
    else return false;
    refresh();return true;
}
bool NativePane::apply(unsigned ix,int value,uint32_t token){
    if(!active() || ix>=rows.size() || current_tab<0 || (ix<roots)!=(page==Page::root))return false;
    const auto row=rows[ix];
    const auto& id=row.id;
    if(row.tab!=upper(std::string(stock::tabs[current_tab].title)) ||
       !row.enabled || value<0 || value>row.maximum || row.token!=token ||
       (row.kind==NativeRow::action && value!=1))return false;
    const auto f=field(id);
    if(menu.pending_slider && menu.pending_slider!=f)menu.flush_slider();
    feedback=id; menu.message.clear();

    if(page==Page::value)draft_event(id,value);
    else if(page!=Page::root)library_event(id);
    else if(id=="files.open" || id=="links.open"){
        cancel();return_id=id;youtube=id=="links.open";
        load_library();navigate(Page::library,youtube?"links.add":"files.folder");
    }else if(f && menu.loaded && menu.show_field(*f,f->tier)){
        if(row.kind==NativeRow::action)select_edit(*f);
        else {
            if(menu.editing())cancel();
            feedback=id;
            if(f->kind=="bool")menu.write_inline(*f,value?"1":"0");
            else if(f->kind=="choice")menu.write_inline(*f,split(f->choices)[value]);
            else if(numeric(*f)){
                const int offset=std::min(row.maximum,((value+row.step/2)/row.step)*row.step);
                const int raw=row.minimum+offset;
                menu.pending_slider=f;
                double result=raw;
                if(audio_meter(*f))result=f->low+(f->high-f->low)*offset/full_scale;
                else result/=slider_scale(*f);
                menu.pending_value=number(result);
                menu.slider_due=GetTickCount64()+190;
            }
        }
    }else return false;
    if(feedback.empty())feedback=id;
    refresh();
    return true;
}
bool NativePane::input(std::string text,bool erase,bool recorded){
    if(!active() || !menu.editing())return false;
    if(recorded && menu.capturing()){
        review=!text.empty() && valid(*menu.spec,text);
        menu.captured(text);menu.replace_input=false;
        if(review)menu.message.clear();
        else menu.message="That shortcut is not supported. Try another.";
        navigate(Page::value,review?"save":"record");
    }
    else if(typing()){if(erase)menu.erase();else menu.type_from_keyboard(text);}
    else return false;
    feedback=menu.spec->key;
    refresh();
    return true;
}
bool NativePane::update(uint64_t now){
    if(!active())return false;
    bool changed=false;
    if(menu.pending_slider && now>=menu.slider_due){
        feedback=menu.pending_slider->key;
        menu.flush_slider();
        changed=true;
    }
    if(page==Page::item && youtube && now>=status_due){
        status_due=now+750;
        auto next=links.items.empty() || !menu.act.link_status?"":menu.act.link_status(links.items[links.index].first);
        if(status!=next){status=next;changed=true;}
    }
    if(changed)refresh();
    return changed;
}
} // namespace fm::menu
