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
        REQUIRE(std::abs(card.x+card.w*.5f-w*.5f)<=1.f && card.y>=h*.20f-1.f);
        const hud::Obstacles obstacles(state.corners,w,h);
        REQUIRE(!obstacles.map.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(!obstacles.vehicle.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(card.labels.size()<=34 && measured<200);
        bool index=false,current=false,selected=false,duration=false,passive=false;
        size_t rows=0;
        for(const auto& l:card.labels){
            REQUIRE(l.x>=0 && l.y>=0 && l.x+l.width<=card.w+.01f && l.y+l.height<=card.h+.01f);
            index|=l.text=="5001 / 10000";
            current|=l.text==">";
            selected|=l.text.starts_with("Track 5000");
            rows+=l.text.starts_with("Track ");
            duration|=l.text=="3:05";
            passive|=l.text=="Press D-pad Down / Down to control playlist";
        }
        REQUIRE(index && current && selected && duration && passive && rows>=7 && rows<=9);
        auto has=[](const hud::Card& c,const char* t){return std::any_of(c.labels.begin(),c.labels.end(),[&](const auto& l){return l.text==t;});};
        state.playlist_focused=true;
        auto focused=hud::playlist_layout(state,w,h,measure);
        REQUIRE(focused.x==card.x && focused.y==card.y && focused.w==card.w && focused.h==card.h);
        REQUIRE(has(focused,"CONTROL ACTIVE") && has(focused,"Cross / Enter: Play") && !has(focused,"NOT FOCUSED"));
        state.xbox_names=true;
        REQUIRE(has(hud::playlist_layout(state,w,h,measure),"A / Enter: Play"));
        state.playlist_loading=true;
        auto loading=hud::playlist_layout(state,w,h,measure);
        REQUIRE(has(loading,"Loading playlist...") && !has(loading,"A / Enter: Play"));
        state.playlist_loading=state.playlist_focused=state.xbox_names=false;
        state.playlist_selected=SIZE_MAX;
        auto end=hud::playlist_layout(state,w,h,measure);
        REQUIRE(std::any_of(end.labels.begin(),end.labels.end(),[](const auto& l){return l.text=="Track 9999";}));
        state.playlist_selected=5000;
    }
    std::cout<<"PASS playlist HUD: bounded rows, clipping, safe area, selection and hidden state.\n";
    return 0;
}
