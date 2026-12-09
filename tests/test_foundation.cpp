// Foundation tests: data model (Session + EventBus), AlbumSend state
// machine, and ApiWrap echo/album handling against the stub TdClient
// (no TDLib linked — responses are simulated as JSON).
// Compile: g++ -std=c++17 -I src tests/test_foundation.cpp src/data/model.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp src/tdlib_client.cpp
//          -o /tmp/test_foundation && /tmp/test_foundation
// No CUI dependency. Album tests write two temp files under /tmp.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "tdlib_client.h"

static int failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::Json;
using telim::data::Chat;
using telim::data::Message;
using telim::data::Session;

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

// A TDLib `message` object. sendingId == 0 means no sending_state
// (a normal received message).
Json messageTl(int64_t id, int64_t chatId, const std::string &text, bool mine,
               int64_t date = 1700000000, int32_t sendingId = 0) {
    Json m = obj("message");
    m.set("id", Json::makeInt(id));
    m.set("chat_id", Json::makeInt(chatId));
    m.set("is_outgoing", Json::makeBool(mine));
    m.set("date", Json::makeInt(date));
    m.set("content", messageTextContent(text));
    if (sendingId != 0) {
        Json ss = obj("messageSendingStatePending");
        ss.set("sending_id", Json::makeInt(sendingId));
        m.set("sending_state", std::move(ss));
    } else {
        m.set("sending_state", Json());
    }
    m.set("reply_to", Json());
    m.set("sender_id", Json());
    return m;
}

Json chatTl(int64_t id, const char *title, const char *typeName,
           int64_t userId = 0) {
    Json c = obj("chat");
    c.set("id", Json::makeInt(id));
    c.set("title", Json::makeStr(title));
    Json t = obj(typeName);
    if (userId != 0) t.set("user_id", Json::makeInt(userId));
    c.set("type", std::move(t));
    c.set("unread_count", Json::makeInt(0));
    c.set("unread_mention_count", Json::makeInt(0));
    c.set("unread_reaction_count", Json::makeInt(0));
    c.set("unread_poll_vote_count", Json::makeInt(0));
    c.set("last_read_outbox_message_id", Json::makeInt(0));
    c.set("last_message", Json());
    c.set("positions", Json::makeArr());
    return c;
}

const Message *findMsg(const Chat &c, int64_t id) {
    for (const Message &m : c.messages)
        if (m.id == id) return &m;
    return nullptr;
}

void writeFile(const std::string &path, const std::string &data) {
    std::ofstream out(path, std::ios::binary);
    out << data;
}

}  // namespace

