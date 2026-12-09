// Telim news-feed tests: feed paging/state machine, read-mark
// retry/backoff + drop/revoke + background timeout, settings
// debounce + hourly refresh rule, interests save + quit-prevent,
// hidden-channel limit, MTProto request-builder field checks for
// every feed_* method (method name + parameters), stub transport
// refusal, and the tickNews pump in mock and live (stub) modes.
// No CUI calls are executed here — rendering is verified by
// screenshot, not by unit test — but the UI translation unit is
// compiled and linked (with libcui.a) so the render functions are
// at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_news.cpp src/news/news_model.cpp
//          src/news/news_requests.cpp src/ui/news.cpp
//          build/_deps/cui-build/libcui.a
//          -o /tmp/test_news && /tmp/test_news

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "json.h"
#include "news/news_model.h"
#include "news/news_requests.h"
#include "ui/news.h"

static int failures = 0;
static int checks = 0;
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
using telim::news::FeedEvent;
using telim::news::FeedEventKind;
using telim::news::HiddenChannel;
using telim::news::InterestCategory;
using telim::news::MtProtoRequest;
using telim::news::NewsController;
using telim::news::NewsFeed;
using telim::news::NewsInterests;
using telim::news::NewsMediaKind;
using telim::news::NewsMode;
using telim::news::NewsPosition;
using telim::news::NewsPost;
using telim::news::NewsReadMark;
using telim::news::NewsSettings;
using telim::news::NewsTab;
using telim::news::NewsTransport;
using telim::newsui::NewsUiState;

std::string fieldStr(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asString() : std::string("<missing>");
}
int64_t fieldInt(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asInt(-777) : -999;
}
bool fieldBool(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asBool(false) : false;
}
const Json *fieldArr(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return (v && v->isArray()) ? v : nullptr;
}

NewsPost post(int64_t id, int64_t date = 1000) {
    NewsPost p;
    p.id = id;
    p.channelId = -7;
    p.channelName = "Test";
    p.date = date;
    return p;
}

NewsPosition pos(int64_t id, int64_t date = 1000) {
    return NewsPosition{date, -7, id};
}

// A transport that records requests and answers success.
struct RecordingTransport : NewsTransport {
    std::vector<std::string> methods;
    bool send(const MtProtoRequest &request, Json &outResult,
              std::string &outError) override {
        methods.push_back(request.method);
        outResult = Json::makeObj();
        outResult.set("@type", Json::makeStr("ok"));
        (void)outError;
        return true;
    }
};

// ------------------------------------------------------------ constants
void testConstants() {
    CHECK(telim::news::kAddedFeedFilterId == 0);
    CHECK(telim::news::kReadRetryDelaySec == 5);
    CHECK(telim::news::kReadRetryDelayMaxSec == 600);
    CHECK(telim::news::kVisitBackgroundTimeoutSec == 300);
    CHECK(telim::news::kSettingsRefreshEachSec == 3600);
    CHECK(telim::news::kFeedEventsSendTimeoutSec == 5);
    CHECK(telim::news::kFeedEventsRetryDelaySec == 2);
    CHECK(telim::news::kFeedEventsMaxRetryShift == 7);
    CHECK(telim::news::kFeedEventsMaxPerRequest == 100);
    CHECK(telim::news::kFeedEventsMaxAgeSec == 3600);
    CHECK(telim::news::kReadMetricsSendTimeoutSec == 5);
    CHECK(std::string(telim::news::newsTabName(NewsTab::ForYou)) ==
          "For You");
    CHECK(std::string(telim::news::newsTabName(NewsTab::Added)) == "Added");
    CHECK(std::string(telim::news::feedEventAction(FeedEventKind::Like)) ==
          "like_post");
    CHECK(std::string(telim::news::feedEventAction(FeedEventKind::Dislike)) ==
          "dislike_post");
}

// -------------------------------------------------------------- position
void testPositions() {
    CHECK(!NewsPosition{}.valid());
    CHECK(pos(5).valid());
    CHECK(telim::news::newsPositionBefore(pos(1, 100), pos(2, 100)));
    CHECK(!telim::news::newsPositionBefore(pos(2, 100), pos(1, 100)));
    CHECK(!telim::news::newsPositionBefore(pos(1, 100), pos(1, 100)));
    CHECK(telim::news::newsPositionBefore(pos(9, 100), pos(1, 200)));
}

