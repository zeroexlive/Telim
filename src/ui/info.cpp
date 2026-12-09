// Telim — info/ profile panes implementation.
// Fresh code; behaviour reference only (see info.h).

#include "ui/info.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "data/profile.h"
#include "ui/info_stats.h"

namespace telim::info {

namespace {

using telim::data::Session;

// Row helpers (same conventions as the settings screens).
void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

void inputRow(cui_ctx *ui, const char *id, char *buf, size_t cap,
              const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    (void)cui_input_ex(ui, id, buf, cap, &o);
}

std::string initials(const std::string &name) {
    if (name.empty()) return "?";
    std::string out;
    out += name[0];
    return out;
}

}  // namespace

// ---------------------------------------------------------------- BackButton
// profile.md: arrow + title + subtitle + optional embedded userpic.
// Returns true when clicked.
bool drawBackHeader(cui_ctx *ui, const char *title, const char *subtitle,
                    bool showAvatar, const char *avatarInitial) {
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.width = CUI_FILL;
    hdr.gap = 8;
    hdr.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &hdr);
    cui_button_opts bo{};
    bo.variant = CUI_BUTTON_GHOST;
    bool clicked = cui_button_ex(ui, "<", &bo);
    if (showAvatar && avatarInitial) {
        cui_avatar_opts ao{};
        ao.size = 32;
        cui_avatar_ex(ui, avatarInitial, &ao);
    }
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    cui_label(ui, title);
    if (subtitle && subtitle[0]) cui_muted(ui, subtitle);
    cui_box_end(ui);
    cui_box_end(ui);
    return clicked;
}

// ---------------------------------------------------------------- state
void openPane(InfoState &state, Pane pane, int64_t chatId, int64_t userId,
              int64_t messageId) {
    state.openPane = pane;
    state.chatId = chatId;
    state.userId = userId;
    state.messageId = messageId;
    state.membersSearch[0] = '\0';
    state.membersPage = 0;
    state.pollPage = 0;
    state.undoToast.clear();
    state.undoRequestUserId = 0;
    state.statsRequested = false;
    state.membersRequested = false;
    state.requestsRequested = false;
    state.albumsRequested = false;
}

void closePane(InfoState &state) {
    // Join requests: the undo toast is flushed on close (info.md
    // §2.8.4 — closing the pane discards pending undo).
    state.undoToast.clear();
    state.undoRequestUserId = 0;
    state.openPane = Pane::None;
}

// ---------------------------------------------------------------- members
bool drawMemberRow(cui_ctx *ui, const data::Member &member, bool canKick,
                   bool showTag) {
    std::string name = member.name.empty()
                           ? "User " + std::to_string(member.userId)
                           : member.name;
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    cui_avatar_opts ao{};
    ao.size = 36;
    cui_avatar_ex(ui, name.c_str(), &ao);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 2;
    cui_column_begin(ui, &col);
    std::string label = name;
    if (showTag && !member.customRank.empty())
        label += "  [" + member.customRank + "]";
    cui_label(ui, label.c_str());
    const char *roleText =
        member.role == data::Member::Role::Owner
            ? "Owner"
            : member.role == data::Member::Role::Admin ? "Admin" : "";
    if (roleText[0])
        cui_muted(ui, roleText);
    else if (!member.status.empty())
        cui_muted(ui, member.status.c_str());
    cui_box_end(ui);
    bool kick = false;
    if (canKick) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_DANGER;
        kick = cui_button_ex(ui, "Kick", &bo);
    }
    cui_box_end(ui);
    return kick;
}

