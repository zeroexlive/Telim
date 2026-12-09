// Telim — statistics/ pane + XLSX export implementation.
// Fresh code; behaviour reference only (see info_stats.h).

#include "ui/info_stats.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <vector>

#include "data/profile.h"

namespace telim::info {

namespace {

using telim::data::Session;

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

// Format a unix-ms timestamp as "YYYY-MM-DD HH:00" (hour bucket).
std::string formatHour(int64_t ms) {
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:00", &tmv);
    return buf;
}

// Format a unix-ms timestamp as "YYYY-MM-DD" (range labels).
std::string dateStr(int64_t ms) {
    std::time_t t = (std::time_t)(ms / 1000);
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &tmv);
    return buf;
}

// ---------------------------------------------------------------- XLSX
// Minimal stored-ZIP OpenXML writer (no compression). The writer is
// pure logic and is covered by tests/test_profiles_settings.cpp.

uint32_t crc32Of(const std::string &data) {
    static uint32_t table[256];
    static bool ready = false;
    if (!ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : (c >> 1);
            table[i] = c;
        }
        ready = true;
    }
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char ch : data) crc = table[(crc ^ ch) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void put16(std::string &out, uint16_t v) {
    out += (char)(v & 0xFF);
    out += (char)((v >> 8) & 0xFF);
}

void put32(std::string &out, uint32_t v) {
    out += (char)(v & 0xFF);
    out += (char)((v >> 8) & 0xFF);
    out += (char)((v >> 16) & 0xFF);
    out += (char)((v >> 24) & 0xFF);
}

std::string xmlEscape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string colName(int col) {  // 0-based -> A, B, ..., AA, ...
    std::string out;
    col++;
    while (col > 0) {
        col--;
        out = (char)('A' + col % 26) + out;
        col /= 26;
    }
    return out;
}

std::string cellRef(int row, int col) {
    return colName(col) + std::to_string(row + 1);
}

std::string inlineStrCell(int row, int col, const std::string &value) {
    return "<c r=\"" + cellRef(row, col) +
           "\" t=\"inlineStr\"><is><t>" + xmlEscape(value) +
           "</t></is></c>";
}

std::string numCell(int row, int col, int64_t value) {
    return "<c r=\"" + cellRef(row, col) + "\"><v>" +
           std::to_string(value) + "</v></c>";
}

// Sheet names: max 31 chars, no [ ] : * ? / \ characters.
std::string sheetName(const std::string &title) {
    std::string out;
    for (char c : title) {
        if (c == '[' || c == ']' || c == ':' || c == '*' || c == '?' ||
            c == '/' || c == '\\')
            out += ' ';
        else
            out += c;
    }
    if (out.size() > 31) out = out.substr(0, 31);
    if (out.empty()) out = "Sheet";
    return out;
}

std::string buildSheetXml(const std::vector<std::string> &rows) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<worksheet xmlns=\"http://schemas.openxmlformats.org/"
        "spreadsheetml/2006/main\"><sheetData>";
    for (const std::string &row : rows) xml += "<row>" + row + "</row>";
    xml += "</sheetData></worksheet>";
    return xml;
}

struct ZipEntry {
    std::string name;
    std::string data;
};

bool writeStoredZip(const std::string &path,
                    const std::vector<ZipEntry> &entries,
                    std::string &error) {
    std::string out;
    struct Central {
        std::string name;
        uint32_t crc, size, offset;
    };
    std::vector<Central> centrals;
    for (const ZipEntry &e : entries) {
        uint32_t offset = (uint32_t)out.size();
        uint32_t crc = crc32Of(e.data);
        uint32_t size = (uint32_t)e.data.size();
        put32(out, 0x04034b50);
        put16(out, 20);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, crc);
        put32(out, size);
        put32(out, size);
        put16(out, (uint16_t)e.name.size());
        put16(out, 0);
        out += e.name;
        out += e.data;
        centrals.push_back({e.name, crc, size, offset});
    }
    uint32_t centralOffset = (uint32_t)out.size();
    for (const Central &c : centrals) {
        put32(out, 0x02014b50);
        put16(out, 20);
        put16(out, 20);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, c.crc);
        put32(out, c.size);
        put32(out, c.size);
        put16(out, (uint16_t)c.name.size());
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put16(out, 0);
        put32(out, 0);
        put32(out, c.offset);
        out += c.name;
    }
    uint32_t centralSize = (uint32_t)out.size() - centralOffset;
    put32(out, 0x06054b50);
    put16(out, 0);
    put16(out, 0);
    put16(out, (uint16_t)centrals.size());
    put16(out, (uint16_t)centrals.size());
    put32(out, centralSize);
    put32(out, centralOffset);
    put16(out, 0);
    std::ofstream f(path, std::ios::binary);
    if (!f) {
        error = "Cannot write " + path;
        return false;
    }
    f.write(out.data(), (std::streamsize)out.size());
    return f.good();
}

}  // namespace

std::string statisticsXlsxName(const std::string &chatTitle) {
    std::string name = chatTitle.empty() ? "Chat" : chatTitle;
    return name + " statistics.xlsx";
}

