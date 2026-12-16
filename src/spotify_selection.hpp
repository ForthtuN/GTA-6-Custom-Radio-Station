#pragma once
#include <atomic>
#include <cstdint>
#include <string_view>

namespace fm {
// One engine-side writer selects the source. A single word carries the entire activation to
// either local SMTC or the helper: a running session never observes half an edit or changes player.
class SpotifySelection {
public:
    void preferences(std::string_view player, bool launch) { pending_ = encode(player, launch); }
    void apple_preferences(std::string_view player, bool launch) { apple_ = encode(player, launch); }
    void tidal_preferences(std::string_view player, bool launch) { tidal_ = encode(player, launch); }
    uint32_t select(int next) {
        const auto previous = active_.load();
        if (target(previous) == next) return previous;
        const auto policy = next == 1 ? pending_.load() : next == 2 ? apple_.load() : next == 3 ? tidal_.load() : 0u;
        const auto word = ((previous & ~31u) + 32u) | (policy << 2) | static_cast<unsigned>(next);
        active_ = word;
        return word;
    }
    uint32_t current() const { return active_.load(); }
    void receive(uint32_t word) { active_ = word; } // helper-side mirror
    static int target(uint32_t word) { return word & 3u; }
    static bool launch(uint32_t word) { return (word & 16u) != 0; }
    static bool should_launch(uint32_t word,bool audible,bool launched) {
        return audible && target(word)!=0 && launch(word) && !launched && player(word)!="browser";
    }
    static std::string_view player(uint32_t word) {
        constexpr std::string_view names[]={"auto","app","browser","window"};
        return names[(word>>2)&3u];
    }
private:
    static unsigned encode(std::string_view p, bool open) {
        return (p=="app" ? 1u : p=="browser" ? 2u : p=="window" ? 3u : 0u) | (open ? 4u : 0u);
    }
    std::atomic<uint32_t> pending_{4}, apple_{4}, tidal_{4}, active_{0};
};
} // namespace fm