void drawMembersDialog(cui_ctx *ui, InfoState &state, Session &session,
                       ApiWrap &api, bool mock) {
    const data::Chat *chat = session.chat(state.chatId);
    std::string title = chat ? "Members — " + chat->title : "Members";
    cui_heading(ui, title.c_str(), 2);
    if (!state.membersRequested) {
        state.membersRequested = true;
        if (!mock) (void)api.requestSupergroupMembers(state.chatId, 0, 200);
    }
    const std::vector<data::Member> &members = session.members(state.chatId);
    int64_t total = session.memberTotalCount(state.chatId);
    bool needSearch = telim::profile::membersNeedSearch(total);
    if (needSearch) {
        inputRow(ui, "members-search", state.membersSearch,
                 sizeof(state.membersSearch), "Search members",
                 "Name or username");
    } else if (total > 0) {
        note(ui, "Member search appears at 20+ members "
                 "(kEnableSearchMembersAfterCount = 20, info.md §2.2).");
    }
    std::vector<data::Member> shown =
        telim::profile::filterMembers(members, state.membersSearch);
    if (shown.empty()) {
        note(ui, members.empty()
                     ? "No members loaded. Members arrive from "
                       "getSupergroupMembers when live."
                     : "No members match this search.");
        return;
    }
    // The caller owns admin rights in the mock (mock seed marks the
    // user as creator for the group chats).
    bool canKick = mock;
    for (const data::Member &m : shown) {
        // The owner cannot be kicked; the Kick button is hidden for
        // them even when the viewer can manage the chat.
        bool kickable = canKick && m.role != data::Member::Role::Owner;
        if (drawMemberRow(ui, m, kickable, true) && !mock) {
            Json status = Json::makeObj();
            status.set("@type", Json::makeStr("chatMemberStatusBanned"));
            status.set("banned_until_date", Json::makeInt(0));
            // setChatMemberStatus takes a MessageSender object.
            Json sender = Json::makeObj();
            sender.set("@type", Json::makeStr("messageSenderUser"));
            sender.set("user_id", Json::makeInt(m.userId));
            (void)api.info().setChatMemberStatus(state.chatId, sender,
                                                 status);
        }
    }
    if (total > (int64_t)shown.size())
        note(ui, ("Showing " + std::to_string(shown.size()) + " of " +
                  std::to_string(total) + " members.")
                     .c_str());
}

// ---------------------------------------------------------------- stories
void drawStoriesDialog(cui_ctx *ui, InfoState &state, Session &session,
                       ApiWrap &api, bool mock) {
    const data::Chat *chat = session.chat(state.chatId);
    std::string title = chat ? "Stories — " + chat->title : "Stories";
    cui_heading(ui, title.c_str(), 2);
    if (!state.albumsRequested) {
        state.albumsRequested = true;
        if (!mock) (void)api.requestStoryAlbums(state.chatId);
    }
    // Albums (getChatStoryAlbums, td_api.tl:15616+).
    const Json &albums = api.liveInfo().storyAlbums;
    if (albums.isObject()) {
        const Json *arr = albums.find("albums");
        if (arr && arr->isArray() && !arr->arr.empty()) {
            cui_label(ui, "Albums");
            for (const Json &a : arr->arr) {
                const Json *name = a.find("name");
                if (name) cui_text_ex(ui, name->asString().c_str(), nullptr);
            }
        }
    }
    std::vector<data::Story> stories = session.storiesForChat(state.chatId);
    if (stories.empty()) {
        note(ui, "No stories. Stories arrive from getChatActiveStories "
                 "when live.");
        return;
    }
    for (const data::Story &s : stories) {
        std::string label = s.mediaKind + " story";
        if (!s.caption.empty()) label += " — " + s.caption;
        if (s.isRead) label += " (seen)";
        cui_text_ex(ui, label.c_str(), nullptr);
    }
}

// ---------------------------------------------------------------- gifts
void drawGiftsDialog(cui_ctx *ui, InfoState &state, Session &session,
                     ApiWrap &api, bool mock) {
    (void)state;
    (void)session;
    (void)api;
    (void)mock;
    cui_heading(ui, "Gifts", 2);
    // Honest empty state: saved star gifts / gift collections have NO
    // TDLib function in 1.8.71 (only getStarGiftPaymentOptions exists).
    // The pane is built (grid + collections chrome) but shows the
    // empty state until the gifts track lands (P3).
    cui_empty_opts eo{};
    eo.description =
        "No gifts to show. Saved star gifts have no TDLib function in "
        "1.8.71 (TODO(P3) — gift collections are a custom track).";
    (void)cui_empty_state_ex(ui, "No gifts yet", &eo);
    note(ui, "StarRef / boosts / earnings entry points live on the "
             "Statistics pane (getChatBoosts, getChatRevenueStatistics).");
}

