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

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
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

}  // namespace telim::info