// ------------------------------------------------------------------ feed
void testFeedPaging() {
    NewsFeed feed;
    CHECK(!feed.loading());
    CHECK(!feed.full());
    CHECK(feed.unreadCount() == 0);
    CHECK(feed.requestNext());
    CHECK(feed.loading());
    CHECK(!feed.requestNext());  // already loading
    feed.applyPage({post(1), post(2)}, false, pos(2));
    CHECK(!feed.loading());
    CHECK(!feed.full());
    CHECK(feed.pagesLoaded == 1);
    CHECK(feed.posts.size() == 2);
    CHECK(feed.unreadCount() == 2);
    CHECK(feed.nextOffset.id == 2);
    feed.posts[0].read = true;
    CHECK(feed.unreadCount() == 1);
    feed.posts[1].hidden = true;
    CHECK(feed.unreadCount() == 0);  // hidden posts do not count
    CHECK(feed.requestNext());
    feed.failPage();
    CHECK(!feed.loading());
    CHECK(!feed.full());
    CHECK(feed.requestNext());
    feed.applyPage({}, true);
    CHECK(feed.full());
    CHECK(!feed.requestNext());  // full: nothing more to page
    CHECK(feed.pagesLoaded == 2);  // two applyPage calls; failPage is free

    NewsFeed other;
    other.tab = NewsTab::Added;
    other.applyPage({post(9)}, false);
    other.switchTab(NewsTab::ForYou);
    CHECK(other.tab == NewsTab::ForYou);
    CHECK(other.posts.empty());
    CHECK(other.pagesLoaded == 0);
    CHECK(!other.full());
    CHECK(!other.loading());
}

// -------------------------------------------------------------- read mark
void testReadMark() {
    NewsReadMark m;
    CHECK(!m.hasPending());
    CHECK(!m.sendDue(1000));
    m.read(pos(5));
    CHECK(m.hasPending());
    CHECK(m.sendDue(1000));
    m.read(pos(3));  // older position does not move the mark back
    CHECK(m.pending.id == 5);
    m.read(pos(9));
    CHECK(m.pending.id == 9);

    // Drop / revoke.
    CHECK(m.dropPending());
    CHECK(!m.hasPending());
    CHECK(!m.dropPending());
    m.read(pos(4));
    CHECK(m.revokePending());
    CHECK(!m.hasPending());
    CHECK(!m.revokePending());

    // Send + ack.
    m.read(pos(7));
    const auto sent = m.beginSend();
    CHECK(sent.has_value());
    CHECK(sent->id == 7);
    CHECK(!m.hasPending());
    CHECK(!m.sendDue(1000));  // in flight, not due
    CHECK(!m.beginSend().has_value());
    m.onSendDone();
    CHECK(m.mark.id == 7);
    CHECK(m.retries == 0);
    CHECK(m.retryDelaySec == 0);

    // Send + failure: doubling backoff 5, 10, 20, ... capped at 600.
    m.read(pos(8));
    (void)m.beginSend();
    m.onSendFailed(1000);
    CHECK(m.hasPending());  // the mark goes back to pending
    CHECK(m.retryDelaySec == 5);
    CHECK(m.nextRetryAt == 1005);
    CHECK(!m.sendDue(1004));
    CHECK(m.sendDue(1005));
    (void)m.beginSend();
    m.onSendFailed(1005);
    CHECK(m.retryDelaySec == 10);
    CHECK(m.nextRetryAt == 1015);
    (void)m.beginSend();
    m.onSendFailed(1015);
    CHECK(m.retryDelaySec == 20);
    for (int i = 0; i < 10; i++) {
        (void)m.beginSend();
        m.onSendFailed(2000 + i);
    }
    CHECK(m.retryDelaySec == 600);  // capped at 10 min
    CHECK(m.retries == 13);

    // Revoke rolls an in-flight mark back to unconfirmed.
    NewsReadMark m2;
    m2.read(pos(3));
    (void)m2.beginSend();
    CHECK(m2.revokePending());
    CHECK(!m2.sent.valid());
    CHECK(!m2.mark.valid());

    // Background timeout: 5 min, strictly greater.
    NewsReadMark m3;
    m3.setBackground(1000);
    CHECK(!m3.backgroundTimedOut(1300));
    CHECK(m3.backgroundTimedOut(1301));
    m3.setForeground();
    CHECK(!m3.backgroundTimedOut(99999));
}