// ---------------------------------------------------------------- requests
void drawRequestsDialog(cui_ctx *ui, InfoState &state, Session &session,
                        ApiWrap &api, bool mock) {
    const data::Chat *chat = session.chat(state.chatId);
    std::string title =
        chat ? "Join requests — " + chat->title : "Join requests";
    cui_heading(ui, title.c_str(), 2);
    if (!state.requestsRequested) {
        state.requestsRequested = true;
        if (!mock) (void)api.requestChatJoinRequests(state.chatId);
    }
    // Undo toast (info.md §2.8.4): 3s, flushed on close.
    if (!state.undoToast.empty()) {
        int64_t now = std::time(nullptr);
        if (now < state.undoToastUntil) {
            cui_text_ex(ui, state.undoToast.c_str(), nullptr);
            if (actionRow(ui, "Undo", false)) {
                if (!mock)
                    (void)api.info().processChatJoinRequest(
                        state.chatId, state.undoRequestUserId, true);
                state.undoToast.clear();
                state.undoRequestUserId = 0;
            }
        } else {
            state.undoToast.clear();
            state.undoRequestUserId = 0;
        }
    }
    const Json &jr = api.liveInfo().joinRequests;
    bool any = false;
    if (jr.isObject()) {
        const Json *arr = jr.find("requests");
        if (arr && arr->isArray()) {
            for (const Json &r : arr->arr) {
                any = true;
                const Json *user = r.find("user_id");
                const Json *bio = r.find("bio");
                std::string label =
                    user ? "User " + std::to_string(user->asInt())
                         : "Join request";
                if (bio) label += " — " + bio->asString();
                cui_text_ex(ui, label.c_str(), nullptr);
                if (user) {
                    int64_t uid = user->asInt();
                    if (actionRow(ui, "Accept", true)) {
                        if (!mock)
                            (void)api.info().processChatJoinRequest(
                                state.chatId, uid, true);
                    }
                    if (actionRow(ui, "Decline", false)) {
                        if (!mock)
                            (void)api.info().processChatJoinRequest(
                                state.chatId, uid, false);
                        state.undoToast = "Request declined.";
                        state.undoRequestUserId = uid;
                        state.undoToastUntil = std::time(nullptr) + 3;
                    }
                }
            }
        }
    }
    if (!any)
        note(ui, "No pending join requests. Requests arrive from "
                 "getChatJoinRequests when live.");
}

// ---------------------------------------------------------------- downloads
void drawDownloadsDialog(cui_ctx *ui, InfoState &state, Session &session,
                         ApiWrap &api, bool mock) {
    (void)api;
    (void)mock;
    cui_heading(ui, "Downloads", 2);
    std::vector<telim::data::Session::FileProgress> files =
        session.allFileProgress();
    if (files.empty()) {
        note(ui, "No active downloads.");
        return;
    }
    for (const telim::data::Session::FileProgress &f : files) {
        std::string label = "File " + std::to_string(f.fileId) + ": " +
                            std::to_string(f.downloadedPrefixSize) + " / " +
                            std::to_string(f.size) + " bytes";
        cui_text_ex(ui, label.c_str(), nullptr);
        float frac = f.size > 0
                         ? (float)f.downloadedPrefixSize / (float)f.size
                         : 0.0f;
        cui_progress_opts po{};
        cui_progress_ex(ui, frac, &po);
    }
    if (!state.downloadsConfirmClear) {
        if (actionRow(ui, "Delete all downloads", false))
            state.downloadsConfirmClear = true;
    } else {
        note(ui, "Delete all downloaded files?");
        if (actionRow(ui, "Confirm delete", false)) {
            // P2: the file manager owns the deletion; the confirm is
            // the UI half of the flow.
            note(ui, "Download deletion is a P2 track (file manager).");
            state.downloadsConfirmClear = false;
        }
        if (actionRow(ui, "Cancel", false))
            state.downloadsConfirmClear = false;
    }
}