bool writeStatisticsXlsx(const std::string &path, const std::string &title,
                         const data::ChatStatistics &stats,
                         std::string &error) {
    // Sheets: Overview + one per chart (statistics.md §4.3).
    std::vector<std::pair<std::string, std::string>> sheets;  // name, xml
    {
        std::vector<std::string> rows;
        rows.push_back(inlineStrCell(0, 0, "Metric") +
                       inlineStrCell(0, 1, "Value") +
                       inlineStrCell(0, 2, "Previous"));
        int r = 1;
        for (const data::StatOverviewTile &t : stats.overview) {
            rows.push_back(inlineStrCell(r, 0, t.name) +
                           numCell(r, 1, t.value) +
                           numCell(r, 2, t.previous));
            r++;
        }
        sheets.emplace_back("Overview", buildSheetXml(rows));
    }
    for (const data::StatChart &chart : stats.charts) {
        std::vector<std::string> rows;
        std::string header = inlineStrCell(0, 0, "Date");
        for (size_t i = 0; i < chart.lineNames.size(); i++)
            header += inlineStrCell(0, (int)i + 1, chart.lineNames[i]);
        rows.push_back(header);
        size_t points = chart.x.size();
        for (size_t i = 0; i < points; i++) {
            std::string row = inlineStrCell((int)i + 1, 0, formatHour(chart.x[i]));
            for (size_t l = 0; l < chart.lineValues.size(); l++) {
                int64_t v = i < chart.lineValues[l].size()
                                ? chart.lineValues[l][i]
                                : 0;
                row += numCell((int)i + 1, (int)l + 1, v);
            }
            rows.push_back(row);
        }
        sheets.emplace_back(sheetName(chart.title), buildSheetXml(rows));
    }

    std::vector<ZipEntry> entries;
    entries.push_back({"[Content_Types].xml",
                       "<?xml version=\"1.0\" encoding=\"UTF-8\" "
                       "standalone=\"yes\"?>\n<Types xmlns=\"http://"
                       "schemas.openxmlformats.org/package/2006/"
                       "content-types\"><Default Extension=\"rels\" "
                       "ContentType=\"application/vnd.openxmlformats-"
                       "package.relationships+xml\"/><Default Extension="
                       "\"xml\" ContentType=\"application/xml\"/>"
                       "<Override PartName=\"/xl/workbook.xml\" "
                       "ContentType=\"application/vnd.openxmlformats-"
                       "officedocument.spreadsheetml.sheet.main+xml\"/>"
                       "<Override PartName=\"/xl/styles.xml\" "
                       "ContentType=\"application/vnd.openxmlformats-"
                       "officedocument.spreadsheetml.styles+xml\"/>"});
    // Add the per-sheet overrides.
    std::string &ct = entries.back().data;
    for (size_t i = 0; i < sheets.size(); i++) {
        ct += "<Override PartName=\"/xl/worksheets/sheet" +
              std::to_string(i + 1) +
              ".xml\" ContentType=\"application/vnd.openxmlformats-"
              "officedocument.spreadsheetml.worksheet+xml\"/>";
    }
    ct += "</Types>";
    entries.push_back({"_rels/.rels",
                       "<?xml version=\"1.0\" encoding=\"UTF-8\" "
                       "standalone=\"yes\"?>\n<Relationships xmlns=\"http://"
                       "schemas.openxmlformats.org/package/2006/"
                       "relationships\"><Relationship Id=\"rId1\" Type="
                       "\"http://schemas.openxmlformats.org/officeDocument/"
                       "2006/relationships/officeDocument\" Target=\"xl/"
                       "workbook.xml\"/></Relationships>"});
    std::string wb =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<workbook xmlns=\"http://schemas.openxmlformats.org/"
        "spreadsheetml/2006/main\" xmlns:r=\"http://schemas."
        "openxmlformats.org/officeDocument/2006/relationships\">"
        "<sheets>";
    for (size_t i = 0; i < sheets.size(); i++) {
        wb += "<sheet name=\"" + xmlEscape(sheets[i].first) +
              "\" sheetId=\"" + std::to_string(i + 1) + "\" r:id=\"rId" +
              std::to_string(i + 2) + "\"/>";
    }
    wb += "</sheets></workbook>";
    entries.push_back({"xl/workbook.xml", wb});
    std::string rels =
        "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
        "<Relationships xmlns=\"http://schemas.openxmlformats.org/"
        "package/2006/relationships\">";
    for (size_t i = 0; i < sheets.size(); i++) {
        rels += "<Relationship Id=\"rId" + std::to_string(i + 2) +
                "\" Type=\"http://schemas.openxmlformats.org/"
                "officeDocument/2006/relationships/worksheet\" Target="
                "\"worksheets/sheet" +
                std::to_string(i + 1) + ".xml\"/>";
    }
    rels += "<Relationship Id=\"rId1\" Type=\"http://schemas."
            "openxmlformats.org/officeDocument/2006/relationships/"
            "styles\" Target=\"styles.xml\"/></Relationships>";
    entries.push_back({"xl/_rels/workbook.xml.rels", rels});
    entries.push_back({"xl/styles.xml",
                       "<?xml version=\"1.0\" encoding=\"UTF-8\" "
                       "standalone=\"yes\"?>\n<styleSheet xmlns=\"http://"
                       "schemas.openxmlformats.org/spreadsheetml/2006/"
                       "main\"><fonts count=\"1\"><font><sz val=\"11\"/>"
                       "</font></fonts><fills count=\"1\"><fill><patternFill "
                       "patternType=\"none\"/></fill></fills><borders count="
                       "\"1\"><border/></borders><cellStyleXfs count=\"1\">"
                       "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" "
                       "borderId=\"0\"/></cellStyleXfs><cellXfs count=\"1\">"
                       "<xf numFmtId=\"0\" fontId=\"0\" fillId=\"0\" "
                       "borderId=\"0\"/></cellXfs></styleSheet>"});
    for (size_t i = 0; i < sheets.size(); i++) {
        entries.push_back({"xl/worksheets/sheet" + std::to_string(i + 1) +
                               ".xml",
                           sheets[i].second});
    }
    (void)title;
    return writeStoredZip(path, entries, error);
}

