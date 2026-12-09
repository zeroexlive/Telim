// Dialogs + history tests: pure logic only (filtering, ordering,
// badges, archive band, date dividers, sender grouping, reply-quote
// resolution, draft save/restore, global-search and pinned-message
// response routing). No CUI calls are executed here — rendering is
// verified by screenshot, not by unit test — but the modules'
// translation units are compiled and linked (with libcui.a) so the
// render functions are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_dialogs_history.cpp src/ui/dialogs.cpp
//          src/ui/history.cpp src/data/model.cpp src/apiwrap/api_wrap.cpp
//          src/api/managers.cpp src/tdlib_client.cpp src/ui/fluid/widgets.cpp
//          src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
//          build/_deps/cui-build/libcui.a -o /tmp/test_dialogs_history
//          && /tmp/test_dialogs_history

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "tdlib_client.h"
#include "ui/dialogs.h"
#include "ui/history.h"

static int failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::Json;
using telim::data::Chat;
using telim::data::Message;
using telim::data::Session;
using telim::dialogs::DialogsState;
using telim::dialogs::DialogsTab;
using telim::history::HistoryState;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json formattedText(const std::string &text) {
    Json f = obj("formattedText");
    f.set("text", Json::makeStr(text));
    f.set("entities", Json::makeArr());
    return f;
}

Json messageTextContent(const std::string &text) {
    Json c = obj("messageText");
    c.set("text", formattedText(text));
    c.set("web_page", Json());
    return c;
}

// A TDLib `message` object (for search/pinned response frames).
Json messageTl(int64_t id, int64_t chatId, const std::string &text) {
    Json m = obj("message");
    m.set("id", Json::makeInt(id));
    m.set("chat_id", Json::makeInt(chatId));
    m.set("is_outgoing", Json::makeBool(false));
    m.set("date", Json::makeInt(1700000000));
    m.set("content", messageTextContent(text));
    m.set("sending_state", Json());
    m.set("reply_to", Json());
    m.set("sender_id", Json());
    return m;
}

Chat mkChat(int64_t id, const char *title, const char *kind, int64_t order,
            bool pinned = false) {
    Chat c;
    c.id = id;
    c.title = title;
    c.kind = kind;
    c.order = order;
    c.pinned = pinned;
    return c;
}

Message mkMsg(int64_t id, int64_t senderId, bool mine, int64_t date,
              const char *text) {
    Message m;
    m.id = id;
    m.senderId = senderId;
    m.mine = mine;
    m.date = date;
    m.text = text;
    m.status = Message::Status::Sent;
    return m;
}

// Local-time timestamp (like the mockDate helper in main.cpp).
int64_t ts(int year, int mon, int day, int hour, int min) {
    std::tm t{};
    t.tm_year = year - 1900;
    t.tm_mon = mon - 1;
    t.tm_mday = day;
    t.tm_hour = hour;
    t.tm_min = min;
    t.tm_isdst = -1;
    return (int64_t)std::mktime(&t);
}

std::vector<int64_t> idsOf(
    const std::vector<const Chat *> &chats) {
    std::vector<int64_t> out;
    for (const Chat *c : chats) out.push_back(c->id);
    return out;
}

}  // namespace

