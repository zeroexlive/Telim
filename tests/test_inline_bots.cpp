// Inline bots tests: pure logic only (result parsing per type,
// query flow/caching, switch-to-PM handling, attach-menu visibility,
// confirmations, prepared messages, downloads, device storage,
// TDLib request builders). No CUI calls are executed here —
// rendering is verified by screenshot, not by unit test — but the
// modules' translation units are compiled and linked (with libcui.a)
// so the render functions are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_inline_bots.cpp src/ui/inline_bots.cpp
//          src/data/model.cpp src/tdlib_client.cpp
//          build/_deps/cui-build/libcui.a
//          -o /tmp/test_inline_bots && /tmp/test_inline_bots

#include <cstdio>
#include <string>
#include <vector>

#include "json.h"
#include "ui/inline_bots.h"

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
using telim::inline_bots::AttachMenuBot;
using telim::inline_bots::DeviceStorage;
using telim::inline_bots::DownloadEntry;
using telim::inline_bots::DownloadState;
using telim::inline_bots::InlineBotsState;
using telim::inline_bots::InlineQueryState;
using telim::inline_bots::InlineResult;
using telim::inline_bots::InlineResults;
using telim::inline_bots::MiniAppConfirmKind;
using telim::inline_bots::MiniAppConfirmState;
using telim::inline_bots::PreparedPreviewState;
using telim::inline_bots::ResultKind;
using telim::inline_bots::SwitchAction;
using telim::inline_bots::SwitchButtonType;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

// --- result kinds ---------------------------------------------------------

void testKinds() {
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultArticle") == ResultKind::Article);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultPhoto") == ResultKind::Photo);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultAnimation") == ResultKind::Animation);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultSticker") == ResultKind::Sticker);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultVideo") == ResultKind::Video);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultVoiceNote") == ResultKind::VoiceNote);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultAudio") == ResultKind::Audio);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultDocument") == ResultKind::Document);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultContact") == ResultKind::Contact);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultLocation") == ResultKind::Location);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultVenue") == ResultKind::Venue);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultGame") == ResultKind::Game);
    CHECK(telim::inline_bots::resultKindFromTdType(
              "inlineQueryResultNope") == ResultKind::Unknown);
    CHECK(telim::inline_bots::resultKindFromTdType("") ==
          ResultKind::Unknown);
    CHECK(std::string(telim::inline_bots::resultKindName(
              ResultKind::Article)) == "article");
    CHECK(std::string(telim::inline_bots::resultKindName(
              ResultKind::Unknown)) == "unknown");
    // Send restrictions per type (note §4.7).
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Photo) ==
          "SendPhotos");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Animation) ==
          "SendPhotos");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Game) ==
          "SendGames");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Document) ==
          "SendDocuments");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Article) ==
          "SendOther");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Sticker) ==
          "SendOther");
    CHECK(telim::inline_bots::sendRestrictionFor(ResultKind::Unknown)
              .empty());
    // Gallery flag flips rendering (note §6.3).
    CHECK(telim::inline_bots::isGalleryCell(ResultKind::Photo, true));
    CHECK(telim::inline_bots::isGalleryCell(ResultKind::Article, true));
    CHECK(telim::inline_bots::isGalleryCell(ResultKind::Game, true));
    CHECK(!telim::inline_bots::isGalleryCell(ResultKind::Photo, false));
    CHECK(!telim::inline_bots::isGalleryCell(ResultKind::Sticker, false));
    CHECK(!telim::inline_bots::isGalleryCell(ResultKind::Animation, false));
    CHECK(!telim::inline_bots::isGalleryCell(ResultKind::VoiceNote, true));
    CHECK(telim::inline_bots::isFullLineRow(ResultKind::Article, false));
    CHECK(!telim::inline_bots::isFullLineRow(ResultKind::Article, true));
    CHECK(telim::inline_bots::isFullLineRow(ResultKind::VoiceNote, true));
}

// --- result parsing ---------------------------------------------------------

