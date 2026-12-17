// lyrics.hpp  --  the current song's synced lyrics (LRCLIB), one line at a time.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "radio_engine.hpp"

namespace fm {

struct LyricLine {
    double t = 0.0;       // seconds
    std::string text;     // UTF-8, tags and timestamps removed
};

// One worker thread fetches lyrics for the song the game is playing, once per song. The game tick only
// hands over the song and asks for the line at a position; it never waits on the network.
class Lyrics {
public:
    void start(LogFn log, const std::wstring& data_dir);
    void stop();

    // Called from the game tick with the song now playing and its position in seconds. Returns the line
    // active at pos_s, or an empty string while the song's lyrics are not loaded / it has none.
    std::string tick(const std::string& title, const std::string& artist, double len_s, double pos_s);

private:
    struct Request {
        std::string key, title, artist;
        double len = 0.0;
    };
    void worker();
    bool load(const Request& r, std::shared_ptr<const std::vector<LyricLine>>& out);
    bool fetch(const Request& r, std::string& lrc, bool& found);

    LogFn log_ = nullptr;
    std::wstring dir_;
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool quit_ = false, pending_ = false, in_flight_ = false;
    Request want_;
    std::string want_key_;
    std::shared_ptr<const std::vector<LyricLine>> lines_;
    std::string lines_key_;
    std::unordered_map<std::string, unsigned long long> retry_at_;   // GetTickCount64() before this
    std::unordered_map<std::string, std::shared_ptr<const std::vector<LyricLine>>> mem_;
};

} // namespace fm