// ---------------------------------------------------------------- pane
void drawStatisticsPane(cui_ctx *ui, InfoState &state, Session &session,
                        ApiWrap &api, int64_t chatId, bool mock) {
    const data::Chat *chat = session.chat(chatId);
    std::string title = chat ? "Statistics — " + chat->title : "Statistics";
    cui_heading(ui, title.c_str(), 2);
    if (!state.statsRequested) {
        state.statsRequested = true;
        if (!mock) (void)api.requestChatStatistics(chatId);
    }
    const data::ChatStatistics *stats = session.chatStatistics(chatId);
    if (!stats || !stats->loaded) {
        note(ui, "No statistics loaded. Statistics arrive from "
                 "getChatStatistics when live.");
        return;
    }
    if (!stats->period.empty()) cui_secondary(ui, stats->period.c_str());

    // Overview tiles: value + delta vs previous.
    cui_label(ui, "Overview");
    for (const data::StatOverviewTile &t : stats->overview) {
        std::string line = t.name + ": " + std::to_string(t.value);
        if (t.previous != 0) {
            int64_t delta = t.value - t.previous;
            line += " (" + std::string(delta >= 0 ? "+" : "") +
                    std::to_string(delta) + " vs previous)";
        }
        cui_text_ex(ui, line.c_str(), nullptr);
    }

    // Charts (statistics.md §4: chart 200px, line width 2px).
    if (!stats->charts.empty()) {
        cui_separator(ui);
        cui_label(ui, "Charts");
        std::vector<const char *> names;
        for (const data::StatChart &c : stats->charts)
            names.push_back(c.title.c_str());
        if (cui_select_ex(ui, "stats-chart", names.data(),
                          (int)names.size(), &state.statsChart, nullptr))
            (void)0;
        const data::StatChart &chart = stats->charts
            [std::min(state.statsChart, (int)stats->charts.size() - 1)];
        // Footer mini-map range selector (statistics.md §4.3): a range
        // slider over the x range; no date-range picker. The slider
        // itself is 0..1, so the zoom window is shown as dates below.
        if (!chart.x.empty()) {
            float lo = 0.0f, hi = 1.0f;
            if (cui_range_slider(ui, "Range", &lo, &hi, 0, 1)) {
                state.statsZoomStart =
                    chart.x.front() +
                    (int64_t)(lo * (chart.x.back() - chart.x.front()));
                state.statsZoomEnd =
                    chart.x.front() +
                    (int64_t)(hi * (chart.x.back() - chart.x.front()));
            }
            int64_t from = state.statsZoomStart > 0 ? state.statsZoomStart
                                                    : chart.x.front();
            int64_t to = state.statsZoomEnd > 0 ? state.statsZoomEnd
                                                : chart.x.back();
            cui_text_ex(ui, (dateStr(from) + " – " + dateStr(to)).c_str(),
                        nullptr);
        }
        // Convert to float series, honouring the zoom window.
        size_t startIdx = 0, endIdx = chart.x.size();
        if (state.statsZoomStart > 0 && state.statsZoomEnd > 0) {
            for (size_t i = 0; i < chart.x.size(); i++) {
                if (chart.x[i] < state.statsZoomStart) startIdx = i + 1;
                if (chart.x[i] <= state.statsZoomEnd) endIdx = i + 1;
            }
        }
        std::vector<std::vector<float>> seriesData;
        std::vector<cui_series> series;
        for (size_t l = 0; l < chart.lineValues.size(); l++) {
            std::vector<float> vals;
            for (size_t i = startIdx; i < endIdx && i < chart.lineValues[l].size(); i++)
                vals.push_back((float)chart.lineValues[l][i]);
            seriesData.push_back(vals);
            cui_series s{};
            s.name = l < chart.lineNames.size() ? chart.lineNames[l].c_str()
                                                 : "";
            s.values = seriesData.back().data();
            s.count = (int)seriesData.back().size();
            series.push_back(s);
        }
        if (!series.empty()) {
            cui_chart_opts co{};
            co.height = 200;
            if (chart.kind == "bar" || chart.kind == "stacked-bar") {
                co.stacked = chart.kind == "stacked-bar";
                cui_bar_chart_ex(ui, "stats-chart-view", series.data(),
                                 (int)series.size(), &co);
            } else {
                cui_line_chart_ex(ui, "stats-chart-view", series.data(),
                                  (int)series.size(), &co);
            }
        }
        if (!chart.zoomToken.empty())
            note(ui, "Server zoom available for this chart "
                     "(getStatisticalGraph).");
    }

    // Ranked lists.
    for (const auto &ranked : stats->ranked) {
        cui_separator(ui);
        cui_label(ui, ranked.first.c_str());
        for (const data::StatRankedRow &row : ranked.second) {
            std::string line = row.name + " — " +
                               std::to_string(row.messages) + " messages";
            if (row.invitations > 0)
                line += ", " + std::to_string(row.invitations) + " invites";
            cui_text_ex(ui, line.c_str(), nullptr);
        }
    }

    // Recent posts (10 first, then 30/page — statistics.md §2.4).
    if (!stats->recentPosts.empty()) {
        cui_separator(ui);
        cui_label(ui, "Recent posts");
        for (const data::StatRecentPost &post : stats->recentPosts) {
            std::string line = post.preview + " — " +
                               std::to_string(post.views) + " views";
            cui_text_ex(ui, line.c_str(), nullptr);
        }
        if (stats->recentPostsHasMore)
            note(ui, "More posts available (30 per page) — the next "
                     "page loads from getChatStatistics when live.");
    }

    cui_separator(ui);
    if (actionRow(ui, "Export statistics (.xlsx)", true)) {
        const char *home = std::getenv("HOME");
        std::string dir = home ? home : "/tmp";
        dir += "/Downloads";
        std::string path = dir + "/" +
                           statisticsXlsxName(chat ? chat->title : "Chat");
        std::string error;
        if (writeStatisticsXlsx(path, chat ? chat->title : "Chat", *stats,
                                error)) {
            state.xlsxPath = path;
            state.xlsxError.clear();
        } else {
            state.xlsxPath.clear();
            state.xlsxError = error;
        }
    }
    if (!state.xlsxPath.empty())
        note(ui, ("Exported to " + state.xlsxPath).c_str());
    if (!state.xlsxError.empty())
        note(ui, ("Export failed: " + state.xlsxError).c_str());
}