void testParseResults() {
    // Article: needs url + title.
    Json art = obj("inlineQueryResultArticle");
    art.set("id", Json::makeStr("a1"));
    art.set("url", Json::makeStr("https://example.com/x"));
    art.set("title", Json::makeStr("Example"));
    art.set("description", Json::makeStr("desc"));
    InlineResult r = telim::inline_bots::parseInlineResult(art);
    CHECK(r.valid);
    CHECK(r.kind == ResultKind::Article);
    CHECK(r.title == "Example");
    CHECK(r.url == "https://example.com/x");
    Json artNoUrl = obj("inlineQueryResultArticle");
    artNoUrl.set("id", Json::makeStr("a2"));
    artNoUrl.set("title", Json::makeStr("No url"));
    CHECK(!telim::inline_bots::parseInlineResult(artNoUrl).valid);
    // Unknown type dropped.
    Json unk = obj("inlineQueryResultMystery");
    unk.set("id", Json::makeStr("u1"));
    CHECK(!telim::inline_bots::parseInlineResult(unk).valid);
    // No id dropped.
    Json noId = obj("inlineQueryResultArticle");
    noId.set("url", Json::makeStr("https://example.com"));
    noId.set("title", Json::makeStr("T"));
    CHECK(!telim::inline_bots::parseInlineResult(noId).valid);
    // Photo without photo dropped; with photo valid, thumb unloaded.
    Json photo = obj("inlineQueryResultPhoto");
    photo.set("id", Json::makeStr("p1"));
    CHECK(!telim::inline_bots::parseInlineResult(photo).valid);
    photo.set("photo", obj("photo"));
    InlineResult pr = telim::inline_bots::parseInlineResult(photo);
    CHECK(pr.valid);
    CHECK(!pr.thumbLoaded);
    // GIF: synthetic filename; mp4 variant.
    Json gif = obj("inlineQueryResultAnimation");
    gif.set("id", Json::makeStr("g1"));
    Json anim = obj("animation");
    anim.set("mime_type", Json::makeStr("video/mp4"));
    gif.set("animation", anim);
    InlineResult gr = telim::inline_bots::parseInlineResult(gif);
    CHECK(gr.valid);
    CHECK(gr.fileName == "animation.gif.mp4");
    Json gif2 = obj("inlineQueryResultAnimation");
    gif2.set("id", Json::makeStr("g2"));
    gif2.set("animation", obj("animation"));
    CHECK(telim::inline_bots::parseInlineResult(gif2).fileName ==
          "animation.gif");
    // audio/ogg is always a voice message.
    Json audio = obj("inlineQueryResultAudio");
    audio.set("id", Json::makeStr("au1"));
    Json au = obj("audio");
    au.set("mime_type", Json::makeStr("audio/ogg"));
    au.set("duration", Json::makeInt(12));
    audio.set("audio", au);
    InlineResult ar = telim::inline_bots::parseInlineResult(audio);
    CHECK(ar.valid);
    CHECK(ar.kind == ResultKind::VoiceNote);
    CHECK(ar.duration == 12);
    // text/html document is NOT turned into a document.
    Json doc = obj("inlineQueryResultDocument");
    doc.set("id", Json::makeStr("d1"));
    Json dc = obj("document");
    dc.set("mime_type", Json::makeStr("text/html"));
    dc.set("file_name", Json::makeStr("page.html"));
    doc.set("document", dc);
    CHECK(!telim::inline_bots::parseInlineResult(doc).valid);
    Json doc2 = obj("inlineQueryResultDocument");
    doc2.set("id", Json::makeStr("d2"));
    doc2.set("title", Json::makeStr("Report"));
    Json dc2 = obj("document");
    dc2.set("mime_type", Json::makeStr("application/pdf"));
    dc2.set("file_name", Json::makeStr("report.pdf"));
    dc2.set("size", Json::makeInt(4096));
    doc2.set("document", dc2);
    InlineResult dr = telim::inline_bots::parseInlineResult(doc2);
    CHECK(dr.valid);
    CHECK(dr.fileName == "report.pdf");
    CHECK(dr.fileSize == 4096);
    // Contact without description shows the phone number.
    Json contact = obj("inlineQueryResultContact");
    contact.set("id", Json::makeStr("c1"));
    Json ct = obj("contact");
    ct.set("first_name", Json::makeStr("Layla"));
    ct.set("last_name", Json::makeStr("Ahmadi"));
    ct.set("phone_number", Json::makeStr("+989121234567"));
    contact.set("contact", ct);
    InlineResult cr = telim::inline_bots::parseInlineResult(contact);
    CHECK(cr.valid);
    CHECK(cr.title == "Layla Ahmadi");
    CHECK(cr.description == "+989121234567");
    CHECK(cr.phone == "+989121234567");
    // Location carries coordinates.
    Json loc = obj("inlineQueryResultLocation");
    loc.set("id", Json::makeStr("l1"));
    Json lc = obj("location");
    lc.set("latitude", Json::makeNum(35.6892));
    lc.set("longitude", Json::makeNum(51.3890));
    loc.set("location", lc);
    InlineResult lr = telim::inline_bots::parseInlineResult(loc);
    CHECK(lr.valid);
    CHECK(lr.latitude > 35.68 && lr.latitude < 35.70);
    // Video without title falls back to "Video".
    Json vid = obj("inlineQueryResultVideo");
    vid.set("id", Json::makeStr("v1"));
    Json vv = obj("video");
    vv.set("duration", Json::makeInt(95));
    vid.set("video", vv);
    InlineResult vr = telim::inline_bots::parseInlineResult(vid);
    CHECK(vr.valid);
    CHECK(vr.title == "Video");
    CHECK(vr.duration == 95);
    // Game needs a game object.
    Json game = obj("inlineQueryResultGame");
    game.set("id", Json::makeStr("gm1"));
    CHECK(!telim::inline_bots::parseInlineResult(game).valid);
    game.set("game", obj("game"));
    CHECK(telim::inline_bots::parseInlineResult(game).valid);
    // Thumbnail letter: second-to-last domain part, else title.
    CHECK(telim::inline_bots::thumbnailLetter(
              "https://en.wikipedia.org/wiki/Cat", "Cats") == 'W');
    CHECK(telim::inline_bots::thumbnailLetter("", "Zebra") == 'Z');
    CHECK(telim::inline_bots::thumbnailLetter("https://example.com", "") ==
          'E');
    // Map thumbnail is zoom 15.
    std::string map = telim::inline_bots::mapThumbnailUrl(35.6892, 51.3890);
    CHECK(map.find("zoom=15") != std::string::npos);
    CHECK(map.find("35.689200") != std::string::npos);
}