// --------------------------------------------------------------- settings
void testSettings() {
    NewsSettings s;
    CHECK(s.needsRefresh(0));  // never loaded
    s.markRefreshed(1000);
    CHECK(s.loaded);
    CHECK(!s.needsRefresh(1000));
    CHECK(!s.needsRefresh(4599));  // just inside the hour
    CHECK(s.needsRefresh(4600));   // exactly one hour later
    CHECK(s.needsRefresh(9999));

    // Debounce: a change schedules a save 1 s out; a later change
    // pushes the deadline out again.
    s.requestSave(1000);
    CHECK(s.savePending);
    CHECK(!s.saveDue(1000));
    CHECK(s.saveDue(1001));
    s.requestSave(1001);
    CHECK(!s.saveDue(1001));
    CHECK(s.saveDue(1002));
    s.onSaveDone();
    CHECK(!s.savePending);
    CHECK(!s.saveFailed);
    CHECK(!s.dirty());

    // Failed save is retried silently after 5 s, never shown.
    s.requestSave(2000);
    s.onSaveFailed(2001);
    CHECK(s.saveFailed);
    CHECK(s.savePending);
    CHECK(!s.saveDue(2005));
    CHECK(s.saveDue(2006));

    // Draft diffing against the baseline.
    NewsSettings d;
    d.commitBaseline();
    CHECK(!d.dirty());
    d.values.translateTo = "fa";
    CHECK(d.dirty());
    d.commitBaseline();
    CHECK(!d.dirty());
    d.values.openAdded = true;
    d.values.expandedView = true;
    CHECK(d.dirty());
    d.values = d.baseline;  // cancel restores the pre-edit draft
    CHECK(!d.dirty());

    // Do-not-translate list: deduped add, remove.
    d.values.addDoNotTranslate("fa");
    d.values.addDoNotTranslate("fa");
    CHECK(d.values.doNotTranslate.size() == 1);
    d.values.addDoNotTranslate("de");
    CHECK(d.values.doNotTranslate.size() == 2);
    d.values.removeDoNotTranslate("fa");
    CHECK(d.values.doNotTranslate.size() == 1);
    CHECK(d.values.doNotTranslate[0] == "de");
    d.values.removeDoNotTranslate("xx");  // no-op
    CHECK(d.values.doNotTranslate.size() == 1);

    // Source filters: deduped add, remove, drop-deleted-folders.
    d.values.addSourceFilter(1);
    d.values.addSourceFilter(1);
    d.values.addSourceFilter(2);
    d.values.addSourceFilter(3);
    CHECK(d.values.filterIds.size() == 3);
    d.values.removeSourceFilter(2);
    CHECK(d.values.filterIds.size() == 2);
    d.values.dropDeletedFolders({1});
    CHECK(d.values.filterIds.size() == 1);
    CHECK(d.values.filterIds[0] == 1);
}

// -------------------------------------------------------------- interests
void testInterests() {
    NewsInterests in;
    CHECK(!in.isQuitPrevent());
    in.applyServer({{1, "Tech", "", true}, {2, "Science", "", false}},
                   {1});
    CHECK(in.loaded);
    CHECK(!in.loadFailed);
    CHECK(in.categories.size() == 2);
    CHECK(in.categories[0].selected);
    CHECK(!in.categories[1].selected);
    CHECK(in.selectedIds() == std::vector<int>{1});
    in.toggle(2);
    CHECK(in.selectedIds() == (std::vector<int>{1, 2}));
    in.toggle(1);
    CHECK(in.selectedIds() == std::vector<int>{2});
    in.toggle(99);  // unknown id: no-op
    CHECK(in.selectedIds() == std::vector<int>{2});

    // Save + quit-prevent while in flight.
    CHECK(in.beginSave());
    CHECK(in.isQuitPrevent());
    CHECK(!in.beginSave());  // already saving
    in.endSave(true);
    CHECK(!in.isQuitPrevent());
    CHECK(!in.saveFailed);
    (void)in.beginSave();
    in.endSave(false);
    CHECK(in.saveFailed);  // failed save shows an error toast
    CHECK(!in.isQuitPrevent());
}

// --------------------------------------------------------- hidden channels
void testHiddenChannels() {
    telim::news::NewsHiddenChannels h;
    CHECK(!h.contains(-5));
    CHECK(h.hide(-5, "Chan", 1000));
    CHECK(h.contains(-5));
    CHECK(!h.hide(-5, "Chan", 1000));  // already hidden
    CHECK(h.channels.size() == 1);
    CHECK(h.channels[0].hiddenAt == 1000);
    CHECK(h.unhide(-5));
    CHECK(!h.contains(-5));
    CHECK(!h.unhide(-5));

    // Server-side limit: the refusal is recorded, not a number.
    h.noteLimitError();
    CHECK(h.limitHit);
    CHECK(!h.hide(-6, "Other", 1000));  // refused while limit is hit
    h.applyServerList({HiddenChannel{-6, "Other", 1000}}, 1, "off");
    CHECK(!h.limitHit);  // a fresh list clears the stale flag
    CHECK(h.serverTotalCount == 1);
    CHECK(h.nextOffset == "off");
    CHECK(h.contains(-6));
}

