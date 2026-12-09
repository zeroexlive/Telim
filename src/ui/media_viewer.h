// Telim — media viewer (photo / video / audio / document).
//
// Behaviour reference: tdesktop `media/view/` (9,645-line monolith in
// tdesktop — Telim splits it: this file is the photo/video/audio/
// document viewer; stories have their own host in stories.h; the
// player bar lives in player_bar.h). Fresh code, no tdesktop code
// pasted.
//
// The viewer is a modal dialog over the chat. Photo display uses
// cui_image_viewer_ex (zoom/pan, wheel zoom, drag pan, double-click
// fit/100%, +/-/0/1 keys); video uses the streaming StreamPlayer
// (src/media/streaming.h) so local files and TDLib downloads go
// through the same code path. Audio/voice uses the AudioEngine and
// cui_waveform_ex.
//
// Deviations from tdesktop, documented here rather than silently
// different:
//  - PiP is an in-window floating panel (CUI has one window — tdesktop
//    opens a separate PiP window). The panel keeps playing while the
//    user browses the chat.
//  - Round-video seeking is unsupported in tdesktop and unsupported
//    here (the seek slider is hidden for round videos).
//  - Space pauses / holding Space speed-boosts in tdesktop video
//    playback; here Space toggles play/pause only (hold-to-boost is
//    not implemented).
//  - The playlist panel is hover-only in tdesktop and has no button;
//    here the player bar has an explicit Queue button (see
//    player_bar.h).
//  - Theme preview mode and poll voting inside the viewer are not
//    built in this tranche (explicitly deferred, not faked).

#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "cui/cui.h"
#include "../data/model.h"
#include "../media/audio.h"
#include "../media/ocr.h"
#include "../media/streaming.h"

namespace telim {
class ApiWrap;  // apiwrap/api_wrap.h — only a pointer is used here
}

namespace telim::ui::mediaviewer {

// One item the viewer can show. Built from a Message (fromMessage) or
// from a local fixture (mock mode).
struct ViewerItem {
    std::string kind;  // "photo"|"video"|"audio"|"voice"|"animation"|
                       // "document"|"sticker"|"videoNote"
    std::string path;  // local file path ("" when not downloaded yet)
    std::string title;         // file name / caption / track title
    std::string caption;       // caption text under the media
    int64_t chatId = 0;
    int64_t messageId = 0;
    int32_t fileId = 0;        // TDLib file id (0 = none / local only)
    int64_t size = 0;          // bytes (0 = unknown)
    int width = 0, height = 0;
    int duration = 0;          // seconds
    bool isLocal = false;      // path exists and is complete
    bool supportsStreaming = false;
    bool isRound = false;      // video note
    std::vector<uint8_t> waveform;  // voice-note peaks
    std::string performer;     // audio performer
};

ViewerItem fromMessage(const data::Message &m);

struct ViewerState {
    bool open = false;
    bool pip = false;  // in-window floating panel (see header note)
    ViewerItem item;
    std::vector<ViewerItem> album;  // siblings for prev/next
    int albumIndex = 0;

    // Photo state (owned texture, destroyed on close / item change).
    cui_texture tex = 0;
    int texW = 0, texH = 0;
    cui_image_view view{};  // zoom/pan (zeroed = fit)
    bool flippedH = false, flippedV = false;
    bool loaded = false;
    std::string error;  // set when the file cannot be opened

    // Video state.
    std::unique_ptr<media::StreamPlayer> player;
    double lastTick = 0;     // wall clock of the last tick
    float volume = 1.0f;
    double speed = 1.0;

    // Audio / voice state.
    std::vector<float> peaks;  // 0..1, from waveformPeaks / voice waveform
    float waveProgress = 0;    // 0..1, written by cui_waveform_ex on seek

    // OCR (media.md §2.12): platform recognition over the photo.
    // The state is reset per item in loadItem(); the panel is drawn
    // by drawMediaViewer when st.ocr.panelOpen is set.
    media::OcrState ocr;

    // Callbacks wired by main.cpp (no-op when unset).
    std::function<void(int64_t chatId, int64_t messageId)> onForward;
    std::function<void(int64_t chatId, int64_t messageId)> onDelete;
    std::function<void(int64_t chatId, int64_t messageId)> onGoToMessage;
    // Open the photo editor for the current item (photos only).
    std::function<void(const ViewerItem &item)> onEdit;
    // Download a file range for streaming (live mode): the fetch
    // handler the StreamPlayer calls. Set by main.cpp from
    // ApiWrap::files().downloadFile; null in mock mode.
    media::RangeLoader::FetchFn fetchFn;
};

void openViewer(ViewerState &st, ViewerItem item,
                std::vector<ViewerItem> album = {}, int albumIndex = 0);
void closeViewer(ViewerState &st);
// Draw the modal viewer (and the PiP panel when st.pip is set and the
// dialog was closed into PiP). `audio` is the shared AudioEngine;
// `api` may be null (mock mode — no downloads, local files only).
// Returns true when the viewer was closed this frame.
bool drawMediaViewer(cui_ctx *ui, ViewerState &st, media::AudioEngine &audio,
                     telim::ApiWrap *api);
// Draw only the PiP floating panel (called from the main frame when
// the modal dialog is not open but st.pip is set).
void drawPipPanel(cui_ctx *ui, ViewerState &st, media::AudioEngine &audio);

}  // namespace telim::ui::mediaviewer
