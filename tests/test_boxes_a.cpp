// Boxes-A tests: report-box result parsing + state machine, unpin
// (per-message pinned state + menu flip), saved GIFs plumbing,
// per-sticker cells, calendar-jump date math. Pure logic only — no
// CUI calls are executed here (render functions are link-checked via
// the linked translation units, as in the other suites).
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_boxes_a.cpp src/ui/completion.cpp
//          src/ui/boxes/peer_list_box.cpp src/ui/inline_bots.cpp
//          src/ui/chat_helpers.cpp src/ui/history.cpp src/ui/dialogs.cpp
//          src/ui/menu.cpp src/data/model.cpp src/data/profile.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp src/ui/fluid/widgets.cpp
//          src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
//          src/ui/fluid_assets.cpp src/media/ffmpeg_util.cpp
//          build/_deps/cui-build/libcui.a -o /tmp/test_boxes_a
//          && /tmp/test_boxes_a

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "tdlib_client.h"
#include "ui/chat_helpers.h"
#include "ui/completion.h"
#include "ui/history.h"
#include "ui/menu.h"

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

Json withExtra(Json j, int64_t extra) {
    j.set("@extra", Json::makeInt(extra));
    return j;
}

Json reportOptionJson(const char *id, const char *text) {
    Json o = obj("reportOption");
    o.set("id", Json::makeStr(id));
    o.set("text", Json::makeStr(text));
    return o;
}

// --- report result parsing ---------------------------------------------
void testReportParsing() {
    // Ok
    {
        Json f = obj("reportChatResultOk");
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::Ok);
    }
    // OptionRequired: title + options, ids passed through verbatim
    // (bytes arrive as base64 strings in TDLib JSON).
    {
        Json f = obj("reportChatResultOptionRequired");
        f.set("title", Json::makeStr("Why are you reporting this?"));
        Json opts = Json::makeArr();
        opts.push(reportOptionJson("aGVsbG8=", "Spam"));
        opts.push(reportOptionJson("d29ybGQ=", "Violence"));
        f.set("options", opts);
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::OptionRequired);
        CHECK(r.title == "Why are you reporting this?");
        CHECK(r.options.size() == 2);
        CHECK(r.options[0].id == "aGVsbG8=");
        CHECK(r.options[0].text == "Spam");
        CHECK(r.options[1].id == "d29ybGQ=");
    }
    // TextRequired: option id + optional flag.
    {
        Json f = obj("reportChatResultTextRequired");
        f.set("option_id", Json::makeStr("b3B0aW9u"));
        f.set("is_optional", Json::makeBool(true));
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::TextRequired);
        CHECK(r.optionId == "b3B0aW9u");
        CHECK(r.textOptional);
        Json g = obj("reportChatResultTextRequired");
        g.set("option_id", Json::makeStr("x"));
        g.set("is_optional", Json::makeBool(false));
        comp::ReportResult r2 = comp::parseReportChatResult(g);
        CHECK(!r2.textOptional);
    }
    // MessagesRequired
    {
        Json f = obj("reportChatResultMessagesRequired");
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::MessagesRequired);
    }
    // Error frame -> Error with the server text, never a fake success.
    {
        Json f = obj("error");
        f.set("message", Json::makeStr("MESSAGE_ID_REQUIRED"));
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::Error);
        CHECK(r.error == "MESSAGE_ID_REQUIRED");
    }
    // Unknown type -> Error, never Ok.
    {
        Json f = obj("somethingElse");
        comp::ReportResult r = comp::parseReportChatResult(f);
        CHECK(r.kind == comp::ReportResult::Kind::Error);
        CHECK(!r.error.empty());
    }
}