// ---------------------------------------------------------------- features
// tranche additions (see info_stats.h: reused vs added). The chart
// card below is the shared renderer for the new pages; the old
// drawStatisticsPane above is left untouched so info.cpp keeps
// working unchanged.

namespace {

using telim::profile::SegmentTree;

int64_t jsonInt(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asInt() : 0;
}

// A StarAmount / plain-amount value: either a bare number, or an
// object with nanostar_amount / amount (starAmount, td_api.tl).
int64_t amountValue(const Json &v) {
    if (v.isObject()) {
        const Json *nano = v.find("nanostar_amount");
        if (nano) return nano->asInt();
        const Json *amount = v.find("amount");
        if (amount) return amount->asInt();
        return 0;
    }
    return v.asInt();
}

std::pair<size_t, size_t> visibleRange(const data::StatChart &chart,
                                       const StatsPageState &state) {
    size_t start = 0, end = chart.x.size();
    int64_t from = state.zoomStart, to = state.zoomEnd;
    if (state.localZoomed && state.localZoomCenterMs != 0) {
        auto w = localZoomWindow(chart, state.localZoomCenterMs, 0.25);
        from = w.first;
        to = w.second;
    }
    if (from > 0 && to > 0 && !chart.x.empty()) {
        start = chart.x.size();
        end = 0;
        for (size_t i = 0; i < chart.x.size(); i++) {
            if (chart.x[i] >= from && start == chart.x.size()) start = i;
            if (chart.x[i] <= to) end = i + 1;
        }
        if (start == chart.x.size()) start = 0;
        if (end < start) end = start;
    }
    return {start, end};
}

// One chart card (statistics.md §2.3/§3): header, filter chips,
// chart area, footer range, local zoom, details values.
void drawStatChartCard(cui_ctx *ui, StatsPageState &state,
                       const data::StatChart &chart) {
    cui_heading(ui, chart.title.c_str(), 3);
    if (!chart.x.empty()) {
        std::string range = dateStr(chart.x.front()) + " – " +
                            dateStr(chart.x.back());
        cui_secondary(ui, range.c_str());
    }
    // Filter chips (statistics.md §3 #3): one toggle per line; the
    // last visible line cannot be turned off.
    std::vector<int> visible = visibleLineIndexes(chart, state.hiddenLines);
    for (size_t l = 0; l < chart.lineNames.size(); l++) {
        bool on = std::find(visible.begin(), visible.end(), (int)l) !=
                  visible.end();
        std::string label = std::string(on ? "✓ " : "○ ") + chart.lineNames[l];
        if (actionRow(ui, label.c_str(), false)) {
            if (!toggleStatLineHidden(state.hiddenLines, (int)l,
                                      (int)chart.lineNames.size()))
                note(ui, "The last visible line cannot be hidden.");
            // Recompute after the toggle for the Y-range labels below.
            visible = visibleLineIndexes(chart, state.hiddenLines);
        }
    }
    // Footer mini-map range selector (reused from the old pane: a
    // range slider over the x range; no date-range picker).
    if (!chart.x.empty()) {
        float lo = 0.0f, hi = 1.0f;
        if (cui_range_slider(ui, "Range", &lo, &hi, 0, 1)) {
            state.zoomStart = chart.x.front() +
                              (int64_t)(lo * (chart.x.back() -
                                              chart.x.front()));
            state.zoomEnd = chart.x.front() +
                            (int64_t)(hi * (chart.x.back() -
                                            chart.x.front()));
            state.localZoomed = false;
        }
    }
    auto range = visibleRange(chart, state);
    // Y-axis range labels from the segment tree (statistics.md §4):
    // the Y-axis rescales to the visible lines over the window.
    for (int l : visible) {
        if (l >= (int)chart.lineValues.size()) continue;
        auto mm = chartRangeMinMax(chart, l, range.first, range.second);
        std::string y = chart.lineNames[(size_t)l] + " range: " +
                        std::to_string(mm.first) + " – " +
                        std::to_string(mm.second);
        note(ui, y.c_str());
    }
    std::vector<std::vector<float>> seriesData;
    std::vector<cui_series> series;
    for (int l : visible) {
        if (l >= (int)chart.lineValues.size()) continue;
        std::vector<float> vals;
        for (size_t i = range.first;
             i < range.second && i < chart.lineValues[(size_t)l].size();
             i++)
            vals.push_back((float)chart.lineValues[(size_t)l][i]);
        seriesData.push_back(vals);
        cui_series s{};
        s.name = chart.lineNames[(size_t)l].c_str();
        s.values = seriesData.back().data();
        s.count = (int)seriesData.back().size();
        series.push_back(s);
    }
    if (!series.empty()) {
        cui_chart_opts co{};
        co.height = 200;  // statistics.style statisticsChartHeight
        if (chart.kind == "bar" || chart.kind == "stacked-bar") {
            co.stacked = chart.kind == "stacked-bar";
            cui_bar_chart_ex(ui, "stats-page-chart-view", series.data(),
                             (int)series.size(), &co);
        } else {
            cui_line_chart_ex(ui, "stats-page-chart-view", series.data(),
                              (int)series.size(), &co);
        }
    }
    // Details values at a selected point (statistics.md §2.4: the
    // hover/tap popup — CUI has no hover, so Telim selects the point
    // with a slider and shows the same per-line values).
    if (!chart.x.empty()) {
        float point = state.selectedPoint < 0
                          ? 0.0f
                          : (float)state.selectedPoint;
        if (cui_slider_ex(ui, "Point", &point, 0,
                          (float)(chart.x.size() - 1), nullptr)) {
            state.selectedPoint = (int)(point + 0.5f);
            state.selectedPoint = std::max(
                0, std::min((int)chart.x.size() - 1, state.selectedPoint));
        }
        if (state.selectedPoint >= 0 &&
            state.selectedPoint < (int)chart.x.size()) {
            size_t p = (size_t)state.selectedPoint;
            std::string header = dateStr(chart.x[p]) + ":";
            cui_label(ui, header.c_str());
            for (int l : visible) {
                if (l >= (int)chart.lineValues.size()) continue;
                int64_t v = p < chart.lineValues[(size_t)l].size()
                                ? chart.lineValues[(size_t)l][p]
                                : 0;
                std::string row = chart.lineNames[(size_t)l] + ": " +
                                  std::to_string(v);
                cui_text_ex(ui, row.c_str(), nullptr);
            }
        }
    }
    // Local zoom (statistics.md §3 #5-6): narrow the window around
    // the selected point; "Zoom out" restores the pre-zoom range.
    if (!state.localZoomed) {
        if (actionRow(ui, "Zoom in on selected point", false) &&
            state.selectedPoint >= 0 &&
            state.selectedPoint < (int)chart.x.size()) {
            state.localZoomCenterMs = chart.x[(size_t)state.selectedPoint];
            state.localZoomed = true;
        }
    } else {
        if (actionRow(ui, "Zoom out", false)) state.localZoomed = false;
    }
    // Server zoom (statistics.md §4): available when the chart
    // carries a zoomToken; the request goes through
    // getStatisticalGraph (requestStatisticalGraph below).
    if (!chart.zoomToken.empty())
        note(ui, "Server zoom available for this chart "
                 "(getStatisticalGraph).");
}

void drawOverviewTiles(cui_ctx *ui, const data::ChatStatistics &stats) {
    cui_label(ui, "Overview");
    for (const data::StatOverviewTile &t : stats.overview) {
        std::string line = t.name + ": " + std::to_string(t.value);
        int64_t delta = statDelta(t);
        double pct = statGrowthPct(t);
        if (t.previous != 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, " (%+lld, %+.1f%% vs previous)",
                          (long long)delta, pct);
            line += buf;
        }
        cui_text_ex(ui, line.c_str(), nullptr);
    }
}

