// Telim — player bar (bottom of the chat column).
//
// Behaviour reference: tdesktop `media/player/` (media_player.cpp)
// and the player bar in `window/` (review note
// `~/workspace/analysis/tdesktop-review/media.md` §4.1). Fresh code.
//
// The bar is cui_now_playing_ex (artwork, title, artist, scrubber,
// transport) plus a queue panel, volume, repeat/order and speed.
// The AudioEngine owns playback state; this bar owns the playlist.
//
// Deviations from tdesktop, documented here:
//  - The playlist panel is hover-only in tdesktop and has no button;
//    here it is an explicit Queue toggle (CUI has no hover-only
//    panel primitive).
//  - PiP lives in the media viewer (media_viewer.h), not here.
//  - System media controls (MPRIS) are a separate module; see
//    src/media/mpris.h when it lands, otherwise the README's
//    deferred list.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "cui/cui.h"
#include "../media/audio.h"

namespace telim::ui::playerbar {

struct TrackItem {
    std::string title;
    std::string artist;
    std::string path;  // local file path (must be downloaded)
    int64_t chatId = 0;
    int64_t messageId = 0;
    double duration = 0;  // seconds (0 = unknown)
    int32_t fileId = 0;
};

struct PlayerBarState {
    bool visible = false;
    std::vector<TrackItem> queue;
    int queueIndex = 0;
    bool queueOpen = false;
    float volume = 1.0f;
};

// Replace the queue and start playing at startIndex.
void playQueue(PlayerBarState &st, std::vector<TrackItem> queue,
               int startIndex, media::AudioEngine &audio);
// Draw the bar (no-op when !visible). Must be called once per frame
// so end-of-track advance happens.
void drawPlayerBar(cui_ctx *ui, PlayerBarState &st,
                   media::AudioEngine &audio);

}  // namespace telim::ui::playerbar