// ------------------------------------------------------------ feed events
void testFeedEvents() {
    telim::news::NewsFeedEvents ev;
    CHECK(!ev.dueToSend(1000));
    FeedEvent like{FeedEventKind::Like, -7, 11, "", "feed", 1000, 11};
    CHECK(ev.add(like));
    CHECK(!ev.add(like));  // duplicate suppressed
    FeedEvent view{FeedEventKind::View, -7, 11, "", "feed", 1000, 12};
    CHECK(ev.add(view));  // same post, different kind: kept
    CHECK(ev.pending.size() == 2);
    CHECK(ev.dueToSend(1000));
    CHECK(ev.batchSize() == 2);
    ev.beginSend();
    CHECK(ev.sending == 2);
    CHECK(!ev.dueToSend(1000));  // in flight
    ev.onSendDone();
    CHECK(ev.pending.empty());
    CHECK(ev.sending == 0);
    CHECK(ev.retries == 0);

    // Failure: 2 s retry, doubling, shift capped at 7 (256 s).
    ev.add(like);
    ev.beginSend();
    ev.onSendFailed(1000);
    CHECK(ev.nextSendAt == 1002);
    CHECK(!ev.dueToSend(1001));
    CHECK(ev.dueToSend(1002));
    ev.beginSend();
    ev.onSendFailed(1002);
    CHECK(ev.nextSendAt == 1006);  // 2 << 1
    ev.beginSend();
    ev.onSendFailed(1006);
    CHECK(ev.nextSendAt == 1014);  // 2 << 2
    for (int i = 0; i < 10; i++) {
        ev.beginSend();
        ev.onSendFailed(2000 + i);
    }
    CHECK(ev.nextSendAt == 2009 + 256);  // 2 << 7 cap

    // Refused events are dropped, not retried forever.
    telim::news::NewsFeedEvents ev2;
    ev2.add(like);
    ev2.add(FeedEvent{FeedEventKind::Like, -7, 22, "", "feed", 1000, 22});
    ev2.onRefused(-7, 11);
    CHECK(ev2.pending.size() == 1);
    CHECK(ev2.pending[0].postId == 22);

    // Prune: events older than 1 h drop (in-flight ones do not).
    telim::news::NewsFeedEvents ev3;
    ev3.add(FeedEvent{FeedEventKind::View, -7, 1, "", "feed", 1000, 1});
    ev3.add(FeedEvent{FeedEventKind::View, -7, 2, "", "feed", 5000, 2});
    CHECK(ev3.prune(4600) == 1);  // 1000 <= 4600-3600
    CHECK(ev3.pending.size() == 1);
    CHECK(ev3.prune(4600) == 0);

    // Batch cap: at most 100 per request.
    telim::news::NewsFeedEvents ev4;
    for (int i = 0; i < 150; i++)
        ev4.add(FeedEvent{FeedEventKind::View, -7, i, "", "feed", 1000, i});
    CHECK(ev4.batchSize() == 100);
    ev4.beginSend();
    ev4.onSendDone();
    CHECK(ev4.pending.size() == 50);
}

// ------------------------------------------------------------ read metrics
void testReadMetrics() {
    telim::news::NewsReadMetrics m;
    CHECK(!m.isQuitPrevent());
    m.add(-7, 30, 1000);
    CHECK(m.isQuitPrevent());
    m.add(-7, 20, 1010);  // same peer merges
    CHECK(m.pending.size() == 1);
    CHECK(m.pending[0].seconds == 50);
    m.add(-8, 5, 1010);
    CHECK(m.pending.size() == 2);
    auto batch = m.takeBatch();
    CHECK(batch.size() == 2);
    CHECK(m.pending.empty());
    CHECK(!m.isQuitPrevent());

    m.add(-7, 10, 1000);
    m.add(-8, 10, 5000);
    CHECK(m.prune(4600) == 1);  // aged out (1 h rule)
    CHECK(m.pending.size() == 1);
}

// ------------------------------------------------------------- availability
void testAvailability() {
    CHECK(telim::news::newsAvailable(NewsMode::Mock, false));
    CHECK(telim::news::newsAvailable(NewsMode::Mock, true));
    CHECK(!telim::news::newsAvailable(NewsMode::Live, false));
    CHECK(telim::news::newsAvailable(NewsMode::Live, true));
}

// --------------------------------------------------------------- controller
void testController() {
    NewsController c;
    CHECK(!c.isQuitPrevent());
    c.metrics.add(-7, 5, 1000);
    CHECK(c.isQuitPrevent());  // metrics flush holds quit
    (void)c.metrics.takeBatch();
    (void)c.interests.beginSave();
    CHECK(c.isQuitPrevent());  // interests save holds quit
    c.interests.endSave(true);
    CHECK(!c.isQuitPrevent());

    // Tab switching keeps each tab's loaded pages.
    c.forYou.applyPage({post(1)}, false);
    c.switchTab(NewsTab::Added);
    CHECK(c.selectedTab == NewsTab::Added);
    CHECK(c.currentFeed().posts.empty());
    c.added.applyPage({post(2)}, false);
    c.switchTab(NewsTab::ForYou);
    CHECK(c.currentFeed().posts.size() == 1);
    CHECK(c.currentFeed().posts[0].id == 1);
    c.switchTab(NewsTab::Added);
    CHECK(c.currentFeed().posts.size() == 1);
}