// --- report state machine (router; no ApiWrap calls here) -------------
void testReportStateMachine() {
    comp::ReportBoxState st;
    st.open = true;
    st.chatId = -2;
    st.messageIds = {42};
    st.pendingExtra = 7;  // pretend requestReport sent @extra 7
    // Wrong @extra: not consumed.
    {
        Json f = withExtra(obj("reportChatResultOk"), 8);
        CHECK(!comp::applyReportResponse(st, f));
        CHECK(st.pendingExtra == 7);
    }
    // Options arrive.
    {
        Json f = obj("reportChatResultOptionRequired");
        f.set("title", Json::makeStr("Pick a reason"));
        Json opts = Json::makeArr();
        opts.push(reportOptionJson("opt1", "Spam"));
        f.set("options", opts);
        f = withExtra(f, 7);
        CHECK(comp::applyReportResponse(st, f));
        CHECK(st.step == comp::ReportStep::Options);
        CHECK(st.options.size() == 1);
        CHECK(st.title == "Pick a reason");
        CHECK(st.pendingExtra == 0);
    }
    // User picks the option; next request is in flight.
    st.optionId = "opt1";
    st.pendingExtra = 9;
    {
        Json f = obj("reportChatResultTextRequired");
        f.set("option_id", Json::makeStr("opt1"));
        f.set("is_optional", Json::makeBool(false));
        f = withExtra(f, 9);
        CHECK(comp::applyReportResponse(st, f));
        CHECK(st.step == comp::ReportStep::Text);
        CHECK(st.optionId == "opt1");
        CHECK(!st.textOptional);
    }
    // Text submitted; server says Ok.
    std::strncpy(st.details, "They keep spamming links", sizeof st.details - 1);
    st.pendingExtra = 11;
    {
        Json f = withExtra(obj("reportChatResultOk"), 11);
        CHECK(comp::applyReportResponse(st, f));
        CHECK(st.step == comp::ReportStep::Done);
    }
    // MessagesRequired path + selection helper.
    comp::ReportBoxState st2;
    st2.open = true;
    st2.chatId = -2;
    st2.pendingExtra = 3;
    st2.messageChoices = {{1, "first"}, {2, "second"}, {3, "third"}};
    st2.messageSelected = {false, false, false};
    {
        Json f = withExtra(obj("reportChatResultMessagesRequired"), 3);
        CHECK(comp::applyReportResponse(st2, f));
        CHECK(st2.step == comp::ReportStep::Messages);
        CHECK(comp::reportSelectedMessageIds(st2).empty());
        st2.messageSelected[1] = true;
        std::vector<int64_t> ids = comp::reportSelectedMessageIds(st2);
        CHECK(ids.size() == 1 && ids[0] == 2);
    }
    // Error path.
    comp::ReportBoxState st3;
    st3.open = true;
    st3.chatId = -2;
    st3.pendingExtra = 5;
    {
        Json f = obj("error");
        f.set("message", Json::makeStr("CHAT_NOT_FOUND"));
        f = withExtra(f, 5);
        CHECK(comp::applyReportResponse(st3, f));
        CHECK(st3.step == comp::ReportStep::Failed);
        CHECK(st3.error == "CHAT_NOT_FOUND");
    }
}

// --- pin / unpin state machine ------------------------------------------
Message msgWithId(int64_t id, const char *text, bool mine) {
    Message m;
    m.id = id;
    m.chatId = -2;
    m.text = text;
    m.mine = mine;
    m.date = 1700000000;
    return m;
}

