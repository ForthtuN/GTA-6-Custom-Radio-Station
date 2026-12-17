// cover_art.hpp  --  the playing song's cover art for the "Now playing" card.
//
// One worker thread reads and decodes the picture once per song: the picture the streaming app
// publishes (Spotify, Apple Music, TIDAL through Windows' media session), a cover.jpg / folder.png
// next to a local song, or the cover art in the file's own tags (what Explorer shows for it).
// The game tick only hands over the song and asks for its picture; it never waits on a read.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fm {

using LogFn = void (*)(const char* fmt, ...);

struct CoverImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;   // w * h * 4, straight alpha, rows top to bottom
};

class CoverArt {
public:
    void start(LogFn log);
    void stop();

    // The song now playing: key changes with every song (and when a player's picture turns up);
    // file = the song's file (empty for streaming apps); art = the encoded picture the player
    // published, if any. Returns the picture once it has been loaded: null while loading, and
    // for a song that has none.
    std::shared_ptr<const CoverImage> tick(const std::string& key, const std::wstring& file,
                                            const std::shared_ptr<const std::vector<uint8_t>>& art,
                                            const std::string& what = {});

private:
    struct Request {
        std::string key;
        std::wstring file;
        std::shared_ptr<const std::vector<uint8_t>> art;
        std::string what;   // the song, for the log
    };
    void worker();
    bool load(const Request& r, std::shared_ptr<const CoverImage>& out);

    LogFn log_ = nullptr;
    std::thread thread_;
    std::mutex mu_;
    std::condition_variable cv_;
    bool quit_ = false, pending_ = false, in_flight_ = false;
    Request want_;
    std::string want_key_;
    std::shared_ptr<const CoverImage> image_;   // the picture for done_key_ (null = the song has none)
    std::string done_key_;
    std::unordered_map<std::string, std::shared_ptr<const CoverImage>> mem_;
};

} // namespace fm
