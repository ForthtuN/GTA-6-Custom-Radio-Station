// The test executable can impersonate only the data channel: it does not display a window or send OS input.
static int mock_desktop_client(const wchar_t* arg) {
    using namespace fm::surface;
    HANDLE map=(HANDLE)(uintptr_t)wcstoull(arg,nullptr,10);
    auto c=(Channel*)MapViewOfFile(map,FILE_MAP_ALL_ACCESS,0,0,sizeof(Channel));
    REQUIRE(c && c->scene.count>0 && c->revision==1);
    bool title=false;
    for(int i=0;i<c->scene.count;++i)if(strcmp(c->scene.items[i].text,"FortuN Enhanced Radio")==0)title=true;
    REQUIRE(title);
    REQUIRE(send(*c,{PointerDown,0,int((fm::menu::tab_area(1).x+.012f)*100000),int((fm::menu::tabs_y+.012f)*100000)}));
    REQUIRE(send(*c,{PointerUp,0,int((fm::menu::tab_area(1).x+.012f)*100000),int((fm::menu::tabs_y+.012f)*100000)}));
    REQUIRE(send(*c,{Key,VK_DOWN}));
    REQUIRE(send(*c,{Wheel,1}));
    REQUIRE(send(*c,{Back}));
    REQUIRE(send(*c,{Key,VK_ESCAPE}));
    REQUIRE(send(*c,{Key,VK_F2,0,0,false,true})); // ordinary function key
    REQUIRE(send(*c,{Key,VK_F2}));
    UnmapViewOfFile(c);CloseHandle(map);return 0;
}
static int check_tab_navigation_and_reset() {
    using namespace fm::surface;
    const auto saved_act=g_menu.act;
    const auto prev=g_pad_prev, buttons=g_pad_now;
    int writes=0, folders=0;
    std::string stock="81",failure;
    g_menu.act.load=[&](auto &m){m["game_radio_volume"]=stock;return true;};
    g_menu.act.save=[&](const auto &f,const auto &before,const auto &after)->std::string {
        if (!failure.empty()) return failure;
        if (f.key!="game_radio_volume" || stock!=before) return "Unexpected write";
        ++writes;stock=after;return {};
    };
    g_menu.act.folder=[&](){++folders;return std::string{};};
    DesktopInput in;
    g_menu.open();g_menu.move(1);
    in.event({Key,'R'});REQUIRE(stock=="100" && writes==1 && g_menu.view().selected==1);
    stock="81";g_menu.open();g_menu.move(1);
    g_pad_prev=0;g_pad_now=XINPUT_GAMEPAD_X;in.pad(0);
    REQUIRE(stock=="100" && writes==2 && g_menu.view().selected==1);
    g_pad_prev=g_pad_now=0;
    failure="Access denied";g_menu.change(-1);g_menu.switch_tab(1);
    REQUIRE(g_menu.view().title=="Music sources" && g_menu.view().message=="Built-in stations volume: Access denied");
    auto route=[&](Event e){in.route(e,GetTickCount64(),true);};
    route({Key,VK_RETURN});route({Key,'R'}); // no activation/reset of an unseen row
    const auto a=fm::menu::row_area(0);
    for(auto kind:{PointerDown,PointerUp}) route({kind,0,int((a.x+.01f)*100000),int((a.y+.01f)*100000)});
    REQUIRE(folders==0 && writes==2 && g_menu.view().selected==0);
    route({Key,VK_TAB});REQUIRE(g_menu.view().title=="World radios");
    route({Key,VK_TAB,0,0,false,false,true});REQUIRE(g_menu.view().title=="Music sources");
    route({Key,'S'});REQUIRE(g_menu.view().selected==1 && !g_menu.transitioning(GetTickCount64()));
    route({Key,VK_RETURN});REQUIRE(g_menu.view().title=="Music sources"); // stale batch still cannot activate
    const auto tab=fm::menu::tab_area(0);
    for(auto kind:{PointerDown,PointerUp})route({kind,0,int((tab.x+.01f)*100000),int((tab.y+.01f)*100000)});
    REQUIRE(g_menu.view().title=="Playback & volume");
    g_pad_now=XINPUT_GAMEPAD_RIGHT_SHOULDER;in.pad(0,true);REQUIRE(g_menu.view().title=="Music sources");
    g_pad_now=XINPUT_GAMEPAD_A;in.pad(0,true);REQUIRE(folders==0);
    g_pad_now=XINPUT_GAMEPAD_DPAD_DOWN;in.pad(0,true);REQUIRE(g_menu.view().selected==1);
    route({Back});REQUIRE(!g_menu.visible());
    g_menu.close();g_menu.act=saved_act;g_pad_prev=prev;g_pad_now=buttons;
    std::cout<<"Audit input: selected slider reset by R and pad, labeled save failure, rapid tabs/back/scroll and stale activation isolation passed.\n";
    return 0;
}
#include "menu_control_regressions.inc"
static int check_desktop_input(){
    REQUIRE(check_delayed_pad_prompts()==0);
    REQUIRE(check_sdl_empty_discovery()==0);
    REQUIRE(check_key_prompt_labels()==0);
    using namespace fm::surface;
    REQUIRE(check_tab_navigation_and_reset()==0);
    {
        ListPadRepeat list; constexpr WORD up=XINPUT_GAMEPAD_DPAD_UP, down=XINPUT_GAMEPAD_DPAD_DOWN;
        REQUIRE(list.poll(down,0,1)==0 && list.poll(down,down,320)==0);
        REQUIRE(list.poll(down,down,350)==1 && list.poll(down,down,360)==0);
        REQUIRE(list.poll(0,down,365)==0 && list.poll(down,down,550)==0);
        REQUIRE(list.poll(up,0,600)==0 && list.poll(up,up,1000)==-1);
        SliderPadRepeat r; constexpr WORD right=XINPUT_GAMEPAD_DPAD_RIGHT;
        REQUIRE(!r.poll(true,right,0,0) && !r.poll(true,right,right,359));
        REQUIRE(r.poll(true,right,right,360)==1 && !r.poll(true,right,right,385));
        REQUIRE(r.poll(true,right,right,1100)==3);
        REQUIRE(!r.poll(false,right,right,1200) && !r.poll(true,right,right,1500));
        REQUIRE(!r.poll(true,0,right,1510));
    }
    {
        REQUIRE(SdlPads::sony_family(6,3) && SdlPads::sony_family(0,6));
        REQUIRE(!SdlPads::sony_family(3,6) && !SdlPads::sony_family(2,2));
        PadPromptFamily f;
        f.update(0,0,false,true); REQUIRE(f.xbox);
        f.update(XINPUT_GAMEPAD_A,XINPUT_GAMEPAD_A,true,true); REQUIRE(!f.xbox); // mirrored Sony
        f.update(0,XINPUT_GAMEPAD_B,true,true); REQUIRE(f.xbox);
        f.update(0,0,true,true); REQUIRE(f.xbox);
        f.update(XINPUT_GAMEPAD_X,0,true,true); REQUIRE(!f.xbox);
        f.update(0,0,false,false); REQUIRE(!f.xbox);
        const auto prev=g_cfg.button_names;
        g_pad_prompts.xbox=true; g_cfg.button_names=0;
        REQUIRE(xbox_names() && pad_name(parse_pad("R1+CROSS"))=="RB + A");
        g_cfg.button_names=1;
        REQUIRE(!xbox_names() && pad_name(parse_pad("R1+CROSS"))=="R1 + Cross");
        g_cfg.button_names=2; g_pad_prompts.xbox=false; REQUIRE(xbox_names());
        g_cfg.button_names=prev;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa),nullptr,TRUE};
    HANDLE map=CreateFileMappingW(INVALID_HANDLE_VALUE,&sa,PAGE_READWRITE,0,sizeof(Channel),nullptr);
    REQUIRE(map);
    Host host;host.c=(Channel*)MapViewOfFile(map,FILE_MAP_ALL_ACCESS,0,0,sizeof(Channel));REQUIRE(host.c);
    host.scene_ready=CreateEventW(nullptr,FALSE,FALSE,nullptr);
    REQUIRE(host.scene_ready);
    g_menu.open();host.publish(g_menu.view());
    REQUIRE(host.c->revision==1 && scene_opacity(host.c->scene)==255);
    REQUIRE(host.c->published_us>0 && WaitForSingleObject(host.scene_ready,0)==WAIT_OBJECT_0);
    host.publish(g_menu.view(),g_menu.view().opened_at+55);REQUIRE(host.c->revision==1);
    host.publish(g_menu.view(),g_menu.view().opened_at+168);REQUIRE(host.c->revision==1);
    REQUIRE(g_menu.same_viewport(host.c->scene.generation,0));
    REQUIRE(!g_menu.same_viewport(host.c->scene.generation,1));
    REQUIRE(!g_menu.same_viewport(host.c->scene.generation+1,0));
    bool row_tag=false;
    for(int i=0;i<host.c->scene.count;++i)if(!strcmp(host.c->scene.items[i].text,"Volume") &&
        host.c->scene.layer[i]==1)row_tag=true;
    REQUIRE(row_tag && host.c->scene.generation && host.c->scene.items[0].color%256==255);
    REQUIRE(WaitForSingleObject(host.scene_ready,0)==WAIT_TIMEOUT);
    wchar_t exe[1024]{};REQUIRE(GetModuleFileNameW(nullptr,exe,1024)>0);
    std::wstring line=L"\""+std::wstring(exe)+L"\" --mock-desktop "+std::to_wstring((uintptr_t)map);
    STARTUPINFOW si{sizeof(si)};PROCESS_INFORMATION pi{};
    REQUIRE(CreateProcessW(exe,line.data(),nullptr,nullptr,TRUE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi));
    REQUIRE(WaitForSingleObject(pi.hProcess,5000)==WAIT_OBJECT_0);
    DWORD code=1;REQUIRE(GetExitCodeProcess(pi.hProcess,&code)&&!code);
    CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
    DesktopInput input;Event e{};int n=0;
    while(pop(*host.c,e)){
        input.event(e);++n;
        if(n==1)REQUIRE(g_menu.view().title=="Playback & volume");
        if(n==2)REQUIRE(g_menu.view().title=="Music sources");
        if(n==3)REQUIRE(g_menu.view().title=="Music sources");
        if(n==4)REQUIRE(g_menu.view().selected==1);
        if(n>=5)REQUIRE(!g_menu.visible());
    }
    REQUIRE(n==8 && !g_menu.visible());
    auto key = [&](int k){input.event({Key,k});};
    auto letter = [&](int k,int ch){key(k);input.event({Character,ch});};
    g_menu.open();
    key(VK_DOWN);REQUIRE(g_menu.view().selected==0); // arrow navigation was replaced
    letter('S','s');REQUIRE(g_menu.view().selected==1);
    letter('W','w');REQUIRE(g_menu.view().selected==0);
    key(VK_TAB);key(VK_TAB);key(VK_TAB);
    REQUIRE(g_menu.view().title=="Wheel & appearance");
    key(VK_RETURN);REQUIRE(g_menu.keyboard_text_entry());
    letter('W','w');letter('A','a');letter('S','s');letter('D','d');
    REQUIRE(g_menu.view().value=="wasd" && g_menu.view().selected==0);
    key(VK_TAB);REQUIRE(g_menu.view().selected==1); // typing mode can still reach secondary actions
    input.event({Key,VK_TAB,0,0,false,false,true});
    REQUIRE(g_menu.view().selected==0);
    key(VK_ESCAPE);key(VK_ESCAPE);key(VK_ESCAPE);key(VK_ESCAPE);REQUIRE(!g_menu.visible());
    g_menu.open();
    REQUIRE(g_menu.view().title=="Playback & volume");
    g_menu.scroll(-100);
    for (int i=0; i<g_menu.view().total; ++i) {
        const auto v=g_menu.view();
        if (v.rows[v.selected-v.first]=="Volume") break;
        g_menu.scroll(1);
    }
    key(VK_RETURN);REQUIRE(g_menu.view().title=="Playback & volume" && g_menu.adjusting_slider());
    auto value=[](){auto v=g_menu.view();return v.values[v.selected-v.first];};
    auto volume=value();
    letter('D','d');REQUIRE(value()!=volume && !g_menu.editing());
    letter('A','a');REQUIRE(value()==volume && !g_menu.editing());
    g_pad_now=XINPUT_GAMEPAD_DPAD_LEFT; g_pad_prev=0;
    input.pad(0); REQUIRE(value()!=volume && !g_menu.editing());
    g_pad_now=XINPUT_GAMEPAD_DPAD_RIGHT; g_pad_prev=0;
    input.pad(0); REQUIRE(value()==volume && !g_menu.editing());
    g_pad_now=g_pad_prev=0;
    g_menu.dismiss();
    auto outgoing=g_menu.presentation(GetTickCount64());
    REQUIRE(outgoing.exit_scene);
    host.publish(outgoing,outgoing.exit_at+100);
    REQUIRE(scene_opacity(host.c->scene)==128 && host.c->scene.items[0].w==1);
    g_menu.close();
    REQUIRE(WaitForSingleObject(host.scene_ready,0)==WAIT_OBJECT_0); // outgoing visual
    host.close(VK_ESCAPE);REQUIRE(load(host.c->close)==VK_ESCAPE+1);
    REQUIRE(WaitForSingleObject(host.scene_ready,0)==WAIT_OBJECT_0); // close wakes without a new scene
    host.close('W');REQUIRE(load(host.c->close)==VK_ESCAPE+1);
    // A stalled reader never blocks either process or overwrites unconsumed input.
    for(int i=0;i<127;++i)REQUIRE(send(*host.c,{Character,i}));
    REQUIRE(!send(*host.c,{Character,128}) && load(host.c->overflow));
    for(int i=0;i<127;++i)REQUIRE(pop(*host.c,e) && e.value==i);
    REQUIRE(!pop(*host.c,e));host.reset();CloseHandle(map);
    std::cout<<"Keyboard menu: private two-process scene and input round-trip, click, scroll, keys, close/release and queue bounds passed.\n";
    return 0;
}