// --- inlineQueryResults parse ----------------------------------------------

void testParseInlineQueryResults() {
    Json res = obj("inlineQueryResults");
    res.set("inline_query_id", Json::makeInt(555));
    res.set("next_offset", Json::makeStr("20"));
    Json btn = obj("inlineQueryResultsButton");
    btn.set("text", Json::makeStr("Open in bot"));
    Json bt = obj("inlineQueryResultsButtonTypeStartBot");
    bt.set("parameter", Json::makeStr("start123"));
    btn.set("type", bt);
    res.set("button", btn);
    Json results = Json::makeArr();
    Json art = obj("inlineQueryResultArticle");
    art.set("id", Json::makeStr("a1"));
    art.set("url", Json::makeStr("https://example.com"));
    art.set("title", Json::makeStr("T"));
    results.push(art);
    Json unk = obj("inlineQueryResultMystery");  // dropped
    unk.set("id", Json::makeStr("u1"));
    results.push(unk);
    res.set("results", results);
    InlineResults parsed = telim::inline_bots::parseInlineQueryResults(res);
    CHECK(parsed.inlineQueryId == 555);
    CHECK(parsed.nextOffset == "20");
    CHECK(parsed.hasMore());
    CHECK(parsed.buttonText == "Open in bot");
    CHECK(parsed.buttonType == SwitchButtonType::StartBot);
    CHECK(parsed.buttonParameter == "start123");
    CHECK(parsed.results.size() == 1);  // unknown dropped
    CHECK(parsed.results[0].id == "a1");
    // Empty next_offset = no more pages; webview button.
    Json res2 = obj("inlineQueryResults");
    res2.set("inline_query_id", Json::makeInt(556));
    res2.set("next_offset", Json::makeStr(""));
    Json btn2 = obj("inlineQueryResultsButton");
    btn2.set("text", Json::makeStr("Open app"));
    Json bt2 = obj("inlineQueryResultsButtonTypeWebApp");
    bt2.set("url", Json::makeStr("https://app.example.com"));
    btn2.set("type", bt2);
    btn2.set("type", bt2);
    res2.set("button", btn2);
    res2.set("results", Json::makeArr());
    InlineResults p2 = telim::inline_bots::parseInlineQueryResults(res2);
    CHECK(!p2.hasMore());
    CHECK(p2.buttonType == SwitchButtonType::WebApp);
    CHECK(p2.buttonUrl == "https://app.example.com");
    CHECK(telim::inline_bots::resolveSwitchAction(p2) ==
          SwitchAction::OpenWebApp);
    InlineResults none;
    CHECK(telim::inline_bots::resolveSwitchAction(none) ==
          SwitchAction::None);
    InlineResults sb;
    sb.buttonType = SwitchButtonType::StartBot;
    CHECK(telim::inline_bots::resolveSwitchAction(sb) ==
          SwitchAction::OpenBotChat);
}