int main() {
    using telim::data::Draft;
    using telim::data::DraftKey;
    using telim::data::DraftKind;

    // ------------------------------------------------- ordering: pinned first
    {
        Session s;
        s.addChat(mkChat(1, "A", "Chat", 10));
        s.addChat(mkChat(2, "B", "Chat", 5, true));
        s.addChat(mkChat(3, "C", "Chat", 20, true));
        s.addChat(mkChat(4, "D", "Chat", 30));
        DialogsState st;
        std::vector<int64_t> ids = idsOf(telim::dialogs::visibleChats(s, st));
        CHECK(ids.size() == 4);
        // Pinned first by order desc (C:20, B:5), then rest by order
        // desc (D:30, A:10).
        CHECK(ids == std::vector<int64_t>({3, 2, 4, 1}));
    }

    // ------------------------------------------------- tab filter
    {
        Session s;
        s.addChat(mkChat(1, "Alice", "Chat", 3));
        s.addChat(mkChat(2, "Group", "Group", 2));
        s.addChat(mkChat(3, "Chan", "Channel", 1));
        Chat unread = mkChat(4, "Bob", "Chat", 4);
        unread.unread = 2;
        s.addChat(unread);
        DialogsState st;
        st.tab = DialogsTab::Groups;
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({2}));
        st.tab = DialogsTab::Channels;
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({3}));
        st.tab = DialogsTab::Unread;
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({4}));
        st.tab = DialogsTab::All;
        CHECK(telim::dialogs::visibleChats(s, st).size() == 4);
    }

    // ------------------------------------------------- list search
    {
        Session s;
        s.addChat(mkChat(1, "Alice", "Chat", 3));
        Chat g = mkChat(2, "Hiking Club", "Group", 2);
        g.lastText = "bring water bottles";
        s.addChat(g);
        Chat m = mkChat(3, "Bob", "Chat", 1);
        m.unreadMentions = 1;
        s.addChat(m);
        DialogsState st;
        telim::dialogs::setDialogsQuery(st, "ali");
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({1}));
        telim::dialogs::setDialogsQuery(st, "WATER");  // case-insensitive
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({2}));
        telim::dialogs::setDialogsQuery(st, "@");  // mentions only
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({3}));
        telim::dialogs::setDialogsQuery(st, "zzz");
        CHECK(telim::dialogs::visibleChats(s, st).empty());
        // setDialogsQuery keeps the search buffer in sync.
        CHECK(std::string(st.searchBuf) == "zzz");
        CHECK(st.query == "zzz");
    }

    // ------------------------------------------------- preview text + badges
    {
        Chat c = mkChat(1, "Alice", "Chat", 1);
        c.lastText = "hello";
        c.unread = 3;
        c.unreadMentions = 1;
        CHECK(telim::dialogs::dialogPreviewText(c) == "hello");
        CHECK(telim::dialogs::dialogBadgeCount(c) == 3);
        CHECK(telim::dialogs::chatHasUnreadMentions(c));
        c.cloudDraftText = "unsent";
        CHECK(telim::dialogs::dialogPreviewText(c) == "Draft: unsent");
        c.typing = true;  // typing wins over the draft
        CHECK(telim::dialogs::dialogPreviewText(c) == "typing…");
        Chat plain = mkChat(2, "Bob", "Chat", 1);
        CHECK(telim::dialogs::dialogBadgeCount(plain) == 0);
        CHECK(!telim::dialogs::chatHasUnreadMentions(plain));
    }

    // ------------------------------------------------- folders
    {
        Session s;
        s.addChat(mkChat(1, "One", "Chat", 3));
        s.addChat(mkChat(2, "Two", "Group", 2));
        s.addChat(mkChat(3, "Three", "Channel", 1));
        Json f = obj("chatFolder");
        f.set("id", Json::makeInt(7));
        f.set("name", Json::makeStr("Work"));
        f.set("icon", Json());
        f.set("color_id", Json::makeInt(0));
        f.set("is_shareable", Json::makeBool(false));
        f.set("has_my_invite_links", Json::makeBool(false));
        Json inc = Json::makeArr();
        inc.push(Json::makeInt(1));
        inc.push(Json::makeInt(2));
        f.set("included_chat_ids", std::move(inc));
        Json exc = Json::makeArr();
        exc.push(Json::makeInt(2));
        f.set("excluded_chat_ids", std::move(exc));
        f.set("pinned_chat_ids", Json::makeArr());
        s.applyChatFolder(f);
        DialogsState st;
        st.folderId = 7;
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({1}));  // 2 excluded, 3 not included
        // Unknown folder admits nothing.
        st.folderId = 99;
        CHECK(telim::dialogs::visibleChats(s, st).empty());
        // Flag-based folder: groups only.
        Json f2 = obj("chatFolder");
        f2.set("id", Json::makeInt(8));
        f2.set("name", Json::makeStr("Groups"));
        f2.set("icon", Json());
        f2.set("color_id", Json::makeInt(0));
        f2.set("is_shareable", Json::makeBool(false));
        f2.set("has_my_invite_links", Json::makeBool(false));
        f2.set("included_chat_ids", Json::makeArr());
        f2.set("excluded_chat_ids", Json::makeArr());
        f2.set("pinned_chat_ids", Json::makeArr());
        s.applyChatFolder(f2);
        const telim::data::ChatFolder *folder = s.folder(8);
        CHECK(folder != nullptr);
        // include* flags are not settable through applyChatFolder's
        // TDLib shape in this build; the flag path is exercised via a
        // directly-set folder below.
        telim::data::ChatFolder flags;
        flags.id = 9;
        flags.name = "GroupsOnly";
        flags.includeGroups = true;
        s.setFolder(flags);
        st.folderId = 9;
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({2}));
        CHECK(telim::dialogs::chatMatchesFolder(s, *s.chat(2), 9));
        CHECK(!telim::dialogs::chatMatchesFolder(s, *s.chat(3), 9));
    }

    // ------------------------------------------------- archive band
    {
        Session s;
        Chat a = mkChat(1, "Active", "Chat", 3);
        Chat old = mkChat(2, "Old", "Chat", 2);
        old.archived = true;
        old.unread = 5;
        Chat older = mkChat(3, "Older", "Chat", 1);
        older.archived = true;
        older.unread = 2;
        s.addChat(a);
        s.addChat(old);
        s.addChat(older);
        DialogsState st;
        // Archived chats are NOT in the main list.
        CHECK(idsOf(telim::dialogs::visibleChats(s, st)) ==
              std::vector<int64_t>({1}));
        // They ARE in the archive list, pinned-first / order desc.
        CHECK(idsOf(telim::dialogs::archivedChats(s, st)) ==
              std::vector<int64_t>({2, 3}));
        CHECK(telim::dialogs::archivedUnreadTotal(s) == 7);
        // Search applies inside the archive too.
        telim::dialogs::setDialogsQuery(st, "older");
        CHECK(idsOf(telim::dialogs::archivedChats(s, st)) ==
              std::vector<int64_t>({3}));
        CHECK(telim::dialogs::visibleChats(s, st).empty());
        // Nothing archived -> empty band, zero total.
        Session empty;
        empty.addChat(mkChat(9, "Only", "Chat", 1));
        DialogsState st2;
        CHECK(telim::dialogs::archivedChats(empty, st2).empty());
        CHECK(telim::dialogs::archivedUnreadTotal(empty) == 0);
    }

    // ------------------------------------------------- date dividers + labels
    {
        int64_t now = ts(2026, 12, 9, 12, 0);
        CHECK(telim::history::formatDayLabel(ts(2026, 12, 9, 9, 0), now) ==
              "Today");
        CHECK(telim::history::formatDayLabel(ts(2026, 12, 8, 23, 30), now) ==
              "Yesterday");
        // 2026-12-06 is a Sunday.
        CHECK(telim::history::formatDayLabel(ts(2026, 12, 6, 10, 0), now) ==
              "Sunday");
        CHECK(telim::history::formatDayLabel(ts(2026, 11, 20, 10, 0), now) ==
              "20 Nov 2026");

        Session s;
        Chat c = mkChat(1, "Alice", "Chat", 1);
        s.addChat(c);
        s.addMessage(1, mkMsg(10, 11, false, ts(2026, 12, 8, 20, 0), "day1a"));
        s.addMessage(1, mkMsg(11, 11, false, ts(2026, 12, 8, 21, 0), "day1b"));
        s.addMessage(1, mkMsg(12, 11, false, ts(2026, 12, 9, 9, 0), "day2"));
        auto views = telim::history::buildMessageViews(*s.chat(1));
        CHECK(views.size() == 3);
        CHECK(views[0].showDateDivider);
        CHECK(!views[1].showDateDivider);  // same day as previous
        CHECK(views[2].showDateDivider);   // new day
        CHECK(!views[0].dateLabel.empty() && !views[2].dateLabel.empty());
    }

    // ------------------------------------------------- sender grouping
    {
        Session s;
        s.addChat(mkChat(1, "Group", "Group", 1));
        int64_t d = ts(2026, 12, 9, 10, 0);
        s.addMessage(1, mkMsg(10, 11, false, d, "a1"));
        s.addMessage(1, mkMsg(11, 11, false, d + 60, "a2"));
        s.addMessage(1, mkMsg(12, 22, false, d + 120, "b1"));
        s.addMessage(1, mkMsg(13, 22, false, d + 180, "b2"));
        s.addMessage(1, mkMsg(14, 22, false, d + 86400, "b3 next day"));
        auto views = telim::history::buildMessageViews(*s.chat(1));
        CHECK(views.size() == 5);
        CHECK(views[0].showSender && !views[0].grouped && !views[0].lastInGroup);
        CHECK(!views[1].showSender && views[1].grouped && views[1].lastInGroup);
        CHECK(views[2].showSender && !views[2].grouped && !views[2].lastInGroup);
        CHECK(!views[3].showSender && views[3].grouped && views[3].lastInGroup);
        // A new day breaks the group even for the same sender.
        CHECK(views[4].showDateDivider);
        CHECK(views[4].showSender && !views[4].grouped && views[4].lastInGroup);
        // Own messages group by the same rule (mine + sender).
        Session s2;
        s2.addChat(mkChat(1, "Alice", "Chat", 1));
        s2.addMessage(1, mkMsg(20, 7, true, d, "mine1"));
        s2.addMessage(1, mkMsg(21, 7, true, d + 60, "mine2"));
        auto v2 = telim::history::buildMessageViews(*s2.chat(1));
        CHECK(v2[0].showSender && !v2[0].lastInGroup);
        CHECK(v2[1].grouped && v2[1].lastInGroup);
    }

    // ------------------------------------------------- reply-quote resolution
    {
        Session s;
        s.addChat(mkChat(1, "Alice", "Chat", 1));
        int64_t d = ts(2026, 12, 9, 10, 0);
        s.addMessage(1, mkMsg(10, 11, false, d, "original"));
        Message reply = mkMsg(11, 22, false, d + 60, "answer");
        reply.replyToId = 10;
        s.addMessage(1, reply);
        Message dangling = mkMsg(12, 22, false, d + 120, "dangling");
        dangling.replyToId = 999;  // not in the window
        s.addMessage(1, dangling);
        auto views = telim::history::buildMessageViews(*s.chat(1));
        CHECK(views[1].replyTo != nullptr);
        CHECK(views[1].replyTo->id == 10);
        CHECK(views[1].replyQuote == "original");
        CHECK(views[2].replyTo == nullptr);
        CHECK(views[2].replyQuote.empty());
        CHECK(telim::history::findMessageInWindow(*s.chat(1), 10) != nullptr);
        CHECK(telim::history::findMessageInWindow(*s.chat(1), 999) == nullptr);
        CHECK(telim::history::findMessageInWindow(*s.chat(1), 0) == nullptr);
    }

    // ------------------------------------------------- status text
    {
        Message m;
        m.status = Message::Status::Sending;
        CHECK(telim::history::statusTextFor(m) == "Sending…");
        m.status = Message::Status::Sent;
        CHECK(telim::history::statusTextFor(m) == "Sent");
        m.status = Message::Status::Read;
        CHECK(telim::history::statusTextFor(m) == "Read");
        m.status = Message::Status::Failed;
        CHECK(telim::history::statusTextFor(m) == "Failed");
        m.failError = "CHAT_WRITE_FORBIDDEN";
        CHECK(telim::history::statusTextFor(m) ==
              "Failed: CHAT_WRITE_FORBIDDEN");
    }

    // ------------------------------------------------- draft save / restore
    {
        Session s;
        s.addChat(mkChat(1, "Alice", "Chat", 2));
        s.addChat(mkChat(2, "Bob", "Chat", 1));
        DraftKey local{DraftKind::Local, 0, 0};
        s.setDraft(1, local, Draft{"hello draft", 0});
        HistoryState st;
        telim::history::restoreDraftIntoState(s, 1, st);
        CHECK(std::string(st.draftBuf) == "hello draft");
        CHECK(st.draftChatId == 1 && st.draftLoaded);
        // Edit + save back.
        std::snprintf(st.draftBuf, sizeof st.draftBuf, "edited draft");
        telim::history::saveDraftFromState(s, 1, st);
        const Draft *d = s.draft(1, local);
        CHECK(d && d->text == "edited draft");
        // Switching chat parks the buffer as chat 1's draft and loads
        // chat 2's (empty) draft.
        telim::history::restoreDraftIntoState(s, 2, st);
        CHECK(std::string(st.draftBuf).empty());
        CHECK(st.draftChatId == 2);
        const Draft *d1 = s.draft(1, local);
        CHECK(d1 && d1->text == "edited draft");
        // Clearing removes the stored draft and the buffer.
        std::snprintf(st.draftBuf, sizeof st.draftBuf, "bob draft");
        telim::history::saveDraftFromState(s, 2, st);
        CHECK(s.draft(2, local) && s.draft(2, local)->text == "bob draft");
        telim::history::clearDraftForChat(s, 2, st);
        CHECK(s.draft(2, local) == nullptr);
        CHECK(st.draftBuf[0] == '\0');
        // Empty buffer saves as "no draft".
        HistoryState st2;
        telim::history::restoreDraftIntoState(s, 1, st2);
        st2.draftBuf[0] = '\0';
        telim::history::saveDraftFromState(s, 1, st2);
        CHECK(s.draft(1, local) == nullptr);
    }

    // ------------------------------------------------- global search routing
    {
        telim::TdClient td;  // stub (no TDLib linked)
        Session s;
        s.addChat(mkChat(5, "Alice", "Chat", 2));
        s.addChat(mkChat(6, "Hiking", "Group", 1));
        telim::ApiWrap api(td, s);
        telim::dialogs::GlobalSearchResults results;
        telim::dialogs::requestGlobalSearch(api, results, "hike");
        CHECK(results.query == "hike");
        CHECK(results.pending);
        CHECK(results.pendingExtras.size() == 2);  // messages + chats
        // An untracked frame is ignored.
        Json stray = obj("foundMessages");
        stray.set("@extra", Json::makeInt(424242));
        CHECK(!telim::dialogs::applyGlobalSearchResponse(results, s, stray));
        CHECK(results.pending);
        // foundMessages for the tracked "messages" extra.
        int64_t msgExtra = 0;
        int64_t chatExtra = 0;
        for (const auto &kv : results.pendingExtras) {
            if (kv.second == "messages") msgExtra = kv.first;
            if (kv.second == "chats") chatExtra = kv.first;
        }
        CHECK(msgExtra != 0 && chatExtra != 0);
        Json found = obj("foundMessages");
        found.set("@extra", Json::makeInt(msgExtra));
        found.set("next_offset", Json::makeStr("off1"));
        Json arr = Json::makeArr();
        arr.push(messageTl(100, 6, "hike on Saturday"));
        found.set("messages", std::move(arr));
        found.set("total_count", Json::makeInt(1));
        CHECK(telim::dialogs::applyGlobalSearchResponse(results, s, found));
        CHECK(results.messages.size() == 1);
        CHECK(results.messages[0].chatId == 6);
        CHECK(results.messages[0].messageId == 100);
        CHECK(results.messages[0].chatTitle == "Hiking");
        CHECK(results.messages[0].snippet == "hike on Saturday");
        CHECK(results.nextOffset == "off1");
        CHECK(results.pending);  // chats request still in flight
        // chats response for the tracked "chats" extra.
        Json chats = obj("chats");
        chats.set("@extra", Json::makeInt(chatExtra));
        Json ids = Json::makeArr();
        ids.push(Json::makeInt(6));
        ids.push(Json::makeInt(999));  // unknown chat: empty title
        chats.set("chat_ids", std::move(ids));
        CHECK(telim::dialogs::applyGlobalSearchResponse(results, s, chats));
        CHECK(results.chats.size() == 2);
        CHECK(results.chats[0].chatId == 6);
        CHECK(results.chats[0].chatTitle == "Hiking");
        CHECK(results.chats[1].chatId == 999);
        CHECK(results.chats[1].chatTitle.empty());
        CHECK(!results.pending);
        // A tracked error marks the search failed and stays consumed.
        telim::dialogs::requestGlobalSearch(api, results, "again");
        int64_t errExtra = results.pendingExtras.begin()->first;
        Json err = obj("error");
        err.set("@extra", Json::makeInt(errExtra));
        err.set("code", Json::makeInt(500));
        err.set("message", Json::makeStr("boom"));
        CHECK(telim::dialogs::applyGlobalSearchResponse(results, s, err));
        CHECK(results.failed);
        // Empty query: no requests, not pending.
        telim::dialogs::requestGlobalSearch(api, results, "");
        CHECK(!results.pending);
        CHECK(results.pendingExtras.empty());
    }

    // ------------------------------------------------- pinned response routing
    {
        HistoryState st;
        st.pinnedRequestExtra = 123;
        Json msg = messageTl(77, 5, "pinned hello");
        msg.set("@extra", Json::makeInt(123));
        CHECK(telim::history::applyPinnedMessageResponse(st, 5, msg));
        CHECK(st.pinnedMessageId == 77);
        CHECK(st.pinnedText == "pinned hello");
        // Wrong @extra: not consumed.
        HistoryState st2;
        st2.pinnedRequestExtra = 55;
        Json other = messageTl(78, 5, "nope");
        other.set("@extra", Json::makeInt(999));
        CHECK(!telim::history::applyPinnedMessageResponse(st2, 5, other));
        CHECK(st2.pinnedMessageId == 0);
        // Error for the tracked request: no pinned message, bar stays hidden.
        HistoryState st3;
        st3.pinnedRequestExtra = 77;
        st3.pinnedMessageId = 5;
        st3.pinnedText = "stale";
        Json err = obj("error");
        err.set("@extra", Json::makeInt(77));
        err.set("code", Json::makeInt(404));
        err.set("message", Json::makeStr("Chat has no pinned messages"));
        CHECK(telim::history::applyPinnedMessageResponse(st3, 5, err));
        CHECK(st3.pinnedMessageId == 0);
        CHECK(st3.pinnedText.empty());
    }

    if (failures == 0)
        std::printf("test_dialogs_history: all checks passed\n");
    else
        std::printf("test_dialogs_history: %d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
