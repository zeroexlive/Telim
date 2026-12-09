// Telim Fluid widgets — the shared components from DESIGN_SYSTEM.md:
// rail nav item, list tab bar, section labels, chat rows. They are drawn
// with CUI v1.5.0 primitives only and take plain data (no dependency on
// Telim's store), so the screens stay thin adapters over the live store.

#pragma once

#include <cui/cui.h>

namespace fluid {

// Rail nav item (DESIGN_SYSTEM.md: 60x57, icon + 10px label, active tint
// + 3px edge indicator, unread badge). The item is railW-4 wide (72px at
// the 76px rail, not the spec's 60) so the label and the badge fit side
// by side without truncating ("Personal", "Channels").
// 76px the item shows icon + label + badge; on the compact rail (<76px)
// it is icon-only (the tooltip carries the label). Returns true when clicked.
// `packIcon` is the Fluid pack id (raster icon); `cuiFallback` is the CUI
// glyph drawn when the pack art is unavailable.
bool fluid_rail_item(cui_ctx *ui, const char *packIcon, const char *cuiFallback,
                     const char *label, int badge, bool active, float railW);

// Tab bar (All / Unread / Groups / Channels, 28-32 high). Returns the
// clicked tab index, or -1 when nothing was clicked.
int fluid_tab_bar(cui_ctx *ui, const char *const *tabs, int count, int active);

// Small-caps section label ("PINNED", "RECENT").
void fluid_section_label(cui_ctx *ui, const char *label);

// Chat row (68px comfortable, 56px compact; avatar 44 / 36). `status`
// is the presence string ("online" draws the online dot). Returns true
// when the row is clicked.
bool fluid_chat_row(cui_ctx *ui, const char *name, const char *last,
                    const char *time, int unread, const char *status,
                    bool selected, bool compact);

}  // namespace fluid
