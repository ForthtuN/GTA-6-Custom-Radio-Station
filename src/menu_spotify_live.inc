// Streaming sources that can be turned on and off live: Spotify (media 1), Apple Music (2), TIDAL (3).
struct StreamingSource {
    const char *key;      // radio.ini key
    const char *label;    // shown to the player
    const char *id;       // lasting source id
    const wchar_t *name;  // the source's name on Custom
    int media;
};
static const StreamingSource kStreamingSources[] = {
    {"spotify", "Spotify", "spotify", L"Spotify", 1},
    {"apple_music", "Apple Music", "apple", L"Apple Music", 2},
    {"tidal", "TIDAL", "tidal", L"TIDAL", 3},
};
static const StreamingSource *streaming_source(const std::string &key) {
    for (const auto &s : kStreamingSources)
        if (key == s.key) return &s;
    return nullptr;
}
static int &streaming_station(int media) {
    return media == 2 ? g_apple_station : media == 3 ? g_tidal_station : g_spotify_station;
}
static bool streaming_enabled(int media) {
    return media == 2 ? g_cfg.apple_music : media == 3 ? g_cfg.tidal : g_cfg.spotify;
}

static std::string preflight_spotify_option(const std::string &key, const std::string &value) {
    const StreamingSource *src = streaming_source(key);
    if (!src) return {};
    const int station = streaming_station(src->media);
    // Apple Music is not checked: its Store app keeps no install marker the mod can read.
    if (value == "1" && src->media != 2 && g_cfg.hide_uninstalled && !fm::streaming_app_installed(src->media))
        return std::string(src->label) + " is not installed, so its source stays hidden.";
    int other_missing = 0;   // the other streaming sources' reserved slots, not yet in use
    for (const auto &s : kStreamingSources)
        if (s.media != src->media && streaming_station(s.media) < 0) ++other_missing;
    if (value == "1" && station < 0 &&
        g_engine.station_count() >= fm::RadioEngine::kMaxStations - other_missing - (g_has_local ? 0 : 1))
        return std::string("No room for ") + src->label + ". Remove an unused source and restart the game.";
    if (value == "0" && station >= 0 && !g_engine.station_off(station) &&
        g_engine.visible_count()==1 && !g_has_local && g_engine.station_count()>=fm::RadioEngine::kMaxStations)
        return std::string("Add another music source before turning off ") + src->label + ".";
    return {};
}

static void apply_spotify_option(const std::string &key) {
    if (key=="spotify_player" || key=="spotify_launch") {
        fm::spotify_set_preferences(g_cfg.spotify_player, g_cfg.spotify_launch);
        return;
    }
    if (key=="apple_music_player" || key=="apple_music_launch") {
        fm::spotify_set_apple_preferences(g_cfg.apple_music_player, g_cfg.apple_music_launch);
        return;
    }
    if (key=="tidal_launch") {
        fm::spotify_set_tidal_launch(g_cfg.tidal_launch);
        return;
    }
    const StreamingSource *src = streaming_source(key);
    if (!src) return;
    const bool enabled = streaming_enabled(src->media);
    int &station = streaming_station(src->media);
    const int old = g_engine.station_index();
    // Preflight and append run on the same tick; no other thread can allocate source slots.
    if (enabled && station < 0)
        station = g_engine.add_station({src->name, "", false, src->media});
    if (!enabled && station >= 0 && !g_engine.station_off(station) &&
        g_engine.visible_count()==1 && !g_has_local)
        g_has_local = g_engine.add_station({L"Local Music",""}) >= 0;
    if (station >= 0) source_ids[station] = src->id;
    g_engine.set_station_off(station, !enabled);
    fm::spotify_set_available(g_cfg.spotify, g_cfg.apple_music, g_cfg.tidal);
    if (old != g_engine.station_index()) {
        remember_source();
        g_source_ms = GetTickCount64();
        if (g_cfg.now_playing && !g_user_paused) {
            g_np_src_ms = g_source_ms;
            g_np_src_seq = g_engine.now_playing_seq();
        }
    }
}