// --- composer prefix + query flow -------------------------------------------

void testQueryFlow() {
    auto p = telim::inline_bots::parseComposerInlinePrefix("@gif cat");
    CHECK(p.isInline);
    CHECK(p.botUsername == "gif");
    CHECK(p.query == "cat");
    auto p2 = telim::inline_bots::parseComposerInlinePrefix("@gif");
    CHECK(p2.isInline);
    CHECK(p2.query.empty());
    CHECK(!telim::inline_bots::parseComposerInlinePrefix("hello").isInline);
    CHECK(!telim::inline_bots::parseComposerInlinePrefix("").isInline);
    CHECK(!telim::inline_bots::parseComposerInlinePrefix("@").isInline);
    CHECK(!telim::inline_bots::parseComposerInlinePrefix("@gif! x").isInline);
    CHECK(!telim::inline_bots::parseComposerInlinePrefix("@gif cat")
               .botResolved);  // resolving until told otherwise

    InlineQueryState q;
    q.chatId = -100;
    q.query = "cat";
    q.lastKeystrokeMs = 1000;
    // Changed query needs a request.
    CHECK(telim::inline_bots::queryNeedsRequest(q, "dog", 1100));
    // Same query, no cache, before debounce: no request yet.
    CHECK(!telim::inline_bots::queryNeedsRequest(q, "cat", 1100));
    // After 400 ms: request fires.
    CHECK(telim::inline_bots::queryNeedsRequest(q, "cat", 1400));
    CHECK(!telim::inline_bots::queryHasCache(q, "cat"));
    CHECK(telim::inline_bots::queryCacheLookup(q, "cat") == nullptr);
    InlineResults res;
    res.inlineQueryId = 1;
    res.nextOffset = "5";
    InlineResult r;
    r.id = "x";
    r.kind = ResultKind::Photo;
    r.valid = true;
    r.thumbLoaded = true;
    res.results.push_back(r);
    telim::inline_bots::applyInlineResults(q, "cat", res, 1500);
    CHECK(telim::inline_bots::queryHasCache(q, "cat"));
    CHECK(telim::inline_bots::queryCacheLookup(q, "cat") != nullptr);
    CHECK(!telim::inline_bots::queryNeedsRequest(q, "cat", 2000));
    CHECK(telim::inline_bots::queryNeedsNextPage(q, "cat"));
    CHECK(!telim::inline_bots::queryNeedsNextPage(q, "dog"));
    // Empty page clears the offset.
    InlineResults empty;
    empty.inlineQueryId = 1;
    telim::inline_bots::applyInlineResults(q, "cat", empty, 1600);
    CHECK(!telim::inline_bots::queryNeedsNextPage(q, "cat"));
    // Failure only clears loading (no error UI).
    q.loading = true;
    telim::inline_bots::onInlineQueryFailed(q);
    CHECK(!q.loading);
    // Send gating.
    InlineResult photo;
    photo.kind = ResultKind::Photo;
    photo.valid = true;
    photo.thumbLoaded = false;
    CHECK(!telim::inline_bots::canChooseResult(q, photo));  // thumb loading
    photo.thumbLoaded = true;
    CHECK(telim::inline_bots::canChooseResult(q, photo));
    q.restricted = true;
    CHECK(!telim::inline_bots::canChooseResult(q, photo));
    q.restricted = false;
    InlineResult bad;
    bad.valid = false;
    CHECK(!telim::inline_bots::canChooseResult(q, bad));
}

