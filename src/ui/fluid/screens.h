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

#include <cui/cui.h>

namespace fluid {

struct FluidInspectorData {
    const char *title = "";       // chat title
    const char *kind = "Chat";    // "Chat" / "Group" / "Channel" / "Bot" / "Saved"
    const char *status = "";      // presence or member summary
    const char *avatarName = "";  // name used for the avatar initials
    bool hasChat = false;         // false -> draw the empty state
};

// Draw the inspector contents inside the caller's column/popover.
// `tab` is the active media tab (0 Media, 1 Files, 2 Links, 3 Voice),
// read and written. Returns true when the user asked to close it.
bool fluid_draw_inspector(cui_ctx *ui, const FluidInspectorData &data, int &tab);

}  // namespace fluid