bool exportStatsXlsx(cui_ctx *ui, StatsPageState &state,
                     const data::Chat *chat,
                     const data::ChatStatistics &stats) {
    if (!actionRow(ui, "Export statistics (.xlsx)", true)) return false;
    const char *home = std::getenv("HOME");
    std::string dir = home ? home : "/tmp";
    dir += "/Downloads";
    std::string path = dir + "/" +
                       statisticsXlsxName(chat ? chat->title : "Chat");
    std::string error;
    if (writeStatisticsXlsx(path, chat ? chat->title : "Chat", stats,
                            error)) {
        state.xlsxPath = path;
        state.xlsxError.clear();
    } else {
        state.xlsxPath.clear();
        state.xlsxError = error;
    }
    return true;
}

void drawChartSelector(cui_ctx *ui, StatsPageState &state,
                       const data::ChatStatistics &stats) {
    if (stats.charts.empty()) return;
    std::vector<const char *> names;
    for (const data::StatChart &c : stats.charts)
        names.push_back(c.title.c_str());
    int idx = state.chartIndex;
    if (cui_select_ex(ui, "stats-page-chart", names.data(),
                      (int)names.size(), &idx, nullptr)) {
        state.chartIndex = idx;
        state.hiddenLines = 0;  // chips are per-chart
        state.selectedPoint = -1;
        state.localZoomed = false;
    }
    const data::StatChart &chart = stats.charts[std::min(
        state.chartIndex, (int)stats.charts.size() - 1)];
    drawStatChartCard(ui, state, chart);
}

}  // namespace

std::vector<int> visibleLineIndexes(const data::StatChart &chart,
                                    uint64_t hiddenMask) {
    std::vector<int> out;
    for (size_t i = 0; i < chart.lineNames.size(); i++)
        if ((hiddenMask & (1ull << i)) == 0) out.push_back((int)i);
    if (out.empty() && !chart.lineNames.empty()) out.push_back(0);
    return out;
}

bool toggleStatLineHidden(uint64_t &hiddenMask, int lineIndex,
                          int lineCount) {
    if (lineIndex < 0 || lineIndex >= lineCount || lineCount <= 0)
        return false;
    uint64_t bit = 1ull << lineIndex;
    if ((hiddenMask & bit) == 0) {
        // Hiding: refuse when it would hide the last visible line.
        int visible = 0;
        for (int i = 0; i < lineCount; i++)
            if ((hiddenMask & (1ull << i)) == 0) visible++;
        if (visible <= 1) return false;
        hiddenMask |= bit;
    } else {
        hiddenMask &= ~bit;
    }
    return true;
}

std::pair<int64_t, int64_t> chartRangeMinMax(const data::StatChart &chart,
                                             int lineIndex, size_t lo,
                                             size_t hi) {
    if (lineIndex < 0 || lineIndex >= (int)chart.lineValues.size() ||
        lo >= hi)
        return {0, 0};
    const std::vector<int64_t> &values = chart.lineValues[(size_t)lineIndex];
    SegmentTree tree(values);
    if (hi > values.size()) hi = values.size();
    if (lo >= hi) return {0, 0};
    return tree.rangeMinMax((int)lo, (int)hi - 1);
}

std::pair<int64_t, int64_t> localZoomWindow(const data::StatChart &chart,
                                            int64_t centerMs,
                                            double fraction) {
    if (chart.x.empty() || fraction <= 0.0 || fraction >= 1.0)
        return {0, 0};
    int64_t span = chart.x.back() - chart.x.front();
    int64_t half = (int64_t)(span * fraction / 2.0);
    int64_t start = std::max(chart.x.front(), centerMs - half);
    int64_t end = std::min(chart.x.back(), centerMs + half);
    if (end <= start) return {0, 0};
    return {start, end};
}

int64_t statDelta(const data::StatOverviewTile &tile) {
    return tile.value - tile.previous;
}

double statGrowthPct(const data::StatOverviewTile &tile) {
    if (tile.previous == 0) return 0.0;
    return 100.0 * (double)(tile.value - tile.previous) /
           (double)tile.previous;
}

