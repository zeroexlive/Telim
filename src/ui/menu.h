// Telim — context menus (menu/ tranche).
//
// A generic popup-menu model plus the specific builders for the chat and
// message context menus and the composer's send-options menu.
//
// Behaviour reference: tdesktop `Telegram/SourceFiles/menu/` as
// documented in ~/workspace/analysis/tdesktop-review/menu.md (own words;
// no tdesktop code copied, tdesktop is GPLv3). Two things that note
// establishes and this module follows:
//   * menu/ itself owns no standalone menu: the big message/chat context
//     menus are assembled by callers (history/, dialogs/) from small
//     building blocks. Telim follows the same shape — the builders here
//     return a Menu; main.cpp (the caller) renders it and executes the
//     chosen action. This module NEVER calls ApiWrap itself.
//   * The send menu is data-driven by its Details (menu_send.cpp
//     FillSendMenu): rows appear/disappear with the send type. The
//     Telim send-options builder takes the same kind of flags.
//
// TDLib facts verified by grep against td_api.tl v1.8.71 (9 Dec 2026):
//   * No archive function exists (no toggleChatIsArchived /
//     setChatPosition). The Archive row is therefore DISABLED, with the
//     reason in disabledReason() — see chatContextMenu().
//   * Silent send / send-when-online / scheduling are messageSendOptions
//     fields (disableNotification, messageSchedulingStateSendWhenOnline,
//     messageSchedulingStateSendAtDate — td_api.tl:6876-6879, 14036).
//     The SCHEDULE action opens the schedule-date picker (completion
//     tranche): choosing it never schedules without a picked date.

#pragma once

#include <cui/cui.h>

#include <string>
#include <vector>

#include "data/model.h"

namespace telim::menu {

// Actions returned by the builders / drawMenu. The int value is what
// goes into MenuItem::action and what drawMenu() returns (0 = none /
// dismissed). Keep the values stable: main.cpp switches on them.
enum class MenuAction {
    kNone = 0,
    kReply = 1,
    kForward = 2,
    kCopy = 3,
    kEdit = 4,
    kDelete = 5,
    kReact = 6,
    kMute = 7,
    kUnmute = 8,
    kMarkRead = 9,
    kPin = 10,
    kUnpin = 11,
    kArchive = 12,
    kSendSilent = 13,
    kSchedule = 14,       // NOT YET IMPLEMENTED — see sendActionNote()
    kSendWhenOnline = 15,
    kMuteForever = 16,
    kMute1Hour = 17,
    kMute8Hours = 18,
    kMute2Days = 19,
    kMuteCustom = 20,     // opens the custom-mute picker (completion)
    kUnmuteAction = 21,   // alias-safe unmute from the mute submenu
    kPinMessage = 22,     // pin one message (pin confirm box)
    kCloseSecretChat = 23,  // closeSecretChat (td_api.tl:17132)
    kUnpinMessage = 24,     // unpin one message (boxes-A: shown when
                            // the message is already pinned)
    kReportMessage = 25,    // report one message (boxes-A report box)
    kTranslate = 26,  // translate one message (translate box, Boxes B)
};

struct MenuItem {
    std::string label;
    const char *icon = nullptr;  // CUI_ICON_* glyph, or nullptr
    // Fluid pack icon id (e.g. "pin"), or nullptr. When set and the pack
    // texture exists, the menu row renders the raster icon in the icon
    // slot; `icon` above stays the fallback (disabled rows and missing
    // art always render the glyph). See renderMenuItems() in menu.cpp.
    const char *packIcon = nullptr;
    bool enabled = true;
    bool destructive = false;
    const char *shortcut = nullptr;
    int action = 0;  // a MenuAction value; 0 = no action (separator rows use an empty label)
};

struct Menu {
    std::vector<MenuItem> items;
};

// --- pure builders (no CUI) --------------------------------------------
// Chat context menu (dialogs row right-click): Mute/Unmute (label flips
// with chat.mute), Mark as read, Pin/Unpin (label flips with
// chat.pinned), Archive. Archive is DISABLED: there is no archive
// function in td_api.tl 1.8.71 — see the TODO(P2) comment on that item
// and disabledReason().
Menu chatContextMenu(const data::Chat &chat);

// Message context menu: Reply, Forward, Copy text, Edit (only when
// `mine` — the item is omitted, not disabled, for others' messages),
// Delete (destructive; the caller decides revoke/self-vs-all from the
// chat type — admin rules for deleting others' messages are NOT modelled
// here, see the comment on the item), React.
Menu messageContextMenu(const data::Message &msg, bool mine);

// Mute submenu (menu/menu_mute.cpp:323-371): mute-forever toggle, preset
// durations (default 8 hours, kMuteDurSecondsDefault = 8 * 3600), and a
// Custom row that opens the duration picker (completion tranche).
Menu muteDurationMenu(bool muted);

// Composers' send-options menu (menu/menu_send.cpp FillSendMenu, rows
// 1-3 of menu.md §3): Send silently, Schedule message, Send when
// online. Rows are only enabled when the corresponding capability flag
// is set. Choosing kSchedule opens the schedule-date picker in the
// caller (completion tranche); it never schedules without a date.
Menu sendOptionsMenu(bool canSchedule, bool canSendWhenOnline);

// --- helpers ------------------------------------------------------------
// Seconds for a mute action: -1 = forever, 0 = unmute, -2 = needs the
// duration picker (kMuteCustom), otherwise the preset duration.
int64_t muteActionSeconds(MenuAction action);

// Human-readable reason an item is disabled, or nullptr when the action
// is not a known-disabled one. Used by main.cpp for the toast shown when
// a disabled row is explained to the user (CUI cannot be clicked on a
// disabled row, so the reason is surfaced by the caller, not here).
const char *disabledReason(const Menu &menu, MenuAction action);

// Note for a send action that is not really available yet, or nullptr.
// All three send-options rows are implemented now (completion tranche:
// silent send, schedule picker, send-when-online), so this always
// returns nullptr — kept for callers that probe it.
const char *sendActionNote(MenuAction action);

// --- rendering ----------------------------------------------------------
// Render `menu` as a CUI context menu anchored to the previous component
// (cui_context_menu_begin: opens on right-click over it). Call once per
// frame while the menu should be available; returns the chosen action id
// (a MenuAction value) or 0 when nothing was chosen / the menu was
// dismissed. An item with an empty label renders as a separator.
// Disabled items are shown disabled; destructive items use the danger
// style. This function never executes an action.
int drawMenu(cui_ctx *ui, const char *id, const Menu &menu);

// Same menu, rendered as a CUI popover the caller opens itself with
// cui_popover_open(). For anchors that are NOT hoverable — CUI chat
// bubbles carry no CUI_NF_INTERACTIVE, so cui_context_menu_begin can
// never open on a bubble: history/ hit-tests the message's rect
// (cui_get_rect) against the mouse and opens this popover on
// right-click instead. Call once per frame, same id as the open call.
int drawPopoverMenu(cui_ctx *ui, const char *id, const Menu &menu);

}  // namespace telim::menu
