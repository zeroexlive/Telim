// Tests for the chat_helpers / menu / PeerListBox tranche: pure logic
// only (no CUI context, no live TDLib — the Session is fed by mock
// chats / simulated TDLib JSON, as in test_foundation.cpp).
//
// Build + run (tests are not wired into CMake yet; run from the Telim
// repo root):
//   g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//     tests/test_chat_helpers_boxes.cpp src/data/model.cpp
//     src/tdlib_client.cpp src/ui/chat_helpers.cpp src/ui/menu.cpp
//     src/ui/boxes/peer_list_box.cpp -o /tmp/test_chat_helpers_boxes
//     build/_deps/cui-build/libcui.a -L ../tdlib-install/lib -ltdjson
//     -Wl,-rpath,../tdlib-install/lib -lX11 -lSM -lICE -lXext -ldl
//     && /tmp/test_chat_helpers_boxes
//
// The CUI link is needed because the modules under test contain render
// functions; the tests below never create a CUI context.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "data/model.h"
#include "ui/boxes/peer_list_box.h"
#include "ui/chat_helpers.h"
#include "ui/menu.h"

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

namespace {

using telim::Json;
using telim::data::Chat;
using telim::data::Message;
using telim::data::Peer;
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

// A TDLib `message` object; replyMarkupJson is "" for no markup.
Json messageTl(int64_t id, int64_t chatId, const std::string &text, bool mine,
               const std::string &replyMarkupJson = "") {
    Json m = obj("message");
    m.set("id", Json::makeInt(id));
    m.set("chat_id", Json::makeInt(chatId));
    m.set("is_outgoing", Json::makeBool(mine));
    m.set("date", Json::makeInt(1700000000));
    m.set("content", messageTextContent(text));
    m.set("sending_state", Json());
    m.set("reply_to", Json());
    if (replyMarkupJson.empty()) {
        m.set("reply_markup", Json());
    } else {
        Json rm;
        CHECK(telim::jsonParse(replyMarkupJson, rm));
        m.set("reply_markup", std::move(rm));
    }
    return m;
}

void seedChats(Session &s) {
    auto add = [&](int64_t id, const char *title, const char *kind,
                   const char *status) {
        Chat c;
        c.id = id;
        c.title = title;
        c.kind = kind;
        c.status = status;
        s.addChat(c);
    };
    add(-1, "Saved Messages", "Saved", "Cloud storage");
    add(-2, "Alice", "Chat", "online");
    add(-3, "Family Group", "Group", "6 members, 2 online");
    add(-4, "Telegram News", "Channel", "1.2M subscribers");
    add(-5, "Bob", "Chat", "last seen recently");
    add(-7, "BotFather", "Bot", "bot");
    add(-9, "Music Channel", "Channel", "48K subscribers");
}

bool hasAction(const telim::menu::Menu &menu, telim::menu::MenuAction a) {
    for (const telim::menu::MenuItem &it : menu.items)
        if (it.action == (int)a) return true;
    return false;
}

const telim::menu::MenuItem *findAction(const telim::menu::Menu &menu,
                                        telim::menu::MenuAction a) {
    for (const telim::menu::MenuItem &it : menu.items)
        if (it.action == (int)a) return &it;
    return nullptr;
}

}  // namespace

