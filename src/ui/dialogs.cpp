// Telim — dialogs/: chat list. See dialogs.h for the spec and the
// TDLib verification notes. Fresh code on CUI v1.5.0; no tdesktop code.

#include "ui/dialogs.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include <cui/cui_icons.h>

#include "tdlib_client.h"
#include "ui/fluid/widgets.h"
#include "ui/fluid_assets.h"
#include "ui/menu.h"

namespace telim::dialogs {

namespace {

// ASCII case-insensitive substring (same helper as main.cpp's
// ci_contains; Telegram search itself is Unicode-aware, but Telim's
// list filter is ASCII-folded in this tranche — non-ASCII queries
// still match when the case already agrees).
std::string lowerAscii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

bool ciContains(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return lowerAscii(hay).find(lowerAscii(needle)) != std::string::npos;
}

// Pinned-first, then order desc; deterministic tie-break by chat id.
bool chatOrderLess(const data::Chat *a, const data::Chat *b) {
    if (a->pinned != b->pinned) return a->pinned > b->pinned;
    if (a->order != b->order) return a->order > b->order;
    return a->id < b->id;
}

bool matchesQuery(const data::Chat &chat, const std::string &query) {
    if (query.empty()) return true;
    // dialogs.md §2.9: "@" alone lists chats with unread mentions.
    if (query == "@") return chat.unreadMentions > 0;
    return ciContains(chat.title + " " + chat.lastText, query);
}

void text(cui_ctx *ui, const char *s, cui_font font, float size,
          cui_color color, bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

// One chat row, 62px comfortable / 56px compact (dialogs.md §2.2:
// dialog row 62px; Fluid's own row is 68px — this tranche follows the
// note's 62px). Avatar 44/36, name + time, preview + badge. Returns
// true when the row was clicked. Typing replaces the preview line
// (dialogs.md §4.1); mentions get their own "@N" marker next to the
// badge because the model keeps them as a separate counter
// (dialogs.md §2.2 badge icons; data.md §4.3 four counters).
bool drawDialogRow(cui_ctx *ui, const data::Chat &chat, bool selected,
                   bool compact) {
    const float rowH = compact ? 56.0f : 62.0f;
    const float avatarSize = compact ? 36.0f : 44.0f;
    cui_card_opts co{};
    co.width = CUI_FILL;
    co.height = CUI_PX(rowH);
    co.hoverable = true;
    co.selected = selected;
    co.pad = 8;
    co.gap = 10;
    bool clicked = cui_card_begin(ui, &co);
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 10;
    row.width = CUI_FILL;
    row.height = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_avatar_opts ao{};
    ao.size = avatarSize;
    ao.status = chat.status == "online" ? "online" : nullptr;
    cui_avatar_ex(ui, chat.title.c_str(), &ao);
    cui_box c2{};
    c2.width = CUI_FILL;
    c2.gap = 2;
    cui_column_begin(ui, &c2);
    cui_box r2{};
    r2.dir = CUI_ROW;
    r2.width = CUI_FILL;
    r2.gap = 8;
    cui_row_begin(ui, &r2);
    // Secret chats (TDLib-only; Desktop has none) are marked distinctly:
    // "[Secret] " prefixes the title. The CUI font has no lock glyph /
    // colour emoji, so a text mark is used instead of an icon — the
    // mark is the distinction, and the encryption state lives in the
    // chat header (see draw_chat_view in main.cpp).
    std::string displayTitle = chat.title;
    if (chat.isSecret()) displayTitle = "[Secret] " + displayTitle;
    text(ui, displayTitle.c_str(),
         chat.unread > 0 ? CUI_FONT_MEDIUM : CUI_FONT_BODY, 14,
         CUI_COLOR_FOREGROUND, true, CUI_FILL);
    text(ui, chat.lastTime.c_str(), CUI_FONT_BODY, 11,
         CUI_COLOR_TEXT_MUTED, true, CUI_FIT);
    cui_box_end(ui);
    cui_box r3{};
    r3.dir = CUI_ROW;
    r3.width = CUI_FILL;
    r3.gap = 8;
    r3.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &r3);
    std::string preview = dialogPreviewText(chat);
    text(ui, preview.c_str(), CUI_FONT_BODY, 12,
         chat.typing ? CUI_COLOR_ACCENT : CUI_COLOR_TEXT_SECONDARY, true,
         CUI_FILL);
    if (chat.unreadMentions > 0) {
        char mention[24];
        std::snprintf(mention, sizeof mention, "@%d", chat.unreadMentions);
        text(ui, mention, CUI_FONT_MEDIUM, 11, CUI_COLOR_ACCENT, true,
             CUI_FIT);
    }
    if (chat.unread > 0) {
        char badge[16];
        std::snprintf(badge, sizeof badge, "%d", chat.unread);
        cui_badge_opts bo{};
        // Muted chats get a grey badge (dialogs.md §2.2: "muted grey
        // when the chat is muted").
        bo.tone = chat.mute == data::Chat::Mute::Muted
                      ? CUI_TONE_NEUTRAL
                      : CUI_TONE_ACCENT;
        bo.solid = true;
        bo.size = CUI_SIZE_SM;
        cui_badge_ex(ui, badge, &bo);
    }
    cui_box_end(ui);
    cui_box_end(ui);  // c2
    cui_box_end(ui);  // row
    cui_card_end(ui);
    return clicked;
}

// The row context menu. The full menu::chatContextMenu is rendered
// here — the row is the anchor (cui_context_menu_begin opens on
// right-click over the row just drawn), so the menu is built where the
// click happened, not in main.cpp after the fact. The chosen action is
// returned for main.cpp to execute; nothing is executed here. The
// Archive item inside chatContextMenu is DISABLED (TODO(P2): verify
// against a newer TDLib — no archive function in td_api.tl 1.8.71).
void drawRowMenu(cui_ctx *ui, const data::Chat &chat, DialogsAction &action) {
    std::string menuId = "dialog-row-" + std::to_string(chat.id);
    telim::menu::Menu menu = telim::menu::chatContextMenu(chat);
    int chosen = telim::menu::drawMenu(ui, menuId.c_str(), menu);
    if (chosen != 0) {
        action.chatMenuAction = chosen;
        action.contextMenuChatId = chat.id;
    }
}

Json requestObj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

// Extract the display text of one TDLib `message` object for a search
// snippet. messageContentText (tdlib_client.h) already maps every
// content type to "[Photo] …" / caption / text.
std::string messageSnippet(const Json &m) {
    const Json *content = m.find("content");
    if (!content) return "";
    return messageContentText(*content);
}

}  // namespace

void setDialogsQuery(DialogsState &state, const std::string &query) {
    state.query = query;
    std::snprintf(state.searchBuf, sizeof state.searchBuf, "%s",
                  query.c_str());
}

bool chatMatchesTab(const data::Chat &chat, DialogsTab tab) {
    switch (tab) {
        case DialogsTab::All: return true;
        case DialogsTab::Unread: return chat.unread > 0;
        case DialogsTab::Groups: return chat.kind == "Group";
        case DialogsTab::Channels: return chat.kind == "Channel";
    }
    return true;
}

bool chatMatchesFolder(const data::Session &session, const data::Chat &chat,
                       int32_t folderId) {
    if (folderId == 0) return true;
    const data::ChatFolder *folder = session.folder(folderId);
    if (!folder) return false;
    // A folder with explicit include/exclude lists is decided by them.
    // NOTE: ChatFolder::contains() does not consult the excluded list
    // (it admits included OR pinned ids), so the exclusion is checked
    // here first; contains() is only the inclusion half.
    if (!folder->includedChatIds.empty() || !folder->excludedChatIds.empty()) {
        for (int64_t id : folder->excludedChatIds)
            if (id == chat.id) return false;
        return folder->contains(chat.id);
    }
    // Otherwise the include* flags decide. A chat whose kind the flags
    // do not classify is admitted rather than hidden.
    bool anyFlag = folder->includeGroups || folder->includeChannels ||
                   folder->includeBots || folder->includeContacts ||
                   folder->includeNonContacts;
    if (!anyFlag) return true;
    if (chat.kind == "Group") return folder->includeGroups;
    if (chat.kind == "Channel") return folder->includeChannels;
    if (chat.kind == "Bot") return folder->includeBots;
    if (chat.kind == "Chat" || chat.kind == "Saved") {
        const data::Peer *peer = session.peer(chat.id);
        if (!peer) {
            // Unknown contact state: admit only if the folder wants
            // private chats at all (either contacts or non-contacts).
            return folder->includeContacts || folder->includeNonContacts;
        }
        return peer->isContact ? folder->includeContacts
                               : folder->includeNonContacts;
    }
    return true;
}

std::vector<const data::Chat *> visibleChats(const data::Session &session,
                                             const DialogsState &state) {
    std::vector<const data::Chat *> out;
    for (const data::Chat &chat : session.chats()) {
        // Archive rule: normally archived chats live behind the band;
        // with showArchiveOnly (rail Archive filter) they ARE the list.
        if (state.showArchiveOnly ? !chat.archived : chat.archived)
            continue;
        if (!state.kindFilter.empty() && chat.kind != state.kindFilter)
            continue;
        if (!chatMatchesFolder(session, chat, state.folderId)) continue;
        if (!chatMatchesTab(chat, state.tab)) continue;
        if (!matchesQuery(chat, state.query)) continue;
        out.push_back(&chat);
    }
    std::sort(out.begin(), out.end(), chatOrderLess);
    return out;
}

std::vector<const data::Chat *> archivedChats(const data::Session &session,
                                              const DialogsState &state) {
    std::vector<const data::Chat *> out;
    for (const data::Chat &chat : session.chats()) {
        if (!chat.archived) continue;
        if (!state.kindFilter.empty() && chat.kind != state.kindFilter)
            continue;
        if (!chatMatchesTab(chat, state.tab)) continue;
        if (!matchesQuery(chat, state.query)) continue;
        out.push_back(&chat);
    }
    std::sort(out.begin(), out.end(), chatOrderLess);
    return out;
}

// Total unread across archived chats. NOTE: the archive band label
// does NOT use this — the band lists the archived chats, so its count
// is archivedChats(...).size(). Kept for a future unread badge.
int archivedUnreadTotal(const data::Session &session) {
    int total = 0;
    for (const data::Chat &chat : session.chats())
        if (chat.archived) total += chat.unread;
    return total;
}

int dialogBadgeCount(const data::Chat &chat) { return chat.unread; }

bool chatHasUnreadMentions(const data::Chat &chat) {
    return chat.unreadMentions > 0;
}

std::string dialogPreviewText(const data::Chat &chat) {
    if (chat.typing) return "typing…";
    if (!chat.cloudDraftText.empty())
        return "Draft: " + chat.cloudDraftText;
    return chat.lastText;
}

DialogsAction drawDialogs(cui_ctx *ui, data::Session &session,
                          DialogsState &state, int64_t selectedChatId,
                          bool compact) {
    DialogsAction action;
    // The search buffer is the live value while typing; an external
    // query change (via setDialogsQuery) flows into the buffer here.
    if (state.query != std::string(state.searchBuf))
        std::snprintf(state.searchBuf, sizeof state.searchBuf, "%s",
                      state.query.c_str());
    cui_input_opts so{};
    so.placeholder = "Search chats";
    so.size = CUI_SIZE_SM;
    so.autofocus = state.focusSearch;
    cui_search_ex(ui, "dialogs-search", state.searchBuf,
                  sizeof state.searchBuf, &so);
    state.focusSearch = false;
    state.query = state.searchBuf;

    // Folder strip (dialogs.md §2.5): "All" + one tab per folder.
    // Hidden while searching (dialogs.md §2.1 step 2) — the search
    // already scopes the list.
    if (!session.folders().empty() && state.query.empty()) {
        cui_box frow{};
        frow.dir = CUI_ROW;
        frow.width = CUI_FILL;
        frow.gap = 4;
        frow.wrap = true;
        cui_row_begin(ui, &frow);
        {
            cui_button_opts bo{};
            bo.variant = CUI_BUTTON_GHOST;
            bo.size = CUI_SIZE_SM;
            bo.selected = state.folderId == 0;
            if (cui_button_ex(ui, "All", &bo)) state.folderId = 0;
        }
        for (const auto &kv : session.folders()) {
            cui_button_opts bo{};
            bo.variant = CUI_BUTTON_GHOST;
            bo.size = CUI_SIZE_SM;
            bo.selected = state.folderId == kv.first;
            if (cui_button_ex(ui, kv.second.name.c_str(), &bo))
                state.folderId = kv.first;
        }
        cui_box_end(ui);
    }

    // Tab bar: All / Unread / Groups / Channels.
    const char *tabs[4] = {"All", "Unread", "Groups", "Channels"};
    int activeTab = static_cast<int>(state.tab);
    int clickedTab = fluid::fluid_tab_bar(ui, tabs, 4, activeTab);
    if (clickedTab >= 0) state.tab = static_cast<DialogsTab>(clickedTab);

    auto drawRow = [&](const data::Chat &chat) {
        cui_push_id_int(ui, (int)(chat.id & 0x7fffffff));
        if (drawDialogRow(ui, chat, chat.id == selectedChatId, compact))
            action.selectedChatId = chat.id;
        drawRowMenu(ui, chat, action);
        cui_pop_id(ui);
    };

    cui_scroll_opts sc{};
    sc.id = "dialogs-list";
    sc.width = CUI_FILL;
    sc.height = CUI_FILL;
    sc.gap = 4;
    cui_scroll_begin(ui, &sc);

    // Archive band (dialogs.md §2.3): a 37px bar at the top of the list
    // with the folder name and its unread count. Clicking expands the
    // archived chats inline (tdesktop opens a child list; Telim
    // expands in place in this tranche).
    std::vector<const data::Chat *> archived;
    if (state.folderId == 0 && !state.showArchiveOnly)
        archived = archivedChats(session, state);
    if (!archived.empty()) {
        cui_box band{};
        band.width = CUI_FILL;
        band.height = CUI_PX(37);
        band.dir = CUI_ROW;
        band.gap = 8;
        band.pad_x = 12;
        band.align = CUI_ALIGN_CENTER;
        band.bg = CUI_COLOR_SURFACE_MUTED;
        band.radius = 8;
        cui_row_begin(ui, &band);
        char label[64];
        // POLISH (profiles tranche): the band lists the archived chats,
        // so the count is the number of chats in the band — not the
        // unread total (which is 0 when the archived chats are all
        // read, e.g. Music Channel).
        std::snprintf(label, sizeof label, "Archived Chats (%d)",
                      (int)archived.size());
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        bo.size = CUI_SIZE_SM;
        bo.tooltip = state.archiveExpanded ? "Collapse archived chats"
                                           : "Expand archived chats";
        // Pack chevron as its own icon button: a CUI text button's
        // icon slot takes glyph strings only (no raster slot), so the
        // chevron and the label are two buttons; either toggles.
        const char *chevronPack =
            state.archiveExpanded ? "chevron-up" : "chevron-down";
        const char *chevronGlyph = state.archiveExpanded
                                       ? CUI_ICON_CHEVRON_UP
                                       : CUI_ICON_CHEVRON_DOWN;
        if (telim::fluid_assets::icon_button(ui, chevronPack, chevronGlyph,
                                             telim::fluid_assets::dark_theme(ui),
                                             &bo))
            state.archiveExpanded = !state.archiveExpanded;
        cui_button_opts lbo{};
        lbo.variant = CUI_BUTTON_GHOST;
        lbo.size = CUI_SIZE_SM;
        if (cui_button_ex(ui, label, &lbo))
            state.archiveExpanded = !state.archiveExpanded;
        cui_box_end(ui);
        if (state.archiveExpanded) {
            for (const data::Chat *chat : archived) drawRow(*chat);
        }
    }

    std::vector<const data::Chat *> visible = visibleChats(session, state);
    bool showSections = state.tab == DialogsTab::All &&
                        state.folderId == 0 && state.query.empty();
    int shown = 0;
    if (showSections) {
        for (int pass = 0; pass < 2; pass++) {
            bool any = false;
            for (const data::Chat *chat : visible) {
                if (chat->pinned != (pass == 0)) continue;
                if (!any) {
                    fluid::fluid_section_label(
                        ui, pass == 0 ? "PINNED" : "RECENT");
                    any = true;
                }
                drawRow(*chat);
                shown++;
            }
        }
    } else {
        for (const data::Chat *chat : visible) {
            drawRow(*chat);
            shown++;
        }
    }
    if (shown == 0 && archived.empty()) {
        if (state.showArchiveOnly) {
            // Archive filter with nothing archived: pack no-archive
            // (pack title; the site's own description is kept).
            // Any other filter has no pack illustration — keep CUI.
            (void)telim::fluid_assets::empty_state(
                ui, "no-archive", telim::fluid_assets::dark_theme(ui),
                false, CUI_ICON_MESSAGE_SQUARE, nullptr,
                "No chats match this filter.");
        } else {
            cui_empty_opts eo{};
            eo.icon = CUI_ICON_MESSAGE_SQUARE;
            eo.description = "No chats match this filter.";
            cui_empty_state_ex(ui, "No chats here", &eo);
        }
    }
    if (!visible.empty()) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        bo.size = CUI_SIZE_SM;
        if (cui_button_ex(ui, "Load more chats", &bo))
            action.requestMoreChats = true;
    }
    cui_scroll_end(ui);
    return action;
}