// -------------------------------------------------------------- mock seed
void testMockSeed() {
    NewsController c;
    telim::news::seedMockNews(c);
    CHECK(c.forYou.posts.size() == 4);
    CHECK(c.added.posts.size() == 1);
    CHECK(c.forYou.pagesLoaded == 1);
    bool anySponsored = false;
    for (const auto &p : c.forYou.posts) {
        CHECK(p.mock);  // every mock item is labelled mock
        if (p.sponsored) anySponsored = true;
    }
    CHECK(anySponsored);
    CHECK(c.added.posts[0].mock);
    CHECK(c.interests.categories.size() == 5);
    CHECK(c.interests.selectedIds() == (std::vector<int>{1, 3}));
    CHECK(c.settings.loaded);
    CHECK(c.settings.values.translateTo == "en");
    CHECK(c.settings.values.translateEnabled);
    CHECK(c.settings.values.doNotTranslate ==
          std::vector<std::string>{"fa"});
    CHECK(c.settings.values.filterIds == (std::vector<int>{1, 2}));
    CHECK(c.settings.expandedViewSupported);
    CHECK(!c.settings.dirty());
    CHECK(c.hidden.channels.size() == 1);
    CHECK(c.hidden.serverTotalCount == 1);
}

// ------------------------------------------------------- request builders
void checkMethod(const MtProtoRequest &r, const char *method,
                 const char *ctor, const char *expected) {
    CHECK(r.method == method);
    CHECK(r.tlConstructor == ctor);
    CHECK(r.expectedResult == expected);
}

void testBuildersFeed() {
    using namespace telim::news;
    // feed.getFeed: Added feed, filter 0, no offset on page 1.
    MtProtoRequest r = buildGetFeed(kAddedFeedFilterId, nullptr, 0, 20);
    checkMethod(r, "feed.getFeed", "feed.getFeed#9be28f71",
                "feed.FeedMessages");
    CHECK(fieldInt(r.params, "filter_id") == 0);
    CHECK(fieldInt(r.params, "limit") == 20);
    CHECK(fieldInt(r.params, "add_offset") == 0);
    CHECK(fieldInt(r.params, "hash") == 0);
    CHECK(fieldInt(r.params, "flags") == 0);
    CHECK(r.params.find("offset_position") == nullptr);

    // Page 2: offset position sets flag bit 0; sources set bit 4.
    NewsPosition off = pos(42, 900);
    NewsSettingsValues src;
    src.excludeArchive = true;
    src.filterIds = {1, 2};
    r = buildGetFeed(0, &off, 0, 20, 123, false, &src);
    CHECK(fieldInt(r.params, "flags") == (1 | 16));
    const Json *op = r.params.find("offset_position");
    CHECK(op != nullptr);
    CHECK(fieldInt(*op, "date") == 900);
    CHECK(fieldInt(*op, "id") == 42);
    const Json *peer = op->find("peer");
    CHECK(peer != nullptr);
    CHECK(fieldStr(*peer, "_") == "peerChannel");
    CHECK(fieldInt(*peer, "channel_id") == -7);
    const Json *settings = r.params.find("settings");
    CHECK(settings != nullptr);
    CHECK(fieldBool(*settings, "exclude_archive"));
    const Json *filters = fieldArr(*settings, "filter_ids");
    CHECK(filters != nullptr && filters->arr.size() == 2);
    CHECK(fieldInt(r.params, "hash") == 123);
    r = buildGetFeed(0, nullptr, 0, 20, 0, true);
    CHECK(fieldInt(r.params, "flags") == 8);  // offset_to_max_read bit 3
    CHECK(fieldBool(r.params, "offset_to_max_read"));

    // feed.getForYou.
    r = buildGetForYou(20);
    checkMethod(r, "feed.getForYou", "feed.getForYou#33b8e5eb",
                "feed.ForYouFeed");
    CHECK(fieldInt(r.params, "limit") == 20);
    CHECK(fieldInt(r.params, "flags") == 0);
    r = buildGetForYou(10, "cats", true);
    CHECK(fieldInt(r.params, "flags") == 3);  // query bit 0, refresh bit 1
    CHECK(fieldStr(r.params, "query") == "cats");
    CHECK(fieldBool(r.params, "refresh"));

    // feed.readFeed.
    r = buildReadFeed(0, pos(77, 800));
    checkMethod(r, "feed.readFeed", "feed.readFeed#b436c1ff", "Updates");
    CHECK(fieldInt(r.params, "filter_id") == 0);
    const Json *mp = r.params.find("max_position");
    CHECK(mp != nullptr);
    CHECK(fieldInt(*mp, "id") == 77);
    CHECK(fieldInt(*mp, "date") == 800);

    // feed.getSponsoredMessages.
    r = buildGetSponsoredMessages(true);
    checkMethod(r, "feed.getSponsoredMessages",
                "feed.getSponsoredMessages#87af16d4",
                "messages.SponsoredMessages");
    CHECK(fieldInt(r.params, "flags") == 1);
    CHECK(fieldBool(r.params, "for_you"));
    r = buildGetSponsoredMessages(false);
    CHECK(fieldInt(r.params, "flags") == 0);

    // feed.getInterestCategories / setInterestCategories.
    r = buildGetInterestCategories(42);
    checkMethod(r, "feed.getInterestCategories",
                "feed.getInterestCategories#ba7a1dba",
                "feed.InterestCategories");
    CHECK(fieldInt(r.params, "hash") == 42);
    r = buildSetInterestCategories({1, 3, 5});
    checkMethod(r, "feed.setInterestCategories",
                "feed.setInterestCategories#9f2958dc", "Bool");
    const Json *ids = fieldArr(r.params, "category_ids");
    CHECK(ids != nullptr && ids->arr.size() == 3);
    CHECK(ids->arr[0].asInt() == 1 && ids->arr[2].asInt() == 5);
}

