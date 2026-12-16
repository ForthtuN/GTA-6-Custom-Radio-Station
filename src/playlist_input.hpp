#pragma once

#include "radio_engine.hpp"
#include <cstddef>
#include <cstdint>

namespace fm {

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

} // namespace fm