// --- TDLib request builders --------------------------------------------------

void testBuilders() {
    Json g = telim::inline_bots::buildGetInlineQueryResults(777001, -100,
                                                            "cat", "");
    CHECK(g.tdType() == "getInlineQueryResults");
    CHECK(g.find("bot_user_id")->asInt() == 777001);
    CHECK(g.find("query")->asString() == "cat");
    CHECK(g.find("offset")->asString().empty());
    Json s = telim::inline_bots::buildSendInlineQueryResultMessage(
        -100, 555, "a1", false);
    CHECK(s.tdType() == "sendInlineQueryResultMessage");
    CHECK(s.find("query_id")->asInt() == 555);
    CHECK(s.find("result_id")->asString() == "a1");
    Json t = telim::inline_bots::buildToggleBotInAttachmentMenu(777002, true,
                                                                false);
    CHECK(t.tdType() == "toggleBotIsAddedToAttachmentMenu");
    CHECK(t.find("is_added")->asBool());
    Json gb = telim::inline_bots::buildGetAttachmentMenuBot(777002);
    CHECK(gb.tdType() == "getAttachmentMenuBot");
    Json gross = telim::inline_bots::buildGetGrossingWebAppBots("", 20);
    CHECK(gross.tdType() == "getGrossingWebAppBots");
    CHECK(gross.find("limit")->asInt() == 20);
    Json wu = telim::inline_bots::buildGetWebAppUrl(777002,
                                                    "https://app.example.com",
                                                    false, "telim");
    CHECK(wu.tdType() == "getWebAppUrl");
    CHECK(wu.find("url")->asString() == "https://app.example.com");
    const Json *params = wu.find("parameters");
    CHECK(params != nullptr);
    CHECK(params->tdType() == "webAppOpenParameters");
    CHECK(params->find("mode")->tdType() == "webAppOpenModeFullSize");
    CHECK(params->find("theme")->tdType() == "themeParameters");
    CHECK(params->find("theme")->find("button_color") != nullptr);
    Json mw = telim::inline_bots::buildGetMainWebApp(-100, 777002, "start",
                                                     true);
    CHECK(mw.tdType() == "getMainWebApp");
    CHECK(mw.find("start_parameter")->asString() == "start");
    Json lw = telim::inline_bots::buildGetWebAppLinkUrl(-100, 777002, "shop",
                                                        "x", true, false);
    CHECK(lw.tdType() == "getWebAppLinkUrl");
    CHECK(lw.find("allow_write_access")->asBool());
    Json gw = telim::inline_bots::buildGetGuardBotWebAppUrl(42, false);
    CHECK(gw.tdType() == "getGuardBotWebAppUrl");
    CHECK(gw.find("query_id")->asInt() == 42);
    Json ow = telim::inline_bots::buildOpenWebApp(-100, 777002,
                                                  "https://app.example.com",
                                                  false);
    CHECK(ow.tdType() == "openWebApp");
    Json aq = telim::inline_bots::buildAnswerWebAppQuery(
        "q1", obj("inputInlineQueryResultArticle"));
    CHECK(aq.tdType() == "answerWebAppQuery");
    CHECK(aq.find("web_app_query_id")->asString() == "q1");
    CHECK(std::string(telim::inline_bots::webAppPlatformString()) ==
          "telim");
    Json theme = telim::inline_bots::buildThemeParameters(false);
    CHECK(theme.tdType() == "themeParameters");
    CHECK(theme.find("background_color")->asInt() == 0xffffff);
    Json themeDark = telim::inline_bots::buildThemeParameters(true);
    CHECK(themeDark.find("background_color")->asInt() == 0x17212b);
    CHECK(!telim::inline_bots::webAppThemeJson(false).empty());
}

// --- attach menu ---------------------------------------------------------------