void testBuildersSettings() {
    using namespace telim::news;
    MtProtoRequest r = buildGetSettings();
    checkMethod(r, "feed.getSettings", "feed.getSettings#c840bdc7",
                "FeedSettings");
    CHECK(r.params.isObject() && r.params.obj.empty());

    r = buildSetForYouSettings("fa", {"en", "de"}, true);
    checkMethod(r, "feed.setForYouSettings",
                "feed.setForYouSettings#de270467", "FeedSettings");
    CHECK(fieldInt(r.params, "flags") == 3);
    CHECK(fieldStr(r.params, "translate_to_lang") == "fa");
    const Json *langs = fieldArr(r.params, "do_not_translate_langs");
    CHECK(langs != nullptr && langs->arr.size() == 2);
    CHECK(langs->arr[0].asString() == "en");
    // Without replacing the exception list, the list is not sent.
    r = buildSetForYouSettings("", {}, false);
    CHECK(fieldInt(r.params, "flags") == 0);
    CHECK(r.params.find("do_not_translate_langs") == nullptr);
    CHECK(r.params.find("translate_to_lang") == nullptr);

    r = buildSetSelectedTab(true);
    checkMethod(r, "feed.setSelectedTab", "feed.setSelectedTab#fc22dbd8",
                "FeedSettings");
    CHECK(fieldBool(r.params, "open_added"));
    r = buildSetSelectedTab(false);
    CHECK(!fieldBool(r.params, "open_added"));

    r = buildSetExpandedView(true);
    checkMethod(r, "feed.setExpandedView",
                "feed.setExpandedView#d09bf9b7", "FeedSettings");
    CHECK(fieldBool(r.params, "expanded_view"));

    r = buildGetHiddenChannels("", "", 100);
    checkMethod(r, "feed.getHiddenChannels",
                "feed.getHiddenChannels#ed7bf82b", "feed.HiddenChannels");
    CHECK(fieldInt(r.params, "limit") == 100);
    CHECK(fieldStr(r.params, "offset") == "");
    CHECK(fieldInt(r.params, "flags") == 0);
    r = buildGetHiddenChannels("news", "abc", 50);
    CHECK(fieldInt(r.params, "flags") == 1);
    CHECK(fieldStr(r.params, "query") == "news");
    CHECK(fieldStr(r.params, "offset") == "abc");
    CHECK(fieldInt(r.params, "limit") == 50);

    r = buildSetChannelHidden(-100, true);
    checkMethod(r, "feed.setChannelHidden",
                "feed.setChannelHidden#1e9646f1", "Bool");
    CHECK(fieldBool(r.params, "hidden"));
    const Json *ch = r.params.find("channel");
    CHECK(ch != nullptr);
    CHECK(fieldInt(*ch, "channel_id") == -100);
    CHECK(fieldInt(*ch, "access_hash") == 0);  // placeholder (see header)
}

