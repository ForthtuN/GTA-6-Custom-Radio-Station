#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>

namespace fm {
// One controller button (or chord) on the open radio wheel that can do one thing on a tap and
// another when held, e.g. Options: tap = next song, hold for 4 seconds = next source.
// Without a hold action a tap fires on press, as wheel buttons always have. With one, the tap
// waits for the release and only fires if the hold time was not reached; the hold fires once,
// when the time is up, so the same press never does both. A press only counts if it started
// while the wheel was open, and closing the wheel cancels it.
struct WheelHold {
    enum Gesture { none, tap, hold };
    bool down = false, armed = false, fired = false;
    uint64_t since = 0;

    // chord: XInput button bits (0 = unbound). pad: buttons down now. hold_ms 0 = hold on press.
    Gesture poll(uint16_t chord, bool has_tap, bool has_hold, uint64_t hold_ms, bool open, uint16_t pad,
                 uint64_t now) {
        // Extra bumpers mean a longer shortcut, as for the other wheel bindings.
        constexpr uint16_t shoulders = 0x0100 | 0x0200;
        const bool is_down = chord && (pad & chord) == chord && !(pad & shoulders & ~chord);
        Gesture g = none;
        if (!open) armed = false;
        if (is_down && !down) {
            since = now;
            fired = false;
            armed = open;
            if (armed && has_tap && !has_hold) g = tap;
        } else if (!is_down && down && armed && has_tap && has_hold && !fired) {
            g = tap;
        }
        if (is_down && armed && has_hold && !fired && now - since >= hold_ms) {
            fired = true;
            g = hold;
        }
        down = is_down;
        return g;
    }
};

// Legend text for a held wheel action: "Next source (hold 4s)", "Play / pause (hold 1.5s)".
// The time comes from radio.ini; 0 means the action fires on press, so no "hold".
inline std::string hold_label(const char* action, float seconds) {
    if (!(seconds > 0)) return action;
    char n[16];
    std::snprintf(n, sizeof n, "%g", std::round(double(seconds) * 10) / 10);
    return std::string(action) + " (hold " + n + "s)";
}
} // namespace fm
