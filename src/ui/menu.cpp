// Telim — context menus. See menu.h.

#include "ui/menu.h"

#include <cui/cui_icons.h>

namespace telim::menu {

namespace {

MenuItem item(const char *label, MenuAction action, const char *icon = nullptr,
              bool enabled = true, bool destructive = false) {
    MenuItem it;
    it.label = label;
    it.icon = icon;
    it.enabled = enabled;
    it.destructive = destructive;
    it.action = (int)action;
    return it;
}

// Shared item rendering for drawMenu / drawPopoverMenu: separators,
// icons, disabled and destructive styles; returns the chosen action.
int renderMenuItems(cui_ctx *ui, const Menu &menu) {
    int chosen = 0;
    for (const MenuItem &it : menu.items) {
        if (it.label.empty()) {
            cui_menu_separator(ui);
            continue;
        }
        cui_menu_item_opts io{};
        io.icon = it.icon;
        io.shortcut = it.shortcut;
        io.danger = it.destructive;
        io.disabled = !it.enabled;
        if (cui_menu_item_ex(ui, it.label.c_str(), &io)) chosen = it.action;
    }
    return chosen;
}

}  // namespace

Menu chatContextMenu(const data::Chat &chat) {
    Menu menu;
    // Mute/Unmute flips with the current mute state (menu_mute.cpp
    // ToggleMuteForever; mute is a notification setting, muteFor).
    if (chat.mute == data::Chat::Mute::Muted)
        menu.items.push_back(item("Unmute", MenuAction::kUnmute, CUI_ICON_VOLUME_2));
    else {
        menu.items.push_back(item("Mute", MenuAction::kMute, CUI_ICON_VOLUME_X));
        // "Mute for…" opens the duration picker (presets + custom —
        // completion tranche). The plain Mute row above stays the
        // forever toggle (menu_mute.cpp ToggleMuteForever); Telim has
        // no submenu primitive, so the durations live behind this row.
        menu.items.push_back(
            item("Mute for…", MenuAction::kMuteCustom, CUI_ICON_CLOCK));
    }
    // Mark as read: only meaningful while there is something unread.
    MenuItem markRead = item("Mark as read", MenuAction::kMarkRead, CUI_ICON_CHECK_CHECK);
    markRead.enabled = chat.unread > 0 || chat.unreadMentions > 0 ||
                       chat.unreadReactions > 0 || chat.unreadPollVotes > 0;
    menu.items.push_back(markRead);
    // Pin/Unpin flips with the pinned flag.
    if (chat.pinned)
        menu.items.push_back(item("Unpin", MenuAction::kUnpin, CUI_ICON_MAP_PIN));
    else
        menu.items.push_back(item("Pin", MenuAction::kPin, CUI_ICON_MAP_PIN));
    // TODO(P2): verify against a newer TDLib — no archive function in td_api.tl 1.8.71
    MenuItem archive = item("Archive", MenuAction::kArchive, CUI_ICON_ARCHIVE);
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
    menu.items.push_back(item("Reply", MenuAction::kReply, CUI_ICON_UNDO_2));
    menu.items.push_back(item("Forward", MenuAction::kForward, CUI_ICON_SKIP_FORWARD));
    MenuItem copy = item("Copy text", MenuAction::kCopy, CUI_ICON_COPY);
    copy.enabled = !msg.text.empty();
    menu.items.push_back(copy);
    // Edit is offered for the user's own messages only. (TDLib edit
    // rights for others' messages depend on chat admin rights, which
    // the model does not carry — the item is omitted, not faked.)
    if (mine) menu.items.push_back(item("Edit", MenuAction::kEdit, CUI_ICON_PENCIL));
    // Delete is always offered; the caller decides revoke vs
    // delete-for-self from the chat type and the user's rights.
    // NOTE: deleting OTHERS' messages for everyone requires admin rights
    // in groups/channels — Telim does not model per-chat admin rights
    // yet, so main.cpp must confirm (and, for others' messages, only
    // offer delete-for-all when the user is known to be an admin).
    menu.items.push_back(
        item("Delete", MenuAction::kDelete, CUI_ICON_TRASH_2, true, true));
    menu.items.push_back(item("React", MenuAction::kReact, CUI_ICON_HEART));
    // Pin this message (pin_messages_box.cpp: the confirm box asks
    // whether to notify members; unpinning needs the message's pinned
    // state, which the model does not carry yet — deferred, not dropped).
    menu.items.push_back(
        item("Pin message", MenuAction::kPinMessage, CUI_ICON_MAP_PIN));
    return menu;
}

Menu muteDurationMenu(bool muted) {
    Menu menu;
    // menu.md §2.3: ToggleMuteForever flips mute on/off; the full menu
    // offers preset durations and a custom duration. The 8-hour default
    // (kMuteDurSecondsDefault = 8 * 3600) is the first preset.
    if (muted) {
        menu.items.push_back(item("Unmute", MenuAction::kUnmuteAction, CUI_ICON_VOLUME_2));
    } else {
        menu.items.push_back(item("Mute forever", MenuAction::kMuteForever, CUI_ICON_VOLUME_X));
        menu.items.push_back(item("Mute for 1 hour", MenuAction::kMute1Hour, CUI_ICON_CLOCK));
        menu.items.push_back(item("Mute for 8 hours", MenuAction::kMute8Hours, CUI_ICON_CLOCK));
        menu.items.push_back(item("Mute for 2 days", MenuAction::kMute2Days, CUI_ICON_CLOCK));
        menu.items.push_back(item("Custom duration…", MenuAction::kMuteCustom, CUI_ICON_CLOCK));
    }
    return menu;
}

Menu sendOptionsMenu(bool canSchedule, bool canSendWhenOnline) {
    Menu menu;
    // menu.md §3 rows 1-3 (FillSendMenu): silent send, schedule, send
    // when online (only for Type::ScheduledToUser — the flag stands in
    // for that here).
    menu.items.push_back(item("Send silently", MenuAction::kSendSilent, CUI_ICON_BELL));
    MenuItem schedule = item("Schedule message", MenuAction::kSchedule, CUI_ICON_CLOCK);
    schedule.enabled = canSchedule;
    menu.items.push_back(schedule);
    MenuItem online = item("Send when online", MenuAction::kSendWhenOnline, CUI_ICON_CLOCK);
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
