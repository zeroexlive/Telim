// Telim — info/ profile panes (profiles + settings tranche).
//
// Behaviour reference: tdesktop `info/` as documented in
// ~/workspace/analysis/tdesktop-review/info.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the
// spec per pane; §7.1 picks the tabs presentation as the P2 target
// (the inspector shows shared media as tabs, not counted buttons).
//
// Presentation split:
//   * The inspector column (fluid_draw_inspector) is the profile
//     pane: cover, details block, action row (max 3 buttons + More),
//     inline members (capped at 5, kMembersInlineMax), the tab strip
//     (Members / Stories / Gifts / Statistics / Requests) and the
//     shared-media tabs. It is extended via new fields on
//     FluidInspectorData (see fluid/screens.h).
//   * The full panes below open as dialogs from the tab strip: full
//     members list, statistics, stories, gifts, requests, downloads,
//     polls, reactions, saved sublists, common groups, similar peers
//     and the bot widget page.
//   * profile/ (tdesktop) is nearly dead code: only BackButton is
//     live (profile.md) — drawBackHeader() is the Telim equivalent,
//     used by the sub-panes. BlockWidget and CoverDropArea are dead
//     code and are NOT ported.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"

namespace telim::info {

// ---------------------------------------------------------------- BackButton
// profile.md: arrow + title + subtitle + optional embedded userpic
// widget, fires clicked on press-down. Returns true when clicked.
// (CUI has no press-down event; a click is the equivalent.)
bool drawBackHeader(cui_ctx *ui, const char *title, const char *subtitle,
                    bool showAvatar, const char *avatarInitial);

// ---------------------------------------------------------------- state
// Full panes, opened from the inspector tab strip.
enum class Pane {
    None,
    Members,      // full member list (search at >= 20 members)
    Statistics,   // channel/group statistics (getChatStatistics)
    Stories,      // stories grid + albums
    Gifts,        // peer gifts (honest empty state — no TDLib fn)
    Requests,     // join requests (accept/decline + undo toast)
    Downloads,    // downloads pane (from FileProgress)
    Polls,        // poll results for one message
    Reactions,    // reactions list for one message
    Saved,        // saved-messages sublists (topics)
    CommonGroups, // groups in common with a user
    Similar,      // similar chats
    BotWidget,    // bot widget page (native chrome only)
};

struct InfoState {
    Pane openPane = Pane::None;
    int64_t chatId = 0;       // chat the pane belongs to
    int64_t userId = 0;       // user the pane belongs to (common groups)
    int64_t messageId = 0;    // message the pane belongs to (polls/reactions)
    int32_t pollOptionId = -1;
    char membersSearch[128] = "";
    int membersPage = 0;      // members paging (200 per page)
    int statsChart = 0;       // selected chart index in the statistics pane
    int64_t statsZoomStart = 0;  // footer mini-map range (unix ms, 0 = all)
    int64_t statsZoomEnd = 0;
    int pollPage = 0;         // poll voters paging (15 first, then 50)
    std::string undoToast;    // join-request undo text ("" = no toast)
    int64_t undoRequestUserId = 0;
    int64_t undoToastUntil = 0;  // unix seconds (3s toast)
    bool downloadsConfirmClear = false;
    std::string xlsxPath;     // last statistics export path
    std::string xlsxError;
    bool statsRequested = false;
    bool membersRequested = false;
    bool requestsRequested = false;
    bool albumsRequested = false;
};

void openPane(InfoState &state, Pane pane, int64_t chatId,
              int64_t userId = 0, int64_t messageId = 0);
void closePane(InfoState &state);

// Draw whichever full pane is open (a modal dialog). Returns true
// while a pane is open. `mock` = mock data (no live requests).
bool drawInfoDialogs(cui_ctx *ui, InfoState &state, data::Session &session,
                     ApiWrap &api, bool mock);

// Individual panes (also used by tests via the pure helpers in
// data/profile.h where applicable).
void drawMembersDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                       ApiWrap &api, bool mock);
void drawStoriesDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                       ApiWrap &api, bool mock);
void drawGiftsDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                     ApiWrap &api, bool mock);
void drawRequestsDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                        ApiWrap &api, bool mock);
void drawDownloadsDialog(cui_ctx *ui, InfoState &state,
                         data::Session &session, ApiWrap &api, bool mock);
void drawPollsDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                     ApiWrap &api, bool mock);
void drawReactionsDialog(cui_ctx *ui, InfoState &state,
                         data::Session &session, ApiWrap &api, bool mock);
void drawSavedDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                     ApiWrap &api, bool mock);
void drawCommonGroupsDialog(cui_ctx *ui, InfoState &state,
                            data::Session &session, ApiWrap &api, bool mock);
void drawSimilarDialog(cui_ctx *ui, InfoState &state, data::Session &session,
                       ApiWrap &api, bool mock);
void drawBotWidgetDialog(cui_ctx *ui, InfoState &state,
                         data::Session &session, ApiWrap &api, bool mock);

// One member row (avatar initial + name + tag pill + optional kick).
// Returns true when the kick button was pressed.
bool drawMemberRow(cui_ctx *ui, const data::Member &member, bool canKick,
                   bool showTag);

}  // namespace telim::info