// ---------------------------------------------------------------- polls
void drawPollsDialog(cui_ctx *ui, InfoState &state, Session &session,
                     ApiWrap &api, bool mock) {
    (void)session;
    cui_heading(ui, "Poll results", 2);
    if (state.pollOptionId < 0) {
        note(ui, "Select a poll option to see its voters.");
        return;
    }
    if (!mock) {
        int limit = state.pollPage == 0 ? 15 : 50;
        int offset = state.pollPage == 0 ? 0 : 15 + (state.pollPage - 1) * 50;
        (void)api.requestPollVoters(state.chatId, state.messageId,
                                    state.pollOptionId, offset, limit);
    }
    const Json &voters = api.liveInfo().pollVoters;
    bool any = false;
    if (voters.isObject()) {
        const Json *arr = voters.find("members");
        if (arr && arr->isArray()) {
            for (const Json &m : arr->arr) {
                any = true;
                const Json *user = m.find("user_id");
                if (user)
                    cui_text_ex(ui,
                                ("User " + std::to_string(user->asInt()))
                                    .c_str(),
                                nullptr);
            }
        }
    }
    if (!any)
        note(ui, "No voters loaded. Voters arrive from getPollVoters "
                 "(15 first, then 50 per page) when live.");
    if (actionRow(ui, "Load more voters", false)) state.pollPage++;
}

// ---------------------------------------------------------------- reactions
void drawReactionsDialog(cui_ctx *ui, InfoState &state, Session &session,
                         ApiWrap &api, bool mock) {
    (void)session;
    cui_heading(ui, "Reactions", 2);
    if (!mock) {
        // getMessageAddedReactions returns the reactions on the message;
        // the pane requests it on open (null reaction = all reactions).
        (void)api.reactions().getMessageAddedReactions(
            state.chatId, state.messageId, Json(), "", 100);
    }
    note(ui, "Reactions arrive from getMessageAddedReactions when live.");
}

// ---------------------------------------------------------------- saved
void drawSavedDialog(cui_ctx *ui, InfoState &state, Session &session,
                     ApiWrap &api, bool mock) {
    (void)state;
    cui_heading(ui, "Saved messages", 2);
    if (!mock) (void)api.requestSavedTopics();
    const std::vector<data::SavedTopic> &topics = session.savedTopics();
    if (topics.empty()) {
        note(ui, "No saved-message topics yet. Topics arrive from "
                 "loadSavedMessagesTopics when live.");
        return;
    }
    for (const data::SavedTopic &t : topics) {
        std::string label = t.title.empty() ? "Topic" : t.title;
        label += " (" + std::to_string(t.messageCount) + " messages)";
        cui_text_ex(ui, label.c_str(), nullptr);
    }
}

// ---------------------------------------------------------------- common groups
void drawCommonGroupsDialog(cui_ctx *ui, InfoState &state, Session &session,
                            ApiWrap &api, bool mock) {
    (void)session;
    cui_heading(ui, "Groups in common", 2);
    if (!mock) (void)api.requestGroupsInCommon(state.userId);
    const Json &g = api.liveInfo().groupsInCommon;
    bool any = false;
    if (g.isObject()) {
        const Json *arr = g.find("chat_ids");
        if (arr && arr->isArray()) {
            for (const Json &id : arr->arr) {
                any = true;
                const data::Chat *chat = session.chat(id.asInt());
                cui_text_ex(ui,
                            chat ? chat->title.c_str() : "Chat",
                            nullptr);
            }
        }
    }
    if (!any)
        note(ui, "No groups in common. The list arrives from "
                 "getGroupsInCommon when live.");
}

