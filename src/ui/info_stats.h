// Telim — statistics/ pane + XLSX export (profiles + settings tranche).
//
// Behaviour reference: tdesktop `statistics/` as documented in
// ~/workspace/analysis/tdesktop-review/statistics.md (behaviour
// reference only — tdesktop is GPLv3, no code copied). The library
// note is the spec: chart data arrives as JSON in stats.Graph (x
// timestamps in ms, per-line y arrays, subchart.show/defaultZoom),
// two-level zoom (local + server via zoomToken/getStatisticalGraph),
// XLSX export (Overview sheet + one sheet per chart, 31-char sheet
// names, Hour/Date/DateTime first column, default filename
// "<title> statistics.xlsx"), no date-range picker (footer mini-map
// drag only), charts sized from statistics.style (chart 200px,
// header 36px, footer 42px, line width 2px).
//
// The XLSX writer is a minimal stored-ZIP OpenXML writer (no
// compression) — pure logic, testable without a display.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"
#include "ui/info.h"

namespace telim::info {

// Draw the statistics pane (overview tiles + charts + ranked lists +
// recent posts + export) into the caller's frame. The data comes from
// Session::chatStatistics (filled by ApiWrap from getChatStatistics /
// getMessageStatistics responses) or from the mock seed.
void drawStatisticsPane(cui_ctx *ui, InfoState &state, data::Session &session,
                        ApiWrap &api, int64_t chatId, bool mock);

// Write <title> statistics.xlsx (Overview sheet + one sheet per
// chart, sheet names truncated to 31 chars). Returns true on success;
// `error` carries the failure reason.
bool writeStatisticsXlsx(const std::string &path, const std::string &title,
                         const data::ChatStatistics &stats,
                         std::string &error);

// Default export filename for a chat title.
std::string statisticsXlsxName(const std::string &chatTitle);

// ---------------------------------------------------------------- features
// tranche additions (statistics.md §5 — what profiles+settings did
// NOT build yet).
//
// REUSED from profiles+settings (not rebuilt): the Overview tiles +
// delta rendering, the chart selector + range-slider footer mini-map
// (no date-range picker), the CUI line/bar chart drawing, the ranked
// lists + recent-posts rendering, and the whole minimal stored-ZIP
// OpenXML XLSX writer (writeStatisticsXlsx + statisticsXlsxName).
// What is ADDED here:
//
//   * Message / story statistics pages (getMessageStatistics,
//     td_api.tl:17993; messageStatistics carries two named graphs,
//     td_api.tl:11519; public forwards via getMessagePublicForwards
//     td_api.tl:18002 / getStoryPublicForwards td_api.tl:15613).
//   * Revenue statistics (getChatRevenueStatistics td_api.tl:17726,
//     getStarRevenueStatistics td_api.tl:17958,
//     getGramRevenueStatistics td_api.tl:17971; the payload types are
//     chatRevenueStatistics td_api.tl:11514, starRevenueStatistics
//     td_api.tl:11593, gramRevenueStatistics td_api.tl:11606). These
//     feed the Earn pages that reuse these charts (statistics.md
//     §2.1). ApiWrap exposes no revenue request, so the request
//     builders below take TdClient& directly (ApiWrap/managers are
//     NOT modified); the parsed revenue is rendered by reusing the
//     same chart-card helper and the same XLSX writer (via
//     revenueToChatStatistics).
//   * Per-line filter chips (statistics.md §3 #3): toggling a line
//     re-scales the Y-axis to the visible lines; the last visible
//     line cannot be turned off (the chip shakes in tdesktop —
//     Telim shows an honest note instead, CUI has no shake).
//   * Local zoom (statistics.md §3 #5-6, §4): tap a point to narrow
//     the footer window around it, with a "Zoom out" button; plus
//     server zoom via getStatisticalGraph (td_api.tl:18011) when the
//     chart carries a zoomToken.
//   * Details values at a selected point (statistics.md §2.4: the
//     hover/tap popup — CUI has no hover, so Telim shows the values
//     for a selected point index), Y-axis range labels from the
//     segment tree (statistics.md §4), and recent-posts paging
//     (10 first, then 30 per page, statistics.md §2.2).
//   * NOT built: pie-chart helpers (statistics_graphics.cpp) — they
//     serve the boosts/earn pages, not statistics charts
//     (statistics.md §5), and stay with that work.

// Revenue statistics: one parsed revenue payload. `kind` is "chat",
// "star" or "gram". Amounts are in the payload's own unit (Stars for
// chat/star revenue, Grams for gram revenue); usdRate converts to USD.
struct RevenueStatistics {
    bool loaded = false;
    std::string kind;  // "chat" | "star" | "gram"
    std::string cryptocurrency;  // chat revenue only ("TON", ...)
    int64_t totalAmount = 0;
    int64_t balanceAmount = 0;
    int64_t availableAmount = 0;
    bool withdrawalEnabled = false;
    int32_t nextWithdrawalIn = 0;  // star revenue only, seconds
    double usdRate = 0.0;
    std::vector<data::StatChart> charts;  // revenue-by-hour/day + revenue
};

// Parse a TDLib chatRevenueStatistics / starRevenueStatistics /
// gramRevenueStatistics object (td_api.tl:11514 / 11593 / 11606).
// Graphs are parsed with profile::parseStatisticalGraph, reusing the
// same JSON field names as the channel/group charts.
RevenueStatistics revenueStatsFromChatRevenue(const Json &stats);
RevenueStatistics revenueStatsFromStarRevenue(const Json &stats);
RevenueStatistics revenueStatsFromGramRevenue(const Json &stats);
// Render revenue through the existing XLSX writer: overview tiles
// (amounts + USD rate) + one sheet per revenue chart.
data::ChatStatistics revenueToChatStatistics(const RevenueStatistics &rev);

// State for the new statistics pages. The old drawStatisticsPane
// keeps its InfoState (owned by info.h, untouched); this state
// carries the additions that had nowhere to live there (hidden-line
// mask, local zoom, selected point, recent-posts page, revenue).
struct StatsPageState {
    int chartIndex = 0;
    int64_t zoomStart = 0;  // footer mini-map range (unix ms, 0 = all)
    int64_t zoomEnd = 0;
    uint64_t hiddenLines = 0;  // filter-chip bitmask for the selected chart
    bool localZoomed = false;
    int64_t localZoomCenterMs = 0;
    int selectedPoint = -1;  // details-popup point index, -1 = none
    int recentPage = 0;  // recent posts: page 0 = first 10, then 30/page
    bool requested = false;
    bool messageRequested = false;
    int64_t messageId = 0;
    RevenueStatistics revenue;
    bool revenueRequested = false;
    std::string xlsxPath;
    std::string xlsxError;
    bool open = false;  // page window (dialog)
};

// Visible line indexes of a chart after applying the hidden-line
// bitmask (filter chips, statistics.md §3 #3).
std::vector<int> visibleLineIndexes(const data::StatChart &chart,
                                    uint64_t hiddenMask);
// Toggle one line's chip. Returns false (and changes nothing) when
// it would hide the last visible line (statistics.md §3 #3).
bool toggleStatLineHidden(uint64_t &hiddenMask, int lineIndex, int lineCount);
// Range min/max of one line over point indexes [lo, hi) via the
// segment tree (statistics.md §4: Y-axis rescales as the footer
// window moves). Empty range -> {0, 0}.
std::pair<int64_t, int64_t> chartRangeMinMax(const data::StatChart &chart,
                                             int lineIndex, size_t lo,
                                             size_t hi);
// Local-zoom window around a point: a centred window `fraction`
// (0..1) of the x range (statistics.md §3 #5). Returns {start, end}
// unix-ms timestamps; empty chart -> {0, 0}.
std::pair<int64_t, int64_t> localZoomWindow(const data::StatChart &chart,
                                            int64_t centerMs,
                                            double fraction);
// Delta vs the previous period, and growth percentage (0 when the
// previous value is 0 / absent).
int64_t statDelta(const data::StatOverviewTile &tile);
double statGrowthPct(const data::StatOverviewTile &tile);
// Ranked-list sorting: `by` is "messages" | "characters" |
// "invitations" | "deletions" | "bans" | "restrictions" (unknown ->
// "messages"). Descending.
std::vector<data::StatRankedRow> sortRankedRows(
    std::vector<data::StatRankedRow> rows, const std::string &by);
// Recent-posts paging (statistics.md §2.2): page 0 returns the
// first 10, later pages 30 each.
std::vector<data::StatRecentPost> recentPostsPage(
    const std::vector<data::StatRecentPost> &posts, int page);

// Revenue / server-zoom / public-forwards requests. These take
// TdClient& directly because ApiWrap has no revenue or
// getStatisticalGraph request (ApiWrap/managers are NOT modified).
// getChatRevenueStatistics (td_api.tl:17726).
int64_t requestChatRevenueStatistics(TdClient &td, int64_t chatId);
// getStarRevenueStatistics (td_api.tl:17958). `owner` is a
// MessageSender object (messageSenderUser / messageSenderChat).
int64_t requestStarRevenueStatistics(TdClient &td, const Json &owner);
// getGramRevenueStatistics (td_api.tl:17971).
int64_t requestGramRevenueStatistics(TdClient &td);
// getStatisticalGraph (td_api.tl:18011) — server zoom by token.
int64_t requestStatisticalGraph(TdClient &td, int64_t chatId,
                                const std::string &token, int64_t x);
// getMessagePublicForwards (td_api.tl:18002).
int64_t requestMessagePublicForwards(TdClient &td, int64_t chatId,
                                     int64_t messageId);

// Fill the state + session with mock channel statistics and mock
// revenue so the parent can wire headless screenshots (mock mode).
void seedMockStatistics(StatsPageState &state, data::Session &session,
                        int64_t chatId);

// Full statistics page with the additions above (filter chips, local
// zoom + Zoom out, details values, Y-range labels, recent-posts
// paging). Data comes from Session::chatStatistics, filled by
// ApiWrap::requestChatStatistics (already wired) or the mock seed.
void drawStatisticsPage(cui_ctx *ui, StatsPageState &state,
                        data::Session &session, ApiWrap &api, int64_t chatId,
                        bool mock);
// Message / story statistics page: the two message charts
// (Interactions, Reactions by emotion) plus the public-forwards
// note. Uses ApiWrap::requestMessageStatistics (already wired);
// the response lands in Session::chatStatistics(chatId).
void drawMessageStatisticsPage(cui_ctx *ui, StatsPageState &state,
                               data::Session &session, ApiWrap &api,
                               int64_t chatId, int64_t messageId, bool mock);
// Revenue (Earn) page: revenue charts + amounts + USD rate, XLSX
// export through the reused writer. `chatId` is 0 for the
// star/gram (own-account) revenue pages.
void drawRevenueStatisticsPage(cui_ctx *ui, StatsPageState &state,
                               TdClient &td, int64_t chatId, bool mock);

}  // namespace telim::info