void testBuildersEvents() {
    using namespace telim::news;
    MtProtoRequest r = buildLikePost(-7, 11);
    checkMethod(r, "feed.likePost", "feed.likePost#1b4b627e", "Bool");
    const Json *peer = r.params.find("peer");
    CHECK(peer != nullptr);
    CHECK(fieldStr(*peer, "_") == "inputPeerChannel");
    CHECK(fieldInt(*peer, "channel_id") == -7);
    CHECK(fieldInt(r.params, "msg_id") == 11);
    r = buildDislikePost(-7, 12);
    checkMethod(r, "feed.dislikePost", "feed.dislikePost#4d70175c", "Bool");
    CHECK(fieldInt(r.params, "msg_id") == 12);

    r = buildTranslatePosts({{-7, 11}, {-8, 22}}, "fa");
    checkMethod(r, "feed.translatePosts", "feed.translatePosts#e6d7795e",
                "messages.TranslatedText");
    CHECK(fieldStr(r.params, "to_lang") == "fa");
    const Json *posts = fieldArr(r.params, "posts");
    CHECK(posts != nullptr && posts->arr.size() == 2);
    CHECK(fieldStr(posts->arr[0], "_") == "inputFeedPost");
    CHECK(fieldInt(posts->arr[1], "msg_id") == 22);

    std::vector<FeedEvent> events = {
        {FeedEventKind::Like, -7, 11, "", "feed", 1000, 999},
        {FeedEventKind::Report, -8, 22, "spam", "for_you", 1001, 1000},
    };
    r = buildReportFeedEvents(events);
    checkMethod(r, "messages.reportFeedEvents",
                "messages.reportFeedEvents#e4a2d5d0", "Bool");
    const Json *evs = fieldArr(r.params, "events");
    CHECK(evs != nullptr && evs->arr.size() == 2);
    CHECK(fieldStr(evs->arr[0], "_") == "inputFeedEvent");
    CHECK(fieldStr(evs->arr[0], "action") == "like_post");
    CHECK(fieldStr(evs->arr[0], "surface") == "feed");
    CHECK(fieldInt(evs->arr[0], "event_time") == 1000);
    CHECK(fieldInt(evs->arr[0], "random_id") == 999);
    CHECK(fieldInt(evs->arr[0], "flags") == (32 | 64));  // bits 5, 6
    CHECK(fieldStr(evs->arr[1], "action") == "report_post");
    CHECK(fieldInt(evs->arr[1], "msg_id") == 22);

    r = buildReportReadMetrics(-7, {{11, 1, 2500, 2000}});
    checkMethod(r, "messages.reportReadMetrics",
                "messages.reportReadMetrics#4067c5e6", "Bool");
    const Json *mets = fieldArr(r.params, "metrics");
    CHECK(mets != nullptr && mets->arr.size() == 1);
    CHECK(fieldStr(mets->arr[0], "_") == "inputMessageReadMetric");
    CHECK(fieldInt(mets->arr[0], "msg_id") == 11);
    CHECK(fieldInt(mets->arr[0], "view_id") == 1);
    CHECK(fieldInt(mets->arr[0], "time_in_view_ms") == 2500);
    CHECK(fieldInt(mets->arr[0], "active_time_in_view_ms") == 2000);

    r = buildGetPeerDialogs({-7, -8});
    checkMethod(r, "messages.getPeerDialogs",
                "messages.getPeerDialogs#e470bcfd", "messages.PeerDialogs");
    const Json *peers = fieldArr(r.params, "peers");
    CHECK(peers != nullptr && peers->arr.size() == 2);
    CHECK(fieldStr(peers->arr[0], "_") == "inputDialogPeer");

    r = buildGetDialogFilters();
    checkMethod(r, "messages.getDialogFilters",
                "messages.getDialogFilters#efd48c89",
                "messages.DialogFilters");

    r = buildMoveChannelToNews(-9);
    checkMethod(r, "channels.editChannelNews",
                "channels.editChannelNews#d704f985", "Updates");
    CHECK(fieldBool(r.params, "news"));
    const Json *mc = r.params.find("channel");
    CHECK(mc != nullptr);
    CHECK(fieldInt(*mc, "channel_id") == -9);
}

void testPrimitives() {
    using namespace telim::news;
    Json j = inputChannelJson(-7);
    CHECK(fieldStr(j, "_") == "inputChannel");
    CHECK(fieldInt(j, "channel_id") == -7);
    CHECK(fieldInt(j, "access_hash") == 0);  // placeholder by design
    j = inputPeerChannelJson(-7);
    CHECK(fieldStr(j, "_") == "inputPeerChannel");
    j = peerChannelJson(-7);
    CHECK(fieldStr(j, "_") == "peerChannel");
    j = feedPositionJson(pos(5, 123));
    CHECK(fieldInt(j, "date") == 123);
    CHECK(fieldInt(j, "id") == 5);
    NewsSettingsValues v;
    v.excludeArchive = true;
    v.filterIds = {4};
    j = feedSourcesSettingsJson(v);
    CHECK(fieldStr(j, "_") == "feedSourcesSettings");
    CHECK(fieldBool(j, "exclude_archive"));
    const Json *f = fieldArr(j, "filter_ids");
    CHECK(f != nullptr && f->arr.size() == 1 && f->arr[0].asInt() == 4);
    Json rm = readMetricJson(ReadMetricInput{3, 2, 100, 90});
    CHECK(fieldInt(rm, "msg_id") == 3);
    CHECK(fieldInt(rm, "time_in_view_ms") == 100);
    CHECK(fieldInt(rm, "flags") == 0);
}

// ---------------------------------------------------------- stub transport
void testStubTransport() {
    using namespace telim::news;
    StubNewsTransport stub;
    Json out;
    std::string err;
    MtProtoRequest r = buildGetFeed(0, nullptr, 0, 20);
    CHECK(!stub.send(r, out, err));
    CHECK(err.find("feed.getFeed") != std::string::npos);
    CHECK(err.find("not available") != std::string::npos);
    CHECK(out.isNull());  // never a fake answer

    // Null transport = stub refusal.
    CHECK(!newsSend(nullptr, buildGetSettings(), out, err));
    CHECK(err.find("feed.getSettings") != std::string::npos);

    // A real transport gets the built request.
    RecordingTransport rec;
    CHECK(newsSend(&rec, buildGetForYou(5), out, err));
    CHECK(rec.methods.size() == 1);
    CHECK(rec.methods[0] == "feed.getForYou");
    CHECK(out.tdType() == "ok");
}