void testPinUnpin() {
    Session s;
    Chat c;
    c.id = -2;
    c.title = "Alice";
    c.kind = "Chat";
    c.historyLoaded = true;
    s.addChat(c);
    s.addMessage(-2, msgWithId(1, "hello", false));
    s.addMessage(-2, msgWithId(2, "world", true));

    // messageFromTl parses is_pinned (td_api.tl:7232).
    {
        Json m = obj("message");
        m.set("id", Json::makeInt(9));
        m.set("chat_id", Json::makeInt(-2));
        m.set("is_pinned", Json::makeBool(true));
        // messageFromTl is private; go through applyNewMessage instead.
        s.applyNewMessage(m, true);
        const Chat *cc = s.chat(-2);
        CHECK(cc != nullptr);
        bool found = false;
        for (const Message &mm : cc->messages)
            if (mm.id == 9) found = mm.isPinned;
        CHECK(found);
    }
    // Unpinned by default; the menu offers "Pin".
    {
        const Chat *cc = s.chat(-2);
        CHECK(cc != nullptr);
        telim::menu::Menu menu =
            telim::menu::messageContextMenu(cc->messages[0], false);
        bool hasPin = false, hasUnpin = false;
        for (const auto &it : menu.items) {
            if (it.label == "Pin message") hasPin = true;
            if (it.label == "Unpin message") hasUnpin = true;
        }
        CHECK(hasPin && !hasUnpin);
    }
    // Pin it (optimistic path main.cpp uses): flag flips, menu flips.
    CHECK(s.applyMessageIsPinned(-2, 1, true));
    {
        const Chat *cc = s.chat(-2);
        CHECK(cc->messages[0].isPinned);
        telim::menu::Menu menu =
            telim::menu::messageContextMenu(cc->messages[0], false);
        bool hasPin = false, hasUnpin = false;
        for (const auto &it : menu.items) {
            if (it.label == "Pin message") hasPin = true;
            if (it.label == "Unpin message") hasUnpin = true;
        }
        CHECK(!hasPin && hasUnpin);
    }
    // Unpin it again; unknown id returns false and changes nothing.
    CHECK(s.applyMessageIsPinned(-2, 1, false));
    {
        const Chat *cc = s.chat(-2);
        CHECK(!cc->messages[0].isPinned);
    }
    CHECK(!s.applyMessageIsPinned(-2, 999, true));
    CHECK(!s.applyMessageIsPinned(-99, 1, true));
    // No-op flip (already unpinned) still returns true.
    CHECK(s.applyMessageIsPinned(-2, 1, false));
}

// --- saved GIFs plumbing -------------------------------------------------
void testSavedAnimations() {
    Session s;
    CHECK(s.savedAnimations().empty());
    Json anims = obj("animations");
    Json arr = Json::makeArr();
    auto anim = [](int32_t fileId, const char *name, int dur) {
        Json a = obj("animation");
        a.set("duration", Json::makeInt(dur));
        a.set("width", Json::makeInt(480));
        a.set("height", Json::makeInt(270));
        a.set("file_name", Json::makeStr(name));
        a.set("mime_type", Json::makeStr("image/gif"));
        a.set("has_stickers", Json::makeBool(false));
        Json file = obj("file");
        file.set("id", Json::makeInt(fileId));
        a.set("animation", file);
        return a;
    };
    arr.push(anim(2001, "celebration.gif", 2));
    arr.push(anim(2002, "thumbs-up.gif", 1));
    // Malformed entry (no file id) is skipped, never faked in.
    Json bad = obj("animation");
    bad.set("file_name", Json::makeStr("bad.gif"));
    arr.push(bad);
    anims.set("animations", arr);
    s.setSavedAnimations(anims);
    const auto &saved = s.savedAnimations();
    CHECK(saved.size() == 2);
    CHECK(saved[0].fileId == 2001);
    CHECK(saved[0].fileName == "celebration.gif");
    CHECK(saved[0].duration == 2);
    CHECK(saved[0].mimeType == "image/gif");
    CHECK(saved[1].fileId == 2002);
    // Replacing clears the old list.
    Json empty = obj("animations");
    empty.set("animations", Json::makeArr());
    s.setSavedAnimations(empty);
    CHECK(s.savedAnimations().empty());
}

