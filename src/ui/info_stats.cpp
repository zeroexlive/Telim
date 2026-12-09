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

}  // namespace telim::info
