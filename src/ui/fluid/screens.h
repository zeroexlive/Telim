// Telim Fluid inspector — the right-hand info panel from DESIGN_SYSTEM.md
// (group/user/channel variants: avatar, title, status, media tabs).
//
// What P1 can actually fill: title, kind, status text and the avatar
// initials. Members, shared media and the quick actions (Mute / Add /
// Search) need backend calls P1 never wired, so they are NOT shown as
// working controls: the media tabs show an honest empty state instead,
// and the member list and quick actions are omitted until the backend
// exists (see README "Not yet built"). Nothing here invents data.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

namespace fluid {

struct FluidInspectorData {
    const char *title = "";       // chat title
    const char *kind = "Chat";    // "Chat" / "Group" / "Channel" / "Bot" / "Saved"
    const char *status = "";      // presence or member summary
    const char *avatarName = "";  // name used for the avatar initials
    bool hasChat = false;         // false -> draw the empty state

    // Shared media for the active tab (P2 media tranche), filled by
    // the caller (main.cpp) from Session::sharedMedia (live) or from
    // the chat window (mock). The inspector renders them and reports
    // a click via clickedSharedMediaId; the caller opens the viewer.
    struct SharedMediaEntry {
        int64_t messageId = 0;
        std::string kind;  // "photo"|"video"|"document"|"audio"|"voice"|…
        std::string title;     // file name / caption
        std::string localPath; // TDLib cache path ("" when not downloaded)
        bool isLocal = false;
        int64_t size = 0;
        int duration = 0;      // seconds (video/audio/voice)
        cui_texture thumb = 0; // cached thumbnail texture (0 = none)
    };
    const std::vector<SharedMediaEntry> *sharedMedia = nullptr;
    bool sharedMediaLoading = false;  // request in flight, no data yet
    int64_t clickedSharedMediaId = 0;  // set by the draw on click
};

// Draw the inspector contents inside the caller's column/popover.
// `tab` is the active media tab (0 Media, 1 Files, 2 Links, 3 Voice),
// read and written. Returns true when the user asked to close it.
bool fluid_draw_inspector(cui_ctx *ui, FluidInspectorData &data, int &tab);

}  // namespace fluid
