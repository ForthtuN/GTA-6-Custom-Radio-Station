#pragma once

#include "radio_engine.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace fm {

// Prefer the actual wheel opener or a fresh navigation press, not mere pad
// presence (keyboard mappers may expose a virtual XInput controller).
struct PlaylistPromptInput {
    unsigned prev_keys=0, prev_pad=0, pending_mirror=0;
    bool keyboard=false;
    void update(unsigned keys,unsigned pad,bool has_pad) {
        const unsigned ke=keys & ~prev_keys, pe=pad & ~prev_pad;
        if(!has_pad || ke) keyboard=true;
        else if(pe & ~pending_mirror) keyboard=false;
        pending_mirror=ke & ~pe;
        prev_keys=keys; prev_pad=pad;
    }
};

// One cursor per open Custom wheel. Entry, focus regain and queue revision
// changes sample held buttons without replaying them as a new press.
struct PlaylistNavigation {
    enum : unsigned { up=1, down=2, accept=4 };
    size_t selected=0;
    uint64_t revision=0;
    int station=-1;
    unsigned previous=0;
    bool active=false;

    bool update(const PlaylistSnapshot* queue, unsigned buttons) {
        const unsigned pressed=buttons & ~previous;
        previous=buttons;
        if(!queue || queue->entries.empty()) {
            active=false;
            return false;
        }
        if(!active || revision!=queue->revision || station!=queue->station) {
            active=true;
            revision=queue->revision;
            station=queue->station;
            selected=queue->current<queue->entries.size() ? queue->current : 0;
            return false;
        }
        if(selected>=queue->entries.size()) selected=queue->entries.size()-1;
        const bool go_up=(pressed&up)!=0, go_down=(pressed&down)!=0;
        if(go_up && !go_down && selected>0) --selected;
        if(go_down && !go_up && selected+1<queue->entries.size()) ++selected;
        // Don't select an adjacent row accidentally when two actions overlap.
        return (pressed&accept) && !go_up && !go_down;
    }
};

// Explicit focus is separate from the queue's lifetime: opening another song
// temporarily removes its snapshot, but must never return Cross to the game.
struct PlaylistFocus {
    enum : unsigned { up=PlaylistNavigation::up, down=PlaylistNavigation::down,
                      accept=PlaylistNavigation::accept, cancel=8, modifier=16, controls=15 };
    PlaylistNavigation nav;
    bool active=false, focused=false, suppress=false, rearm=false;
    int station=-1;
    unsigned previous=0, drain=0;
    static constexpr uint64_t hold_ms=700;
    uint64_t hold_start=0;
    bool holding=false, tap_previous=false;
    float hold_progress(uint64_t now) const {
        return holding && now>=hold_start ? std::min(1.f,float(now-hold_start)/float(hold_ms)) : 0.f;
    }

    // eligible identifies the confirmed Custom wheel, including temporary
    // missing snapshots. ready is the current (not retained) worker view.
    bool update(bool eligible, int source, const PlaylistSnapshot* ready, unsigned buttons, uint64_t now) {
        tap_previous=false;
        const unsigned pressed=buttons & ~previous;
        previous=buttons;
        const bool draining=drain!=0;
        drain &= buttons;
        const bool was_focused=focused;
        suppress=was_focused || draining;
        if(!eligible || (active && station!=source)) {
            if(was_focused || holding) drain|=buttons&controls;
            suppress=suppress || holding;
            holding=false;
            active=focused=false;
            nav.update(nullptr,buttons);
            station=-1;
            return false;
        }
        if(!active) {
            active=true;
            station=source;
            nav.update(ready,buttons);
            return false;
        }
        if(!focused) {
            // Defer the ordinary previous-track action until release. A
            // continuous 700 ms hold enters focus without changing tracks.
            suppress=suppress || reserves_down(buttons);
            if(ready && !drain && buttons==down && pressed==down) {
                holding=true;
                hold_start=now;
            }
            if(holding) {
                suppress=true;
                if(!ready || draining || (buttons!=down && buttons!=0)) {
                    holding=false;
                    drain|=buttons&down;
                } else if(buttons==0) {
                    tap_previous=now>=hold_start && now-hold_start<hold_ms;
                    holding=false;
                } else if(now>=hold_start && now-hold_start>=hold_ms) {
                    holding=false;
                    focused=true;
                }
            }
            nav.update(nullptr,buttons);
            nav.update(ready,buttons);
            return false;
        }
        if(pressed&cancel) {
            focused=false;
            drain|=buttons&controls;
            nav.update(nullptr,buttons);
            return false;
        }
        return nav.update(ready,buttons);
    }
    static bool reserves_down(unsigned buttons) { return (buttons&down) && !(buttons&modifier); }
    // A disconnected controller or an inactive window can report a false
    // release. Re-sample held navigation on recovery before yielding it.
    void input_lost() { rearm=rearm || capturing() || holding; holding=false; }
    void input_resumed(unsigned buttons) {
        if(rearm) { drain|=buttons&controls; rearm=false; }
    }
    void guard_buttons(unsigned buttons) { drain|=buttons&controls; }
    bool capturing() const { return focused || drain!=0; }
};

} // namespace fm
