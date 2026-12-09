// Completion tranche tests (worker A): in-chat search + jump,
// reactions, multi-line composer, GIF/masks tabs, schedule + mute
// pickers, send-files / share / pin / delete boxes. Pure logic only —
// no CUI calls are executed here (render functions are link-checked
// via the linked translation units, as in the other suites).
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_completion.cpp src/ui/completion.cpp
//          src/ui/boxes/peer_list_box.cpp src/ui/inline_bots.cpp
//          src/ui/chat_helpers.cpp src/ui/history.cpp src/ui/dialogs.cpp
//          src/ui/menu.cpp src/data/model.cpp src/data/profile.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp src/ui/fluid/widgets.cpp
//          src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
//          build/_deps/cui-build/libcui.a -o /tmp/test_completion
//          && /tmp/test_completion

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "tdlib_client.h"
#include "ui/chat_helpers.h"
#include "ui/completion.h"
#include "ui/history.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::Json;
using telim::data::Chat;
using telim::data::Message;
using telim::data::Session;
namespace comp = telim::completion;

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

// A minimal TDLib `message` object with messageText content.
Json tlMessage(int64_t id, int64_t chatId, const std::string &text) {
    Json m = obj("message");
    m.set("id", Json::makeInt(id));
    m.set("chat_id", Json::makeInt(chatId));
    m.set("date", Json::makeInt(1700000000));
    m.set("content", messageTextContent(text));
    return m;
}

Chat chatWithMessages(std::vector<std::pair<int64_t, std::string>> rows) {
    Chat c;
    c.id = 7;
    c.title = "Test";
    for (auto &r : rows) {
        Message m;
        m.id = r.first;
        m.text = r.second;
        m.date = 1700000000 + r.first;
        c.messages.push_back(m);
    }
    return c;
}

int weekdayOf(int64_t t) {
    std::time_t tt = (std::time_t)t;
    std::tm local = *std::localtime(&tt);
    return local.tm_wday;
}

int hourOf(int64_t t) {
    std::time_t tt = (std::time_t)t;
    std::tm local = *std::localtime(&tt);
    return local.tm_hour;
}

}  // namespace