// ---------------------------------------------------------------- similar
void drawSimilarDialog(cui_ctx *ui, InfoState &state, Session &session,
                       ApiWrap &api, bool mock) {
    cui_heading(ui, "Similar channels", 2);
    if (!mock) (void)api.requestSimilarChats(state.chatId);
    const Json &s = api.liveInfo().similarChats;
    bool any = false;
    if (s.isObject()) {
        const Json *arr = s.find("chat_ids");
        if (arr && arr->isArray()) {
            for (const Json &id : arr->arr) {
                any = true;
                const data::Chat *chat = session.chat(id.asInt());
                cui_text_ex(ui,
                            chat ? chat->title.c_str() : "Chat",
                            nullptr);
            }
        }
    }
    if (!any)
        note(ui, "No similar channels. The list arrives from "
                 "getChatSimilarChats when live.");
}

// ---------------------------------------------------------------- bot widget
void drawBotWidgetDialog(cui_ctx *ui, InfoState &state, Session &session,
                         ApiWrap &api, bool mock) {
    (void)api;
    (void)mock;
    const data::Chat *chat = session.chat(state.chatId);
    std::string title = chat ? chat->title : "Bot";
    if (drawBackHeader(ui, title.c_str(), "Bot", true,
                       initials(title).c_str())) {
        closePane(state);
        return;
    }
    note(ui, "Bot widget page: the native chrome (back, close, menu, "
             "Start) is Telim UI. The Mini App host itself is a P3 "
             "custom track — the note records that the Mini App "
             "replaces the native profile here.");
    if (actionRow(ui, "View profile", true)) {
        // Falls back to the plain profile pane.
        state.openPane = Pane::None;
    }
    if (actionRow(ui, "Start", false)) {
        note(ui, "Starting the bot sends /start when live.");
    }
}

// ---------------------------------------------------------------- dispatch
bool drawInfoDialogs(cui_ctx *ui, InfoState &state, Session &session,
                     ApiWrap &api, bool mock) {
    if (state.openPane == Pane::None) return false;
    const char *title = "Info";
    switch (state.openPane) {
        case Pane::Members: title = "Members"; break;
        case Pane::Statistics: title = "Statistics"; break;
        case Pane::Stories: title = "Stories"; break;
        case Pane::Gifts: title = "Gifts"; break;
        case Pane::Requests: title = "Join requests"; break;
        case Pane::Downloads: title = "Downloads"; break;
        case Pane::Polls: title = "Poll results"; break;
        case Pane::Reactions: title = "Reactions"; break;
        case Pane::Saved: title = "Saved messages"; break;
        case Pane::CommonGroups: title = "Groups in common"; break;
        case Pane::Similar: title = "Similar channels"; break;
        case Pane::BotWidget: title = "Bot"; break;
        case Pane::None: break;
    }
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, title, &open, &dopts)) return true;
    switch (state.openPane) {
        case Pane::Members:
            drawMembersDialog(ui, state, session, api, mock);
            break;
        case Pane::Statistics:
            drawStatisticsPane(ui, state, session, api, state.chatId, mock);
            break;
        case Pane::Stories:
            drawStoriesDialog(ui, state, session, api, mock);
            break;
        case Pane::Gifts:
            drawGiftsDialog(ui, state, session, api, mock);
            break;
        case Pane::Requests:
            drawRequestsDialog(ui, state, session, api, mock);
            break;
        case Pane::Downloads:
            drawDownloadsDialog(ui, state, session, api, mock);
            break;
        case Pane::Polls:
            drawPollsDialog(ui, state, session, api, mock);
            break;
        case Pane::Reactions:
            drawReactionsDialog(ui, state, session, api, mock);
            break;
        case Pane::Saved:
            drawSavedDialog(ui, state, session, api, mock);
            break;
        case Pane::CommonGroups:
            drawCommonGroupsDialog(ui, state, session, api, mock);
            break;
        case Pane::Similar:
            drawSimilarDialog(ui, state, session, api, mock);
            break;
        case Pane::BotWidget:
            drawBotWidgetDialog(ui, state, session, api, mock);
            break;
        case Pane::None:
            break;
    }
    cui_dialog_end(ui);
    if (!open) closePane(state);
    return true;
}

}  // namespace telim::info