// --- per-sticker cells ----------------------------------------------------
void testPerStickerCells() {
    Session s;
    Json set = obj("stickerSet");
    set.set("id", Json::makeInt(9001));
    set.set("title", Json::makeStr("Mock Stickers"));
    set.set("name", Json::makeStr("mock_stickers"));
    Json st = obj("stickerTypeRegular");
    set.set("sticker_type", st);
    set.set("is_installed", Json::makeBool(true));
    Json stickers = Json::makeArr();
    auto sticker = [](int64_t id, const char *emoji) {
        Json x = obj("sticker");
        x.set("id", Json::makeInt(id));
        x.set("set_id", Json::makeInt(9001));
        x.set("width", Json::makeInt(512));
        x.set("height", Json::makeInt(512));
        x.set("emoji", Json::makeStr(emoji));
        Json fmt = obj("stickerFormatWebp");
        x.set("format", fmt);
        Json file = obj("file");
        file.set("id", Json::makeInt((int32_t)id));
        x.set("sticker", file);
        return x;
    };
    stickers.push(sticker(1001, "😀"));
    stickers.push(sticker(1002, "😂"));
    stickers.push(sticker(1003, ""));
    set.set("stickers", stickers);
    s.setStickerSet(set);
    const telim::data::StickerSet *got = s.stickerSet(9001);
    CHECK(got != nullptr);
    CHECK(got->count == 3);
    CHECK(got->stickers.size() == 3);
    CHECK(got->stickers[0].fileId == 1001);
    CHECK(got->stickers[0].emoji == "😀");
    CHECK(got->stickers[0].format == "stickerFormatWebp");
    CHECK(!got->stickers[0].isAnimated);
    CHECK(got->stickers[1].fileId == 1002);
    CHECK(got->stickers[2].emoji.empty());
    // A set header without stickers keeps an empty cell list (the
    // picker falls back to the set-level row).
    Json bare = obj("stickerSet");
    bare.set("id", Json::makeInt(9002));
    bare.set("title", Json::makeStr("Bare Set"));
    bare.set("name", Json::makeStr("bare"));
    bare.set("sticker_type", obj("stickerTypeRegular"));
    bare.set("stickers", Json::makeArr());
    s.setStickerSet(bare);
    const telim::data::StickerSet *b = s.stickerSet(9002);
    CHECK(b != nullptr);
    CHECK(b->count == 0);
    CHECK(b->stickers.empty());
}

// --- calendar jump --------------------------------------------------------
int64_t dayStart(int y, int m, int d) {
    std::tm tmv{};
    tmv.tm_year = y - 1900;
    tmv.tm_mon = m - 1;
    tmv.tm_mday = d;
    tmv.tm_hour = 12;
    tmv.tm_isdst = -1;
    return (int64_t)std::mktime(&tmv);
}

Json calendarFrame(int64_t total,
                   std::vector<std::pair<int64_t, int64_t>> days) {
    // (date, first message id) pairs, newest first.
    Json f = obj("messageCalendar");
    f.set("total_count", Json::makeInt(total));
    Json arr = Json::makeArr();
    for (auto &p : days) {
        Json d = obj("messageCalendarDay");
        d.set("total_count", Json::makeInt(3));
        Json m = obj("message");
        m.set("id", Json::makeInt(p.second));
        m.set("date", Json::makeInt(p.first));
        d.set("message", m);
        arr.push(d);
    }
    f.set("days", arr);
    return f;
}

