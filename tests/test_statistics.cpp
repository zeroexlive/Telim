// Statistics additions tests: filter chips, segment-tree Y ranges,
// local zoom, deltas/growth, ranked sorting, recent-posts paging,
// revenue parsing (chat/star/gram), revenue -> XLSX conversion,
// request builders, mock seed. Pure logic only — no CUI calls are
// executed here (rendering is verified by screenshot), but
// src/ui/info_stats.cpp is compiled and linked so the draw functions
// are link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_statistics.cpp src/data/model.cpp src/data/profile.cpp
//          src/data/settings_store.cpp src/ui/settings.cpp
//          src/ui/info_stats.cpp src/ui/history.cpp
//          src/ui/dialogs.cpp src/ui/shell.cpp src/ui/menu.cpp
//          src/ui/chat_helpers.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp src/ui/fluid/widgets.cpp
//          src/ui/fluid/theme.cpp src/ui/kit.cpp src/ui/qr.cpp
//          build/_deps/cui-build/libcui.a
//          -o /tmp/test_statistics && /tmp/test_statistics

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "data/profile.h"
#include "tdlib_client.h"
#include "ui/info_stats.h"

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
using telim::data::StatChart;
using telim::data::StatRankedRow;
using telim::data::StatRecentPost;
using telim::info::StatsPageState;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json graphData(const std::string &jsonData, const std::string &token = "") {
    Json g = obj("statisticalGraphData");
    g.set("json_data", Json::makeStr(jsonData));
    g.set("zoom_token", Json::makeStr(token));
    return g;
}

StatChart sampleChart() {
    StatChart c;
    c.title = "Views";
    c.kind = "line";
    c.lineNames = {"Views", "Shares", "Reactions"};
    c.x = {1000, 2000, 3000, 4000};
    c.lineValues = {{10, 20, 30, 40}, {1, 2, 3, 4}, {5, 5, 5, 5}};
    c.zoomToken = "tok-1";
    return c;
}

void testFilterChips() {
    StatChart c = sampleChart();
    auto all = telim::info::visibleLineIndexes(c, 0);
    CHECK(all.size() == 3);
    CHECK(all[0] == 0 && all[1] == 1 && all[2] == 2);
    auto two = telim::info::visibleLineIndexes(c, 1ull << 1);
    CHECK(two.size() == 2);
    CHECK(two[0] == 0 && two[1] == 2);
    // Hiding everything falls back to line 0 (never an empty chart).
    auto fallback = telim::info::visibleLineIndexes(c, 0b111);
    CHECK(fallback.size() == 1 && fallback[0] == 0);
    uint64_t mask = 0;
    CHECK(telim::info::toggleStatLineHidden(mask, 1, 3) == true);
    CHECK(mask == (1ull << 1));
    CHECK(telim::info::toggleStatLineHidden(mask, 1, 3) == true);  // unhide
    CHECK(mask == 0);
    // Hide two of three, then the last one refuses.
    CHECK(telim::info::toggleStatLineHidden(mask, 0, 3) == true);
    CHECK(telim::info::toggleStatLineHidden(mask, 1, 3) == true);
    CHECK(telim::info::toggleStatLineHidden(mask, 2, 3) == false);
    CHECK(mask == 0b011);
    // Out of range / degenerate counts refuse.
    CHECK(telim::info::toggleStatLineHidden(mask, 3, 3) == false);
    CHECK(telim::info::toggleStatLineHidden(mask, -1, 3) == false);
    CHECK(telim::info::toggleStatLineHidden(mask, 0, 0) == false);
    // Single-line chart: hiding its only line refuses.
    uint64_t single = 0;
    CHECK(telim::info::toggleStatLineHidden(single, 0, 1) == false);
}