int main() {
    using telim::boxes::PeerListBoxState;
    using telim::boxes::PeerListMode;
    using telim::boxes::PeerSection;
    using telim::chathelpers::AutocompleteResult;
    using telim::chathelpers::BotCommand;
    using telim::chathelpers::PickerState;
    using telim::chathelpers::TriggerKind;
    using telim::menu::MenuAction;

    // ------------------------------------------------- PeerListBox: filter
    {
        Session s;
        seedChats(s);
        // Empty query: all rows, section-ordered Contacts, Groups, Channels.
        std::vector<telim::boxes::PeerRow> all =
            telim::boxes::filterPeers(s, "", PeerListMode::Single);
        CHECK(all.size() == 7);
        CHECK(all[0].section == PeerSection::Contacts);
        // Section order: no Group/Channel row precedes a Contacts row.
        bool seenGroup = false, seenChannel = false, orderOk = true;
        for (const auto &r : all) {
            if (r.section == PeerSection::Groups) seenGroup = true;
            if (r.section == PeerSection::Channels) seenChannel = true;
            if (r.section == PeerSection::Contacts && (seenGroup || seenChannel))
                orderOk = false;
        }
        CHECK(orderOk);
        // Contacts are name-sorted: Alice before Bob.
        CHECK(all[0].name == "Alice");
        // Bot chat is a Contact with the bot flag.
        bool botFound = false;
        for (const auto &r : all)
            if (r.name == "BotFather") botFound = r.isBot && r.section == PeerSection::Contacts;
        CHECK(botFound);

        // Name substring, case-insensitive.
        auto ali = telim::boxes::filterPeers(s, "ali", PeerListMode::Single);
        CHECK(ali.size() == 1 && ali[0].name == "Alice");
        auto chan = telim::boxes::filterPeers(s, "CHANNEL", PeerListMode::Multi);
        CHECK(chan.size() == 1 && chan[0].name == "Music Channel");
        auto none = telim::boxes::filterPeers(s, "zzz-no-such", PeerListMode::Single);
        CHECK(none.empty());
        // Group-only query.
        auto fam = telim::boxes::filterPeers(s, "family", PeerListMode::Single);
        CHECK(fam.size() == 1 && fam[0].section == PeerSection::Groups);

        // sectionForChatKind mapping.
        CHECK(telim::boxes::sectionForChatKind("Chat") == PeerSection::Contacts);
        CHECK(telim::boxes::sectionForChatKind("Saved") == PeerSection::Contacts);
        CHECK(telim::boxes::sectionForChatKind("Bot") == PeerSection::Contacts);
        CHECK(telim::boxes::sectionForChatKind("Group") == PeerSection::Groups);
        CHECK(telim::boxes::sectionForChatKind("Channel") == PeerSection::Channels);

        // Explicit peers (no chats): contacts + a group chat peer.
        Peer alice;
        alice.id = 42;
        alice.kind = Peer::Kind::User;
        alice.name = "Alice";
        alice.username = "alice";
        Peer group;
        group.id = 100;
        group.kind = Peer::Kind::Chat;
        group.name = "Dev Group";
        std::vector<Peer> peers = {alice, group};
        auto prow = telim::boxes::filterPeers(peers, "alice", PeerListMode::Single);
        CHECK(prow.size() == 1 && prow[0].username == "alice" &&
              prow[0].section == PeerSection::Contacts);
        auto grow = telim::boxes::filterPeers(peers, "", PeerListMode::Single);
        CHECK(grow.size() == 2 && grow[1].section == PeerSection::Groups);

        // Merging extra peers into the session list dedupes by id.
        Peer extra;
        extra.id = 55;
        extra.kind = Peer::Kind::User;
        extra.name = "Zoe";
        extra.username = "zoe";
        Peer dup = alice;
        dup.id = -2;  // same id as the Alice chat row
        dup.name = "Alice Dup";
        std::vector<Peer> extras = {extra, dup};
        auto merged = telim::boxes::filterPeers(s, "", PeerListMode::Single, extras);
        CHECK(merged.size() == 8);  // 7 chats + Zoe; the dup is dropped
        bool zoeFound = false, dupFound = false;
        for (const auto &r : merged) {
            if (r.name == "Zoe") zoeFound = true;
            if (r.name == "Alice Dup") dupFound = true;
        }
        CHECK(zoeFound && !dupFound);
    }

    // --------------------------------------- PeerListBox: selection state
    {
        PeerListBoxState st;
        CHECK(!st.isSelected(-2));
        st.toggleSelect(-2, PeerListMode::Single);
        CHECK(st.isSelected(-2) && st.selectedIds.size() == 1);
        st.toggleSelect(-5, PeerListMode::Single);  // single: replaces
        CHECK(!st.isSelected(-2) && st.isSelected(-5) && st.selectedIds.size() == 1);
        st.clearSelection();
        CHECK(st.selectedIds.empty());
        st.toggleSelect(-2, PeerListMode::Multi);
        st.toggleSelect(-3, PeerListMode::Multi);
        CHECK(st.selectedIds.size() == 2);
        st.toggleSelect(-2, PeerListMode::Multi);  // multi: toggles off
        CHECK(!st.isSelected(-2) && st.isSelected(-3) && st.selectedIds.size() == 1);
        CHECK(!st.confirmed && !st.cancelled && st.open);
    }

    // ------------------------------------------------------- autocomplete
    {
        std::vector<Peer> peers;
        Peer alice;
        alice.id = 42;
        alice.kind = Peer::Kind::User;
        alice.name = "Alice";
        alice.username = "alice";
        Peer albert;
        albert.id = 43;
        albert.kind = Peer::Kind::User;
        albert.name = "Albert";
        albert.username = "albert";
        Peer bob;
        bob.id = 44;
        bob.kind = Peer::Kind::User;
        bob.name = "Bob";
        bob.username = "bobby";
        peers = {alice, albert, bob};

        // @ mention: prefix match, username-prefix ranked first.
        AutocompleteResult r = telim::chathelpers::suggest("hi @al", 6, peers, {}, {});
        CHECK(r.kind == TriggerKind::Mention);
        CHECK(r.query == "al");
        CHECK(r.replaceStart == 3 && r.replaceEnd == 6);
        CHECK(r.matches.size() == 2);
        CHECK(r.matches[0].insertText == "@alice");
        CHECK(r.matches[0].peerId == 42);
        // Bare @ lists everyone (capped).
        AutocompleteResult bare = telim::chathelpers::suggest("@", 1, peers, {}, {});
        CHECK(bare.kind == TriggerKind::Mention && bare.matches.size() == 3);
        // No trigger mid-word.
        AutocompleteResult none = telim::chathelpers::suggest("email@x", 7, peers, {}, {});
        CHECK(none.kind == TriggerKind::None);
        // Trigger must be at a word start; "hi@al" is one word starting 'h'.
        AutocompleteResult mid = telim::chathelpers::suggest("hi@al", 5, peers, {}, {});
        CHECK(mid.kind == TriggerKind::None);

        // # hashtag: prefix then substring.
        std::vector<std::string> tags = {"news", "newfeature", "random"};
        AutocompleteResult h = telim::chathelpers::suggest("see #new", 8, {}, tags, {});
        CHECK(h.kind == TriggerKind::Hashtag && h.query == "new");
        CHECK(h.matches.size() == 2);
        CHECK(h.matches[0].insertText == "#news");

        // / bot command.
        std::vector<BotCommand> cmds = {
            {"start", "Start the bot", 7, "mybot"},
            {"settings", "Open settings", 7, "mybot"},
            {"stop", "Stop the bot", 7, "mybot"},
        };
        AutocompleteResult c = telim::chathelpers::suggest("/st", 3, {}, {}, cmds);
        CHECK(c.kind == TriggerKind::BotCommand && c.query == "st");
        CHECK(c.matches.size() == 2);  // /start, /stop
        CHECK(c.matches[0].insertText == "/start");
        // WrapCommandInChat: group appends @bot, 1:1 does not.
        CHECK(telim::chathelpers::wrapCommandInChat("/start", "mybot", true) ==
              "/start@mybot");
        CHECK(telim::chathelpers::wrapCommandInChat("/start", "mybot", false) ==
              "/start");
        CHECK(telim::chathelpers::wrapCommandInChat("/start@other", "mybot", true) ==
              "/start@other");
        CHECK(telim::chathelpers::wrapCommandInChat("start", "mybot", false) ==
              "/start");

        // : emoji shortcode.
        AutocompleteResult e = telim::chathelpers::suggest("that is :gr", 11, {}, {}, {});
        CHECK(e.kind == TriggerKind::EmojiShortcode && e.query == "gr");
        CHECK(!e.matches.empty());
        CHECK(e.matches[0].insertText == "\xF0\x9F\x98\x80");  // 😀 grin
        // Lone ':' is not a trigger.
        AutocompleteResult colon = telim::chathelpers::suggest("time:", 5, {}, {}, {});
        CHECK(colon.kind == TriggerKind::None);

        // Emoji suggestion for a typed word.
        auto sugg = telim::chathelpers::suggestEmojiForWord("heart");
        CHECK(!sugg.empty());
        CHECK(sugg[0].insertText == "\xE2\x9D\xA4\xEF\xB8\x8F");  // ❤️
        CHECK(telim::chathelpers::suggestEmojiForWord("zzzz").empty());
        // Emoji table has the 7 categories.
        CHECK(telim::chathelpers::emojiCategoryName(0) != nullptr);
        CHECK(telim::chathelpers::emojiCategoryName(6) != nullptr);
        CHECK(telim::chathelpers::emojiCategoryName(7) == nullptr);
        CHECK(telim::chathelpers::emojiTable().size() >= 40);
    }

    // ------------------------------------------- picker: recents + stickers
    {
        PickerState st;
        telim::chathelpers::noteRecentEmoji(st, "\xF0\x9F\x98\x80");
        telim::chathelpers::noteRecentEmoji(st, "\xF0\x9F\x94\xA5");
        telim::chathelpers::noteRecentEmoji(st, "\xF0\x9F\x98\x80");  // dedupe, to front
        CHECK(st.recentEmoji.size() == 2);
        CHECK(st.recentEmoji[0] == "\xF0\x9F\x98\x80");
        // Cap at kMaxRecent.
        for (int i = 0; i < 20; i++)
            telim::chathelpers::noteRecentEmoji(st, "e" + std::to_string(i));
        CHECK(st.recentEmoji.size() == PickerState::kMaxRecent);

        // Empty query: recents first, then the table.
        PickerState st2;
        telim::chathelpers::noteRecentEmoji(st2, "\xF0\x9F\x94\xA5");
        auto all = telim::chathelpers::filterEmoji(st2, "");
        CHECK(!all.empty() && all[0].emoji == "\xF0\x9F\x94\xA5");
        auto fire = telim::chathelpers::filterEmoji(st2, "fire");
        CHECK(fire.size() == 1 && fire[0].emoji == "\xF0\x9F\x94\xA5");
        CHECK(telim::chathelpers::filterEmoji(st2, "zzzz").empty());

        // Sticker sets from the Session, by id list.
        Session s;
        Json set = obj("stickerSet");
        set.set("id", Json::makeInt(11));
        set.set("title", Json::makeStr("Cats"));
        set.set("name", Json::makeStr("cats"));
        set.set("sticker_type", obj("stickerTypeRegular"));
        set.set("is_installed", Json::makeBool(true));
        set.set("is_archived", Json::makeBool(false));
        set.set("is_official", Json::makeBool(false));
        Json stickers = Json::makeArr();
        stickers.push(obj("sticker"));
        stickers.push(obj("sticker"));
        set.set("stickers", std::move(stickers));
        s.setStickerSet(set);
        auto sets = telim::chathelpers::filterStickerSets(s, {11, 999}, "");
        CHECK(sets.size() == 1 && sets[0].title == "Cats" && sets[0].count == 2);
        CHECK(telim::chathelpers::filterStickerSets(s, {11}, "dog").empty());
        CHECK(telim::chathelpers::filterStickerSets(s, {11}, "cat").size() == 1);
    }

    // ------------------------------------------------- chat context menu
    {
        Chat muted;
        muted.id = 1;
        muted.title = "Group";
        muted.kind = "Group";
        muted.unread = 3;
        muted.mute = Chat::Mute::Muted;
        muted.pinned = true;
        telim::menu::Menu m = telim::menu::chatContextMenu(muted);
        CHECK(hasAction(m, MenuAction::kUnmute));
        CHECK(!hasAction(m, MenuAction::kMute));
        CHECK(hasAction(m, MenuAction::kMarkRead));
        CHECK(hasAction(m, MenuAction::kUnpin));
        CHECK(!hasAction(m, MenuAction::kPin));
        const telim::menu::MenuItem *arch = findAction(m, MenuAction::kArchive);
        CHECK(arch != nullptr);
        CHECK(arch && !arch->enabled);  // MUST be disabled: no TDLib fn
        CHECK(telim::menu::disabledReason(m, MenuAction::kArchive) != nullptr);

        Chat plain;
        plain.id = 2;
        plain.title = "Alice";
        plain.kind = "Chat";
        plain.unread = 0;
        plain.mute = Chat::Mute::Unmuted;
        telim::menu::Menu m2 = telim::menu::chatContextMenu(plain);
        CHECK(hasAction(m2, MenuAction::kMute));
        CHECK(hasAction(m2, MenuAction::kPin));
        const telim::menu::MenuItem *mr = findAction(m2, MenuAction::kMarkRead);
        CHECK(mr && !mr->enabled);  // nothing unread
    }

    // ---------------------------------------------- message context menu
    {
        Message msg;
        msg.id = 5;
        msg.text = "hello";
        telim::menu::Menu mine = telim::menu::messageContextMenu(msg, true);
        CHECK(hasAction(mine, MenuAction::kReply));
        CHECK(hasAction(mine, MenuAction::kForward));
        CHECK(hasAction(mine, MenuAction::kCopy));
        CHECK(hasAction(mine, MenuAction::kEdit));
        CHECK(hasAction(mine, MenuAction::kDelete));
        CHECK(hasAction(mine, MenuAction::kReact));
        CHECK(hasAction(mine, MenuAction::kPinMessage));
        const telim::menu::MenuItem *del = findAction(mine, MenuAction::kDelete);
        CHECK(del && del->destructive);

        telim::menu::Menu theirs = telim::menu::messageContextMenu(msg, false);
        CHECK(!hasAction(theirs, MenuAction::kEdit));  // mine only
        CHECK(hasAction(theirs, MenuAction::kReply));
        CHECK(hasAction(theirs, MenuAction::kDelete));

        Message empty;
        empty.id = 6;
        telim::menu::Menu noText = telim::menu::messageContextMenu(empty, true);
        const telim::menu::MenuItem *copy = findAction(noText, MenuAction::kCopy);
        CHECK(copy && !copy->enabled);  // nothing to copy
    }

    // ------------------------------------------- mute + send-options menus
    {
        telim::menu::Menu mute = telim::menu::muteDurationMenu(false);
        CHECK(hasAction(mute, MenuAction::kMuteForever));
        CHECK(hasAction(mute, MenuAction::kMute8Hours));
        CHECK(hasAction(mute, MenuAction::kMuteCustom));
        CHECK(telim::menu::muteActionSeconds(MenuAction::kMuteForever) == -1);
        CHECK(telim::menu::muteActionSeconds(MenuAction::kMute1Hour) == 3600);
        CHECK(telim::menu::muteActionSeconds(MenuAction::kMute8Hours) == 8 * 3600);
        CHECK(telim::menu::muteActionSeconds(MenuAction::kMute2Days) == 2 * 24 * 3600);
        CHECK(telim::menu::muteActionSeconds(MenuAction::kMuteCustom) == -2);
        CHECK(telim::menu::muteActionSeconds(MenuAction::kUnmuteAction) == 0);
        telim::menu::Menu unmute = telim::menu::muteDurationMenu(true);
        CHECK(hasAction(unmute, MenuAction::kUnmuteAction));
        CHECK(!hasAction(unmute, MenuAction::kMuteForever));

        telim::menu::Menu send = telim::menu::sendOptionsMenu(true, true);
        CHECK(hasAction(send, MenuAction::kSendSilent));
        CHECK(hasAction(send, MenuAction::kSchedule));
        CHECK(hasAction(send, MenuAction::kSendWhenOnline));
        // Schedule is implemented now (completion tranche): the picker
        // supplies the date, so there is no not-implemented note.
        CHECK(telim::menu::sendActionNote(MenuAction::kSchedule) == nullptr);
        CHECK(telim::menu::sendActionNote(MenuAction::kSendSilent) == nullptr);
        telim::menu::Menu send2 = telim::menu::sendOptionsMenu(false, false);
        const telim::menu::MenuItem *sched = findAction(send2, MenuAction::kSchedule);
        CHECK(sched && !sched->enabled);
        const telim::menu::MenuItem *online = findAction(send2, MenuAction::kSendWhenOnline);
        CHECK(online && !online->enabled);
    }

    // --------------------------------- reply markup: model + parser
    {
        Session s;
        Chat c;
        c.id = 300;
        c.title = "Bot";
        c.kind = "Bot";
        s.addChat(c);

        // Inline keyboard round-trips through the model.
        const char *inlineJson =
            R"({"@type":"replyMarkupInlineKeyboard","force_reply":false,"rows":[[{"text":"Yes","type":{"@type":"inlineKeyboardButtonTypeCallback","data":"eWVz"}},{"text":"Docs","type":{"@type":"inlineKeyboardButtonTypeUrl","url":"https://example.org"}}],[{"text":"Copy","type":{"@type":"inlineKeyboardButtonTypeCopyText","text":"copied"}}]]})";
        s.applyNewMessage(messageTl(10, 300, "pick one", false, inlineJson), false);
        const Chat *chat = s.chat(300);
        CHECK(chat && chat->messages.size() == 1);
        const Message *m = chat ? &chat->messages[0] : nullptr;
        CHECK(m && !m->replyMarkupJson.empty());
        CHECK(m && telim::chathelpers::replyMarkupKind(m->replyMarkupJson) == "inline");
        telim::chathelpers::InlineKeyboard kb =
            telim::chathelpers::parseReplyMarkup(m ? m->replyMarkupJson : "");
        CHECK(kb.rows.size() == 2);
        CHECK(kb.rows[0].size() == 2);
        CHECK(kb.rows[0][0].text == "Yes" && kb.rows[0][0].type == "callback");
        CHECK(kb.rows[0][0].data == "eWVz");
        CHECK(kb.rows[0][1].type == "url" && kb.rows[0][1].url == "https://example.org");
        CHECK(kb.rows[1].size() == 1 && kb.rows[1][0].type == "copyText");
        CHECK(kb.rows[1][0].data == "copied");

        // No markup -> empty field, empty keyboard.
        s.applyNewMessage(messageTl(11, 300, "plain", false), false);
        const Message *plain = nullptr;
        for (const Message &mm : s.chat(300)->messages)
            if (mm.id == 11) plain = &mm;
        CHECK(plain && plain->replyMarkupJson.empty());
        CHECK(telim::chathelpers::replyMarkupKind("").empty());
        CHECK(telim::chathelpers::parseReplyMarkup("").rows.empty());
        CHECK(telim::chathelpers::parseReplyMarkup("not json").rows.empty());
        CHECK(telim::chathelpers::parseReplyMarkup("{}").rows.empty());

        // Custom (show) keyboard parses with its own button types.
        const char *showJson =
            R"({"@type":"replyMarkupShowKeyboard","rows":[[{"text":"Send location","type":{"@type":"keyboardButtonTypeRequestLocation"}}]],"is_persistent":false,"resize_keyboard":true,"one_time":false,"is_personal":false,"force_reply":false,"input_field_placeholder":""})";
        auto kb2 = telim::chathelpers::parseReplyMarkup(showJson);
        CHECK(telim::chathelpers::replyMarkupKind(showJson) == "keyboard");
        CHECK(kb2.rows.size() == 1 && kb2.rows[0].size() == 1);
        CHECK(kb2.rows[0][0].text == "Send location");
        CHECK(kb2.rows[0][0].type == "requestLocation");

        // Remove-keyboard / force-reply yield no rows.
        CHECK(telim::chathelpers::replyMarkupKind(
                  R"({"@type":"replyMarkupRemoveKeyboard","is_personal":false})") == "remove");
        CHECK(telim::chathelpers::parseReplyMarkup(
                  R"({"@type":"replyMarkupRemoveKeyboard","is_personal":false})")
                  .rows.empty());
        CHECK(telim::chathelpers::replyMarkupKind(
                  R"({"@type":"replyMarkupForceReply","is_personal":false,"input_field_placeholder":""})") ==
              "force_reply");

        // Disabled inline button is preserved as disabled.
        auto kb3 = telim::chathelpers::parseReplyMarkup(
            R"({"@type":"replyMarkupInlineKeyboard","rows":[[{"text":"Off","type":{"@type":"inlineKeyboardButtonTypeDisabled"}}]]})");
        CHECK(kb3.rows.size() == 1 && kb3.rows[0][0].disabled);
    }

    if (g_failures == 0)
        std::printf("test_chat_helpers_boxes: all %d checks passed\n", g_checks);
    else
        std::printf("test_chat_helpers_boxes: %d/%d checks FAILED\n", g_failures, g_checks);
    return g_failures == 0 ? 0 : 1;
}