// ------------------------------------------------------------ global search

void requestGlobalSearch(ApiWrap &api, GlobalSearchResults &results,
                         const std::string &query) {
    results.query = query;
    results.chats.clear();
    results.messages.clear();
    results.nextOffset.clear();
    results.pendingExtras.clear();
    results.failed = false;
    if (query.empty()) {
        results.pending = false;
        return;
    }
    // searchMessages (td_api.tl:13419): chat_list null = all lists,
    // 50/page (dialogs.md §4.2 kSearchPerPage). ApiWrap has no wrapper
    // for it, so the request goes through the client directly; the
    // response is routed by applyGlobalSearchResponse.
    Json req = requestObj("searchMessages");
    req.set("chat_list", Json());
    req.set("query", Json::makeStr(query));
    req.set("offset", Json::makeStr(""));
    req.set("limit", Json::makeInt(50));
    req.set("filter", Json());
    req.set("chat_type_filter", Json());
    req.set("min_date", Json::makeInt(0));
    req.set("max_date", Json::makeInt(0));
    int64_t extra = api.client().send(req);
    results.pendingExtras[extra] = "messages";
    // searchChats (td_api.tl:13062): offline known-chat title search.
    Json creq = requestObj("searchChats");
    creq.set("query", Json::makeStr(query));
    creq.set("type_filter", Json());
    creq.set("limit", Json::makeInt(50));
    int64_t cextra = api.client().send(creq);
    results.pendingExtras[cextra] = "chats";
    results.pending = true;
}

