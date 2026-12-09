// Telim Fluid inspector — the right-hand info panel from DESIGN_SYSTEM.md
// (group/user/channel variants: avatar, title, status, media tabs).
//
// Profiles + settings tranche: the member list is now filled from the
// foundation model (Session::members), the action row (Call / Mute /
// More, max 3 buttons + More — info.md §2.1) and the tab strip
// (Members / Stories / Gifts / Statistics / Requests — the tabs
// presentation from info.md §7.1) are wired. The tab strip reports
// clicks via clickedInfoPane; the caller opens the full pane dialog.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"

namespace fluid {

struct FluidInspectorData {
    const char *title = "";       // chat title
    const char *kind = "Chat";    // "Chat" / "Group" / "Channel" / "Bot" / "Saved"
    const char *status = "";      // presence or member summary
    const char *avatarName = "";  // name used for the avatar initials
    bool hasChat = false;         // false -> draw the empty state

    // Profile pane (info.md §2.1–2.2): inline members, capped at 5
    // (kMembersInlineMax), filled by the caller from Session::members.
    const std::vector<telim::data::Member> *inlineMembers = nullptr;
    int memberTotalCount = 0;
    bool canManage = false;  // admin/creator: show the Manage button
    bool isMuted = false;    // current mute state (action row label)
    const char *details = "";   // bio / description (one line)
    const char *username = "";  // @username ("" = none)
    // Click reports, read by the caller after the draw:
    // 0 none, 1 members, 2 stories, 3 gifts, 4 statistics, 5 requests,
    // 6 downloads.
    int clickedInfoPane = 0;
    bool clickedMute = false;
    bool clickedCall = false;
    bool clickedMore = false;
    bool clickedManage = false;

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
