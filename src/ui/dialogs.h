// Telim — dialogs/: the chat list on the foundation Session.
//
// Behaviour reference: tdesktop `dialogs/` as documented in
// ~/workspace/analysis/tdesktop-review/dialogs.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec:
//   * Chat list from getChats / updateNewChat / updateChatLastMessage /
//     updateChatPosition; pinned order arrives in chatPosition.order /
//     isPinned (dialogs.md §5, "Chat list").
//   * Row 62px, avatar 46px, name + date, preview line, unread badge
//     (dialogs.md §2.2; badge icons for mentions / reactions / polls in
//     dialogs.style). Telim rows are 62px comfortable / 56px compact.
//   * Pinned first in user-defined order, then date-sorted (dialogs.md
//     §2.2: "pinned-first (in the pinned order), then by last-message
//     date descending"). Telim sorts on Chat::order (the TDLib position
//     order, which tracks last-message date); ties break by chat id so
//     the order is deterministic.
//   * Archive: collapsed 37px band at the top of the list
//     (dialogs.md §2.3, dialogsImportantBarHeight 37px). Clicking it
//     opens the archive as a child list; Telim expands it inline.
//   * Local name filtering is instant and offline; server search is
//     debounced 900ms, cached per query, paged at 50 (dialogs.md §4.2).
//     Telim's list search filters visibleChats live as the user types;
//     global search goes through searchMessages / searchChats.
//   * Typing replaces the preview line (dialogs.md §4.1); drafts show
//     with a "Draft" prefix (dialogs.md §4.1).
//   * Typing "@" alone lists chats with unread mentions (dialogs.md
//     §2.9, refreshFilterResults).
//
// TDLib coverage re-verified by grep against td_api.tl v1.8.71
// (9 Dec 2026, this tranche):
//   * searchChats (td_api.tl:13062), searchChatsOnServer, searchMessages
//     (td_api.tl:13419), searchChatMessages (td_api.tl:13406),
//     getChatPinnedMessage (td_api.tl:12976), pinChatMessage /
//     unpinChatMessage (td_api.tl:15299/15305), toggleChatIsMarkedAsUnread
//     (td_api.tl:15246), getTopChats (td_api.tl:13100), getForumTopics
//     (td_api.tl:14343), getChatFolder (td_api.tl:15058),
//     getChatActiveStories (td_api.tl:15531) — all present.
//   * The note's "searchPublicChat" is actually `searchPublicChats`
//     (plural, td_api.tl:13049); "getChatDraftMessage" does NOT exist —
//     cloud drafts arrive via updateChatDraftMessage only (model.h).
//   * NO archive function: `toggleChatIsArchived` and `setChatPosition`
//     are both absent from td_api.tl 1.8.71 — archive state is read-only
//     from updateChatPosition (chatListArchive). The archive ACTION is
//     therefore a TODO(P2) below; the menu item is disabled with that
//     reason and no button claims to archive.
//
// This module never executes an action itself: drawDialogs returns a
// DialogsAction and main.cpp executes it via ApiWrap.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"

