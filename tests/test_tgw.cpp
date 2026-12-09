// tgw tests: pure logic only (widget media parse, height protocol,
// runtime states + crash counting, start policy, helper failures,
// theme, bridge method dispatch + validation, widget-query builders,
// storage, canvas limits, log bounds, selection/copy, profile page).
// No CUI calls are executed here — rendering is verified by
// screenshot, not by unit test — but the modules' translation units
// are compiled and linked (with libcui.a) so the render functions
// are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_tgw.cpp src/ui/tgw.cpp
//          src/data/model.cpp src/tdlib_client.cpp
//          build/_deps/cui-build/libcui.a
//          -o /tmp/test_tgw && /tmp/test_tgw

#include <cstdio>
#include <string>
#include <vector>

#include "json.h"
#include "ui/tgw.h"

static int checks = 0;
static int failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

namespace {

using telim::Json;
using telim::tgw::BotWidgetPageState;
using telim::tgw::BridgeMethod;
using telim::tgw::BridgeOutcomeKind;
using telim::tgw::HelperState;
using telim::tgw::ProfileWidgetAction;
using telim::tgw::RuntimeState;
using telim::tgw::StorageRetireReason;
using telim::tgw::TgwState;
using telim::tgw::TouchOwner;
using telim::tgw::WidgetInstance;
using telim::tgw::WidgetLog;
using telim::tgw::WidgetRuntime;
using telim::tgw::WidgetStorage;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

// --- engine status (TODO P3, honest) -----------------------------------------

void testEngineStatus() {
    CHECK(telim::tgw::engineStatus() ==
          telim::tgw::EngineStatus::NotAvailable);
    auto missing = telim::tgw::engineMissingPieces();
    CHECK(!missing.empty());
    bool mentionsTwidget = false;
    bool mentionsWire = false;
    for (const auto &m : missing) {
        if (m.find("twidget") != std::string::npos) mentionsTwidget = true;
        if (m.find("wire") != std::string::npos) mentionsWire = true;
    }
    CHECK(mentionsTwidget);
    CHECK(mentionsWire);
}

// --- widget media + height ------------------------------------------------------

void testWidgetMedia() {
    Json w = obj("messageWidget");
    w.set("width", Json::makeInt(400));
    w.set("height", Json::makeInt(300));
    w.set("html", Json::makeStr("<p>hi</p>"));
    w.set("public_data", Json::makeStr("{\"a\":1}"));
    w.set("chat_data", Json::makeStr("{}"));
    w.set("widget_id", Json::makeInt(9001));
    Json cap = obj("formattedText");
    cap.set("text", Json::makeStr("caption"));
    w.set("caption", cap);
    w.set("show_caption_above_media", Json::makeBool(true));
    w.set("is_copy", Json::makeBool(false));
    w.set("can_send_queries", Json::makeBool(true));
    w.set("can_send_background_queries", Json::makeBool(false));
    auto m = telim::tgw::parseWidgetMedia(w);
    CHECK(m.width == 400);
    CHECK(m.height == 300);
    CHECK(m.html == "<p>hi</p>");
    CHECK(m.publicData == "{\"a\":1}");
    CHECK(m.widgetId == 9001);
    CHECK(m.caption == "caption");
    CHECK(m.showCaptionAboveMedia);
    CHECK(!m.isCopy);
    CHECK(m.canSendQueries);
    CHECK(!m.canSendBackgroundQueries);
    // Forwarded copy keeps the same fields.
    w.set("is_copy", Json::makeBool(true));
    CHECK(telim::tgw::parseWidgetMedia(w).isCopy);
    // Missing fields default to zero/false, no crash.
    Json empty = obj("messageWidget");
    auto e = telim::tgw::parseWidgetMedia(empty);
    CHECK(e.width == 0);
    CHECK(e.widgetId == 0);
    CHECK(!e.canSendQueries);
    CHECK(std::string(telim::tgw::widgetStubText()) == "Widget");
    // Height protocol: placeholder while unknown, 50–600 bubble,
    // up to 4000 for profile pages.
    CHECK(telim::tgw::clampWidgetHeight(0, false) == 160);
    CHECK(telim::tgw::clampWidgetHeight(-5, false) == 160);
    CHECK(telim::tgw::clampWidgetHeight(30, false) == 50);
    CHECK(telim::tgw::clampWidgetHeight(300, false) == 300);
    CHECK(telim::tgw::clampWidgetHeight(601, false) == 600);
    CHECK(telim::tgw::clampWidgetHeight(600, false) == 600);
    CHECK(telim::tgw::clampWidgetHeight(2000, false) == 600);
    CHECK(telim::tgw::clampWidgetHeight(2000, true) == 2000);
    CHECK(telim::tgw::clampWidgetHeight(5000, true) == 4000);
    CHECK(telim::tgw::clampWidgetHeight(20, true) == 50);
    CHECK(telim::tgw::widgetPlaceholderHeight() == 160);
    CHECK(telim::tgw::storedHeightApplies(50));
    CHECK(telim::tgw::storedHeightApplies(600));
    CHECK(!telim::tgw::storedHeightApplies(49));
    CHECK(!telim::tgw::storedHeightApplies(601));
    CHECK(!telim::tgw::storedHeightApplies(0));
    // Constants match the note.
    CHECK(telim::tgw::kWidgetMinWidthPx == 200);
    CHECK(telim::tgw::kWidgetMinHeightPx == 50);
    CHECK(telim::tgw::kWidgetMaxHeightPx == 600);
    CHECK(telim::tgw::kWidgetPageMaxHeightPx == 4000);
    CHECK(telim::tgw::kWidgetMaxAlive == 8);
    CHECK(telim::tgw::kWidgetMaxCrashes == 2);
    CHECK(telim::tgw::kKeptPictureLimitMB == 48);
    CHECK(telim::tgw::kWidgetQueryTimeoutSeconds == 30);
    CHECK(std::string(telim::tgw::runtimeStateName(RuntimeState::Live)) ==
          "Live");
    CHECK(std::string(
              telim::tgw::runtimeStateName(RuntimeState::Stopped)) ==
          "Stopped");
}

// --- runtime: start policy + crash counting --------------------------------------

void testRuntime() {
    WidgetRuntime rt;
    CHECK(telim::tgw::liveWidgetCount(rt) == 0);
    CHECK(telim::tgw::canStartWidget(rt));
    CHECK(telim::tgw::findWidget(rt, 1) == nullptr);
    for (int i = 0; i < 8; i++) {
        WidgetInstance w;
        w.widgetId = 100 + i;
        w.state = RuntimeState::Live;
        rt.widgets.push_back(w);
    }
    CHECK(telim::tgw::liveWidgetCount(rt) == 8);
    CHECK(!telim::tgw::canStartWidget(rt));  // at the 8-live cap
    CHECK(telim::tgw::findWidget(rt, 103) != nullptr);
    CHECK(telim::tgw::findWidget(rt, 999) == nullptr);
    // Crash counting is per widget: first crash -> Failed, second -> Stopped.
    WidgetRuntime rt2;
    WidgetInstance w;
    w.widgetId = 7;
    w.state = RuntimeState::Live;
    rt2.widgets.push_back(w);
    CHECK(!telim::tgw::recordWidgetCrash(rt2, 7));
    CHECK(rt2.widgets[0].state == RuntimeState::Failed);
    CHECK(rt2.widgets[0].crashesInRow == 1);
    CHECK(telim::tgw::recordWidgetCrash(rt2, 7));  // 2nd crash: stopped
    CHECK(rt2.widgets[0].state == RuntimeState::Stopped);
    CHECK(rt2.widgets[0].stopReason == "2 crashes in a row.");
    CHECK(telim::tgw::crashStopReason(2) == "2 crashes in a row.");
    // Unknown widget: no crash recorded.
    CHECK(!telim::tgw::recordWidgetCrash(rt2, 999));
    // A healthy live run clears the count.
    WidgetRuntime rt3;
    WidgetInstance h;
    h.widgetId = 8;
    h.state = RuntimeState::Failed;
    h.crashesInRow = 1;
    rt3.widgets.push_back(h);
    telim::tgw::noteWidgetHealthyRun(rt3, 8);
    CHECK(rt3.widgets[0].crashesInRow == 0);
    CHECK(rt3.widgets[0].state == RuntimeState::Live);
    telim::tgw::noteWidgetHealthyRun(rt3, 999);  // unknown: no crash
    // Victim: least-recently-hidden heavy widget.
    WidgetRuntime rt4;
    WidgetInstance a, b, c;
    a.widgetId = 1;
    a.state = RuntimeState::Live;
    a.hidden = true;
    a.heavy = true;
    a.lastHiddenMs = 100;
    b.widgetId = 2;
    b.state = RuntimeState::Live;
    b.hidden = true;
    b.heavy = true;
    b.lastHiddenMs = 50;  // oldest -> victim
    c.widgetId = 3;
    c.state = RuntimeState::Live;
    c.hidden = false;  // visible: never a victim
    c.heavy = true;
    rt4.widgets = {a, b, c};
    const WidgetInstance *victim = telim::tgw::findVictim(rt4);
    CHECK(victim != nullptr);
    CHECK(victim->widgetId == 2);
    WidgetRuntime rt5;  // no hidden heavy widgets -> no victim
    WidgetInstance d;
    d.widgetId = 9;
    d.state = RuntimeState::Live;
    d.hidden = true;
    d.heavy = false;
    rt5.widgets.push_back(d);
    CHECK(telim::tgw::findVictim(rt5) == nullptr);
    // Helper failures: 3 in 60 s -> engine Nowhere.
    HelperState hs;
    CHECK(!telim::tgw::recordHelperFailure(hs, 0));
    CHECK(!telim::tgw::recordHelperFailure(hs, 1000));
    CHECK(!hs.engineNowhere);
    CHECK(telim::tgw::recordHelperFailure(hs, 2000));
    CHECK(hs.engineNowhere);
    CHECK(!hs.refusalReason.empty());
    telim::tgw::resetHelperFailures(hs);
    CHECK(!hs.engineNowhere);
    CHECK(hs.failuresInRun == 0);
    // A failure after the 60 s run window starts a fresh run.
    HelperState hs2;
    CHECK(!telim::tgw::recordHelperFailure(hs2, 0));
    CHECK(!telim::tgw::recordHelperFailure(hs2, 1000));
    CHECK(!telim::tgw::recordHelperFailure(hs2, 61000));  // fresh run
    CHECK(hs2.failuresInRun == 1);
    CHECK(!hs2.engineNowhere);
}

// --- theme -------------------------------------------------------------------------

void testTheme() {
    auto light = telim::tgw::widgetThemeFromPalette(false);
    CHECK(light.bgColor == "#ffffff");
    CHECK(light.textColor == "#000000");
    CHECK(light.buttonColor == "#40a7e3");
    CHECK(light.buttonTextColor == "#ffffff");
    auto dark = telim::tgw::widgetThemeFromPalette(true);
    CHECK(dark.bgColor == "#17212b");
    CHECK(dark.textColor == "#ffffff");
    CHECK(dark.buttonColor == "#5288c1");
    std::string j = telim::tgw::widgetThemeJson(light);
    CHECK(j.find("\"bg_color\":\"#ffffff\"") != std::string::npos);
    CHECK(j.find("\"button_color\":\"#40a7e3\"") != std::string::npos);
    CHECK(j.find("\"secondary_bg_color\"") != std::string::npos);
    CHECK(j.find("\"section_bg_color\"") != std::string::npos);
    CHECK(j.find("\"bottom_bar_bg_color\"") != std::string::npos);
    CHECK(j.find("\"destructive_text_color\"") != std::string::npos);
    // 14 theme fields in the JSON.
    int fields = 0;
    for (const char *f : {"bg_color", "text_color", "hint_color",
                          "link_color", "button_color", "button_text_color",
                          "secondary_bg_color", "accent_text_color",
                          "subtitle_text_color", "destructive_text_color",
                          "section_bg_color", "section_header_text_color",
                          "header_bg_color", "bottom_bar_bg_color"})
        if (j.find(f) != std::string::npos) fields++;
    CHECK(fields == 14);
}

// --- bridge --------------------------------------------------------------------------

void testBridge() {
    CHECK(telim::tgw::bridgeMethodFromName("openLink") ==
          BridgeMethod::OpenLink);
    CHECK(telim::tgw::bridgeMethodFromName("copyText") ==
          BridgeMethod::CopyText);
    CHECK(telim::tgw::bridgeMethodFromName("requestBotQuery") ==
          BridgeMethod::RequestBotQuery);
    CHECK(telim::tgw::bridgeMethodFromName("storageWrite") ==
          BridgeMethod::StorageWrite);
    CHECK(telim::tgw::bridgeMethodFromName("nope") == BridgeMethod::Unknown);
    CHECK(std::string(telim::tgw::bridgeMethodName(
              BridgeMethod::OpenLink)) == "openLink");
    CHECK(std::string(telim::tgw::bridgeMethodName(
              BridgeMethod::CopyText)) == "copyText");
    // URL validation: http(s) only, no passport/login links.
    CHECK(telim::tgw::isOpenableExternalUrl("https://example.com"));
    CHECK(telim::tgw::isOpenableExternalUrl("http://example.com/x"));
    CHECK(!telim::tgw::isOpenableExternalUrl(""));
    CHECK(!telim::tgw::isOpenableExternalUrl("tg://resolve?domain=x"));
    CHECK(!telim::tgw::isOpenableExternalUrl("ftp://example.com"));
    CHECK(!telim::tgw::isOpenableExternalUrl(
        "https://example.com/passport/auth"));
    CHECK(!telim::tgw::isOpenableExternalUrl(
        "https://example.com/login"));
    CHECK(telim::tgw::isPassportOrLoginUrl("https://x/login"));
    CHECK(!telim::tgw::isPassportOrLoginUrl("https://example.com/page"));
    // Copy toast: at most 4 lines.
    std::string toast = telim::tgw::copyToastText("hello");
    CHECK(toast == "Copied: hello");
    std::string longText = "l1\nl2\nl3\nl4\nl5\nl6";
    std::string t2 = telim::tgw::copyToastText(longText);
    CHECK(t2.rfind("Copied: ", 0) == 0);
    CHECK(t2.find("l5") == std::string::npos);
    CHECK(t2.find("l4") != std::string::npos);
    // Dispatch: openLink gates.
    auto ok = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::OpenLink, "https://example.com", true, false, true,
        false);
    CHECK(telim::tgw::bridgeOutcomeOk(ok));
    CHECK(ok.response == "https://example.com");
    auto noWindow = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::OpenLink, "https://example.com", false, false, true,
        false);
    CHECK(!telim::tgw::bridgeOutcomeOk(noWindow));
    CHECK(noWindow.kind == BridgeOutcomeKind::Refused);
    auto dialogShown = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::OpenLink, "https://example.com", true, true, true,
        false);
    CHECK(dialogShown.kind == BridgeOutcomeKind::Refused);
    auto badUrl = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::OpenLink, "tg://resolve", true, false, true, false);
    CHECK(badUrl.kind == BridgeOutcomeKind::Refused);
    // Copy: refused without a window; allowed even in protected chats.
    auto copyOk = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::CopyText, "abc", true, false, true, false);
    CHECK(telim::tgw::bridgeOutcomeOk(copyOk));
    CHECK(copyOk.response == "Copied: abc");
    auto copyNoWin = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::CopyText, "abc", false, false, true, false);
    CHECK(copyNoWin.kind == BridgeOutcomeKind::Refused);
    // Bot query: non-regular messages cannot query; wallet busy rejects.
    auto qOk = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::RequestBotQuery, "{}", true, false, true, false);
    CHECK(telim::tgw::bridgeOutcomeOk(qOk));
    auto qService = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::RequestBotQuery, "{}", true, false, false, false);
    CHECK(qService.kind == BridgeOutcomeKind::Refused);
    auto qBusy = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::RequestBotQuery, "{}", true, false, true, true);
    CHECK(qBusy.kind == BridgeOutcomeKind::Rejected);
    // Unknown method.
    auto unk = telim::tgw::dispatchBridgeMethod(
        BridgeMethod::Unknown, "", true, false, true, false);
    CHECK(unk.kind == BridgeOutcomeKind::BadRequest);
    // Error mapping.
    CHECK(telim::tgw::mapWidgetQueryError("FLOOD_WAIT_10") ==
          BridgeOutcomeKind::RateLimited);
    CHECK(telim::tgw::mapWidgetQueryError("429 too many") ==
          BridgeOutcomeKind::RateLimited);
    CHECK(telim::tgw::mapWidgetQueryError("WIDGET_RESPONSE_TIMEOUT") ==
          BridgeOutcomeKind::Timeout);
    CHECK(telim::tgw::mapWidgetQueryError("something else") ==
          BridgeOutcomeKind::Failed);
    // Widget-query builders.
    Json ans = telim::tgw::buildGetWidgetQueryAnswer(
        -100, 42, telim::tgw::buildWidgetQueryTypeData(true), "payload");
    CHECK(ans.tdType() == "getWidgetQueryAnswer");
    CHECK(ans.find("chat_id")->asInt() == -100);
    CHECK(ans.find("message_id")->asInt() == 42);
    CHECK(ans.find("query_type")->tdType() == "widgetQueryTypeData");
    CHECK(ans.find("query_type")->find("with_wallet")->asBool());
    Json sign = telim::tgw::buildWidgetQueryTypeSignData("addr", 1000,
                                                         "sig");
    CHECK(sign.tdType() == "widgetQueryTypeSignData");
    CHECK(sign.find("sign_data")->asString() == "sig");
    Json tx = telim::tgw::buildWidgetQueryTypeSentTransaction("addr", 1000,
                                                             "hash");
    CHECK(tx.tdType() == "widgetQueryTypeSentTransaction");
    CHECK(tx.find("msg_hash")->asString() == "hash");
    Json im = telim::tgw::buildInputMessageWidget(400, 300, "<p/>", "{}",
                                                 "{}", true, false);
    CHECK(im.tdType() == "inputMessageWidget");
    CHECK(im.find("allow_queries")->asBool());
    Json ims = telim::tgw::buildInputMessageWidget(400, 300, "<p/>", "{}",
                                                  "{}", true, true);
    CHECK(ims.tdType() == "inputMessageSharedWidget");
}

