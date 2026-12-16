// Shared VISE/layered layout: bounded visible rows, selection and safe area.
static int check_playlist_hud(){
    using namespace fm;
    OverlayState state;
    auto snapshot=std::make_shared<PlaylistSnapshot>();
    snapshot->entries.resize(10000);
    for(size_t i=0;i<snapshot->entries.size();++i){
        snapshot->entries[i].title="Track "+std::to_string(i);
        snapshot->entries[i].artist="Artist";
        snapshot->entries[i].duration=185;
    }
    snapshot->current=5000;
    snapshot->entries[5000].title="Track 5000 ";
    for(int i=0;i<1000;++i)snapshot->entries[5000].title+="\xD0\x96";
    state.playlist=snapshot;
    state.playlist_selected=5000;
    state.controls.push_back({"Next source","F8","R1 + Triangle"});
    for(const auto& [w,h]:{std::pair{1920.f,1080.f},{1280.f,720.f},{3440.f,1440.f},{1024.f,768.f}}){
        size_t measured=0;
        auto measure=[&](hud::Face,const std::string& t){++measured;return hud::Size{h*.011f*t.size(),h*.022f};};
        state.playlist_open=false;
        REQUIRE(hud::playlist_layout(state,w,h,measure).labels.empty() && measured==0);
        state.playlist_open=true;
        state.corners.map=WheelHud::shown;
        state.corners.vehicle=WheelHud::shown;
        auto card=hud::playlist_layout(state,w,h,measure);
        REQUIRE(card.w>0 && card.h>0 && card.x>=0 && card.y>=0 && card.x+card.w<=w && card.y+card.h<=h);
        REQUIRE(std::abs(card.x+card.w*.5f-w*.5f)<=1.f && card.y>=h*.285f-1.f);
        const hud::Obstacles obstacles(state.corners,w,h);
        REQUIRE(!obstacles.map.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(!obstacles.vehicle.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(card.labels.size()<=37 && measured<200);
        bool index=false,current=false,selected=false,duration=false,passive=false;
        size_t rows=0;
        for(const auto& l:card.labels){
            REQUIRE(l.x>=0 && l.y>=0 && l.x+l.width<=card.w+.01f && l.y+l.height<=card.h+.01f);
            index|=l.text=="5001 / 10000";
            current|=l.text==">";
            selected|=l.text.starts_with("Track 5000");
            rows+=l.text.starts_with("Track ");
            duration|=l.text=="3:05";
            passive|=l.text=="Tap: Previous | Hold: Control playlist";
        }
        REQUIRE(index && current && selected && duration && passive && rows>=6 && rows<=9);
        auto has=[](const hud::Card& c,const char* t){return std::any_of(c.labels.begin(),c.labels.end(),[&](const auto& l){return l.text==t;});};
        REQUIRE(has(card,"FortuN Enhanced"));
        for(size_t i=0;i<3;++i)REQUIRE(card.labels[i].x+card.labels[i].width<=card.labels[i+1].x);
        REQUIRE(card.labels[3].x>=card.w*.73f && card.labels[3].text=="FortuN Enhanced");
        auto glyph=[](const hud::Card& c,const char* key,const char* image){return std::any_of(c.glyphs.begin(),c.glyphs.end(),[&](const auto& g){return g.key==key && g.image && std::string_view(g.image)==image;});};
        auto family=[](const hud::Card& c,bool keyboard,const char* prefix){
            return !c.glyphs.empty() && std::all_of(c.glyphs.begin(),c.glyphs.end(),[&](const auto& g){
                return g.keyboard==keyboard && (!g.image || keyboard || std::string_view(g.image).starts_with(prefix)) &&
                    g.x>=0 && g.y>=0 && g.x+g.w<=c.w+.01f && g.y+g.h<=c.h+.01f;
            });
        };
        REQUIRE(family(card,false,"ps-") && glyph(card,"D-pad Down","ps-down") && glyph(card,"R1","ps-rb"));
        state.playlist_hold_progress=.5f;
        auto holding=hud::playlist_layout(state,w,h,measure);
        REQUIRE(holding.x==card.x && holding.y==card.y && holding.w==card.w && holding.h==card.h);
        auto dots=[](const hud::Card& c){return std::count_if(c.boxes.begin(),c.boxes.end(),[](const auto& b){return b.radius>0 && b.r==1.f && b.g==.53f && b.b==.71f;});};
        REQUIRE(dots(card)==0 && dots(holding)==12);
        state.playlist_hold_progress=0.f;
        state.playlist_focused=true;
        auto focused=hud::playlist_layout(state,w,h,measure);
        REQUIRE(focused.x==card.x && focused.y==card.y && focused.w==card.w && focused.h==card.h);
        REQUIRE(has(focused,"CONTROL ACTIVE") && has(focused,"FortuN Enhanced") && has(focused,"Play") && !has(focused,"NOT FOCUSED"));
        REQUIRE(family(focused,false,"ps-") && glyph(focused,"Cross","ps-a") && glyph(focused,"Circle","ps-b"));
        state.xbox_names=true;
        auto xbox=hud::playlist_layout(state,w,h,measure);
        REQUIRE(family(xbox,false,"xbox-") && glyph(xbox,"A","xbox-a") && glyph(xbox,"B","xbox-b"));
        state.playlist_keyboard=true;
        auto keys=hud::playlist_layout(state,w,h,measure);
        REQUIRE(family(keys,true,"") && glyph(keys,"Enter","keys-enter") && glyph(keys,"Esc","keys-esc"));
        REQUIRE(keys.x==focused.x && keys.y==focused.y && keys.w==focused.w && keys.h==focused.h);
        state.playlist_loading=true;
        auto loading=hud::playlist_layout(state,w,h,measure);
        REQUIRE(has(loading,"Loading playlist...") && has(loading,"FortuN Enhanced") && !has(loading,"Play") && family(loading,true,"") && glyph(loading,"Esc","keys-esc"));
        state.playlist_loading=state.playlist_focused=false;
        auto passive_keys=hud::playlist_layout(state,w,h,measure);
        REQUIRE(family(passive_keys,true,"") && glyph(passive_keys,"F8","kbd-f8") && has(passive_keys,"Tap: Previous | Hold: Control playlist"));
        state.xbox_names=state.playlist_keyboard=false;
        state.playlist_selected=SIZE_MAX;
        auto end=hud::playlist_layout(state,w,h,measure);
        REQUIRE(std::any_of(end.labels.begin(),end.labels.end(),[](const auto& l){return l.text=="Track 9999";}));
        state.playlist_selected=5000;
        state.corners.map=state.corners.vehicle=WheelHud::hidden;
        auto clear=hud::playlist_layout(state,w,h,measure);
        REQUIRE(clear.w==card.w && clear.y>=h*.285f-1.f && clear.y+clear.h<=h*.92f);
        REQUIRE(has(clear,"FortuN Enhanced"));
    }
    std::cout<<"PASS playlist HUD: bounded rows, clipping, safe area, selection and hidden state.\n";
    return 0;
}