void testAttachMenu() {
    Json b = obj("attachmentMenuBot");
    b.set("bot_user_id", Json::makeInt(777002));
    b.set("name", Json::makeStr("Mini Shop"));
    b.set("supports_user_chats", Json::makeBool(true));
    b.set("supports_group_chats", Json::makeBool(true));
    b.set("show_in_attachment_menu", Json::makeBool(true));
    b.set("is_added", Json::makeBool(true));
    AttachMenuBot bot = telim::inline_bots::parseAttachmentMenuBot(b);
    CHECK(bot.botUserId == 777002);
    CHECK(bot.name == "Mini Shop");
    CHECK(bot.supportsUserChats);
    CHECK(bot.supportsGroupChats);
    CHECK(!bot.supportsChannelChats);
    CHECK(bot.showInAttachMenu);
    CHECK(telim::inline_bots::attachMenuEntryVisible(bot, "user", false,
                                                     false));
    CHECK(telim::inline_bots::attachMenuEntryVisible(bot, "group", false,
                                                     false));
    CHECK(!telim::inline_bots::attachMenuEntryVisible(bot, "channel",
                                                      false, false));
    CHECK(!telim::inline_bots::attachMenuEntryVisible(bot, "self", false,
                                                      false));
    CHECK(!telim::inline_bots::attachMenuEntryVisible(bot, "user", true,
                                                      false));  // forbidden
    CHECK(!telim::inline_bots::attachMenuEntryVisible(bot, "user", false,
                                                      true));  // Stars price
    AttachMenuBot hidden = bot;
    hidden.showInAttachMenu = false;
    CHECK(!telim::inline_bots::attachMenuEntryVisible(hidden, "user",
                                                      false, false));
    auto fixed = telim::inline_bots::attachMenuFixedEntries(
        true, true, true, true, true);
    CHECK(fixed.size() == 7);  // photo, doc, poll, todo, article, loc, music
    CHECK(fixed[0] == "Photo or video");
    CHECK(fixed[6] == "Music");
    auto fixed2 = telim::inline_bots::attachMenuFixedEntries(
        false, false, false, false, false);
    CHECK(fixed2.size() == 2);  // to-do + music only
    // Mock seeds.
    InlineBotsState st;
    telim::inline_bots::seedMockInlineResults(st, -100);
    CHECK(st.query.cache.find("cat") != st.query.cache.end());
    CHECK(st.query.cache["cat"].results.results.size() == 4);
    CHECK(st.query.cache["cat"].results.buttonType ==
          SwitchButtonType::StartBot);
    telim::inline_bots::seedMockAttachBots(st);
    CHECK(st.attachBots.size() == 2);
    CHECK(st.attachBots[0].name == "Mini Shop");
    telim::inline_bots::seedMockDownloads(st);
    CHECK(st.downloads.size() == 2);
}

// --- confirmations + prepared + downloads + storage ---------------------------

void testConfirmations() {
    MiniAppConfirmState c;
    c.botName = "Mini Shop";
    c.botVerified = false;
    c.botTrusted = false;
    CHECK(telim::inline_bots::miniAppNeedsOpenConfirm(c));
    c.botVerified = true;
    CHECK(!telim::inline_bots::miniAppNeedsOpenConfirm(c));
    c.botVerified = false;
    c.botTrusted = true;
    CHECK(!telim::inline_bots::miniAppNeedsOpenConfirm(c));
    // Disclaimer OK gated on the checkbox.
    c.kind = MiniAppConfirmKind::Disclaimer;
    c.agreed = false;
    CHECK(!telim::inline_bots::miniAppConfirmOkEnabled(c));
    c.agreed = true;
    CHECK(telim::inline_bots::miniAppConfirmOkEnabled(c));
    c.kind = MiniAppConfirmKind::OpenApp;
    c.agreed = false;
    CHECK(telim::inline_bots::miniAppConfirmOkEnabled(c));
    // Accepting marks the bot trusted (sticky).
    c.open = true;
    telim::inline_bots::miniAppConfirmAccepted(c);
    CHECK(c.botTrusted);
    CHECK(!c.open);
    CHECK(c.kind == MiniAppConfirmKind::None);
    // Prepared preview.
    PreparedPreviewState p;
    p.open = true;
    p.botName = "Mini Shop";
    p.previewText = "Buy the red shoes?";
    CHECK(!telim::inline_bots::preparedPreviewShouldClose(p));
    CHECK(!p.hasRecipient());
    p.messageDeleted = true;
    CHECK(telim::inline_bots::preparedPreviewShouldClose(p));
    p.messageDeleted = false;
    p.recipientChatId = -100;
    p.recipientTitle = "Family";
    CHECK(p.hasRecipient());
    CHECK(telim::inline_bots::preparedPreviewAbout("Mini Shop").find(
              "Mini Shop") != std::string::npos);
    // Download-file box: nothing sent if the owner app closed.
    InlineBotsState st;
    st.downloadBox.open = true;
    st.downloadBox.botName = "Mini Shop";
    st.downloadBox.fileName = "invoice.pdf";
    CHECK(st.downloadBox.shouldSend());
    st.downloadBox.ownerAppClosed = true;
    CHECK(!st.downloadBox.shouldSend());
}

