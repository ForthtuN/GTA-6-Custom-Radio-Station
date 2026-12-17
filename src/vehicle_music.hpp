#pragma once
#include <cstdint>
struct ExitGesture {
    uint64_t secondBy = 0, exitBy = 0;
    bool playing = false;
    bool update(uint64_t now, bool tap, bool seated, bool newCar, bool eligible) {
        if (newCar) *this = {};
        if (now > secondBy) secondBy = 0;
        if (now > exitBy) exitBy = 0;
        if (tap && secondBy) {
            secondBy = 0;
            exitBy = now + 3000; // allow time for the exit animation
        } else if (tap && eligible) secondBy = now + 550;
        if (!seated && exitBy) playing = true;
        return playing || secondBy || exitBy;
    }
};
// Keep a virtual Custom selection; never force a game station change.
struct VehicleMusic {
    bool active = false;
    bool heardRadio = false;
    uint32_t initial = 0;
    void enter(bool enabled) {
        active = enabled;
        heardRadio = false;
        initial = 0;
    }
    bool follow(uint32_t station, bool on) {
        if (!active) return false;
        if (!on && heardRadio) return active = false;
        if (on && station && station != 0xffffffffu) {
            heardRadio = true;
            if (!initial) initial = station;
            if (station != initial) active = false;
        }
        return active;
    }
};