std::vector<data::StatRankedRow> sortRankedRows(
    std::vector<data::StatRankedRow> rows, const std::string &by) {
    auto key = [&](const data::StatRankedRow &r) {
        if (by == "characters") return r.characters;
        if (by == "invitations") return r.invitations;
        if (by == "deletions") return r.deletions;
        if (by == "bans") return r.bans;
        if (by == "restrictions") return r.restrictions;
        return r.messages;
    };
    std::sort(rows.begin(), rows.end(),
              [&](const data::StatRankedRow &a,
                  const data::StatRankedRow &b) { return key(a) > key(b); });
    return rows;
}

std::vector<data::StatRecentPost> recentPostsPage(
    const std::vector<data::StatRecentPost> &posts, int page) {
    if (page < 0) page = 0;
    size_t start = page == 0 ? 0 : 10 + (size_t)(page - 1) * 30;
    size_t count = page == 0 ? 10 : 30;
    if (start >= posts.size()) return {};
    size_t end = std::min(posts.size(), start + count);
    return std::vector<data::StatRecentPost>(posts.begin() + (long)start,
                                             posts.begin() + (long)end);
}

// ---------------------------------------------------------------- revenue
RevenueStatistics revenueStatsFromChatRevenue(const Json &stats) {
    RevenueStatistics rev;
    rev.loaded = true;
    rev.kind = "chat";
    const Json *amount = stats.find("revenue_amount");
    if (amount) {
        const Json *crypto = amount->find("cryptocurrency");
        rev.cryptocurrency = crypto ? crypto->asString() : "";
        rev.totalAmount = jsonInt(*amount, "total_amount");
        rev.balanceAmount = jsonInt(*amount, "balance_amount");
        rev.availableAmount = jsonInt(*amount, "available_amount");
        const Json *we = amount->find("withdrawal_enabled");
        rev.withdrawalEnabled = we ? we->asBool(false) : false;
    }
    rev.usdRate = stats.find("usd_rate") ? stats.find("usd_rate")->asDouble()
                                         : 0.0;
    const char *fields[2] = {"revenue_by_hour_graph", "revenue_graph"};
    const char *titles[2] = {"Revenue by hour", "Revenue"};
    for (int i = 0; i < 2; i++) {
        const Json *g = stats.find(fields[i]);
        if (!g) continue;
        data::StatChart chart;
        if (telim::profile::parseStatisticalGraph(*g, titles[i], chart))
            rev.charts.push_back(std::move(chart));
    }
    return rev;
}

RevenueStatistics revenueStatsFromStarRevenue(const Json &stats) {
    RevenueStatistics rev;
    rev.loaded = true;
    rev.kind = "star";
    const Json *status = stats.find("status");
    if (status) {
        const Json *total = status->find("total_amount");
        if (total) rev.totalAmount = amountValue(*total);
        const Json *bal = status->find("current_amount");
        if (bal) rev.balanceAmount = amountValue(*bal);
        const Json *avail = status->find("available_amount");
        if (avail) rev.availableAmount = amountValue(*avail);
        const Json *we = status->find("withdrawal_enabled");
        rev.withdrawalEnabled = we ? we->asBool(false) : false;
        rev.nextWithdrawalIn = (int32_t)jsonInt(*status, "next_withdrawal_in");
    }
    rev.usdRate = stats.find("usd_rate") ? stats.find("usd_rate")->asDouble()
                                         : 0.0;
    const Json *g = stats.find("revenue_by_day_graph");
    if (g) {
        data::StatChart chart;
        if (telim::profile::parseStatisticalGraph(*g, "Revenue by day",
                                                  chart))
            rev.charts.push_back(std::move(chart));
    }
    return rev;
}

RevenueStatistics revenueStatsFromGramRevenue(const Json &stats) {
    RevenueStatistics rev;
    rev.loaded = true;
    rev.kind = "gram";
    const Json *status = stats.find("status");
    if (status) {
        rev.totalAmount = jsonInt(*status, "total_amount");
        rev.balanceAmount = jsonInt(*status, "balance_amount");
        rev.availableAmount = jsonInt(*status, "available_amount");
        const Json *we = status->find("withdrawal_enabled");
        rev.withdrawalEnabled = we ? we->asBool(false) : false;
    }
    rev.usdRate = stats.find("usd_rate") ? stats.find("usd_rate")->asDouble()
                                         : 0.0;
    const Json *g = stats.find("revenue_by_day_graph");
    if (g) {
        data::StatChart chart;
        if (telim::profile::parseStatisticalGraph(*g, "Revenue by day",
                                                  chart))
            rev.charts.push_back(std::move(chart));
    }
    return rev;
}

data::ChatStatistics revenueToChatStatistics(const RevenueStatistics &rev) {
    data::ChatStatistics out;
    out.loaded = rev.loaded;
    out.overview = {{"Total revenue", rev.totalAmount, 0},
                    {"Balance", rev.balanceAmount, 0},
                    {"Available", rev.availableAmount, 0}};
    out.charts = rev.charts;
    return out;
}

// ---------------------------------------------------------------- requests
int64_t requestChatRevenueStatistics(TdClient &td, int64_t chatId) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getChatRevenueStatistics"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("is_dark", Json::makeBool(false));
    return td.send(r);
}

int64_t requestStarRevenueStatistics(TdClient &td, const Json &owner) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getStarRevenueStatistics"));
    r.set("owner_id", owner);
    r.set("is_dark", Json::makeBool(false));
    return td.send(r);
}

int64_t requestGramRevenueStatistics(TdClient &td) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getGramRevenueStatistics"));
    r.set("is_dark", Json::makeBool(false));
    return td.send(r);
}

int64_t requestStatisticalGraph(TdClient &td, int64_t chatId,
                                const std::string &token, int64_t x) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getStatisticalGraph"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("token", Json::makeStr(token));
    r.set("x", Json::makeInt(x));
    return td.send(r);
}

