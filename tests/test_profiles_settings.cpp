// Profiles + settings tests: pure logic only (settings search index
// and deep links, settings store round-trip, member inline cap /
// search threshold / filter, statistics JSON parse + SegmentTree +
// XLSX writer bytes, archive-band count, edit-draft stash). No CUI
// calls are executed here — rendering is verified by screenshot, not
// by unit test — but the modules' translation units are compiled and
// linked (with libcui.a) so the render functions are at least
// link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_profiles_settings.cpp src/data/model.cpp
//          src/data/profile.cpp src/data/settings_store.cpp
//          src/ui/settings.cpp src/ui/info_stats.cpp src/ui/history.cpp
//          src/ui/dialogs.cpp src/ui/shell.cpp src/api/managers.cpp
//          src/apiwrap/api_wrap.cpp src/tdlib_client.cpp
//          src/ui/fluid/widgets.cpp src/ui/fluid/theme.cpp src/ui/kit.cpp
//          src/ui/qr.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_profiles_settings && /tmp/test_profiles_settings

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "data/profile.h"
#include "data/settings_store.h"
#include "tdlib_client.h"
#include "ui/dialogs.h"
#include "ui/history.h"
#include "ui/info_stats.h"
#include "ui/settings.h"

static int failures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

namespace {

using telim::Json;
using telim::data::Chat;
using telim::data::Member;
using telim::data::Session;
using telim::dialogs::DialogsState;
using telim::history::HistoryState;
using telim::settingsui::DeepLink;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json statisticalValue(int64_t value, int64_t previous) {
    Json v = obj("statisticalValue");
    v.set("value", Json::makeInt(value));
    v.set("previous_value", Json::makeInt(previous));
    return v;
}

Json statisticalGraphData(const std::string &jsonData,
                          const std::string &zoomToken) {
    Json g = obj("statisticalGraphData");
    g.set("json_data", Json::makeStr(jsonData));
    g.set("zoom_token", Json::makeStr(zoomToken));
    return g;
}

// --- settings index + search -------------------------------------------

void testSettingsIndex() {
    std::vector<telim::settingsui::SettingsEntry> index =
        telim::settingsui::buildSettingsIndex();
    CHECK(!index.empty());
    // Every entry has an id, a title and a section.
    for (const auto &e : index) {
        CHECK(!e.id.empty());
        CHECK(!e.title.empty());
        CHECK(!e.section.empty());
    }
    // Title match ranks first: "passcode" is a title on several rows.
    auto hits = telim::settingsui::searchSettingsIndex(index, "passcode");
    CHECK(!hits.empty());
    CHECK(hits[0]->title.find("Passcode") != std::string::npos ||
          hits[0]->title.find("passcode") != std::string::npos);
    // Keyword-only match: "2fa" is a keyword of the cloud-password row.
    auto kw = telim::settingsui::searchSettingsIndex(index, "2fa");
    CHECK(!kw.empty());
    bool foundCloud = false;
    for (const auto *e : kw)
        if (e->id == "cloud/start") foundCloud = true;
    CHECK(foundCloud);
    // Case-insensitive substring.
    auto ci = telim::settingsui::searchSettingsIndex(index, "DEVICES");
    CHECK(!ci.empty());
    bool foundDevices = false;
    for (const auto *e : ci)
        if (e->id == "main/devices") foundDevices = true;
    CHECK(foundDevices);
    // No match.
    auto none = telim::settingsui::searchSettingsIndex(index, "zzzzqqq");
    CHECK(none.empty());
}

// --- deep links -----------------------------------------------------------

void testDeepLinks() {
    DeepLink l = telim::settingsui::parseSettingsDeepLink(
        "tg://settings/privacy/passcode");
    CHECK(l.valid);
    CHECK(l.section == "privacy");
    CHECK(l.highlight == "privacy/passcode");
    DeepLink l2 = telim::settingsui::parseSettingsDeepLink(
        "tg://settings/chat");
    CHECK(l2.valid);
    CHECK(l2.section == "chat");
    CHECK(l2.highlight.empty());
    DeepLink l3 =
        telim::settingsui::parseSettingsDeepLink("settings/calls");
    CHECK(l3.valid);
    CHECK(l3.section == "calls");
    DeepLink bad = telim::settingsui::parseSettingsDeepLink("");
    CHECK(!bad.valid);
    DeepLink bad2 = telim::settingsui::parseSettingsDeepLink("tg://settings/");
    CHECK(!bad2.valid);
    DeepLink bad3 = telim::settingsui::parseSettingsDeepLink("https://t.me/");
    CHECK(!bad3.valid);
    // Screen ids: the Devices-on-Main trap (Main -> Devices opens
    // Calls, not Sessions) and the Advanced alias.
    CHECK(telim::settingsui::screenFromId("devices") ==
          telim::settingsui::Screen::Calls);
    CHECK(telim::settingsui::screenFromId("advanced") ==
          telim::settingsui::Screen::DataStorage);
    CHECK(telim::settingsui::screenFromId("no-such-screen") ==
          telim::settingsui::Screen::Main);
    // openDeepLink navigates the stack + highlight.
    telim::settingsui::SettingsUiState st;
    CHECK(telim::settingsui::openDeepLink(st, "tg://settings/privacy/passcode"));
    CHECK(telim::settingsui::currentScreen(st) ==
          telim::settingsui::Screen::Privacy);
    CHECK(st.highlight == "privacy/passcode");
    CHECK(!telim::settingsui::openDeepLink(st, "not-a-link"));
}

// --- settings store ---------------------------------------------------------

void testSettingsStore() {
    std::string path = "/tmp/telim-test-settings.conf";
    std::remove(path.c_str());
    telim::settings::Store store;
    store.setPath(path);
    // Defaults.
    CHECK(store.dark() == false);
    CHECK(store.interfaceScale() == "auto");
    CHECK(store.sendWithEnter() == true);
    CHECK(store.masterVolume() == 100);
    CHECK(store.shortcut("Search") == "Ctrl+K");
    CHECK(store.experimental("profile-media-tabs") == false);
    // Round-trip.
    store.setDark(true);
    store.setCompactDensity(true);
    store.setInterfaceScale("125");
    store.setLanguage("Persian (Farsi)");
    store.setSendWithEnter(false);
    store.setMasterVolume(75);
    store.setDownloadPath("/tmp/dl");
    store.setShortcut("Search", "Ctrl+F");
    store.setExperimental("profile-media-tabs", true);
    store.save();
    telim::settings::Store store2;
    store2.setPath(path);
    store2.load();
    CHECK(store2.dark() == true);
    CHECK(store2.compactDensity() == true);
    CHECK(store2.interfaceScale() == "125");
    CHECK(store2.language() == "Persian (Farsi)");
    CHECK(store2.sendWithEnter() == false);
    CHECK(store2.masterVolume() == 75);
    CHECK(store2.downloadPath() == "/tmp/dl");
    CHECK(store2.shortcut("Search") == "Ctrl+F");
    CHECK(store2.experimental("profile-media-tabs") == true);
    // Untouched keys keep their defaults.
    CHECK(store2.notificationSound() == true);
    CHECK(store2.keepMediaDays() == 0);
    // Reset shortcuts restores the defaults.
    store2.resetShortcuts();
    CHECK(store2.shortcut("Search") == "Ctrl+K");
    std::remove(path.c_str());
}

// --- members ---------------------------------------------------------------

void testMembers() {
    std::vector<Member> twelve;
    for (int i = 0; i < 12; i++) {
        Member m;
        m.userId = 100 + i;
        m.name = "Member " + std::to_string(i);
        twelve.push_back(m);
    }
    // Inline cap: at most 5.
    std::vector<Member> inlined = telim::profile::inlineMembers(twelve);
    CHECK(inlined.size() == 5);
    CHECK(inlined[0].userId == 100);
    // Search threshold: 20+.
    CHECK(telim::profile::membersNeedSearch(20) == true);
    CHECK(telim::profile::membersNeedSearch(19) == false);
    CHECK(telim::profile::membersNeedSearch(0) == false);
    // Filter: ASCII-folded substring over the name.
    Member layla;
    layla.userId = 1;
    layla.name = "Layla";
    Member ramin;
    ramin.userId = 2;
    ramin.name = "Ramin";
    std::vector<Member> both = {layla, ramin};
    auto filtered = telim::profile::filterMembers(both, "LAY");
    CHECK(filtered.size() == 1);
    CHECK(filtered[0].userId == 1);
    auto all = telim::profile::filterMembers(both, "");
    CHECK(all.size() == 2);
    auto none = telim::profile::filterMembers(both, "zzz");
    CHECK(none.empty());
}

// --- statistics parse + segment tree ----------------------------------------

void testStatistics() {
    // One graph: x timestamps + two lines + subchart.
    std::string jsonData =
        "{\"x\":[1700000000000,1700086400000,1700172800000],"
        "\"columns\":[{\"name\":\"Views\",\"y\":[10,20,30]},"
        "{\"name\":\"Shares\",\"y\":[1,2,3]}],"
        "\"subchart\":{\"show\":true,\"defaultZoom\":[0,1000]}}";
    telim::data::StatChart chart;
    Json graph = statisticalGraphData(jsonData, "zoom-token-1");
    CHECK(telim::profile::parseStatisticalGraph(graph, "Views", chart));
    CHECK(chart.title == "Views");
    CHECK(chart.x.size() == 3);
    CHECK(chart.x[0] == 1700000000000LL);
    CHECK(chart.lineNames.size() == 2);
    CHECK(chart.lineNames[0] == "Views");
    CHECK(chart.lineValues[0].size() == 3);
    CHECK(chart.lineValues[0][2] == 30);
    CHECK(chart.zoomToken == "zoom-token-1");
    CHECK(chart.hasSubchart == true);
    CHECK(chart.defaultZoomTo == 1.0);
    // Malformed JSON -> false, no crash.
    telim::data::StatChart bad;
    Json badGraph = statisticalGraphData("{not json", "");
    CHECK(telim::profile::parseStatisticalGraph(badGraph, "Bad", bad) == false);
    // Bare-y single-line payload.
    telim::data::StatChart single;
    Json singleGraph = statisticalGraphData(
        "{\"x\":[1,2],\"y\":[5,6]}", "");
    CHECK(telim::profile::parseStatisticalGraph(singleGraph, "Single", single));
    CHECK(single.lineValues.size() == 1);
    CHECK(single.lineValues[0][1] == 6);

    // Full channel statistics (named fields, not an overview array).
    Json stats = obj("chatStatisticsChannel");
    stats.set("member_count", statisticalValue(1200, 1150));
    stats.set("mean_message_view_count", statisticalValue(840, 800));
    stats.set("member_count_graph",
              statisticalGraphData(
                  "{\"x\":[1,2],\"y\":[1200,1210]}", ""));
    std::vector<std::string> titles = {"Members", "Joins", "Mutes",
                                       "Views by hour", "Views by source",
                                       "Joins by source", "Languages",
                                       "Interactions", "Reactions",
                                       "Story interactions",
                                       "Story reactions", "Instant views"};
    telim::data::ChatStatistics parsed =
        telim::profile::statisticsFromChatStatistics(stats, titles);
    CHECK(parsed.loaded == true);
    CHECK(parsed.overview.size() == 2);
    CHECK(parsed.overview[0].name == "Members");
    CHECK(parsed.overview[0].value == 1200);
    CHECK(parsed.overview[0].previous == 1150);
    CHECK(parsed.charts.size() == 1);
    CHECK(parsed.charts[0].title == "Members");
    CHECK(parsed.charts[0].x.size() == 2);

    // Segment tree: range min/max.
    telim::profile::SegmentTree tree(std::vector<int64_t>{3, 1, 4, 1, 5, 9, 2});
    auto mm = tree.rangeMinMax(0, 6);
    CHECK(mm.first == 1);
    CHECK(mm.second == 9);
    auto sub = tree.rangeMinMax(2, 4);
    CHECK(sub.first == 1);
    CHECK(sub.second == 5);
    telim::profile::SegmentTree empty;
    auto e = empty.rangeMinMax(0, 0);
    CHECK(e.first == 0 && e.second == 0);
}

// --- XLSX writer --------------------------------------------------------------

void testXlsx() {
    telim::data::ChatStatistics stats;
    stats.loaded = true;
    stats.overview = {{"Members", 1200, 1150}, {"Mean views", 840, 800}};
    telim::data::StatChart chart;
    chart.title = "Views";
    chart.kind = "line";
    chart.lineNames = {"Views"};
    chart.x = {1700000000000LL, 1700086400000LL};
    chart.lineValues = {{10, 20}};
    stats.charts = {chart};
    // A chart title longer than 31 chars must be truncated.
    telim::data::StatChart longChart;
    longChart.title = "A very long chart title that exceeds thirty-one chars";
    longChart.kind = "line";
    longChart.lineNames = {"V"};
    longChart.x = {1700000000000LL};
    longChart.lineValues = {{1}};
    stats.charts.push_back(longChart);

    std::string path = "/tmp/telim-test-stats.xlsx";
    std::remove(path.c_str());
    std::string error;
    CHECK(telim::info::writeStatisticsXlsx(path, "News", stats, error));
    CHECK(error.empty());
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    CHECK(bytes.size() > 100);
    // ZIP magic.
    CHECK(bytes[0] == 'P' && bytes[1] == 'K' && bytes[2] == 3 &&
          bytes[3] == 4);
    // The workbook, the Overview sheet and the chart title are inside.
    CHECK(bytes.find("[Content_Types].xml") != std::string::npos);
    CHECK(bytes.find("xl/workbook.xml") != std::string::npos);
    CHECK(bytes.find("Overview") != std::string::npos);
    CHECK(bytes.find("Views") != std::string::npos);
    CHECK(bytes.find("Members") != std::string::npos);
    // The long title is truncated to 31 chars.
    CHECK(bytes.find("A very long chart title that ex") != std::string::npos);
    CHECK(bytes.find("A very long chart title that exceeds") ==
          std::string::npos);
    std::remove(path.c_str());
    // Default export filename.
    CHECK(telim::info::statisticsXlsxName("News") == "News statistics.xlsx");
}

// --- archive band count ---------------------------------------------------------

void testArchiveBand() {
    Session session;
    Chat archivedRead;
    archivedRead.id = -9;
    archivedRead.title = "Music Channel";
    archivedRead.kind = "Channel";
    archivedRead.archived = true;
    archivedRead.unread = 0;  // read: unread total is 0
    session.addChat(archivedRead);
    Chat archivedUnread;
    archivedUnread.id = -12;
    archivedUnread.title = "Old Group";
    archivedUnread.kind = "Group";
    archivedUnread.archived = true;
    archivedUnread.unread = 5;
    session.addChat(archivedUnread);
    DialogsState state;
    std::vector<const Chat *> archived =
        telim::dialogs::archivedChats(session, state);
    // The band lists 2 chats — the count is the list size, not the
    // unread total (the polish fix: the band used to read "(0)").
    CHECK(archived.size() == 2);
    CHECK(telim::dialogs::archivedUnreadTotal(session) == 5);
}

// --- edit-draft stash -------------------------------------------------------------

void testEditDraft() {
    HistoryState state;
    std::snprintf(state.draftBuf, sizeof state.draftBuf, "hello draft");
    state.draftLoaded = true;
    state.draftChatId = -2;
    // Begin an edit: the pre-edit draft is stashed, the buffer holds
    // the message text.
    telim::history::beginEditDraft(state, -2, 42, "original message");
    CHECK(state.editingMessageId == 42);
    CHECK(std::string(state.draftBuf) == "original message");
    CHECK(state.preEditDraft == "hello draft");
    // The user types (the buffer changes) — the stash is untouched.
    std::snprintf(state.draftBuf, sizeof state.draftBuf,
                  "original message (edited)");
    CHECK(state.preEditDraft == "hello draft");
    // Cancel: the pre-edit draft comes back, not the edited text.
    telim::history::cancelEditDraft(state);
    CHECK(state.editingMessageId == 0);
    CHECK(std::string(state.draftBuf) == "hello draft");
    CHECK(state.preEditDraft.empty());
    // Begin again, then cancel with an empty pre-edit draft.
    telim::history::beginEditDraft(state, -2, 43, "another message");
    state.draftBuf[0] = '\0';
    telim::history::cancelEditDraft(state);
    CHECK(std::string(state.draftBuf) == "hello draft");
}

}  // namespace

int main() {
    testSettingsIndex();
    testDeepLinks();
    testSettingsStore();
    testMembers();
    testStatistics();
    testXlsx();
    testArchiveBand();
    testEditDraft();
    if (failures == 0) {
        std::printf("test_profiles_settings: all checks passed\n");
        return 0;
    }
    std::printf("test_profiles_settings: %d FAILURES\n", failures);
    return 1;
}