GlobalSearchResults &globalSearchResults() {
    static GlobalSearchResults holder;
    return holder;
}

void requestGlobalSearch(ApiWrap &api, const std::string &query) {
    requestGlobalSearch(api, globalSearchResults(), query);
}

bool applyGlobalSearchResponse(GlobalSearchResults &results,
                               const data::Session &session,
                               const Json &frame) {
    std::string t = frame.tdType();
    const Json *extra = frame.find("@extra");
    int64_t ex = extra ? extra->asInt() : 0;
    auto it = results.pendingExtras.find(ex);
    if (it == results.pendingExtras.end()) return false;
    std::string tag = it->second;
    results.pendingExtras.erase(it);
    results.pending = !results.pendingExtras.empty();
    if (t == "error") {
        // dialogs.md §4.2: a failed search marks the process full — no
        // further paging; already-shown results stay visible.
        results.failed = true;
        return true;
    }
    if (t == "foundMessages" || t == "foundChatMessages") {
        const Json *arr = frame.find("messages");
        if (arr && arr->isArray()) {
            for (const Json &m : arr->arr) {
                GlobalSearchResult r;
                r.chatId = m.find("chat_id") ? m.find("chat_id")->asInt() : 0;
                r.messageId = m.find("id") ? m.find("id")->asInt() : 0;
                const data::Chat *chat = session.chat(r.chatId);
                r.chatTitle = chat ? chat->title : "";
                r.snippet = messageSnippet(m);
                results.messages.push_back(std::move(r));
            }
        }
        if (t == "foundMessages") {
            const Json *off = frame.find("next_offset");
            results.nextOffset = off ? off->asString() : "";
        }
        return true;
    }
    if (t == "chats" && tag == "chats") {
        const Json *ids = frame.find("chat_ids");
        if (ids && ids->isArray()) {
            for (const Json &idv : ids->arr) {
                GlobalSearchResult r;
                r.chatId = idv.asInt();
                const data::Chat *chat = session.chat(r.chatId);
                r.chatTitle = chat ? chat->title : "";
                results.chats.push_back(std::move(r));
            }
        }
        return true;
    }
    return true;  // tracked extra, unexpected type: consumed, not fatal
}