int64_t requestMessagePublicForwards(TdClient &td, int64_t chatId,
                                     int64_t messageId) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getMessagePublicForwards"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("message_id", Json::makeInt(messageId));
    r.set("offset", Json::makeStr(""));
    r.set("limit", Json::makeInt(100));
    return td.send(r);
}

// ---------------------------------------------------------------- mock seed
void seedMockStatistics(StatsPageState &state, data::Session &session,
                        int64_t chatId) {
    state = StatsPageState{};
    data::ChatStatistics stats;
    stats.loaded = true;
    stats.period = "Last 30 days";
    stats.overview = {{"Members", 1200, 1150},
                      {"Mean views", 840, 800},
                      {"Mean shares", 42, 40}};
    data::StatChart members;
    members.title = "Member count";
    members.kind = "line";
    members.lineNames = {"Members"};
    members.x = {1764028800000LL, 1764115200000LL, 1764201600000LL,
                 1764288000000LL};
    members.lineValues = {{1180, 1190, 1200, 1200}};
    members.zoomToken = "mock-zoom-token";
    stats.charts.push_back(members);
    data::StatChart views;
    views.title = "View count by hour";
    views.kind = "bar";
    views.lineNames = {"Views"};
    views.x = {1764028800000LL, 1764032400000LL, 1764036000000LL};
    views.lineValues = {{120, 340, 210}};
    stats.charts.push_back(views);
    data::StatChart langs;
    langs.title = "Language";
    langs.kind = "double-line";
    langs.lineNames = {"English", "Persian"};
    langs.x = {1764028800000LL, 1764115200000LL, 1764201600000LL};
    langs.lineValues = {{600, 620, 640}, {200, 210, 205}};
    stats.charts.push_back(langs);
    std::vector<data::StatRankedRow> senders;
    for (int i = 0; i < 3; i++) {
        data::StatRankedRow row;
        row.peerId = 100 + i;
        row.name = "Sender " + std::to_string(i + 1);
        row.messages = 120 - i * 30;
        row.characters = 4000 - i * 1000;
        row.invitations = i;
        senders.push_back(row);
    }
    stats.ranked.push_back({"Members", senders});
    for (int i = 0; i < 12; i++) {
        data::StatRecentPost post;
        post.messageId = 1000 + i;
        post.preview = "Recent post " + std::to_string(i + 1);
        post.views = 800 - i * 10;
        post.forwards = 5 + i;
        post.reactions = 20 + i;
        stats.recentPosts.push_back(post);
    }
    stats.recentPostsHasMore = true;
    session.setChatStatistics(chatId, stats);
    // Mock revenue (chat kind).
    state.revenue.loaded = true;
    state.revenue.kind = "chat";
    state.revenue.cryptocurrency = "TON";
    state.revenue.totalAmount = 5000;
    state.revenue.balanceAmount = 3000;
    state.revenue.availableAmount = 2000;
    state.revenue.withdrawalEnabled = true;
    state.revenue.usdRate = 5.25;
    data::StatChart revChart;
    revChart.title = "Revenue";
    revChart.kind = "line";
    revChart.lineNames = {"Revenue"};
    revChart.x = {1764028800000LL, 1764115200000LL, 1764201600000LL};
    revChart.lineValues = {{100, 150, 130}};
    state.revenue.charts.push_back(revChart);
}

// ---------------------------------------------------------------- new pages
void drawStatisticsPage(cui_ctx *ui, StatsPageState &state,
                        data::Session &session, ApiWrap &api, int64_t chatId,
                        bool mock) {
    if (!state.open) return;
    // The page is a dialog, not in-flow content — in flow it landed
    // below the window edge and only the heading was visible.
    const data::Chat *chat = session.chat(chatId);
    std::string title = chat ? "Statistics — " + chat->title : "Statistics";
    bool open = state.open;
    cui_dialog_opts dopts{};
    dopts.width = 720;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) {
        state.open = false;
        return;
    }
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_scroll_opts so{};
    so.id = "stats-page";
    so.width = CUI_FILL;
    so.height = CUI_PX(600);
    cui_scroll_begin(ui, &so);
    cui_heading(ui, title.c_str(), 2);
    if (!state.requested) {
        state.requested = true;
        if (!mock) (void)api.requestChatStatistics(chatId);
    }
    const data::ChatStatistics *stats = session.chatStatistics(chatId);
    if (!stats || !stats->loaded) {
        note(ui, "No statistics loaded. Statistics arrive from "
                 "getChatStatistics when live.");
        cui_scroll_end(ui);
        cui_dialog_end(ui);
        return;
    }
    if (!stats->period.empty()) cui_secondary(ui, stats->period.c_str());
    drawOverviewTiles(ui, *stats);
    if (!stats->charts.empty()) {
        cui_separator(ui);
        drawChartSelector(ui, state, *stats);
    }
    for (const auto &ranked : stats->ranked) {
        cui_separator(ui);
        cui_label(ui, ranked.first.c_str());
        for (const data::StatRankedRow &row :
             sortRankedRows(ranked.second, "messages")) {
            std::string line = row.name + " — " +
                               std::to_string(row.messages) + " messages";
            if (row.invitations > 0)
                line += ", " + std::to_string(row.invitations) + " invites";
            cui_text_ex(ui, line.c_str(), nullptr);
        }
    }
    if (!stats->recentPosts.empty()) {
        cui_separator(ui);
        cui_label(ui, "Recent posts");
        for (const data::StatRecentPost &post :
             recentPostsPage(stats->recentPosts, state.recentPage)) {
            std::string line = post.preview + " — " +
                               std::to_string(post.views) + " views, " +
                               std::to_string(post.forwards) + " shares, " +
                               std::to_string(post.reactions) + " reactions";
            cui_text_ex(ui, line.c_str(), nullptr);
        }
        // "Show more" loads the next page (30 per page after the
        // first 10 — statistics.md §2.2).
        size_t shown = state.recentPage == 0
                           ? 10
                           : 10 + (size_t)state.recentPage * 30;
        if (shown < stats->recentPosts.size() ||
            stats->recentPostsHasMore) {
            if (actionRow(ui, "Show more", false)) state.recentPage++;
        }
    }
    cui_separator(ui);
    exportStatsXlsx(ui, state, chat, *stats);
    if (!state.xlsxPath.empty())
        note(ui, ("Exported to " + state.xlsxPath).c_str());
    if (!state.xlsxError.empty())
        note(ui, ("Export failed: " + state.xlsxError).c_str());
    cui_scroll_end(ui);
    cui_dialog_end(ui);
}

