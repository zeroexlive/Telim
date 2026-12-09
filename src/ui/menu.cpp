// Telim — context menus. See menu.h.

#include "ui/menu.h"

#include <cui/cui_icons.h>

#include "ui/fluid_assets.h"

namespace telim::menu {

namespace {

MenuItem item(const char *label, MenuAction action, const char *icon = nullptr,
              bool enabled = true, bool destructive = false,
              const char *packIcon = nullptr) {
    MenuItem it;
    it.label = label;
    it.icon = icon;
    it.enabled = enabled;
    it.destructive = destructive;
    it.action = (int)action;
    it.packIcon = packIcon;
    return it;
}

// Blank slot-keeper for a pack-icon row: cui_menu_item_ex draws its icon
// from a glyph string only, so the raster icon is overlaid on the row
// (see renderMenuItems) while this string reserves the 16px icon slot
// without drawing anything. The Lucide icon font has no blank glyph
// with a 16px advance (its .notdef advance is 0), so the slot is four
// U+00A0 no-break spaces: each falls back to Inter (4.5px at 16pt),
// 4 x 4.5 = 18px, i.e. labels on pack rows sit 2px further right than
// on glyph rows (16px slot). The raster itself sits exactly in the
// 16px slot, and the spaces render nothing (no contours in Inter).
// Deliberately NOT a real icon: this is spacing, never a faked glyph.
const char *kPackIconSlot = "\xC2\xA0\xC2\xA0\xC2\xA0\xC2\xA0";

// Shared item rendering for drawMenu / drawPopoverMenu: separators,
// icons, disabled and destructive styles; returns the chosen action.
int renderMenuItems(cui_ctx *ui, const Menu &menu) {
    int chosen = 0;
    const bool dark = telim::fluid_assets::dark_theme(ui);
    for (const MenuItem &it : menu.items) {
        if (it.label.empty()) {
            cui_menu_separator(ui);
            continue;
        }
        cui_menu_item_opts io{};
        io.shortcut = it.shortcut;
        io.danger = it.destructive;
        io.disabled = !it.enabled;
        // Pack art only for enabled rows: a disabled row's raster would
        // not inherit the item's disabled opacity (it is an overlay, not
        // a child of the item node), so disabled rows keep the glyph
        // exactly as before. Missing art falls back the same way.
        cui_texture packTex = 0;
        if (it.enabled && it.packIcon)
            packTex = telim::fluid_assets::icon_texture(ui, it.packIcon, dark);
        if (!packTex) {
            io.icon = it.icon;
            if (cui_menu_item_ex(ui, it.label.c_str(), &io)) chosen = it.action;
            continue;
        }
        // STACK overlay (the same shape fluid_assets::icon_button
        // uses): the menu item itself still owns all behaviour — hover
        // bg, arrow-key nav, Enter to pick, popup close on choose —
        // and the 16px raster paints above it in the icon slot.
        // cui_menu_item_ex builds its row as pad 10 / icon 16 / gap 10
        // / label (cui_overlay.c), so the overlay row below reproduces
        // exactly that geometry: pad-left 10, 16px image. The overlay
        // row and image are plain non-interactive nodes, so hover and
        // clicks still reach the item underneath.
        io.icon = kPackIconSlot;
        cui_box st{};
        st.dir = CUI_STACK;
        st.width = CUI_FILL;
        st.height = CUI_PX(32);  // cui_menu_item_ex row height
        st.justify = CUI_JUSTIFY_CENTER;
        cui_box_begin(ui, &st);
        if (cui_menu_item_ex(ui, it.label.c_str(), &io)) chosen = it.action;
        cui_box overlay{};
        overlay.dir = CUI_ROW;
        overlay.pad_left = 10;
        overlay.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &overlay);
        cui_image_opts imo{};
        imo.width = CUI_PX(16);
        imo.height = CUI_PX(16);
        // Pack icons are monochrome ink; tint a destructive row danger
        // so it keeps the red icon the glyph had (label + hover bg
        // already stay danger via io.danger).
        if (it.destructive) imo.tint = CUI_COLOR_DANGER;
        cui_image_ex(ui, packTex, &imo);
        cui_box_end(ui);  // overlay row
        cui_box_end(ui);  // stack
    }
    return chosen;
}

}  // namespace