// --- storage / canvas / log / selection / input --------------------------------------

void testStorageCanvasLog() {
    WidgetStorage s;
    CHECK(s.write("k", "v"));
    std::string v;
    CHECK(s.read("k", v) && v == "v");
    CHECK(!s.read("missing", v));
    CHECK(s.totalBytes() == 1);
    // Over-quota single value refused (UNVERIFIED numeric quota, see tgw.h).
    CHECK(!s.write("big", std::string(
                              (size_t)telim::tgw::kWidgetStorageQuotaBytes + 1,
                              'x')));
    CHECK(s.write("a", std::string(1024, 'x')));
    CHECK(s.erase("a"));
    CHECK(!s.erase("a"));
    // Retire: kept but not started; writes stop.
    s.retire(StorageRetireReason::MessageDeleted);
    CHECK(s.retired());
    CHECK(s.retireReason() == StorageRetireReason::MessageDeleted);
    CHECK(!s.write("k2", "v2"));
    CHECK(s.read("k", v) && v == "v");  // old data still readable
    s.clear();
    CHECK(s.size() == 0);
    CHECK(s.totalBytes() == 0);
    // Canvas limits.
    std::string reason;
    telim::tgw::CanvasOp op;
    op.op = "fill";
    CHECK(telim::tgw::validateCanvasOp(op, reason));
    op.textChars = 4097;
    CHECK(!telim::tgw::validateCanvasOp(op, reason));
    CHECK(!reason.empty());
    op.textChars = 0;
    op.gradientStops = 257;
    CHECK(!telim::tgw::validateCanvasOp(op, reason));
    op.gradientStops = 0;
    op.dashes = 129;
    CHECK(!telim::tgw::validateCanvasOp(op, reason));
    op.dashes = 0;
    op.clips = 1026;
    CHECK(!telim::tgw::validateCanvasOp(op, reason));
    op.clips = 1025;
    CHECK(telim::tgw::validateCanvasOp(op, reason));
    CHECK(telim::tgw::canvasSizeAllowed(8192, 8192));
    CHECK(!telim::tgw::canvasSizeAllowed(8193, 100));
    CHECK(!telim::tgw::canvasSizeAllowed(0, 100));
    CHECK(telim::tgw::canvasCountAllowed(128));
    CHECK(!telim::tgw::canvasCountAllowed(129));
    CHECK(telim::tgw::kCanvasMaxSidePx == 8192);
    CHECK(telim::tgw::kCanvasMaxCount == 128);
    // Log bounds: 100 notes, 240 chars/line, 128 KB total.
    WidgetLog log;
    log.append(std::string(300, 'a'));
    CHECK(log.lines().size() == 1);
    CHECK(log.lines()[0].size() == 240);
    for (int i = 0; i < 150; i++) log.append("line " + std::to_string(i));
    CHECK(log.lines().size() == 100);
    CHECK(log.totalBytes() <= telim::tgw::kWidgetLogMaxBytes);
    CHECK(!log.text().empty());
    CHECK(log.text().find("line 149") != std::string::npos);
    log.clear();
    CHECK(log.lines().empty());
    CHECK(log.totalBytes() == 0);
    CHECK(log.text().empty());
    // Selection copy obeys the peer restriction.
    CHECK(telim::tgw::selectionCopyAllowed(false));
    CHECK(!telim::tgw::selectionCopyAllowed(true));
    CHECK(std::string(telim::tgw::copyRestrictionText("channel")).find(
              "channel") != std::string::npos);
    CHECK(std::string(telim::tgw::copyRestrictionText("group")).find(
              "group") != std::string::npos);
    // Input arbitration.
    CHECK(std::string(telim::tgw::touchOwnerName(TouchOwner::Widget)) ==
          "Widget");
    CHECK(std::string(telim::tgw::touchOwnerName(TouchOwner::Scroll)) ==
          "Scroll");
    CHECK(telim::tgw::gestureClaimDeadlineMet(150));
    CHECK(!telim::tgw::gestureClaimDeadlineMet(151));
    CHECK(telim::tgw::kMenuAnswerDeadlineMs == 150);
    CHECK(telim::tgw::kHostedMaxMessageBytes == 32 * 1024 * 1024);
    CHECK(telim::tgw::kHostedMaxFrameBytes == 8 * 1024 * 1024);
    CHECK(telim::tgw::kMaxRasterMs == 1000);
    CHECK(telim::tgw::kMaxPagePixels == 32 * 1024 * 1024);
}