void testCalendar() {
    // Date parts round-trip through the local timezone.
    {
        int64_t t = dayStart(2026, 12, 9);
        int y = 0, m = 0, d = 0;
        comp::calendarDateParts(t, y, m, d);
        CHECK(y == 2026 && m == 12 && d == 9);
        CHECK(comp::calendarDayKey(t) == 20261209);
        CHECK(comp::calendarDayStart(2026, 12, 9) > 0);
        CHECK(comp::calendarDayStart(2026, 2, 30) == 0);  // invalid day
        CHECK(comp::calendarDayStart(2026, 13, 1) == 0);  // invalid month
        CHECK(comp::daysInMonth(2026, 2) == 28);
        CHECK(comp::daysInMonth(2024, 2) == 29);
    }
    // Parse a messageCalendar frame: days newest first, each day's
    // first message id is the jump target.
    {
        comp::ParsedCalendar pc = comp::parseMessageCalendar(
            calendarFrame(10, {{dayStart(2026, 12, 9), 101},
                               {dayStart(2026, 12, 7), 88}}));
        CHECK(pc.totalCount == 10);
        CHECK(pc.days.size() == 2);
        CHECK(pc.days[0].firstMessageId == 101);
        CHECK(pc.days[0].date == dayStart(2026, 12, 9));
        CHECK(pc.days[1].firstMessageId == 88);
        // A non-calendar frame parses to nothing, never a fake day.
        comp::ParsedCalendar empty =
            comp::parseMessageCalendar(obj("message"));
        CHECK(empty.days.empty() && empty.totalCount == 0);
    }
    // Month grid: December 2026 starts on a Tuesday (Monday-first
    // grid => 1 leading blank), 31 days, flags from the day map.
    {
        std::map<int64_t, comp::CalendarDay> days;
        comp::CalendarDay cd;
        cd.totalCount = 2;
        cd.firstMessageId = 101;
        cd.date = dayStart(2026, 12, 9);
        days[comp::calendarDayKey(cd.date)] = cd;
        std::vector<comp::CalendarCell> grid =
            comp::calendarMonthGrid(2026, 12, days);
        CHECK(grid.size() == 1 + 31);  // 1 blank + 31 days
        CHECK(grid[0].day == 0);       // leading blank
        CHECK(grid[1].day == 1);
        CHECK(!grid[1].hasMessages);
        // Day 9 is at index 1 + (9 - 1) = 9.
        CHECK(grid[9].day == 9);
        CHECK(grid[9].hasMessages);
        CHECK(grid[9].firstMessageId == 101);
        CHECK(!grid[10].hasMessages);  // day 10: no messages, disabled
        CHECK(comp::calendarMonthGrid(2026, 13, days).empty());
    }
    // Router: merges pages, tracks the oldest loaded message id for
    // paging, ignores a wrong @extra.
    {
        comp::CalendarState st;
        st.open = true;
        st.chatId = -2;
        st.pendingExtra = 21;
        Json wrong = withExtra(
            calendarFrame(10, {{dayStart(2026, 12, 9), 101}}), 22);
        CHECK(!comp::applyCalendarResponse(st, wrong));
        CHECK(!st.loaded);
        Json page1 = withExtra(
            calendarFrame(10, {{dayStart(2026, 12, 9), 101},
                               {dayStart(2026, 12, 7), 88}}),
            21);
        CHECK(comp::applyCalendarResponse(st, page1));
        CHECK(st.loaded);
        CHECK(st.days.size() == 2);
        CHECK(st.oldestLoadedMessageId == 88);
        CHECK(st.morePages);
        // Second page overlaps the last day (partial day per the
        // td_api.tl doc) and adds an older one.
        st.pendingExtra = 23;
        Json page2 = withExtra(
            calendarFrame(10, {{dayStart(2026, 12, 7), 88},
                               {dayStart(2026, 12, 4), 70}}),
            23);
        CHECK(comp::applyCalendarResponse(st, page2));
        CHECK(st.days.size() == 3);
        CHECK(st.oldestLoadedMessageId == 70);
        // Error frame: honest error, no days invented.
        comp::CalendarState st2;
        st2.open = true;
        st2.pendingExtra = 5;
        Json err = obj("error");
        err.set("message", Json::makeStr("CHAT_NOT_FOUND"));
        err = withExtra(err, 5);
        CHECK(comp::applyCalendarResponse(st2, err));
        CHECK(!st2.error.empty());
        CHECK(!st2.loaded);
    }
    // Mock seeding: first message per local day, newest month shown.
    {
        std::vector<Message> msgs;
        Message a = msgWithId(1, "old", false);
        a.date = dayStart(2026, 12, 4);
        Message b = msgWithId(2, "newer", false);
        b.date = dayStart(2026, 12, 4) + 3600;  // same day, later
        Message c = msgWithId(3, "today", false);
        c.date = dayStart(2026, 12, 9);
        msgs = {a, b, c};
        comp::CalendarState st;
        comp::seedCalendarDays(st, msgs);
        CHECK(st.loaded);
        CHECK(st.days.size() == 2);
        CHECK(st.days[comp::calendarDayKey(dayStart(2026, 12, 4))]
                  .firstMessageId == 1);  // first of the day, not 2
        CHECK(st.days[comp::calendarDayKey(dayStart(2026, 12, 9))]
                  .firstMessageId == 3);
        CHECK(st.year == 2026 && st.month == 12);
    }
}

}  // namespace

int main() {
    testReportParsing();
    testReportStateMachine();
    testPinUnpin();
    testSavedAnimations();
    testPerStickerCells();
    testCalendar();
    std::printf("test_boxes_a: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