Menu chatContextMenu(const data::Chat &chat) {
    Menu menu;
    // Mute/Unmute flips with the current mute state (menu_mute.cpp
    // ToggleMuteForever; mute is a notification setting, muteFor).
    if (chat.mute == data::Chat::Mute::Muted)
        menu.items.push_back(
            item("Unmute", MenuAction::kUnmute, CUI_ICON_VOLUME_2, true,
                 false, "volume"));
    else {
        menu.items.push_back(item("Mute", MenuAction::kMute, CUI_ICON_VOLUME_X,
                                  true, false, "mute"));
        // "Mute for…" opens the duration picker (presets + custom —
        // completion tranche). The plain Mute row above stays the
        // forever toggle (menu_mute.cpp ToggleMuteForever); Telim has
        // no submenu primitive, so the durations live behind this row.
        menu.items.push_back(item("Mute for…", MenuAction::kMuteCustom,
                                  CUI_ICON_CLOCK, true, false, "clock"));
    }
    // Mark as read: only meaningful while there is something unread.
    MenuItem markRead = item("Mark as read", MenuAction::kMarkRead,
                             CUI_ICON_CHECK_CHECK, true, false,
                             "check-double");
    markRead.enabled = chat.unread > 0 || chat.unreadMentions > 0 ||
                       chat.unreadReactions > 0 || chat.unreadPollVotes > 0;
    menu.items.push_back(markRead);
    // Pin/Unpin flips with the pinned flag.
    if (chat.pinned)
        menu.items.push_back(item("Unpin", MenuAction::kUnpin, CUI_ICON_MAP_PIN,
                                  true, false, "unpin"));
    else
        menu.items.push_back(item("Pin", MenuAction::kPin, CUI_ICON_MAP_PIN,
                                  true, false, "pin"));
    // TODO(P2): verify against a newer TDLib — no archive function in td_api.tl 1.8.71
    MenuItem archive = item("Archive", MenuAction::kArchive, CUI_ICON_ARCHIVE,
                            true, false, "archive");
    archive.enabled = false;
    menu.items.push_back(archive);
    // Secret chats (TDLib-only): closeSecretChat ends the encrypted
    // chat (td_api.tl:17132). Destructive: the chat and its messages
    // are gone on this device.
    if (chat.isSecret())
        menu.items.push_back(item("Close secret chat",
                                  MenuAction::kCloseSecretChat,
                                  CUI_ICON_TRASH_2, true, true));
    return menu;
}

Menu messageContextMenu(const data::Message &msg, bool mine) {
    Menu menu;
    menu.items.push_back(item("Reply", MenuAction::kReply, CUI_ICON_UNDO_2,
                              true, false, "reply"));
    menu.items.push_back(item("Forward", MenuAction::kForward,
                              CUI_ICON_SKIP_FORWARD, true, false, "forward"));
    MenuItem copy = item("Copy text", MenuAction::kCopy, CUI_ICON_COPY, true,
                         false, "copy");
    copy.enabled = !msg.text.empty();
    menu.items.push_back(copy);
    // Edit is offered for the user's own messages only. (TDLib edit
    // rights for others' messages depend on chat admin rights, which
    // the model does not carry — the item is omitted, not faked.)
    if (mine)
        menu.items.push_back(item("Edit", MenuAction::kEdit, CUI_ICON_PENCIL,
                                  true, false, "edit"));
    // Delete is always offered; the caller decides revoke vs
    // delete-for-self from the chat type and the user's rights.
    // NOTE: deleting OTHERS' messages for everyone requires admin rights
    // in groups/channels — Telim does not model per-chat admin rights
    // yet, so main.cpp must confirm (and, for others' messages, only
    // offer delete-for-all when the user is known to be an admin).
    menu.items.push_back(item("Delete", MenuAction::kDelete, CUI_ICON_TRASH_2,
                              true, true, "delete"));
    menu.items.push_back(item("React", MenuAction::kReact, CUI_ICON_HEART,
                              true, false, "reaction-heart"));
    // Pin / Unpin (boxes-A): the label flips with the message's pinned
    // state (td_api.tl:7232 `message.is_pinned`, updateMessageIsPinned
    // :11705; pin is pinChatMessage :15299, unpin unpinChatMessage
    // :15305). Previously the menu offered "Pin" only — the model
    // carried no per-message pinned state, so unpinning was deferred.
    if (msg.isPinned)
        menu.items.push_back(item("Unpin message", MenuAction::kUnpinMessage,
                                  CUI_ICON_MAP_PIN, true, false, "pin"));
    else
        menu.items.push_back(item("Pin message", MenuAction::kPinMessage,
                                  CUI_ICON_MAP_PIN, true, false, "pin"));
    // Report this message (boxes-A report box: multi-step reportChat
    // flow; reasons come from the server, never a local list).
    menu.items.push_back(item("Report", MenuAction::kReportMessage,
                              CUI_ICON_FLAG, true, false, "flag"));
    // Translate this message (boxes_b.cpp: the dialog shows the
    // original above the translation; translateMessageText is the
    // TDLib call, td_api.tl:13699). Text messages only.
    MenuItem translate = item("Translate", MenuAction::kTranslate,
                              CUI_ICON_GLOBE, true, false,
                              "languages");
    translate.enabled = !msg.text.empty();
    menu.items.push_back(translate);
    return menu;
}