// ---------------------------------------------------------------- tickNews
void testTickMock() {
    NewsController c;
    NewsUiState ui;
    telim::news::seedMockNews(c);

    // Settings save due -> acked locally.
    c.settings.values.translateTo = "de";
    c.settings.requestSave(1000);
    CHECK(!c.settings.saveDue(1000));
    telim::newsui::tickNews(c, ui, nullptr, 1000, true);
    CHECK(c.settings.savePending);  // not due yet
    telim::newsui::tickNews(c, ui, nullptr, 1001, true);
    CHECK(!c.settings.savePending);
    CHECK(!c.settings.dirty());

    // Interests save in flight -> acked locally.
    (void)c.interests.beginSave();
    telim::newsui::tickNews(c, ui, nullptr, 1001, true);
    CHECK(!c.interests.saving);
    CHECK(!c.interests.saveFailed);

    // Read mark -> acked locally.
    c.readMark.read(pos(9));
    telim::newsui::tickNews(c, ui, nullptr, 1001, true);
    CHECK(c.readMark.mark.id == 9);
    CHECK(!c.readMark.hasPending());

    // Feed events -> sent.
    c.events.add(FeedEvent{FeedEventKind::Like, -7, 11, "", "feed", 1001,
                           11});
    telim::newsui::tickNews(c, ui, nullptr, 1001, true);
    CHECK(c.events.pending.empty());

    // Read metrics -> flushed.
    c.metrics.add(-7, 30, 1001);
    telim::newsui::tickNews(c, ui, nullptr, 1001, true);
    CHECK(c.metrics.pending.empty());
    CHECK(!c.isQuitPrevent());
}

void testTickLiveStub() {
    NewsController c;
    NewsUiState ui;
    telim::news::StubNewsTransport stub;

    // Settings save fails -> silent retry scheduled, never an error.
    c.settings.values.translateTo = "de";
    c.settings.requestSave(1000);
    telim::newsui::tickNews(c, ui, &stub, 1001, false);
    CHECK(c.settings.saveFailed);
    CHECK(c.settings.savePending);
    CHECK(c.settings.saveDueAt == 1006);
    CHECK(ui.toast.empty());  // settings failures are silent

    // Interests save fails -> error toast (the one visible failure).
    (void)c.interests.beginSave();
    telim::newsui::tickNews(c, ui, &stub, 1001, false);
    CHECK(!c.interests.saving);
    CHECK(c.interests.saveFailed);
    CHECK(!ui.toast.empty());

    // Read mark fails -> retry in 5 s, never shown as an error.
    ui.toast.clear();
    c.readMark.read(pos(9));
    telim::newsui::tickNews(c, ui, &stub, 1001, false);
    CHECK(c.readMark.hasPending());
    CHECK(c.readMark.retryDelaySec == 5);
    CHECK(c.readMark.nextRetryAt == 1006);
    CHECK(ui.toast.empty());

    // Feed events fail -> retry in 2 s.
    c.events.add(FeedEvent{FeedEventKind::View, -7, 11, "", "feed", 1001,
                           11});
    telim::newsui::tickNews(c, ui, &stub, 1001, false);
    CHECK(c.events.pending.size() == 1);
    CHECK(c.events.nextSendAt == 1003);

    // Read metrics fail -> re-queued (quit-prevent holds).
    c.metrics.add(-7, 30, 1001);
    telim::newsui::tickNews(c, ui, &stub, 1001, false);
    CHECK(!c.metrics.pending.empty());
    CHECK(c.isQuitPrevent());
}

// ------------------------------------------------------------ debug trigger
void testDebugTrigger() {
    // The trigger reads the environment; with the variable unset it
    // is a no-op (the set case is exercised by the screenshot run).
    const bool wasSet = std::getenv("TELIM_DEBUG_NEWS") != nullptr;
    if (!wasSet) {
        CHECK(!telim::newsui::newsDebugEnvSet());
        NewsController c;
        NewsUiState ui;
        telim::newsui::applyNewsDebugTrigger(c, ui);
        CHECK(!c.sectionOpen);
        CHECK(c.forYou.posts.empty());
    }
}

}  // namespace

int main() {
    testConstants();
    testPositions();
    testFeedPaging();
    testReadMark();
    testSettings();
    testInterests();
    testHiddenChannels();
    testFeedEvents();
    testReadMetrics();
    testAvailability();
    testController();
    testMockSeed();
    testBuildersFeed();
    testBuildersSettings();
    testBuildersEvents();
    testPrimitives();
    testStubTransport();
    testTickMock();
    testTickLiveStub();
    testDebugTrigger();
    std::printf("test_news: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