void testRangeAndZoom() {
    StatChart c = sampleChart();
    auto full = telim::info::chartRangeMinMax(c, 0, 0, 4);
    CHECK(full.first == 10 && full.second == 40);
    auto sub = telim::info::chartRangeMinMax(c, 0, 1, 3);
    CHECK(sub.first == 20 && sub.second == 30);
    auto flat = telim::info::chartRangeMinMax(c, 2, 0, 4);
    CHECK(flat.first == 5 && flat.second == 5);
    CHECK(telim::info::chartRangeMinMax(c, 0, 2, 2).first == 0 &&
          telim::info::chartRangeMinMax(c, 0, 2, 2).second == 0);  // empty
    CHECK(telim::info::chartRangeMinMax(c, 9, 0, 4).first == 0);  // bad line
    CHECK(telim::info::chartRangeMinMax(c, -1, 0, 4).second == 0);
    // Local zoom: a centred quarter window around 2500 of 1000..4000.
    auto w = telim::info::localZoomWindow(c, 2500, 0.25);
    CHECK(w.first == 2125 && w.second == 2875);
    // Clamped at the edges.
    auto wEdge = telim::info::localZoomWindow(c, 1000, 0.25);
    CHECK(wEdge.first == 1000 && wEdge.second == 1375);
    auto wEnd = telim::info::localZoomWindow(c, 4000, 0.25);
    CHECK(wEnd.first == 3625 && wEnd.second == 4000);
    CHECK(telim::info::localZoomWindow(c, 2500, 1.0).first == 0);
    CHECK(telim::info::localZoomWindow(c, 2500, 0.0).second == 0);
    StatChart empty;
    CHECK(telim::info::localZoomWindow(empty, 2500, 0.25).first == 0 &&
          telim::info::localZoomWindow(empty, 2500, 0.25).second == 0);
}

void testDeltasSortingPaging() {
    telim::data::StatOverviewTile t{"Members", 1200, 1150};
    CHECK(telim::info::statDelta(t) == 50);
    double pct = telim::info::statGrowthPct(t);
    CHECK(pct > 4.3 && pct < 4.4);
    telim::data::StatOverviewTile flat{"Views", 100, 100};
    CHECK(telim::info::statDelta(flat) == 0);
    CHECK(telim::info::statGrowthPct(flat) == 0.0);
    telim::data::StatOverviewTile noPrev{"New", 50, 0};
    CHECK(telim::info::statDelta(noPrev) == 50);
    CHECK(telim::info::statGrowthPct(noPrev) == 0.0);  // no previous: 0
    telim::data::StatOverviewTile down{"Lost", 90, 100};
    CHECK(telim::info::statDelta(down) == -10);
    CHECK(telim::info::statGrowthPct(down) == -10.0);
    std::vector<StatRankedRow> rows = {
        {1, "A", 10, 100, 0, 0, 0, 5},
        {2, "B", 30, 50, 0, 0, 0, 1},
        {3, "C", 20, 200, 0, 0, 0, 9},
    };
    auto byMsg = telim::info::sortRankedRows(rows, "messages");
    CHECK(byMsg[0].name == "B" && byMsg[1].name == "C" &&
          byMsg[2].name == "A");
    auto byInv = telim::info::sortRankedRows(rows, "invitations");
    CHECK(byInv[0].name == "C" && byInv[2].name == "B");
    auto byChars = telim::info::sortRankedRows(rows, "characters");
    CHECK(byChars[0].name == "C" && byChars[2].name == "B");
    auto byUnknown = telim::info::sortRankedRows(rows, "nope");
    CHECK(byUnknown[0].name == "B");  // unknown key -> messages
    std::vector<StatRecentPost> posts;
    for (int i = 0; i < 25; i++) {
        StatRecentPost p;
        p.messageId = i;
        p.preview = "Post " + std::to_string(i);
        p.views = 100 - i;
        posts.push_back(p);
    }
    auto page0 = telim::info::recentPostsPage(posts, 0);
    CHECK(page0.size() == 10);
    CHECK(page0[0].messageId == 0 && page0[9].messageId == 9);
    auto page1 = telim::info::recentPostsPage(posts, 1);
    CHECK(page1.size() == 15);  // 30/page cap, only 15 left
    CHECK(page1[0].messageId == 10);
    auto page2 = telim::info::recentPostsPage(posts, 2);
    CHECK(page2.empty());
    CHECK(telim::info::recentPostsPage(posts, -1).size() == 10);
    CHECK(telim::info::recentPostsPage({}, 0).empty());
}