// --- profile page + seeds ----------------------------------------------------------------

void testProfilePage() {
    BotWidgetPageState p;
    p.open = true;
    p.botName = "Shop Bot";
    p.fullInfoLoaded = false;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::Hidden);
    p.fullInfoLoaded = true;
    p.securityWarningShown = false;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::Hidden);
    p.securityWarningShown = true;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::Start);
    CHECK(std::string(telim::tgw::profileWidgetActionLabel(
              ProfileWidgetAction::Start)) == "Start");
    p.botStarted = true;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::Restart);
    CHECK(std::string(telim::tgw::profileWidgetActionLabel(
              ProfileWidgetAction::Restart)) == "Restart");
    p.hasMiniApp = true;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::OpenApp);
    CHECK(std::string(telim::tgw::profileWidgetActionLabel(
              ProfileWidgetAction::OpenApp)) == "Open App");
    p.open = false;
    CHECK(telim::tgw::profileWidgetAction(p) == ProfileWidgetAction::Hidden);
    // Mock seeds.
    TgwState st;
    telim::tgw::seedMockWebApp(st);
    CHECK(st.mock);
    CHECK(st.bubbleOpen);
    CHECK(st.current.widgetId == 9001);
    CHECK(st.current.canSendQueries);
    CHECK(st.runtime.widgets.size() == 1);
    CHECK(st.runtime.widgets[0].state == RuntimeState::Live);
    telim::tgw::seedMockWidget(st, 4242);
    CHECK(st.current.widgetId == 4242);
    CHECK(st.runtime.widgets[0].widgetId == 4242);
}

}  // namespace

int main() {
    testEngineStatus();
    testWidgetMedia();
    testRuntime();
    testTheme();
    testBridge();
    testStorageCanvasLog();
    testProfilePage();
    if (failures == 0) {
        std::printf("test_tgw: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_tgw: %d/%d checks FAILED\n", failures, checks);
    return 1;
}
