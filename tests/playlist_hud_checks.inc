// Shared VISE/layered layout: bounded visible rows, selection and safe area.
static int check_playlist_hud(){
    using namespace fm;
    OverlayState state;
    auto snapshot=std::make_shared<PlaylistSnapshot>();
    snapshot->entries.resize(10000);
    for(size_t i=0;i<snapshot->entries.size();++i){
        snapshot->entries[i].title="Track "+std::to_string(i);
        snapshot->entries[i].artist="Artist";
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
        const hud::Obstacles obstacles(state.corners,w,h);
        REQUIRE(!obstacles.map.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(!obstacles.vehicle.intersects(card.x,card.y,card.w,card.h));
        REQUIRE(card.labels.size()<=24 && measured<200);
        bool index=false,current=false,selected=false;
        for(const auto& l:card.labels){
            REQUIRE(l.x>=0 && l.y>=0 && l.x+l.width<=card.w+.01f && l.y+l.height<=card.h+.01f);
            index|=l.text=="5001 / 10000";
            current|=l.text==">";
            selected|=l.text.starts_with("Track 5000");
        }
        REQUIRE(index && current && selected);
        state.playlist_selected=SIZE_MAX;
        auto end=hud::playlist_layout(state,w,h,measure);
        REQUIRE(std::any_of(end.labels.begin(),end.labels.end(),[](const auto& l){return l.text=="Track 9999";}));
        state.playlist_selected=5000;
    }
    std::cout<<"PASS playlist HUD: bounded rows, clipping, safe area, selection and hidden state.\n";
    return 0;
}