Menu muteDurationMenu(bool muted) {
    Menu menu;
    // menu.md §2.3: ToggleMuteForever flips mute on/off; the full menu
    // offers preset durations and a custom duration. The 8-hour default
    // (kMuteDurSecondsDefault = 8 * 3600) is the first preset.
    if (muted) {
        menu.items.push_back(item("Unmute", MenuAction::kUnmuteAction,
                                  CUI_ICON_VOLUME_2, true, false, "volume"));
    } else {
        menu.items.push_back(item("Mute forever", MenuAction::kMuteForever,
                                  CUI_ICON_VOLUME_X, true, false, "mute"));
        menu.items.push_back(item("Mute for 1 hour", MenuAction::kMute1Hour,
                                  CUI_ICON_CLOCK, true, false, "clock"));
        menu.items.push_back(item("Mute for 8 hours", MenuAction::kMute8Hours,
                                  CUI_ICON_CLOCK, true, false, "clock"));
        menu.items.push_back(item("Mute for 2 days", MenuAction::kMute2Days,
                                  CUI_ICON_CLOCK, true, false, "clock"));
        menu.items.push_back(item("Custom duration…", MenuAction::kMuteCustom,
                                  CUI_ICON_CLOCK, true, false, "clock"));
    }
    return menu;
}

Menu sendOptionsMenu(bool canSchedule, bool canSendWhenOnline) {
    Menu menu;
    // menu.md §3 rows 1-3 (FillSendMenu): silent send, schedule, send
    // when online (only for Type::ScheduledToUser — the flag stands in
    // for that here).
    menu.items.push_back(item("Send silently", MenuAction::kSendSilent,
                              CUI_ICON_BELL, true, false, "bell"));
    MenuItem schedule = item("Schedule message", MenuAction::kSchedule,
                             CUI_ICON_CLOCK, true, false, "schedule");
    schedule.enabled = canSchedule;
    menu.items.push_back(schedule);
    MenuItem online = item("Send when online", MenuAction::kSendWhenOnline,
                           CUI_ICON_CLOCK, true, false, "clock");
    online.enabled = canSendWhenOnline;
    menu.items.push_back(online);
    return menu;
}

int64_t muteActionSeconds(MenuAction action) {
    switch (action) {
        case MenuAction::kMuteForever: return -1;
        case MenuAction::kMute1Hour: return 3600;
        case MenuAction::kMute8Hours: return 8 * 3600;
        case MenuAction::kMute2Days: return 2 * 24 * 3600;
        case MenuAction::kMuteCustom: return -2;  // needs the picker
        case MenuAction::kUnmute:
        case MenuAction::kUnmuteAction: return 0;
        default: return -2;
    }
}

const char *disabledReason(const Menu &menu, MenuAction action) {
    for (const MenuItem &it : menu.items) {
        if (it.action == (int)action && !it.enabled) {
            if (action == MenuAction::kArchive)
                return "Archive is not available yet: no archive function "
                       "in TDLib v1.8.71 (verify against a newer TDLib).";
            return "This action is not available here.";
        }
    }
    return nullptr;
}

const char *sendActionNote(MenuAction action) {
    (void)action;
    return nullptr;  // all send-options rows are implemented now
}

int drawMenu(cui_ctx *ui, const char *id, const Menu &menu) {
    if (!ui || !id) return 0;
    int chosen = 0;
    if (cui_context_menu_begin(ui, id)) {
        chosen = renderMenuItems(ui, menu);
        cui_context_menu_end(ui);
    }
    return chosen;
}

int drawPopoverMenu(cui_ctx *ui, const char *id, const Menu &menu) {
    if (!ui || !id) return 0;
    int chosen = 0;
    cui_popover_opts po{};
    po.placement = CUI_PLACE_BOTTOM_START;
    po.width = 220;
    if (cui_popover_begin(ui, id, &po)) {
        chosen = renderMenuItems(ui, menu);
        cui_popover_end(ui);
    }
    return chosen;
}

}  // namespace telim::menu