int64_t drawGlobalSearchResults(cui_ctx *ui,
                                const GlobalSearchResults &results,
                                int64_t selectedChatId,
                                int64_t *pickedMessageId) {
    int64_t picked = 0;
    if (results.pending && results.chats.empty() &&
        results.messages.empty()) {
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_SEARCH;
        eo.description = "Searching…";
        cui_empty_state_ex(ui, "Searching", &eo);
        return 0;
    }
    if (results.chats.empty() && results.messages.empty()) {
        // Pack illustration + pack title; the site's own description
        // is kept as an override (it has failed / no-results variants).
        // No language accessor reaches global search (English strings).
        // (Pack cta "Clear search" has no old action — its click does
        // nothing here.)
        (void)telim::fluid_assets::empty_state(
            ui, "no-results", telim::fluid_assets::dark_theme(ui), false,
            CUI_ICON_SEARCH, nullptr,
            results.failed
                ? "Search failed. The results shown stay as they are."
                : "No results for this query.");
        return 0;
    }
    if (!results.chats.empty()) {
        fluid::fluid_section_label(ui, "CHATS");
        for (const GlobalSearchResult &r : results.chats) {
            if (fluid::fluid_chat_row(ui, r.chatTitle.c_str(), "", "",
                                      0, nullptr, r.chatId == selectedChatId,
                                      false))
                picked = r.chatId;
        }
    }
    if (!results.messages.empty()) {
        fluid::fluid_section_label(ui, "MESSAGES");
        for (const GlobalSearchResult &r : results.messages) {
            if (fluid::fluid_chat_row(ui, r.chatTitle.c_str(),
                                      r.snippet.c_str(), "", 0, nullptr,
                                      r.chatId == selectedChatId, false)) {
                picked = r.chatId;
                if (pickedMessageId) *pickedMessageId = r.messageId;
            }
        }
    }
    return picked;
}

}  // namespace telim::dialogs