void drawMessageStatisticsPage(cui_ctx *ui, StatsPageState &state,
                               data::Session &session, ApiWrap &api,
                               int64_t chatId, int64_t messageId, bool mock) {
    if (!state.open) return;
    bool open = state.open;
    cui_dialog_opts dopts{};
    dopts.width = 720;
    if (!cui_dialog_begin(ui, "Message statistics", &open, &dopts)) {
        state.open = false;
        return;
    }
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_scroll_opts so{};
    so.id = "stats-msg-page";
    so.width = CUI_FILL;
    so.height = CUI_PX(600);
    cui_scroll_begin(ui, &so);
    cui_heading(ui, "Message statistics", 2);
    if (!state.messageRequested) {
        state.messageRequested = true;
        state.messageId = messageId;
        if (!mock) (void)api.requestMessageStatistics(chatId, messageId);
    }
    const data::ChatStatistics *stats = session.chatStatistics(chatId);
    if (!stats || !stats->loaded || stats->charts.empty()) {
        note(ui, "No message statistics loaded. They arrive from "
                 "getMessageStatistics when live.");
        cui_scroll_end(ui);
        cui_dialog_end(ui);
        return;
    }
    drawChartSelector(ui, state, *stats);
    cui_separator(ui);
    note(ui, "Public forwards of this message are listed via "
             "getMessagePublicForwards (td_api.tl:18002); story "
             "forwards via getStoryPublicForwards (td_api.tl:15613).");
    cui_separator(ui);
    exportStatsXlsx(ui, state, session.chat(chatId), *stats);
    if (!state.xlsxPath.empty())
        note(ui, ("Exported to " + state.xlsxPath).c_str());
    if (!state.xlsxError.empty())
        note(ui, ("Export failed: " + state.xlsxError).c_str());
    cui_scroll_end(ui);
    cui_dialog_end(ui);
}

void drawRevenueStatisticsPage(cui_ctx *ui, StatsPageState &state,
                               TdClient &td, int64_t chatId, bool mock) {
    if (!state.open) return;
    bool open = state.open;
    cui_dialog_opts dopts{};
    dopts.width = 720;
    if (!cui_dialog_begin(ui, "Revenue statistics", &open, &dopts)) {
        state.open = false;
        return;
    }
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_scroll_opts so{};
    so.id = "stats-rev-page";
    so.width = CUI_FILL;
    so.height = CUI_PX(600);
    cui_scroll_begin(ui, &so);
    cui_heading(ui, "Revenue statistics", 2);
    if (!state.revenueRequested) {
        state.revenueRequested = true;
        if (!mock) {
            if (chatId != 0)
                (void)requestChatRevenueStatistics(td, chatId);
            else
                note(ui, "Star / Gram revenue is requested with "
                         "getStarRevenueStatistics / "
                         "getGramRevenueStatistics (owner = the account).");
        }
    }
    const RevenueStatistics &rev = state.revenue;
    if (!rev.loaded) {
        note(ui, "No revenue statistics loaded. They arrive from "
                 "getChatRevenueStatistics / getStarRevenueStatistics / "
                 "getGramRevenueStatistics when live.");
        cui_scroll_end(ui);
        cui_dialog_end(ui);
        return;
    }
    cui_label(ui, "Overview");
    std::string total = "Total revenue: " + std::to_string(rev.totalAmount) +
                        (rev.kind == "gram" ? " Grams" : " Stars");
    cui_text_ex(ui, total.c_str(), nullptr);
    std::string balance = "Balance: " + std::to_string(rev.balanceAmount) +
                          " — Available: " +
                          std::to_string(rev.availableAmount);
    cui_text_ex(ui, balance.c_str(), nullptr);
    if (rev.usdRate != 0.0) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "USD rate: %.4f", rev.usdRate);
        cui_text_ex(ui, buf, nullptr);
    }
    if (!rev.withdrawalEnabled)
        note(ui, "Withdrawal is not enabled for this revenue.");
    if (rev.nextWithdrawalIn > 0) {
        std::string next = "Next withdrawal in " +
                           std::to_string(rev.nextWithdrawalIn) + "s";
        note(ui, next.c_str());
    }
    if (!rev.charts.empty()) {
        cui_separator(ui);
        data::ChatStatistics asStats = revenueToChatStatistics(rev);
        drawChartSelector(ui, state, asStats);
        cui_separator(ui);
        if (actionRow(ui, "Export revenue statistics (.xlsx)", true)) {
            const char *home = std::getenv("HOME");
            std::string dir = home ? home : "/tmp";
            dir += "/Downloads";
            std::string path = dir + "/" + statisticsXlsxName("Revenue");
            std::string error;
            if (writeStatisticsXlsx(path, "Revenue", asStats, error)) {
                state.xlsxPath = path;
                state.xlsxError.clear();
            } else {
                state.xlsxPath.clear();
                state.xlsxError = error;
            }
        }
        if (!state.xlsxPath.empty())
            note(ui, ("Exported to " + state.xlsxPath).c_str());
        if (!state.xlsxError.empty())
            note(ui, ("Export failed: " + state.xlsxError).c_str());
    }
    cui_scroll_end(ui);
    cui_dialog_end(ui);
}

}  // namespace telim::info