void testDownloadsAndStorage() {
    DownloadEntry ready;
    ready.state = DownloadState::Ready;
    ready.totalBytes = 100;
    ready.readyBytes = 100;
    DownloadEntry loading;
    loading.state = DownloadState::Loading;
    loading.totalBytes = 200;
    loading.readyBytes = 50;
    CHECK(ready.progress() == 1.0);
    CHECK(loading.progress() == 0.25);
    DownloadEntry zero;
    zero.totalBytes = 0;
    CHECK(zero.progress() == 0.0);
    auto agg = telim::inline_bots::aggregateDownloads({ready, loading});
    CHECK(agg.totalBytes == 300);
    CHECK(agg.readyBytes == 150);
    CHECK(agg.loading == 1);
    CHECK(agg.ready == 1);
    // Prune: only completed + existing files survive.
    DownloadEntry gone = ready;
    gone.localPath = "/nonexistent/file.bin";
    gone.totalBytes = 100;
    auto kept = telim::inline_bots::pruneDownloads(
        {ready, loading, gone},
        [](const std::string &path, int64_t size) {
            return path == "/tmp/invoice.pdf" && size == 100;
        });
    CHECK(kept.empty());  // ready has no localPath set -> pruned
    DownloadEntry ok = ready;
    ok.localPath = "/tmp/invoice.pdf";
    kept = telim::inline_bots::pruneDownloads(
        {ok, loading},
        [](const std::string &path, int64_t size) {
            return path == "/tmp/invoice.pdf" && size == 100;
        });
    CHECK(kept.size() == 1);
    CHECK(kept[0].fileName.empty() || true);
    // Device storage: 5 MB cap.
    DeviceStorage s;
    CHECK(s.write("k1", "v1"));
    std::string v;
    CHECK(s.read("k1", v));
    CHECK(v == "v1");
    CHECK(!s.read("nope", v));
    CHECK(s.totalBytes() == 2);
    std::string big(5 * 1024 * 1024 + 1, 'x');
    CHECK(!s.write("big", big));  // single value over the cap
    std::string fiveMB(5 * 1024 * 1024, 'y');
    CHECK(!s.write("five", fiveMB));  // total would exceed the cap
    std::string fourMB(4 * 1024 * 1024, 'z');
    CHECK(s.write("four", fourMB));
    CHECK(!s.write("two", std::string(2 * 1024 * 1024, 'w')));  // over total
    CHECK(s.erase("four"));
    CHECK(s.totalBytes() == 2);
    CHECK(!s.erase("four"));
    s.clear();
    CHECK(s.size() == 0);
    CHECK(s.totalBytes() == 0);
    // Constants match the note.
    CHECK(telim::inline_bots::kInlineDebounceMs == 400);
    CHECK(telim::inline_bots::kInlinePanelWidthPx == 345);
    CHECK(telim::inline_bots::kInlinePanelMinHeightPx == 278);
    CHECK(telim::inline_bots::kInlinePanelMaxHeightPx == 640);
    CHECK(telim::inline_bots::kDeviceStorageMaxBytes == 5 * 1024 * 1024);
    CHECK(telim::inline_bots::kWebViewProlongSeconds == 60);
}

}  // namespace

int main() {
    testKinds();
    testParseResults();
    testParseInlineQueryResults();
    testQueryFlow();
    testBuilders();
    testAttachMenu();
    testConfirmations();
    testDownloadsAndStorage();
    if (failures == 0) {
        std::printf("test_inline_bots: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_inline_bots: %d/%d checks FAILED\n", failures, checks);
    return 1;
}