void testRevenueParsing() {
    // Chat revenue (td_api.tl:11514).
    Json chat = obj("chatRevenueStatistics");
    Json amount = obj("chatRevenueAmount");
    amount.set("cryptocurrency", Json::makeStr("TON"));
    amount.set("total_amount", Json::makeInt(5000));
    amount.set("balance_amount", Json::makeInt(3000));
    amount.set("available_amount", Json::makeInt(2000));
    amount.set("withdrawal_enabled", Json::makeBool(true));
    chat.set("revenue_amount", std::move(amount));
    chat.set("usd_rate", Json::makeNum(5.25));
    chat.set("revenue_by_hour_graph",
             graphData("{\"x\":[1,2],\"y\":[10,20]}", ""));
    chat.set("revenue_graph",
             graphData("{\"x\":[1,2],\"y\":[100,150]}", ""));
    auto rev = telim::info::revenueStatsFromChatRevenue(chat);
    CHECK(rev.loaded == true);
    CHECK(rev.kind == "chat");
    CHECK(rev.cryptocurrency == "TON");
    CHECK(rev.totalAmount == 5000);
    CHECK(rev.balanceAmount == 3000);
    CHECK(rev.availableAmount == 2000);
    CHECK(rev.withdrawalEnabled == true);
    CHECK(rev.usdRate == 5.25);
    CHECK(rev.charts.size() == 2);
    CHECK(rev.charts[0].title == "Revenue by hour");
    CHECK(rev.charts[1].title == "Revenue");
    // Star revenue (td_api.tl:11593): status amounts are starAmount
    // objects with nanostar_amount.
    Json star = obj("starRevenueStatistics");
    Json status = obj("starRevenueStatus");
    auto starAmount = [](int64_t nano) {
        Json a = obj("starAmount");
        a.set("amount", Json::makeInt(nano / 1000000000));
        a.set("nanostar_amount", Json::makeInt(nano));
        return a;
    };
    status.set("total_amount", starAmount(7000000000LL));
    status.set("current_amount", starAmount(4000000000LL));
    status.set("available_amount", starAmount(3000000000LL));
    status.set("withdrawal_enabled", Json::makeBool(false));
    status.set("next_withdrawal_in", Json::makeInt(3600));
    star.set("status", std::move(status));
    star.set("usd_rate", Json::makeNum(0.02));
    star.set("revenue_by_day_graph",
             graphData("{\"x\":[1,2],\"y\":[7,8]}", ""));
    auto srev = telim::info::revenueStatsFromStarRevenue(star);
    CHECK(srev.loaded == true);
    CHECK(srev.kind == "star");
    CHECK(srev.totalAmount == 7000000000LL);
    CHECK(srev.balanceAmount == 4000000000LL);
    CHECK(srev.availableAmount == 3000000000LL);
    CHECK(srev.withdrawalEnabled == false);
    CHECK(srev.nextWithdrawalIn == 3600);
    CHECK(srev.usdRate == 0.02);
    CHECK(srev.charts.size() == 1);
    CHECK(srev.charts[0].title == "Revenue by day");
    // Gram revenue (td_api.tl:11606): plain int64 amounts.
    Json gram = obj("gramRevenueStatistics");
    Json gstatus = obj("gramRevenueStatus");
    gstatus.set("total_amount", Json::makeInt(900));
    gstatus.set("balance_amount", Json::makeInt(800));
    gstatus.set("available_amount", Json::makeInt(700));
    gstatus.set("withdrawal_enabled", Json::makeBool(true));
    gram.set("status", std::move(gstatus));
    gram.set("usd_rate", Json::makeNum(3.5));
    gram.set("revenue_by_day_graph",
             graphData("{\"x\":[1],\"y\":[9]}", ""));
    auto grev = telim::info::revenueStatsFromGramRevenue(gram);
    CHECK(grev.loaded == true);
    CHECK(grev.kind == "gram");
    CHECK(grev.totalAmount == 900);
    CHECK(grev.balanceAmount == 800);
    CHECK(grev.availableAmount == 700);
    CHECK(grev.withdrawalEnabled == true);
    CHECK(grev.charts.size() == 1);
    // Revenue -> ChatStatistics for the reused XLSX writer.
    auto asStats = telim::info::revenueToChatStatistics(rev);
    CHECK(asStats.loaded == true);
    CHECK(asStats.overview.size() == 3);
    CHECK(asStats.overview[0].name == "Total revenue");
    CHECK(asStats.overview[0].value == 5000);
    CHECK(asStats.charts.size() == 2);
    std::string path = "/tmp/telim-test-revenue.xlsx";
    std::remove(path.c_str());
    std::string error;
    CHECK(telim::info::writeStatisticsXlsx(path, "Revenue", asStats, error));
    CHECK(error.empty());
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    CHECK(bytes.size() > 100);
    CHECK(bytes.find("Total revenue") != std::string::npos);
    CHECK(bytes.find("Revenue by hour") != std::string::npos);
    std::remove(path.c_str());
}

