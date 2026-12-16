// Runs the actual game-tick menu actions against disposable settings. No VISE host or game memory is used.
#include "../src/plugin.cpp"
// These old surface models remain test-only; there is no desktop entry in the plugin.
#undef small // RPC macro conflicts with menu::Face::small.
#include "../src/menu_surface_host.hpp"
#include "../src/menu_desktop.inc"
#include "../src/menu_capture.inc"
#include <filesystem>
#include <fstream>
#include <iostream>
namespace fs = std::filesystem;
#define REQUIRE(expr)                                                                                                  \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            std::cerr << "FAIL " << __LINE__ << " " << #expr << std::endl;                                             \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)
static void put(const fs::path &p, const std::string &s) {
    std::ofstream f(p, std::ios::binary);
    f << s;
}
static std::string get(const fs::path &p) {
    std::string s;
    fm::menu::read_file(p, s);
    return s;
}
#include "menu_capture_checks.inc"
#include "menu_desktop_checks.inc"
#include "menu_local_files_checks.inc"
#include "menu_cache_live_checks.inc"
#include "menu_level_live_checks.inc"
#include "menu_spotify_live_checks.inc"
#include "menu_focus_live_checks.inc"
#include "menu_pause_checks.inc"
#include "menu_native_checks.inc"
static int check_async_logging(const fs::path& root) {
    fs::create_directories(root);
    const auto current = root / L"radio.log", previous = root / L"radio.log.1";
    put(current, "previous session\n");
    struct Guard { ~Guard() { stop_logging(); } } guard;
    start_logging(root.wstring());
    REQUIRE(g_log_writer.joinable());
    constexpr int producers = 4, per_producer = 100;
    {
        // jthread joins even if constructing a later producer throws.
        std::vector<std::jthread> threads;
        for (int p = 0; p < producers; ++p)
            threads.emplace_back([p] {
                for (int i = 0; i < per_producer; ++i) logf("producer %d line %d", p, i);
            });
    }
    // No tick has drained the host queue: overflow is deterministic, independent of disk speed.
    {
        std::lock_guard<std::mutex> lk(g_log_mx);
        REQUIRE(g_log_queue.size() == kHostLogLimit);
        REQUIRE(g_host_log_dropped == producers * per_producer - kHostLogLimit);
    }
    stop_logging();
    REQUIRE(!g_log_writer.joinable());
    REQUIRE(get(previous) == "previous session\n");
    const auto contents = get(current);
    std::ifstream in(current);
    std::string line;
    int next[producers] = {};
    while (std::getline(in, line)) {
        REQUIRE(line.size() >= 11 && line[0] == '[' && line[3] == ':' && line[6] == ':' && line[9] == ']' && line[10] == ' ');
        int p = -1, i = -1;
        REQUIRE(std::sscanf(line.c_str() + 11, "producer %d line %d", &p, &i) == 2);
        REQUIRE(p >= 0 && p < producers && i == next[p]++);
    }
    in.close();
    for (int n : next) REQUIRE(n == per_producer);
    logf("after stop must be ignored");
    REQUIRE(get(current) == contents);
    {
        std::lock_guard<std::mutex> lk(g_log_mx);
        REQUIRE(g_log_queue.empty() && g_file_queue.empty());
        REQUIRE(!g_host_log_dropped && !g_file_log_dropped);
    }
    start_logging(root.wstring());
    logf("restart marker");
    stop_logging();
    REQUIRE(get(previous) == contents);
    REQUIRE(get(current).find("restart marker") != std::string::npos);
    // An unavailable file must not prevent host queueing or shutdown.
    start_logging((root / L"missing parent" / L"missing child").wstring());
    logf("host only marker");
    {
        std::lock_guard<std::mutex> lk(g_log_mx);
        REQUIRE(!g_file_log_active && g_log_queue.size() == 1 && g_file_queue.empty());
    }
    stop_logging();
    REQUIRE(!g_log_writer.joinable());
    std::cout << "PASS async radio log: rotation, parallel producers, FIFO, host overflow, drain, restart and unavailable file.\n";
    return 0;
}
static int check_volume_saves(const fs::path& root) {
    // The second '=' is the binding itself, not an empty value or a second delimiter.
    const auto defaults = parse_config(kDefaultIni);
    REQUIRE(defaults.key_vol_down == VK_OEM_MINUS && defaults.key_vol_up == VK_OEM_PLUS);
    REQUIRE(Config{}.key_vol_down == VK_OEM_MINUS && Config{}.key_vol_up == VK_OEM_PLUS);
    const std::string legacy = "key_vol_up=]\r\nkey_vol_down=[\r\n";
    const auto oldKeys = parse_config(legacy);
    REQUIRE(oldKeys.key_vol_up == VK_OEM_6 && oldKeys.key_vol_down == VK_OEM_4);
    const auto rebound = fm::menu::edited(fm::menu::edited(legacy, "key_vol_down", "-"), "key_vol_up", "=");
    REQUIRE(rebound == "key_vol_up==\r\nkey_vol_down=-\r\n");
    const auto keys = fm::menu::values(rebound);
    REQUIRE(keys.at("key_vol_up") == "=" && keys.at("key_vol_down") == "-");
    REQUIRE(parse_config(rebound).key_vol_up == VK_OEM_PLUS && parse_config(rebound).key_vol_down == VK_OEM_MINUS);
    std::cout << "PASS volume keys: down=- up==; defaults, INI round trip and legacy overrides.\n";
    REQUIRE(!fs::exists(root));
    fs::create_directories(root);
    {
        const auto file=root/L"bindings.ini";
        const auto second=root/L"controls.ini";
        const auto native=root/L"truekeys.ini";
        WheelBindings mapping;
        mapping.paths={{file.wstring()},{second.wstring()},{native.wstring(),true}};
        put(second,"dpad_left=F9\n");
        mapping.update(10);
        REQUIRE(mapping.keys.arrows==std::vector<int>{VK_F9});
        put(file,"\xef\xbb\xbf" "DpadLeft=Mouse4\n");
        mapping.update(500);
        REQUIRE(mapping.keys.arrows==std::vector<int>{VK_F9});
        mapping.update(1100);
        REQUIRE(mapping.keys.arrows==std::vector<int>{VK_XBUTTON1});
        put(file,"DpadLeft=\n");
        mapping.update(2200);
        REQUIRE(mapping.keys.arrows.empty());
        put(native,"[vehicle]\nR=toggle:key:F15 toggle:layer:radio\n");
        mapping.update(3300);
        REQUIRE(mapping.keys.toggles==std::vector<int>{'R'});
        REQUIRE(get(file)=="DpadLeft=\n");
        std::cout<<"PASS live controls: priority, refresh throttle, BOM, unbind, TrueKeys override and read-only input.\n";
    }
    g_dir=root.wstring();
    const auto path=root/L"radio.ini";
    const std::string original="; Keep me\r\nvolume=90\r\ngame_radio_volume=100\r\nstation_name=Untouched\r\ncustom_logo=test.png\r\n";
    put(path,original);
    g_cfg=load_config(path.wstring());
    g_game_vol=g_cfg.game_radio_volume;
    g_engine.change_volume(g_cfg.volume-g_engine.volume());
    setup_radio_menu();
    REQUIRE(volume_saves.adjust(true,-5,100)==85);
    REQUIRE(volume_saves.adjust(true,-5,550)==80);
    REQUIRE(volume_saves.adjust(false,-7,600)==93);
    volume_saves.flush(1099);
    REQUIRE(get(path)==original && g_cfg.volume==90);
    volume_saves.flush(1100);
    auto saved=fm::menu::edited(original,"volume","80");
    REQUIRE(get(path)==saved && g_cfg.volume==80 && g_game_vol==93);
    volume_saves.flush(1150);
    saved=fm::menu::edited(saved,"game_radio_volume","93");
    REQUIRE(get(path)==saved && !volume_saves.custom.due && !volume_saves.builtin.due);
    const auto after_restart=load_config(path.wstring());
    REQUIRE(after_restart.volume==80 && after_restart.game_radio_volume==93);
    REQUIRE(volume_saves.adjust(true,5,1200)==85 && volume_saves.adjust(true,-5,1210)==80);
    REQUIRE(!volume_saves.custom.due && get(path)==saved);
    // Opening Settings before the timeout must show the just-adjusted values.
    REQUIRE(volume_saves.adjust(true,5,1220)==85 && volume_saves.adjust(false,20,1221)==100);
    std::map<std::string,std::string> snapshot;
    REQUIRE(g_menu.act.load(snapshot));
    REQUIRE(snapshot.at("volume")=="85" && snapshot.at("game_radio_volume")=="100");
    REQUIRE(volume_saves.adjust(false,10,1400)==100 && !volume_saves.builtin.due);
    // A menu change, external change, or concurrent write may supersede a shortcut.
    REQUIRE(volume_saves.adjust(true,5,1500)==90);
    REQUIRE(save_option(*fm::menu::field("volume"),"85","71").empty());
    REQUIRE(!volume_saves.custom.due && g_engine.volume()==71);
    REQUIRE(volume_saves.adjust(true,5,1600)==76);
    REQUIRE(volume_saves.adjust(false,-5,1600)==95);
    const auto manual=fm::menu::edited(get(path),"volume","32");
    put(path,manual);
    volume_saves.flush(1650,true);
    REQUIRE(get(path)==fm::menu::edited(manual,"game_radio_volume","95"));
    REQUIRE(!volume_saves.custom.due && !volume_saves.builtin.due);
    // A transient sharing failure must not change the file or lose the adjustment.
    REQUIRE(volume_saves.adjust(false,-5,1700)==90);
    HANDLE h=CreateFileW(path.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
    REQUIRE(h!=INVALID_HANDLE_VALUE);
    volume_saves.flush(2300);
    CloseHandle(h);
    REQUIRE(volume_saves.builtin.due>2300 && g_cfg.game_radio_volume==95);
    volume_saves.flush(4000);
    REQUIRE(!volume_saves.builtin.due && g_cfg.game_radio_volume==90);
    REQUIRE(get(path)==fm::menu::edited(manual,"game_radio_volume","90"));
    const std::string bom="\xef\xbb\xbf";
    put(path,bom+"volume=090 ; existing\r\ngame_radio_volume=090\r\n");
    g_cfg=load_config(path.wstring());
    g_engine.change_volume(90-g_engine.volume());
    g_game_vol=90;
    REQUIRE(volume_saves.adjust(true,-5,5000)==85 && volume_saves.adjust(false,-10,5000)==80);
    volume_saves.flush(6000);
    REQUIRE(get(path)==bom+"volume=85 ; existing\r\ngame_radio_volume=80\r\n");
    REQUIRE(g_cfg.volume==85 && g_engine.volume()==85 && g_game_vol==80);
    REQUIRE(load_config(path.wstring()).volume==85);
    put(path,bom+"volume=85oops\r\n");
    REQUIRE(!save_option(*fm::menu::field("volume"),"85","80").empty());
    REQUIRE(get(path)==bom+"volume=85oops\r\n");
    std::cout<<"PASS volume persistence: hold debounce, independent groups, restart readback, menu flush, manual override, conflict protection, retry and shutdown flush.\n";
    return 0;
}
static int check_default_logo(const fs::path& png) {
    std::string error;
    const auto bundled=fm::custom_logo_encode(L"",error);
    REQUIRE(error.empty() && bundled.size()==65536);
    REQUIRE(fm::custom_logo_encode(png.wstring(),error)==bundled && error.empty());
    std::cout<<"PASS embedded CUSTOM matches source artwork after native image decoding and encoding.\n";
    return 0;
}
#include "menu_blockers_checks.inc"
int wmain(int argc, wchar_t **argv) {
    if(argc==3 && std::wstring(argv[1])==L"--check-blockers")return check_blockers(argv[2]);
    if(argc==3 && std::wstring(argv[1])==L"--check-logo")return check_default_logo(argv[2]);
    if(argc==3 && std::wstring(argv[1])==L"--check-volume")return check_volume_saves(argv[2]);
    if((argc==2 && std::wstring(argv[1])==L"--check-native") ||
       (argc==3 && std::wstring(argv[1])==L"--check-pause"))return check_native_radio();
    if(argc==2 && std::wstring(argv[1])==L"--check-focus")return check_menu_focus_lifecycle();
    if(argc==3 && std::wstring(argv[1])==L"--mock-desktop")return mock_desktop_client(argv[2]);
    REQUIRE(argc >= 2);
    fs::path root = fs::path(argv[1]) / L"Music folder test \u0416";
    REQUIRE(!fs::exists(root));
    fs::create_directories(root / L"music");
    REQUIRE(check_async_logging(root / L"async log") == 0);
    {
        const auto current=root/L"radio.log", previous=root/L"radio.log.1";
        const auto read=[](const fs::path& p){
            std::ifstream in(p);std::string s;std::getline(in,s);return s;
        };
        FILE* f=start_radio_log(root.wstring());
        REQUIRE(f && !fs::exists(previous));
        std::fputs("first",f);std::fclose(f);
        f=start_radio_log(root.wstring());
        REQUIRE(f && read(previous)=="first");std::fclose(f);
        f=start_radio_log(root.wstring());
        REQUIRE(f && read(previous)=="first");
        std::fputs("second",f);std::fclose(f);
        f=start_radio_log(root.wstring());
        REQUIRE(f && read(previous)=="second");std::fclose(f);
        REQUIRE(fs::file_size(current)==0);
        // A busy destination must not cost the log we are trying to preserve.
        {std::ofstream out(current);out<<"retained";}
        const auto busy=CreateFileW(previous.c_str(),GENERIC_READ,0,nullptr,OPEN_EXISTING,0,nullptr);
        REQUIRE(busy!=INVALID_HANDLE_VALUE);
        f=start_radio_log(root.wstring());
        CloseHandle(busy);
        REQUIRE(f);std::fputs("+more",f);std::fclose(f);
        REQUIRE(read(previous)=="second" && read(current)=="retained+more");
        std::cout<<"PASS radio log: first run, restart, empty run, replace and locked backup.\n";
    }
    g_dir = g_data_dir = root.wstring();
    g_state_path = (root / L"state.ini").wstring();
    const std::string hidden = "mode=wheel\r\nsilence_clone=0 ; user override\r\n"
                               "outside_volume=0.42\r\nplay_from_radios=0\r\nforeign=yes\r\n";
    put(root / L"radio.ini", "; preserve\r\nvolume=35\r\nkey_menu=F7\r\npad_menu=CREATE+R3\r\n" + hidden);
    const std::string a = "https://youtu.be/a", b = "https://youtu.be/b", c = "https://youtu.be/c";
    put(root / L"youtube.txt", "# keep\r\nFirst=" + a + "\r\nSecond=" + b + "\r\n");
    put(root / L"music" / L"untouched.mp3", "sentinel");
    // Plex also uses the engine's track-list flag, but must not be treated as a YouTube link.
    std::vector<fm::Station> st = {{L"Local Music", ""}, {L"Plex Library", "plex:library", true},
                                   {L"same", a, true}, {L"same", b, true}};
    g_engine.start(&logf, st, {}, false, 35, 2);
    struct Guard {
        ~Guard() { g_engine.stop(); }
    } guard;
    setup_radio_menu();
    g_yt_known = {a, b};
    g_yt_station = {{a, 2}, {b, 3}};
    g_has_local = true;
    // Removed menu bindings are not generated on either first install or upgrade.
    const auto defaults = fm::menu::values(kDefaultIni);
    REQUIRE(defaults.at("station_icon")=="-1" && defaults.at("custom_logo")=="logo.png");
    REQUIRE(fm::menu::field("station_icon")->def=="-1");
    {
        Config logo;
        const auto path=(root/L"logo.png").wstring();
        REQUIRE(logo.station_icon==-1 && choose_logo(logo,path)==LogoChoice::bundled);
        std::string error;
        REQUIRE(fm::custom_logo_encode(L"",error).size()==65536 && error.empty());
        logo.station_icon=0;
        REQUIRE(choose_logo(logo,path)==LogoChoice::bundled);
        logo.station_icon=3;
        REQUIRE(choose_logo(logo,path)==LogoChoice::station);
        logo.station_icon=-1;
        logo.custom_logo="other.png";
        REQUIRE(choose_logo(logo,(root/L"other.png").wstring())==LogoChoice::station);
        logo.custom_logo="logo.png";
        put(root/L"logo.png","personal file sentinel");
        REQUIRE(choose_logo(logo,path)==LogoChoice::personal);
        logo.wheel_mode=false;
        REQUIRE(choose_logo(logo,path)==LogoChoice::station);
        logo.wheel_mode=true;
        logo.custom_logo.clear();
        REQUIRE(choose_logo(logo,path)==LogoChoice::station && get(path)=="personal file sentinel");
        std::cout<<"PASS logo selection: fresh, previous default, custom file, disabled, missing and numbered icon.\n";
    }
    REQUIRE(!defaults.count("key_menu") && !defaults.count("pad_menu"));
    REQUIRE(Config{}.radio_clock && !Config{}.pause_unfocused);
    REQUIRE(!Config{}.playlist_mode && defaults.at("playlist_mode")=="0");
    REQUIRE(parse_config("playlist_mode=1\nradio_clock=1\n").playlist_mode);
    REQUIRE(defaults.at("radio_clock")=="1" && defaults.at("pause_when_unfocused")=="0");
    REQUIRE(defaults.at("volume") == "90" && defaults.at("now_playing") == "1");
    REQUIRE(defaults.count("key_add_youtube") == 0 && defaults.count("pad_add_youtube") == 0);
    REQUIRE(!Config{}.key_toggle && !Config{}.pad_pause && !Config{}.pad_next_track && !Config{}.pad_prev_track);
    for(auto key:{"key_toggle","pad_pause","pad_next_track","pad_prev_track"})
        REQUIRE(defaults.at(key).empty() && fm::menu::field(key)->def.empty());
    const auto limits=root/L"range-check.ini";
    const std::string tooHigh="level_target=-5\nnow_playing_seconds=30\nvol_bar_seconds=60\n"
        "outside_range=1000\nradio_range=101\nsong_max_chars=512\npad_pause=RB+X\nkey_toggle=F8\n";
    put(limits,tooHigh);
    const auto high=load_config(limits.wstring());
    REQUIRE(high.level_target==-10 && high.now_playing_seconds==10 && high.vol_bar_seconds==10);
    REQUIRE(high.outside_range==100 && high.radio_range==100 && high.song_max_chars==128);
    REQUIRE(high.key_toggle==VK_F8 && high.pad_pause==parse_pad("RB+X") && get(limits)==tooHigh);
    put(limits,"level_target=-30\nnow_playing_seconds=0.1\nvol_bar_seconds=-1\noutside_range=1\nradio_range=0\nsong_max_chars=0\n");
    const auto low=load_config(limits.wstring());
    REQUIRE(low.level_target==-20 && low.now_playing_seconds==0.5f && low.vol_bar_seconds==0);
    REQUIRE(low.outside_range==5 && low.radio_range==5 && low.song_max_chars==0);
    REQUIRE(!low.key_toggle && !low.pad_pause && !low.pad_next_track && !low.pad_prev_track);
    const auto step_file=root/L"step-limits.ini";
    put(step_file,"scrub_step_seconds=600\nvolume_step=100\n");
    const auto capped=load_config(step_file.wstring());
    REQUIRE(capped.scrub_step==20 && capped.volume_step==10);
    REQUIRE(get(step_file)=="scrub_step_seconds=600\nvolume_step=100\n");
    put(step_file,"scrub_step_seconds=0\nvolume_step=-1\n");
    const auto floor=load_config(step_file.wstring());
    REQUIRE(floor.scrub_step==1 && floor.volume_step==1);
    REQUIRE(Config{}.scrub_step==5 && Config{}.volume_step==5);
    // First startup may append defaults, but existing settings (including spaces and a BOM) remain authoritative.
    const auto migration = root / L"upgrade.ini";
    const std::string profile = "\xef\xbb\xbfVolume = 73 ; tuned\r\nPaD_SkIp=L1+SQUARE ; old mapping\r\n    now_playing = 2\r\nkey_add_youtube=INSERT\r\nforeign=yes\r\n";
    put(migration, profile);
    add_missing_ini_keys(migration.wstring());
    const auto migrated = get(migration);
    REQUIRE(migrated.rfind(profile, 0) == 0);
    auto upgraded = fm::menu::values(migrated);
    REQUIRE(upgraded.at("key_toggle").empty() && upgraded.at("pad_pause").empty() &&
            upgraded.at("pad_prev_track").empty());
    REQUIRE(upgraded.at("volume") == "73" && upgraded.at("now_playing") == "2" &&
            upgraded.at("key_add_youtube") == "INSERT" && upgraded.at("foreign") == "yes");
    REQUIRE(!upgraded.count("key_menu") && !upgraded.count("pad_menu"));
    const auto upgrade_config = load_config(migration.wstring());
    REQUIRE(migrated.find("pad_next_track=")==std::string::npos &&
            upgraded.at("pad_next_track")=="L1+SQUARE" && upgrade_config.pad_next_track==parse_pad("L1+SQUARE"));
    const auto rebound=fm::menu::edited(migrated,"pad_next_track","R1+CIRCLE");
    REQUIRE(rebound.find("PaD_SkIp=R1+CIRCLE ; old mapping")!=std::string::npos);
    REQUIRE(upgrade_config.volume == 73 && upgrade_config.now_playing == 2);
    auto oldProfile = load_config((root / L"radio.ini").wstring());
    REQUIRE(!fm::menu::field("key_menu") && !fm::menu::field("pad_menu"));
    REQUIRE(oldProfile.wheel_mode && !oldProfile.silence_clone && !oldProfile.play_from_radios &&
            oldProfile.outside_volume > 0.419f && oldProfile.outside_volume < 0.421f);
    REQUIRE(check_menu_capture() == 0);
    REQUIRE(check_desktop_input() == 0);
    g_menu.open();
    REQUIRE(g_menu.view().title=="Playback & volume" && g_menu.switch_tab(1));
    REQUIRE(g_menu.view().rows[0]=="Local Files" && g_menu.view().rows[1]=="YouTube Links");
    // Test a real folder-open request only in explicitly selected smoke runs.
    if (argc >= 3) {
        g_menu.choose();g_menu.choose();
        REQUIRE(g_menu.message == "Opened your music folder.");g_menu.back();
    }
    g_menu.move(1);
    g_menu.choose();
    REQUIRE(g_menu.view().rows.size()==3); // Add and the two links.
    g_menu.move(2);
    g_menu.choose();
    REQUIRE(g_menu.view().detail == b);
    REQUIRE(g_menu.view().rows[g_menu.view().selected]=="Keep link");
    g_menu.choose(); // Confirming before focusing Remove leaves the link in place.
    REQUIRE(get(root / L"youtube.txt").find(b) != std::string::npos);
    g_menu.choose(); // "Keep link" returned to the previously selected link.
    g_menu.move(1);  // Focus Remove link.
    g_menu.choose();
    REQUIRE(get(root / L"youtube.txt").find(b) == std::string::npos);
    check_youtube_txt();  // menu changes reconcile via the same path as external edits
    REQUIRE(g_engine.station_index() == 2 && g_engine.station_count() == 4 &&
            g_engine.visible_count() == 3 && g_engine.station_off(3));

    // Remove the selected source: retain slot indices, keep non-YouTube sources and media.
    g_user_paused = true;
    (void)g_menu.act.remove(a);
    REQUIRE(get(root / L"youtube.txt") == "# keep\r\n");
    check_youtube_txt();
    REQUIRE(g_engine.station_index() == 0 && g_engine.station_count() == 4 && g_engine.visible_count() == 2);
    REQUIRE(g_engine.station_off(2) && !g_engine.station_off(1) && g_engine.station_name(1) == L"Plex Library");
    REQUIRE(get(root / L"music" / L"untouched.mp3") == "sentinel");
    REQUIRE(g_saved_station == 0 && g_saved_source == "Local Music");
    REQUIRE(g_user_paused); // automatic fallback does not resume playback
    g_user_paused = false;

    // Reject lookalikes without touching the playlist. Save a valid clipboard URL without starting the
    // fetcher here; the watcher will reactivate the previously seeded slot, just like an external edit.
    const auto empty_links = get(root / L"youtube.txt");
    (void)add_youtube_link_from_menu("https://youtube.com@fake.test/x");
    REQUIRE(get(root / L"youtube.txt") == empty_links);
    (void)add_youtube_link_from_menu(a);
    const auto stored = get(root / L"youtube.txt");
    REQUIRE(stored.rfind(empty_links, 0) == 0 && stored.find(a) != stored.npos);
    (void)add_youtube_link_from_menu(a);
    REQUIRE(get(root / L"youtube.txt") == stored);
    check_youtube_txt();
    REQUIRE(g_engine.station_count() == 4 && !g_engine.station_off(2) && g_engine.visible_count() == 3);

    // Direct disk edits remain supported: re-enable B, then remove it again, without using the menu.
    put(root / L"youtube.txt", stored + "Back=" + b + "\r\n");
    reload_youtube_txt();
    REQUIRE(g_engine.visible_count() == 4 && !g_engine.station_off(3) && g_yt_station.at(b) == 3);
    put(root / L"youtube.txt", stored);
    reload_youtube_txt();
    REQUIRE(g_engine.visible_count() == 3 && g_engine.station_off(3));

    // Model a newly read URL and an outdated completion for the same URL, without network.
    fm::YtTrack track{};
    track.title = "sample";
    put(root / L"youtube.txt", stored + c + "\r\n");
    g_yt_known.push_back(c);
    g_yt_tickets[c] = 11;
    g_yt_added.push_back({c, "outdated", {track}, 10});
    g_yt_reading = 1;
    take_added_youtube();
    REQUIRE(!g_yt_station.count(c) && g_engine.station_count() == 4);
    g_yt_added.push_back({c, "newest", {track}, 11});
    g_yt_reading = 1;
    take_added_youtube();
    REQUIRE(g_engine.station_count() == 5 && g_yt_station.at(c) == 4 && g_engine.station_name(4) == L"newest");
    REQUIRE(!fm::yt_started());

    // Menus retain the raw URL/file, but identify share vs watch links by video/playlist.
    const auto before_alias=get(root/L"youtube.txt");
    REQUIRE(add_youtube_link_from_menu("https://www.youtube.com/watch?v=c&si=ignored").find("already saved")!=std::string::npos);
    REQUIRE(get(root/L"youtube.txt")==before_alias);
    REQUIRE(youtube_status(c)=="Ready");
    g_engine.set_tracks(4,{});
    REQUIRE(youtube_status(c)=="Failed");
    const auto slots=g_engine.station_count();
    int queued=0;
    auto fake_queue=[&](const fm::Station &s) {
        ++queued; g_yt_tickets[youtube_key(s.url)]=12; ++g_yt_reading;
    };
    REQUIRE(retry_youtube_link(c,fake_queue)=="Checking the link again.");
    REQUIRE(youtube_status(c)=="Checking");
    REQUIRE(retry_youtube_link(c,fake_queue)!="Checking the link again." && queued==1);
    g_yt_added.push_back({c,"same slot",{track},12}); take_added_youtube();
    REQUIRE(youtube_status(c)=="Ready" && g_engine.station_count()==slots && get(root/L"youtube.txt")==before_alias);
    const std::string missing="https://youtu.be/fresh";
    put(root/L"youtube.txt",before_alias+missing+"\n");
    g_yt_known.push_back(missing); g_yt_tickets[missing]=13; ++g_yt_reading;
    g_yt_added.push_back({missing,"",{},13}); take_added_youtube();
    REQUIRE(youtube_status(missing)=="Failed" && g_engine.station_count()==slots);
    REQUIRE(retry_youtube_link(missing,fake_queue)=="Checking the link again.");
    put(root/L"youtube.txt",before_alias); REQUIRE(reload_youtube_txt());
    g_yt_added.push_back({missing,"stale",{track},12}); take_added_youtube();
    REQUIRE(!g_yt_station.count(missing) && !g_yt_failed.count(missing) && !g_yt_tickets.count(missing) && !fm::yt_started());
    const std::string aliases="# retained\r\nOne=https://youtu.be/AbCdEfGhI12?si=x\r\nTwo=https://music.youtube.com/watch?v=AbCdEfGhI12\r\nPlaylist=https://www.youtube.com/watch?v=AbCdEfGhI12&list=PL1\r\n";
    put(root/L"aliases.txt",aliases);
    const auto distinct=load_youtube((root/L"aliases.txt").wstring());
    REQUIRE(distinct.size()==2 && distinct[0].name==L"One" && distinct[0].url=="https://youtu.be/AbCdEfGhI12?si=x");
    REQUIRE(fm::menu::without_link(aliases,distinct[0].url)=="# retained\r\nPlaylist=https://www.youtube.com/watch?v=AbCdEfGhI12&list=PL1\r\n");
    REQUIRE(fm::menu::youtube_identity(distinct[1].url)==fm::menu::youtube_identity("https://youtube.com/playlist?list=PL1"));
    REQUIRE(fm::menu::youtube_identity("https://www.youtube.com/feed/subscriptions").empty());
    std::cout<<"YouTube identity, source status, retry, stable slots and stale completions passed without network.\n";

    REQUIRE(defaults.at("pad_wheel_next_track")=="UP" && defaults.at("pad_wheel_prev_track")=="DOWN");
    REQUIRE(upgrade_config.pad_wheel_next_track==parse_pad("UP") && upgrade_config.pad_wheel_prev_track==parse_pad("DOWN"));
    REQUIRE(save_option(*fm::menu::field("pad_wheel_prev_track"),"DOWN","L1+DOWN").empty());
    {
        const auto* mode = fm::menu::field("playlist_mode");
        const auto* clock = fm::menu::field("radio_clock");
        REQUIRE(!g_cfg.playlist_mode && g_cfg.radio_clock);
        REQUIRE(save_option(*mode,"0","1").empty() && g_cfg.playlist_mode && g_cfg.radio_clock);
        REQUIRE(load_config((root/L"radio.ini").wstring()).playlist_mode);
        REQUIRE(save_option(*clock,"1","0").empty() && g_cfg.playlist_mode && !g_cfg.radio_clock);
        REQUIRE(save_option(*mode,"1","0").empty() && !g_cfg.playlist_mode && !g_cfg.radio_clock);
        REQUIRE(save_option(*clock,"0","1").empty() && g_cfg.radio_clock);
        REQUIRE(save_option(*mode,"0","1").empty() && g_cfg.radio_clock);
        REQUIRE(save_option(*mode,"1","0").empty() && !g_cfg.playlist_mode && g_cfg.radio_clock);
        REQUIRE(!load_config((root/L"radio.ini").wstring()).playlist_mode);
    }
    REQUIRE(g_cfg.pad_wheel_prev_track==parse_pad("L1+DOWN"));
    REQUIRE(save_option(*fm::menu::field("pad_wheel_prev_track"),"L1+DOWN","DOWN").empty());
    REQUIRE(save_option(*fm::menu::field("pad_wheel_next_track"),"UP","").empty());
    REQUIRE(g_cfg.pad_wheel_next_track==0);
    REQUIRE(save_option(*fm::menu::field("pad_wheel_next_track"),"","UP").empty());
    // Settings save updates the live value but not other pending or unrelated keys.
    REQUIRE(save_option(*fm::menu::field("volume"), "35", "64").empty());
    REQUIRE(g_engine.volume() == 64);
    REQUIRE(get(root / L"radio.ini").find(hidden) != std::string::npos);
    REQUIRE(!save_option(*fm::menu::field("volume"), "35", "90").empty());
    REQUIRE(g_engine.volume() == 64);
    REQUIRE(!save_option(*fm::menu::field("mode"), "wheel", "hotkey").empty());
    REQUIRE(!save_option(*fm::menu::field("silence_clone"), "0", "1").empty());
    REQUIRE(get(root / L"radio.ini").find(hidden) != std::string::npos);
    REQUIRE(g_cfg.wheel_mode);
    REQUIRE(save_option(*fm::menu::field("now_playing"), "1", "2").empty());
    REQUIRE(g_cfg.now_playing == 2 &&
            fm::menu::values(get(root / L"radio.ini")).at("now_playing") == "2");
    g_np_card_ms = g_np_skip_ms = g_np_radio_ms = g_np_src_ms = 123;
    REQUIRE(save_option(*fm::menu::field("now_playing"), "2", "0").empty());
    REQUIRE(g_cfg.now_playing == 0 && !(g_np_card_ms || g_np_skip_ms || g_np_radio_ms || g_np_src_ms));
    // An old INI may still contain obsolete keys. They are inert and ordinary
    // option edits must not rewrite unrelated entries on disk.
    REQUIRE(get(root / L"radio.ini").find("key_menu=F7\r\npad_menu=CREATE+R3")!=std::string::npos);
    REQUIRE(save_option(*fm::menu::field("station_name"), "Custom", narrow(L"FM \u0416")).empty());
    REQUIRE(get(root / L"radio.ini").find(narrow(L"FM \u0416")) != std::string::npos);
    REQUIRE(g_cfg.station_name==narrow(L"FM \u0416"));
    REQUIRE(save_option(*fm::menu::field("song_lines"),"1","0").empty() && !g_cfg.song_lines);
    REQUIRE(save_option(*fm::menu::field("world_share"),"10","22").empty() && g_cfg.world_share==22);
    REQUIRE(save_option(*fm::menu::field("world_genre"),"any","none").empty() && g_cfg.world_genre=="none");
    REQUIRE(!save_option(*fm::menu::field("custom_logo"),"logo.png","next.png").empty() && g_cfg.custom_logo=="logo.png");
    auto saved = get(root / L"radio.ini");
    HANDLE lock =
        CreateFileW((root / L"radio.ini").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    REQUIRE(lock != INVALID_HANDLE_VALUE);
    REQUIRE(!save_option(*fm::menu::field("volume"), "64", "88").empty());
    CloseHandle(lock);
    REQUIRE(get(root / L"radio.ini") == saved && g_engine.volume() == 64);
    // Keyboard/controller navigation and mouse hit testing use the same menu state.
    g_menu.close();
    g_menu.open();
    REQUIRE(g_menu.view().title=="Playback & volume");
    g_menu.scroll(-100);
    for (int i=0; i<g_menu.view().total; ++i) {
        const auto v=g_menu.view();
        if (v.rows[v.selected-v.first]=="Volume") break;
        g_menu.scroll(1);
    }
    g_menu.choose();
    REQUIRE(g_menu.view().title=="Playback & volume" && g_menu.adjusting_slider());
    g_menu.change(1);
    REQUIRE(get(root/L"radio.ini")==saved);
    g_menu.flush_slider();
    REQUIRE(g_engine.volume()==65 && get(root/L"radio.ini")==fm::menu::edited(saved,"volume","65"));
    g_menu.back();
    g_menu.close();
    // Removing the last source leaves an empty Local Music, not a hidden playing YouTube slot.
    g_engine.stop();
    g_engine.start(&logf, {{L"Last", a, true}}, {}, false, 35, 0);
    g_has_local = false;
    g_yt_known = {a};
    g_yt_station = {{a, 0}};
    g_yt_tickets.clear();
    put(root / L"youtube.txt", "Last=" + a + "\r\n");
    (void)g_menu.act.remove(a);
    check_youtube_txt();
    REQUIRE(g_has_local && g_engine.visible_count() == 1 && g_engine.station_count() == 2 && g_engine.station_off(0));
    REQUIRE(g_engine.station_name(g_engine.station_index()) == L"Local Music");
    REQUIRE(check_local_library(root)==0);
    REQUIRE(check_cache_live(root)==0);
    REQUIRE(check_menu_level_live(root)==0);
    fm::level_start(nullptr,(root/L"level").wstring(),{true,-12,false},{});
    const bool level_saved = save_option(*fm::menu::field("level_mode"),"track","album").empty() &&
        save_option(*fm::menu::field("level_target"),"-12","-15").empty() &&
        fm::level_track_config().album && fm::level_track_config().target==-15 &&
        save_option(*fm::menu::field("level_songs"),"1","0").empty() && !fm::level_track_config().on;
    fm::level_stop(); REQUIRE(level_saved);
    REQUIRE(check_spotify_live(root)==0);
    std::cout << "PASS: menu navigation, cancel, v1.6.1 settings migration, Now Playing, stable sources, "
                 "clipboard/file YouTube edits, stale completions, empty library, no network.\n";
    return 0;
}