namespace telim::dialogs {

// The list tab strip (dialogs.md §2.5; tabs All / Unread / Groups /
// Channels — the Fluid tab bar in src/ui/fluid/widgets.h). Folder tabs
// (user folders) are separate: see DialogsState::folderId.
enum class DialogsTab { All, Unread, Groups, Channels };

// Per-column UI state, owned by main.cpp (one instance for the list).
struct DialogsState {
    std::string query;          // live search text (mirrors searchBuf)
    char searchBuf[256] = "";   // the cui_search_ex buffer; the single
                                // source of truth while the user types
    int32_t folderId = 0;       // 0 = main list, else a ChatFolder id
    DialogsTab tab = DialogsTab::All;
    bool archiveExpanded = false;  // the 37px archive band is open
    bool focusSearch = false;      // set by main.cpp (Ctrl+K): focus the
                                   // search field next frame, then cleared
    // Rail filters that have no tab of their own (Personal / Bots /
    // Saved / Archive): the rail maps them here instead of to a tab.
    // kindFilter is a Chat::kind ("Chat" | "Bot" | "Saved", "" = any);
    // showArchiveOnly lists archived chats as the main list (the band
    // is hidden then). main.cpp syncs these when the rail filter
    // changes; tab clicks still work inside the filtered list.
    bool showArchiveOnly = false;
    std::string kindFilter;
};

// External code must use this setter (not assign .query directly):
// it keeps the search buffer in sync with the query.
void setDialogsQuery(DialogsState &state, const std::string &query);

// Tab predicate (dialogs.md §2.9 chat-type filter). Groups =
// kind "Group" (basic groups and supergroups alike — Telim's model
// collapses both to "Group"); Channels = kind "Channel".
bool chatMatchesTab(const data::Chat &chat, DialogsTab tab);

// Folder predicate. A folder with a non-empty included list admits
// exactly its included chats minus its excluded ones
// (ChatFolder::contains); a folder with empty include/exclude lists
// falls back to its include* flags (groups / channels / bots /
// contacts / non-contacts). Chats whose kind cannot be classified
// against the flags are admitted (the flags are a filter, not a
// whitelist for unknown kinds). Folder id 0 (main list) admits
// everything; archived chats are handled separately by the band.
bool chatMatchesFolder(const data::Session &session, const data::Chat &chat,
                       int32_t folderId);

// The visible list, in display order: pinned first (pinned, then order
// desc), then the rest by order desc (dialogs.md §2.2). Applies, in
// order: folder selection, the tab filter, the live search query, and
// the archive rule (archived chats are NOT in the main list — they live
// behind the archive band; see archivedChats). Pointers into the
// Session's chat vector: use within the frame only.
// Search: case-insensitive substring over title + last message text
// (ASCII folding, same as main.cpp's ci_contains); a query of exactly
// "@" lists chats with unread mentions (dialogs.md §2.9).
std::vector<const data::Chat *> visibleChats(const data::Session &session,
                                             const DialogsState &state);

// Archived chats, in the same pinned-first / order-desc order, filtered
// by the tab and the search query (the folder filter does not apply
// inside the archive — it is its own list). Empty when nothing is
// archived; the archive band is hidden then.
std::vector<const data::Chat *> archivedChats(const data::Session &session,
                                              const DialogsState &state);

// Total unread across archived chats. NOTE: this is NOT the band
// label — the band lists the archived chats, so its count is
// archivedChats(...).size(). Kept for a future unread badge.
int archivedUnreadTotal(const data::Session &session);

// Badge count for one row: the plain unread-message count
// (dialogs.md §2.2 PaintBadges). Mentions / reactions / poll votes are
// separate counters in the model and are shown distinctly — see
// chatHasUnreadMentions and the row painter in dialogs.cpp.
int dialogBadgeCount(const data::Chat &chat);
bool chatHasUnreadMentions(const data::Chat &chat);

// Preview line for one row (dialogs.md §4.1): typing wins over
// everything ("typing…" while Chat::typing), then a cloud draft with
// the "Draft" prefix, then the last message text.
std::string dialogPreviewText(const data::Chat &chat);

// What drawDialogs reports. Selection and menu requests are returned,
// never executed (main.cpp executes them via ApiWrap).
struct DialogsAction {
    int64_t selectedChatId = 0;     // user picked a row (open it)
    int64_t contextMenuChatId = 0;  // user opened the row menu (the chat
                                    // the chosen chatMenuAction applies to)
    int chatMenuAction = 0;         // a menu::MenuAction value, or 0
    bool requestMoreChats = false;  // user hit "Load more chats"
};

// Draw the whole chats column: search field, folder strip (when folders
// exist), tab bar, archive band, PINNED / RECENT sections, rows at 62px
// comfortable / 56px compact with avatar, title, preview, time, unread
// badge (mentions shown distinctly) and typing indicator. The row menu
// (right-click, via cui_context_menu_begin) renders the full
// menu::chatContextMenu and returns the chosen action in
// DialogsAction::chatMenuAction for main.cpp to execute.
DialogsAction drawDialogs(cui_ctx *ui, data::Session &session,
                          DialogsState &state, int64_t selectedChatId,
                          bool compact);

// ------------------------------------------------------------ global search
// One matching chat (messageId == 0) or message row.
struct GlobalSearchResult {
    int64_t chatId = 0;
    int64_t messageId = 0;  // 0 for a chat row
    std::string chatTitle;
    std::string snippet;    // message text for a message row, "" for chats
};

// Results holder owned by main.cpp (one instance). `pending` is true
// while a request is in flight; `failed` is set when the server
// returns an error for a tracked request (dialogs.md §4.2: a failed
// search marks the process full — no further paging is attempted, the
// already-shown results stay visible).
struct GlobalSearchResults {
    std::string query;
    std::vector<GlobalSearchResult> chats;     // searchChats rows
    std::vector<GlobalSearchResult> messages;  // searchMessages rows
    std::string nextOffset;  // paging offset for searchMessages ("" = first page)
    bool pending = false;
    bool failed = false;
    // @extra -> "messages" | "chats": in-flight requests this holder owns.
    std::map<int64_t, std::string> pendingExtras;
};

// Global search (dialogs.md §4.2, server pipeline): searchMessages
// across all chats (50/page) + searchChats over known chats. ApiWrap
// exposes searchChatMessages (per-chat) but no searchMessages wrapper,
// and handleUpdates has no branch for foundMessages / foundChatMessages
// / chats — so the requests go through ApiWrap::client().send() here
// and the responses are routed by applyGlobalSearchResponse below (the
// caller invokes it from the update pump for every frame). Replaces any
// previous query's results. The 2-arg overload operates on the
// module-owned holder returned by globalSearchResults().
void requestGlobalSearch(ApiWrap &api, GlobalSearchResults &results,
                         const std::string &query);
void requestGlobalSearch(ApiWrap &api, const std::string &query);
GlobalSearchResults &globalSearchResults();

// Route one TDLib frame into a results holder. Handles `foundMessages`
// (searchMessages), `foundChatMessages` (searchChatMessages) and
// `chats` (searchChats) responses whose @extra belongs to this holder,
// plus `error` frames for a tracked request (sets failed). Returns true
// when the frame was consumed (a tracked search response). Chat titles
// resolve from the Session; unknown chats keep an empty title and the
// caller can requestChat() for them.
bool applyGlobalSearchResponse(GlobalSearchResults &results,
                               const data::Session &session, const Json &frame);

// Draw the global-search results (chat rows, then message rows).
// Returns the chat id the user picked (0 = none). A message row picks
// its chat AND reports the message id in *pickedMessageId (when
// non-null) so the caller can jump straight to the message
// (completion tranche: the same jump-to-message as in-chat search
// and the pinned bar).
int64_t drawGlobalSearchResults(cui_ctx *ui, const GlobalSearchResults &results,
                                int64_t selectedChatId,
                                int64_t *pickedMessageId = nullptr);

}  // namespace telim::dialogs