int main() {
    // ------------------------------------------------ in-chat search
    {
        Chat c = chatWithMessages({{1, "hello world"},
                                   {2, "HELLO again"},
                                   {3, "nothing here"},
                                   {4, "say hello to the world"}});
        auto hits = comp::searchInWindow(c, "hello");
        CHECK(hits.size() == 3);
        // Newest first.
        CHECK(hits[0].messageId == 4);
        CHECK(hits[1].messageId == 2);
        CHECK(hits[2].messageId == 1);
        CHECK(hits[0].snippet.find("hello") != std::string::npos ||
              hits[0].snippet.find("Hello") != std::string::npos);
        CHECK(comp::searchInWindow(c, "").empty());
        CHECK(comp::searchInWindow(c, "zzz").empty());
        // Case-insensitive match position inside the snippet.
        auto one = comp::searchMessageText(9, "Say HELLO there", "hello");
        CHECK(one.size() == 1 && one[0].matchAt == 4);
        CHECK(one[0].snippet.substr(one[0].matchAt, one[0].matchLen) ==
              "HELLO");
        // Media captions are searched too.
        Chat cap = chatWithMessages({{5, ""}});
        cap.messages[0].media.kind = "photo";
        cap.messages[0].media.caption = "beach sunset";
        CHECK(comp::searchInWindow(cap, "sunset").size() == 1);
        CHECK(comp::searchInWindow(cap, "beach").size() == 1);

        comp::ChatSearchState st;
        st.active = true;
        st.results = hits;
        CHECK(comp::searchNext(st) == 0);
        CHECK(comp::searchCurrentMessageId(st) == 4);
        CHECK(comp::searchNext(st) == 1);
        CHECK(comp::searchNext(st) == 2);
        CHECK(comp::searchNext(st) == 0);  // wraparound
        CHECK(comp::searchPrev(st) == 2);  // wraparound the other way
        CHECK(comp::searchPositionLabel(st) == "3 of 3");
        comp::ChatSearchState empty;
        CHECK(comp::searchNext(empty) == -1);
        CHECK(comp::searchCurrentMessageId(empty) == 0);
        CHECK(comp::searchPositionLabel(empty).empty());
    }

    // --------------------------------- live search request + routing
    {
        telim::TdClient td;  // stub (no TDLib linked in the test)
        Session s;
        s.addChat(chatWithMessages({{1, "hello world"}}));
        telim::ApiWrap api(td, s);
        comp::ChatSearchState st;
        std::strncpy(st.query, "hello", sizeof st.query - 1);
        int64_t extra = comp::requestChatSearch(api, st, 7);
        CHECK(extra != 0);
        CHECK(st.pendingExtra == extra);
        CHECK(st.lastRequestedQuery == "hello");
        // Empty query sends nothing.
        comp::ChatSearchState st2;
        CHECK(comp::requestChatSearch(api, st2, 7) == 0);

        // A foundChatMessages response for the tracked extra.
        Json frame = obj("foundChatMessages");
        frame.set("@extra", Json::makeInt(extra));
        Json msgs = Json::makeArr();
        msgs.push(tlMessage(11, 7, "hello from server"));
        msgs.push(tlMessage(12, 7, "no match"));
        frame.set("messages", std::move(msgs));
        frame.set("next_from_message_id", Json::makeInt(0));
        CHECK(comp::applyChatSearchResponse(st, s, frame));
        CHECK(st.live);
        CHECK(st.pendingExtra == 0);
        CHECK(st.results.size() == 1);
        CHECK(st.results[0].messageId == 11);
        CHECK(st.selected == 0);
        // A frame for another extra is not consumed.
        Json other = obj("foundChatMessages");
        other.set("@extra", Json::makeInt(extra + 99));
        CHECK(!comp::applyChatSearchResponse(st, s, other));
        // Error frame clears the pending flag, keeps window matches.
        comp::ChatSearchState st3;
        std::strncpy(st3.query, "hello", sizeof st3.query - 1);
        int64_t ex3 = comp::requestChatSearch(api, st3, 7);
        Json err = obj("error");
        err.set("@extra", Json::makeInt(ex3));
        err.set("message", Json::makeStr("boom"));
        CHECK(comp::applyChatSearchResponse(st3, s, err));
        CHECK(st3.pendingExtra == 0 && !st3.live);
        // Stale query: response arrives after the user typed on.
        comp::ChatSearchState st4;
        std::strncpy(st4.query, "hell", sizeof st4.query - 1);
        int64_t ex4 = comp::requestChatSearch(api, st4, 7);
        std::strncpy(st4.query, "hello!", sizeof st4.query - 1);
        Json late = obj("foundChatMessages");
        late.set("@extra", Json::makeInt(ex4));
        Json lm = Json::makeArr();
        lm.push(tlMessage(13, 7, "hell o"));
        late.set("messages", std::move(lm));
        CHECK(comp::applyChatSearchResponse(st4, s, late));
        CHECK(st4.results.empty());  // discarded, not applied
    }

    // ------------------------------------------------ jump-to-message
    {
        int64_t jump = 0, hl = 0;
        CHECK(!comp::requestJump(jump, hl, 0));
        CHECK(comp::requestJump(jump, hl, 42));
        CHECK(jump == 42 && hl == 42);
    }

    // --------------------------------------------------------- reactions
    {
        CHECK(!comp::quickReactions().empty());
        Json r = comp::reactionTypeJson("\xE2\x9D\xA4");
        CHECK(r.tdType() == "reactionTypeEmoji");
        CHECK(r.find("emoji")->asString() == "\xE2\x9D\xA4");
        std::vector<std::string> mine = {"\xE2\x9D\xA4"};
        auto added = comp::toggleReactionList(mine, "\xF0\x9F\x91\x8D");
        CHECK(added.size() == 2);
        auto removed = comp::toggleReactionList(mine, "\xE2\x9D\xA4");
        CHECK(removed.empty());

        // Optimistic local application in the Session.
        Session s;
        Chat c = chatWithMessages({{1, "hi"}});
        s.addChat(c);
        CHECK(s.applyLocalReaction(7, 1, "\xE2\x9D\xA4", true));
        const Message *m = nullptr;
        if (const Chat *cc = s.chat(7)) m = &cc->messages[0];
        CHECK(m && m->reactions.size() == 1 && m->reactions[0].count == 1 &&
              m->reactions[0].mine);
        CHECK(s.applyLocalReaction(7, 1, "\xE2\x9D\xA4", false));
        CHECK(m && m->reactions.empty());
        CHECK(!s.applyLocalReaction(7, 999, "\xE2\x9D\xA4", true));

        // Server interaction-info application (updateMessageInteractionInfo).
        Session s2;
        s2.addChat(chatWithMessages({{2, "yo"}}));
        Json info = obj("messageInteractionInfo");
        Json reacts = obj("messageReactions");
        Json arr = Json::makeArr();
        Json one = obj("messageReaction");
        one.set("type", comp::reactionTypeJson("\xF0\x9F\x94\xA5"));
        one.set("total_count", Json::makeInt(5));
        one.set("is_chosen", Json::makeBool(true));
        arr.push(std::move(one));
        // A paid/custom reaction must be dropped (emoji only).
        Json paid = obj("messageReaction");
        paid.set("type", obj("reactionTypePaid"));
        paid.set("total_count", Json::makeInt(9));
        paid.set("is_chosen", Json::makeBool(false));
        arr.push(std::move(paid));
        reacts.set("reactions", std::move(arr));
        info.set("reactions", std::move(reacts));
        s2.applyMessageReactions(7, 2, info);
        const Message *m2 = nullptr;
        if (const Chat *cc = s2.chat(7)) m2 = &cc->messages[0];
        CHECK(m2 && m2->reactions.size() == 1);
        CHECK(m2 && m2->reactions[0].emoji == "\xF0\x9F\x94\xA5" &&
              m2->reactions[0].count == 5 && m2->reactions[0].mine);
    }

    // ------------------------------------------- multi-line composer
    {
        std::string out;
        CHECK(comp::stripInsertedNewline("hello", "hello\n", out) &&
              out == "hello");
        CHECK(comp::stripInsertedNewline("hello", "hel\nlo", out) &&
              out == "hello");
        CHECK(comp::stripInsertedNewline("hello world", "hello\n world", out) &&
              out == "hello world");
        // Newline replacing a selected space: the space stays gone.
        CHECK(comp::stripInsertedNewline("hello world", "hello\nworld", out) &&
              out == "helloworld");
        // Selection replaced by one newline.
        CHECK(comp::stripInsertedNewline("hello world", "hello\n", out) &&
              out == "hello");
        // Not our newline: no change, other edits, missing newline.
        CHECK(!comp::stripInsertedNewline("hello", "hello", out));
        CHECK(!comp::stripInsertedNewline("hello", "helloo", out));
        CHECK(!comp::stripInsertedNewline("hello", "jello\n", out));
        CHECK(!comp::stripInsertedNewline("", "\n\n", out));
        CHECK(comp::stripInsertedNewline("", "\n", out) && out.empty());

        CHECK(comp::composerHeightFor("") > 0);
        float h1 = comp::composerHeightFor("one line");
        float h3 = comp::composerHeightFor("a\nb\nc");
        float h10 = comp::composerHeightFor("a\nb\nc\nd\ne\nf\ng\nh\ni\nj");
        CHECK(h3 > h1);
        CHECK(h10 == comp::composerHeightFor("a\nb\nc\nd\ne"));
    }

    // --------------------------------------------------- schedule pick
    {
        CHECK(comp::daysInMonth(2024, 2) == 29);  // leap year
        CHECK(comp::daysInMonth(2025, 2) == 28);
        CHECK(comp::daysInMonth(2025, 4) == 30);
        CHECK(comp::daysInMonth(2025, 1) == 31);
        CHECK(comp::daysInMonth(2025, 13) == 0);
        CHECK(comp::daysInMonth(2025, 0) == 0);
        int64_t now = 1786000000;  // a fixed local-time anchor
        CHECK(comp::presetScheduleDate(comp::SchedulePreset::InOneHour,
                                       now) == now + 3600);
        int64_t tomorrow =
            comp::presetScheduleDate(comp::SchedulePreset::TomorrowMorning,
                                     now);
        CHECK(tomorrow > now && hourOf(tomorrow) == 9);
        int64_t monday =
            comp::presetScheduleDate(comp::SchedulePreset::NextMondayMorning,
                                     now);
        CHECK(monday > now && weekdayOf(monday) == 1 && hourOf(monday) == 9);
        CHECK(comp::presetScheduleDate(comp::SchedulePreset::Custom, now) ==
              0);
        // Custom date: valid future, past, impossible day.
        comp::SchedulePickerState st;
        st.preset = comp::SchedulePreset::Custom;
        st.customInitialised = true;
        std::time_t t = (std::time_t)now;
        std::tm local = *std::localtime(&t);
        st.year = local.tm_year + 1900;
        st.month = local.tm_mon + 1;
        st.day = local.tm_mday;
        st.hour = local.tm_hour;
        st.minute = local.tm_min;
        // Same minute as now is not in the future (seconds are 0).
        CHECK(comp::scheduleDate(st, now) == 0);
        st.day += 1;
        int64_t d = comp::scheduleDate(st, now);
        CHECK(d > now);
        st.day = 30;
        st.month = 2;
        CHECK(comp::scheduleDate(st, now) == 0);  // Feb 30 impossible
        st.month = 13;
        CHECK(comp::scheduleDate(st, now) == 0);
    }

    // ------------------------------------------------------ mute pick
    {
        comp::MutePickerState st;
        st.presetSeconds = 8 * 3600;
        CHECK(comp::mutePickerSeconds(st) == 8 * 3600);
        st.presetSeconds = -1;
        CHECK(comp::mutePickerSeconds(st) == -1);
        st.useCustom = true;
        st.customValue = 3;
        st.customUnit = comp::MuteUnit::Days;
        CHECK(comp::mutePickerSeconds(st) == 3 * 86400);
        st.customUnit = comp::MuteUnit::Weeks;
        CHECK(comp::mutePickerSeconds(st) == 3 * 7 * 86400);
        st.customValue = 0;
        CHECK(comp::mutePickerSeconds(st) == -2);
        CHECK(comp::muteDurationLabel(-1) == "Forever");
        CHECK(comp::muteDurationLabel(3600) == "1 hour");
        CHECK(comp::muteDurationLabel(8 * 3600) == "8 hours");
        CHECK(comp::muteDurationLabel(2 * 86400) == "2 days");
        CHECK(comp::muteDurationLabel(7 * 86400) == "1 week");
        CHECK(comp::muteDurationLabel(90) == "90 seconds");
    }

    // -------------------------------------------------- send-files box
    {
        CHECK(comp::pathIsPhoto("a.jpg"));
        CHECK(comp::pathIsPhoto("a.JPEG"));
        CHECK(comp::pathIsPhoto("clip.mp4"));
        CHECK(!comp::pathIsPhoto("doc.pdf"));
        CHECK(!comp::pathIsPhoto("noext"));
        comp::SendFilesState st;
        CHECK(!comp::sendFilesAdd(st, ""));
        CHECK(comp::sendFilesAdd(st, "/tmp/pic.jpg"));
        CHECK(!comp::sendFilesAdd(st, "/tmp/pic.jpg"));  // dedupe
        CHECK(comp::sendFilesAdd(st, "/tmp/doc.pdf"));
        CHECK(st.files.size() == 2);
        CHECK(st.files[0].isPhoto && !st.files[1].isPhoto);
        CHECK(comp::sendFilesTitle(st) == "Send 2 items");
        CHECK(!comp::sendFilesRemove(st, 5));
        CHECK(comp::sendFilesRemove(st, 1));
        CHECK(comp::sendFilesTitle(st) == "Send 1 photo");
        CHECK(comp::sendFilesAdd(st, "/tmp/b.png"));
        CHECK(comp::sendFilesAdd(st, "/tmp/c.png"));
        CHECK(comp::sendFilesMove(st, 0, 2));
        CHECK(st.files[2].name == "pic.jpg");
        CHECK(!comp::sendFilesMove(st, 0, 9));
        std::strncpy(st.caption, "hi", sizeof st.caption - 1);
        auto items = comp::sendFilesAlbumItems(st);
        CHECK(items.size() == 3);
        CHECK(items[0].caption == "hi");
        CHECK(items[1].caption.empty());
        comp::SendFilesState empty;
        CHECK(comp::sendFilesTitle(empty) == "Send files");
    }

    // -------------------------------------------------------- GIF tab
    {
        comp::GifTabState g;
        CHECK(!comp::gifSearchNeedsRequest(g, "cat", 1000));  // no bot
        Json req = comp::buildGifSearchRequest(g, "cat", "");
        CHECK(!req.isObject());  // unresolved bot: no request
        CHECK(comp::gifResultsFor(g, "cat") == nullptr);
        comp::seedMockGifResults(g);
        const auto *rows = comp::gifResultsFor(g, "cat");
        CHECK(rows && rows->size() == 3);
        CHECK((*rows)[0].kind ==
              telim::inline_bots::ResultKind::Animation);
        CHECK((*rows)[0].valid);
        comp::seedMockGifResults(g);  // idempotent
        CHECK(comp::gifResultsFor(g, "cat")->size() == 3);

        // Live response routing: error frame consumes the extra.
        g.botUserId = 123;
        g.query.chatId = 7;
        g.query.query = "cat";
        int64_t nowMs = 1000000;
        CHECK(comp::gifSearchNeedsRequest(g, "cat", nowMs));
        telim::TdClient td;
        Session s;
        telim::ApiWrap api(td, s);
        Json rq = comp::buildGifSearchRequest(g, "cat", "");
        CHECK(rq.isObject() && rq.tdType() == "getInlineQueryResults");
        g.pendingExtra = api.client().send(rq);
        Json err = obj("error");
        err.set("@extra", Json::makeInt(g.pendingExtra));
        CHECK(comp::applyGifSearchResponse(g, err));
        CHECK(g.pendingExtra == 0);
        // A frame for another extra is not consumed.
        Json other = obj("inlineQueryResults");
        other.set("@extra", Json::makeInt(424242));
        CHECK(!comp::applyGifSearchResponse(g, other));
        // A real inlineQueryResults frame lands in the cache.
        g.pendingExtra = api.client().send(rq);
        Json frame = obj("inlineQueryResults");
        frame.set("@extra", Json::makeInt(g.pendingExtra));
        frame.set("inline_query_id", Json::makeInt(777));
        frame.set("next_offset", Json::makeStr(""));
        Json results = Json::makeArr();
        Json anim = obj("inlineQueryResultAnimation");
        anim.set("id", Json::makeStr("gif-1"));
        anim.set("title", Json::makeStr("Cat"));
        anim.set("animation", obj("animation"));
        results.push(std::move(anim));
        frame.set("results", std::move(results));
        CHECK(comp::applyGifSearchResponse(g, frame));
        CHECK(g.pendingExtra == 0);
        const auto *live = comp::gifResultsFor(g, "cat");
        CHECK(live && live->size() == 1 && (*live)[0].id == "gif-1");
        // Cache wins over mock rows.
        CHECK(comp::gifResultsFor(g, "other") == nullptr ||
              comp::gifResultsFor(g, "other")->size() == 3);
    }

    // ------------------------------------------------------- masks tab
    {
        Session s;
        Json mask = obj("stickerSet");
        mask.set("id", Json::makeInt(21));
        mask.set("title", Json::makeStr("Masks"));
        mask.set("name", Json::makeStr("masks"));
        mask.set("sticker_type", obj("stickerTypeMask"));
        mask.set("is_installed", Json::makeBool(true));
        mask.set("is_archived", Json::makeBool(false));
        mask.set("is_official", Json::makeBool(false));
        s.setStickerSet(mask);
        Json reg = obj("stickerSet");
        reg.set("id", Json::makeInt(22));
        reg.set("title", Json::makeStr("Cats"));
        reg.set("name", Json::makeStr("cats"));
        reg.set("sticker_type", obj("stickerTypeRegular"));
        reg.set("is_installed", Json::makeBool(true));
        reg.set("is_archived", Json::makeBool(false));
        reg.set("is_official", Json::makeBool(false));
        s.setStickerSet(reg);
        auto masks = telim::chathelpers::filterMaskStickerSets(s, {21, 22}, "");
        CHECK(masks.size() == 1 && masks[0].id == 21);
        CHECK(telim::chathelpers::filterMaskStickerSets(s, {21, 22}, "cat")
                  .empty());
        CHECK(telim::chathelpers::filterMaskStickerSets(s, {21}, "mask")
                  .size() == 1);
    }

    // ------------------------------------------------- options (GIF bot)
    {
        Session s;
        CHECK(s.optionString("animation_search_bot_username", "gif") ==
              "gif");
        Json v = obj("optionValueString");
        v.set("value", Json::makeStr("gif"));
        s.applyOption("animation_search_bot_username", v);
        CHECK(s.optionString("animation_search_bot_username") == "gif");
        CHECK(s.optionString("missing") == "");
    }

    std::printf("completion: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