int main() {
    using telim::data::Draft;
    using telim::data::DraftKey;
    using telim::data::DraftKind;

    // ---------------------------------------------------------- EventBus
    {
        Session s;
        int seen = 0;
        int64_t seenChat = 0;
        uint64_t token = s.bus().subscribe(
            [&](const telim::data::Event &e) {
                seen++;
                seenChat = e.chatId;
            });
        Chat c;
        c.id = 10;
        c.title = "Bus";
        s.addChat(c);
        CHECK(seen >= 1 && seenChat == 10);
        s.bus().unsubscribe(token);
        int before = seen;
        s.removeChat(10);
        CHECK(seen == before);  // unsubscribed: no more calls
    }

    // ---------------------------------------------------------- chat kinds
    {
        Session s;
        s.setMyUserId(777);
        s.upsertChat(chatTl(1, "Saved", "chatTypePrivate", 777));
        s.upsertChat(chatTl(2, "Alice", "chatTypePrivate", 42));
        s.upsertChat(chatTl(3, "Group", "chatTypeBasicGroup"));
        s.upsertChat(chatTl(4, "News", "chatTypeSupergroup"));
        const Chat *saved = s.chat(1);
        const Chat *alice = s.chat(2);
        const Chat *group = s.chat(3);
        const Chat *news = s.chat(4);
        CHECK(saved && saved->kind == "Saved");
        CHECK(alice && alice->kind == "Chat");
        CHECK(group && group->kind == "Group");
        CHECK(news && news->kind == "Group");  // supergroup w/o is_channel
        CHECK(s.chats().size() == 4);
    }

    // ---------------------------------------------------------- local echo
    Session::LocalEcho echo;
    {
        Session s;
        Chat c;
        c.id = 100;
        c.title = "Echo";
        s.addChat(c);
        echo = s.insertLocalMessage(100, "hello", "Text");
        CHECK(echo.tempId < 0);
        CHECK(echo.sendingId != 0);
        const Chat *chat = s.chat(100);
        CHECK(chat && chat->messages.size() == 1);
        const Message *m = findMsg(*chat, echo.tempId);
        CHECK(m && m->status == Message::Status::Sending);
        CHECK(m && m->sendingId == echo.sendingId);

        // Immediate `message` response adopts the server id.
        Json resp = messageTl(500, 100, "hello", true, 1700000000,
                              echo.sendingId);
        CHECK(s.applySentMessageResponse(resp));
        chat = s.chat(100);
        CHECK(findMsg(*chat, 500) != nullptr);
        CHECK(findMsg(*chat, echo.tempId) == nullptr);

        // updateMessageSendSucceeded confirms it.
        Json succ = obj("updateMessageSendSucceeded");
        succ.set("old_message_id", Json::makeInt(500));
        succ.set("message", messageTl(500, 100, "hello", true));
        int32_t sid = s.applyMessageSendSucceeded(500, succ.find("message") ? *succ.find("message") : Json());
        CHECK(sid == echo.sendingId);
        chat = s.chat(100);
        const Message *sent = findMsg(*chat, 500);
        CHECK(sent && sent->status == Message::Status::Sent);

        // A failed send marks the echo.
        Session::LocalEcho echo2 = s.insertLocalMessage(100, "boom", "Text");
        Json failMsg = messageTl(echo2.tempId, 100, "boom", true, 1700000000,
                                 echo2.sendingId);
        Json err = obj("error");
        err.set("code", Json::makeInt(400));
        err.set("message", Json::makeStr("CHAT_WRITE_FORBIDDEN"));
        int32_t sid2 = s.applyMessageSendFailed(echo2.tempId, failMsg, err);
        CHECK(sid2 == echo2.sendingId);
        chat = s.chat(100);
        const Message *failed = findMsg(*chat, echo2.tempId);
        CHECK(failed && failed->status == Message::Status::Failed);
        CHECK(failed && failed->failError == "CHAT_WRITE_FORBIDDEN");
    }

    // ------------------------------------------- echo via updateNewMessage
    {
        Session s;
        Chat c;
        c.id = 101;
        c.title = "Echo2";
        s.addChat(c);
        Session::LocalEcho e = s.insertLocalMessage(101, "via update", "Text");
        // updateNewMessage carrying the same sending_id replaces the echo.
        Json upd = obj("updateNewMessage");
        upd.set("message", messageTl(600, 101, "via update", true, 1700000000,
                                     e.sendingId));
        s.applyNewMessage(*upd.find("message"), false);
        const Chat *chat = s.chat(101);
        CHECK(chat->messages.size() == 1);
        CHECK(findMsg(*chat, 600) != nullptr);
        CHECK(findMsg(*chat, e.tempId) == nullptr);

        // Text-match fallback (mock mode: no sending_id on the reply).
        Session::LocalEcho e2 = s.insertLocalMessage(101, "fallback", "Text");
        Json upd2 = obj("updateNewMessage");
        upd2.set("message", messageTl(601, 101, "fallback", true));
        s.applyNewMessage(*upd2.find("message"), false);
        chat = s.chat(101);
        CHECK(chat->messages.size() == 2);
        CHECK(findMsg(*chat, 601) != nullptr);
        CHECK(findMsg(*chat, e2.tempId) == nullptr);

        // Duplicate delivery is ignored.
        Json upd3 = obj("updateNewMessage");
        upd3.set("message", messageTl(601, 101, "fallback", true));
        s.applyNewMessage(*upd3.find("message"), false);
        CHECK(s.chat(101)->messages.size() == 2);
    }

    // ---------------------------------------------------------- unread
    {
        Session s;
        Chat c;
        c.id = 102;
        c.title = "Unread";
        s.addChat(c);
        s.applyNewMessage(messageTl(1, 102, "hi", false), false);
        CHECK(s.chat(102)->unread == 1);
        s.applyNewMessage(messageTl(2, 102, "hi again", false), true);
        CHECK(s.chat(102)->unread == 1);  // open chat: no increment
        s.applyNewMessage(messageTl(3, 102, "mine", true), false);
        CHECK(s.chat(102)->unread == 1);  // own message: no increment
        // Incoming activity moves the chat to the top.
        Chat c2;
        c2.id = 103;
        c2.title = "Other";
        s.addChat(c2);
        CHECK(s.chats()[1].id == 103);  // addChat appends; TDLib order
        s.applyNewMessage(messageTl(4, 102, "bump", false), false);
        CHECK(s.chats()[0].id == 102);
    }

    // ---------------------------------------------------------- 4-way unread
    {
        Session s;
        Chat c;
        c.id = 104;
        c.title = "Counts";
        s.addChat(c);
        s.applyChatUnreadCounts(104, 5, 2, 1, 3);
        const Chat *chat = s.chat(104);
        CHECK(chat->unread == 5 && chat->unreadMentions == 2 &&
              chat->unreadReactions == 1 && chat->unreadPollVotes == 3);
        s.setUnreadMentions(104, 0);
        CHECK(s.chat(104)->unreadMentions == 0);
        CHECK(s.chat(104)->unread == 5);  // others untouched
        s.setUnreadReactions(104, 7);
        CHECK(s.chat(104)->unreadReactions == 7);
        s.setUnreadPollVotes(104, 9);
        CHECK(s.chat(104)->unreadPollVotes == 9);
    }

    // ---------------------------------------------------------- drafts (7-way)
    {
        Session s;
        Chat c200;
        c200.id = 200;
        c200.title = "Drafts";
        s.addChat(c200);  // applyCloudDraft needs the chat to exist
        DraftKey k1{DraftKind::Local, 0, 0};
        DraftKey k2{DraftKind::Cloud, 0, 0};
        DraftKey k3{DraftKind::Local, 5, 0};       // forum topic 5
        DraftKey k4{DraftKind::ScheduledEdit, 0, 0};
        s.setDraft(200, k1, Draft{"local text", 0});
        s.setDraft(200, k2, Draft{"cloud text", 0});
        s.setDraft(200, k3, Draft{"topic text", 0});
        s.setDraft(200, k4, Draft{"sched edit", 0});
        CHECK(s.draft(200, k1) && s.draft(200, k1)->text == "local text");
        CHECK(s.draft(200, k2) && s.draft(200, k2)->text == "cloud text");
        CHECK(s.draft(200, k3) && s.draft(200, k3)->text == "topic text");
        CHECK(s.draft(200, k4) && s.draft(200, k4)->text == "sched edit");
        CHECK(s.draft(200, DraftKey{DraftKind::LocalEdit, 0, 0}) == nullptr);
        s.clearDraft(200, k1);
        CHECK(s.draft(200, k1) == nullptr);
        CHECK(s.draft(200, k2) && s.draft(200, k2)->text == "cloud text");
        // Cloud draft from TDLib.
        Json dm = obj("draftMessage");
        Json content = obj("draftMessageContentText");
        content.set("text", formattedText("server draft"));
        content.set("link_preview_options", Json());
        dm.set("content", std::move(content));
        dm.set("reply_to", Json());
        dm.set("date", Json::makeInt(1700000000));
        dm.set("effect_id", Json::makeInt(0));
        dm.set("suggested_post_info", Json());
        s.applyCloudDraft(200, dm);
        CHECK(s.draft(200, k2) && s.draft(200, k2)->text == "server draft");
        s.clearCloudDraft(200);
        CHECK(s.draft(200, k2) == nullptr);
    }

    // ---------------------------------------------------------- folders
    {
        Session s;
        Json f = obj("chatFolder");
        f.set("id", Json::makeInt(1));
        f.set("name", Json::makeStr("Work"));
        f.set("icon", Json());
        f.set("color_id", Json::makeInt(0));
        f.set("is_shareable", Json::makeBool(false));
        f.set("has_my_invite_links", Json::makeBool(false));
        // td_api.tl:4240 — chatFolder carries the id lists FLAT (there is
        // no chatFolderFilter type in 1.8.71).
        Json inc = Json::makeArr();
        inc.push(Json::makeInt(10));
        inc.push(Json::makeInt(11));
        f.set("included_chat_ids", std::move(inc));
        f.set("excluded_chat_ids", Json::makeArr());
        f.set("pinned_chat_ids", Json::makeArr());
        s.applyChatFolder(f);
        const telim::data::ChatFolder *folder = s.folder(1);
        CHECK(folder && folder->name == "Work");
        CHECK(folder && folder->contains(10));
        CHECK(folder && !folder->contains(12));
    }

    // ---------------------------------------------------------- premium limits
    {
        Session s;
        // Fallbacks from the review table (data.md §4.5).
        CHECK(s.limits().channels(false) == 500);
        CHECK(s.limits().messageLength(false) == 4096);
        CHECK(s.limits().pinnedDialogs(false) == 5);
        // updateOption carries an OptionValue wrapper — unwrapped here.
        Json v = obj("optionValueInteger");
        v.set("value", Json::makeInt(1000));
        s.applyOption("my_id", v);  // unrelated option: no effect
        CHECK(s.limits().channels(false) == 500);
        Json v2 = obj("optionValueInteger");
        v2.set("value", Json::makeInt(1000));
        s.applyOption("channels_limit_default", v2);
        CHECK(s.limits().channels(false) == 1000);
        CHECK(s.optionInt("channels_limit_default", 0) == 1000);
    }

    // ---------------------------------------------------------- AlbumSend
    {
        telim::AlbumSend a;
        CHECK(a.state() == telim::AlbumSend::State::Preparing);
        CHECK(!a.allReady());
        a.addItem(telim::AlbumItemInput{"/tmp/a.jpg", "one", true});
        a.addItem(telim::AlbumItemInput{"/tmp/b.jpg", "two", true});
        CHECK(a.prepareItem(0, obj("inputMessagePhoto")));
        CHECK(a.state() == telim::AlbumSend::State::Preparing);
        CHECK(!a.allReady());
        CHECK(a.prepareItem(1, obj("inputMessagePhoto")));
        CHECK(a.allReady());
        CHECK(a.state() == telim::AlbumSend::State::Ready);
        a.markSent();
        CHECK(a.state() == telim::AlbumSend::State::Sent);

        telim::AlbumSend b;
        b.addItem(telim::AlbumItemInput{"/tmp/a.jpg", "one", true});
        b.failItem(0);
        CHECK(b.state() == telim::AlbumSend::State::Failed);

        telim::AlbumSend c;
        c.addItem(telim::AlbumItemInput{"/tmp/a.jpg", "one", true});
        c.cancel();
        CHECK(c.state() == telim::AlbumSend::State::Cancelled);
        CHECK(!c.prepareItem(0, obj("inputMessagePhoto")));  // frozen
    }

    // ---------------------------------------------------------- ApiWrap
    {
        telim::TdClient td;  // stub (no TDLib linked in the test)
        Session s;
        telim::ApiWrap api(td, s);
        Chat c;
        c.id = 300;
        c.title = "Api";
        s.addChat(c);

        // Managers exist and return incrementing @extra ids.
        int64_t e1 = api.polls().setPollAnswer(300, 1, {0});
        int64_t e2 = api.reactions().setMessageReactions(300, 1, {}, true);
        CHECK(e1 != 0 && e2 != 0 && e1 != e2);
        CHECK(!api.hasInflightWork());  // manager calls are not sends

        // sendText: echo first, in-flight tracked.
        int64_t extra = api.sendText(300, "hello api");
        CHECK(extra != 0);
        CHECK(api.hasInflightWork());
        const Chat *chat = s.chat(300);
        CHECK(chat->messages.size() == 1);
        const Message *echo = &chat->messages[0];
        CHECK(echo->status == Message::Status::Sending);
        int32_t sid = echo->sendingId;
        int64_t tempId = echo->id;

        // Immediate `message` response adopts the server id.
        Json resp = messageTl(700, 300, "hello api", true, 1700000000, sid);
        resp.set("@extra", Json::makeInt(extra));
        api.handleUpdates({resp}, 0);
        CHECK(!api.hasInflightWork());
        chat = s.chat(300);
        CHECK(findMsg(*chat, 700) != nullptr);
        CHECK(findMsg(*chat, tempId) == nullptr);

        // updateMessageSendSucceeded confirms it.
        Json succ = obj("updateMessageSendSucceeded");
        succ.set("old_message_id", Json::makeInt(700));
        succ.set("message", messageTl(700, 300, "hello api", true));
        api.handleUpdates({succ}, 0);
        CHECK(findMsg(*s.chat(300), 700)->status == Message::Status::Sent);

        // Error response fails the echo.
        int64_t extra2 = api.sendText(300, "will fail");
        CHECK(api.hasInflightWork());
        Json err = obj("error");
        err.set("code", Json::makeInt(400));
        err.set("message", Json::makeStr("CHAT_WRITE_FORBIDDEN"));
        err.set("@extra", Json::makeInt(extra2));
        api.handleUpdates({err}, 0);
        CHECK(!api.hasInflightWork());
        chat = s.chat(300);
        CHECK(chat->messages.size() == 2);
        CHECK(chat->messages[1].status == Message::Status::Failed);

        // sendAlbum: missing file -> 0, all echoes failed, no network call.
        std::vector<telim::AlbumItemInput> bad = {
            {"/tmp/telim-no-such-file.jpg", "one", true},
            {"/tmp/telim-no-such-file2.jpg", "two", true},
        };
        CHECK(api.sendAlbum(300, bad) == 0);
        chat = s.chat(300);
        CHECK(chat->messages.size() == 4);
        CHECK(chat->messages[2].status == Message::Status::Failed);
        CHECK(chat->messages[3].status == Message::Status::Failed);
        CHECK(!api.hasInflightWork());

        // sendAlbum: two real files -> ONE call, echoes adopted in order.
        writeFile("/tmp/telim-test-a.jpg", "fake jpeg 1");
        writeFile("/tmp/telim-test-b.jpg", "fake jpeg 2");
        std::vector<telim::AlbumItemInput> good = {
            {"/tmp/telim-test-a.jpg", "one", true},
            {"/tmp/telim-test-b.jpg", "two", true},
        };
        int64_t albumExtra = api.sendAlbum(300, good);
        CHECK(albumExtra != 0);
        CHECK(api.hasInflightWork());
        chat = s.chat(300);
        CHECK(chat->messages.size() == 6);
        int64_t t1 = chat->messages[4].id;
        int64_t t2 = chat->messages[5].id;
        CHECK(t1 < 0 && t2 < 0);
        Json albumResp = obj("messages");
        albumResp.set("@extra", Json::makeInt(albumExtra));
        Json arr = Json::makeArr();
        arr.push(messageTl(800, 300, "one", true));
        arr.push(messageTl(801, 300, "two", true));
        albumResp.set("messages", std::move(arr));
        albumResp.set("total_count", Json::makeInt(2));
        api.handleUpdates({albumResp}, 0);
        CHECK(!api.hasInflightWork());
        chat = s.chat(300);
        CHECK(findMsg(*chat, 800) != nullptr);
        CHECK(findMsg(*chat, 801) != nullptr);
        CHECK(findMsg(*chat, t1) == nullptr);
        CHECK(findMsg(*chat, t2) == nullptr);
        std::remove("/tmp/telim-test-a.jpg");
        std::remove("/tmp/telim-test-b.jpg");

        // History response lands in the window, newest-first reversed.
        int64_t histExtra = api.requestHistory(300, 0, 50);
        Json hist = obj("messages");
        hist.set("@extra", Json::makeInt(histExtra));
        Json harr = Json::makeArr();
        harr.push(messageTl(902, 300, "second", false, 1700000002));
        harr.push(messageTl(901, 300, "first", false, 1700000001));
        hist.set("messages", std::move(harr));
        hist.set("total_count", Json::makeInt(2));
        api.handleUpdates({hist}, 0);
        chat = s.chat(300);
        CHECK(chat->messages.size() == 2);
        CHECK(chat->messages[0].id == 901);
        CHECK(chat->messages[1].id == 902);
        CHECK(chat->historyLoaded);

        // updateNewChat / updateChatTitle / unread counts flow through.
        Json nc = obj("updateNewChat");
        nc.set("chat", chatTl(301, "New", "chatTypeBasicGroup"));
        api.handleUpdates({nc}, 0);
        CHECK(s.chat(301) != nullptr);
        Json ut = obj("updateChatTitle");
        ut.set("chat_id", Json::makeInt(301));
        ut.set("title", Json::makeStr("Renamed"));
        api.handleUpdates({ut}, 0);
        CHECK(s.chat(301)->title == "Renamed");
        Json um = obj("updateChatUnreadMentionCount");
        um.set("chat_id", Json::makeInt(301));
        um.set("unread_mention_count", Json::makeInt(4));
        api.handleUpdates({um}, 0);
        CHECK(s.chat(301)->unreadMentions == 4);
    }

    if (failures == 0)
        std::printf("test_foundation: all checks passed\n");
    else
        std::printf("test_foundation: %d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