void testRequestsAndSeed() {
    telim::TdClient td;  // stub build: send() is a no-op, ids increment
    int64_t a = telim::info::requestChatRevenueStatistics(td, -5);
    Json owner = obj("messageSenderChat");
    owner.set("chat_id", Json::makeInt(-5));
    int64_t b = telim::info::requestStarRevenueStatistics(td, owner);
    int64_t c = telim::info::requestGramRevenueStatistics(td);
    int64_t d = telim::info::requestStatisticalGraph(td, -5, "tok", 1700000000);
    int64_t e = telim::info::requestMessagePublicForwards(td, -5, 42);
    CHECK(a > 0 && b > 0 && c > 0 && d > 0 && e > 0);
    CHECK(a != b && b != c && c != d && d != e);
    // Mock seed: session statistics + revenue.
    telim::data::Session session;
    telim::data::Chat chat;
    chat.id = -5;
    chat.title = "News";
    chat.kind = "Channel";
    session.addChat(chat);
    StatsPageState state;
    telim::info::seedMockStatistics(state, session, -5);
    const telim::data::ChatStatistics *stats = session.chatStatistics(-5);
    CHECK(stats != nullptr);
    CHECK(stats->loaded == true);
    CHECK(stats->overview.size() == 3);
    CHECK(stats->overview[0].value == 1200);
    CHECK(stats->charts.size() == 3);
    CHECK(stats->charts[0].zoomToken == "mock-zoom-token");
    CHECK(stats->ranked.size() == 1);
    CHECK(stats->ranked[0].second.size() == 3);
    CHECK(stats->recentPosts.size() == 12);
    CHECK(stats->recentPostsHasMore == true);
    CHECK(state.revenue.loaded == true);
    CHECK(state.revenue.kind == "chat");
    CHECK(state.revenue.totalAmount == 5000);
    CHECK(state.revenue.usdRate == 5.25);
    CHECK(state.revenue.charts.size() == 1);
    // The seeded charts flow through the reused XLSX writer.
    std::string path = "/tmp/telim-test-seed-stats.xlsx";
    std::remove(path.c_str());
    std::string error;
    CHECK(telim::info::writeStatisticsXlsx(path, "News", *stats, error));
    std::ifstream in(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(in)),
                      std::istreambuf_iterator<char>());
    CHECK(bytes.find("Member count") != std::string::npos);
    CHECK(bytes.find("View count by hour") != std::string::npos);
    std::remove(path.c_str());
    CHECK(telim::info::statisticsXlsxName("News") == "News statistics.xlsx");
}

}  // namespace

int main() {
    testFilterChips();
    testRangeAndZoom();
    testDeltasSortingPaging();
    testRevenueParsing();
    testRequestsAndSeed();
    if (failures == 0) {
        std::printf("test_statistics: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_statistics: %d FAILURES of %d checks\n", failures,
                checks);
    return 1;
}
