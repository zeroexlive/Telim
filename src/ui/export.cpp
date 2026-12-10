// Telim — export/ data export tool implementation.
// Fresh code; behaviour reference only (see export.h).

#include "ui/export.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sys/stat.h>
#include <sys/types.h>

namespace telim::exporter {

namespace {

using telim::Json;

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

bool checkRow(cui_ctx *ui, const char *label, bool *value) {
    return cui_checkbox_ex(ui, label, value, nullptr);
}

bool ensureDir(const std::string &path) {
    if (path.empty()) return false;
    std::string cur;
    size_t i = 0;
    if (path[0] == '/') {
        cur = "/";
        i = 1;
    }
    while (true) {
        size_t slash = path.find('/', i);
        std::string part = path.substr(
            i, slash == std::string::npos ? std::string::npos : slash - i);
        if (!part.empty() && part != ".") {
            if (!cur.empty() && cur.back() != '/') cur += "/";
            cur += part;
            if (::mkdir(cur.c_str(), 0755) != 0 && errno != EEXIST)
                return false;
        }
        if (slash == std::string::npos) break;
        i = slash + 1;
    }
    return true;
}

bool writeFile(const std::string &path, const std::string &content,
               std::string &error) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) {
        error = "Cannot write " + path;
        return false;
    }
    f.write(content.data(), (std::streamsize)content.size());
    if (!f.good()) {
        error = "Failed writing " + path;
        return false;
    }
    return true;
}

std::string jsonList(const std::vector<std::string> &items) {
    std::string out = "[";
    for (size_t i = 0; i < items.size(); i++) {
        if (i) out += ",";
        out += exportJsonString(items[i]);
    }
    out += "]";
    return out;
}

std::string jsonStringList(const std::vector<std::string> &items,
                           const char *about) {
    std::string out = "{\"about\":" + exportJsonString(about) + ",\"list\":";
    out += jsonList(items);
    out += "}";
    return out;
}

std::string htmlMessage(const ExportMessage &m) {
    std::string out = "<div class=\"message\"><div class=\"date\">";
    std::time_t t = (std::time_t)m.date;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv);
    out += buf;
    out += "</div><div class=\"from\">" +
           exportHtmlEscape(m.senderName) + "</div>";
    if (!m.forwardedFrom.empty())
        out += "<div class=\"forwarded\">Forwarded from " +
               exportHtmlEscape(m.forwardedFrom) + "</div>";
    if (m.replyToId != 0)
        out += "<div class=\"reply\">In reply to message " +
               std::to_string(m.replyToId) + "</div>";
    out += "<div class=\"text\">" + exportHtmlEscape(m.text) + "</div>";
    if (!m.mediaKind.empty()) {
        out += "<div class=\"media\">[" + exportHtmlEscape(m.mediaKind) +
               "]";
        if (!m.mediaPath.empty())
            out += " <a href=\"" + exportHtmlEscape(m.mediaPath) + "\">" +
                   exportHtmlEscape(m.mediaPath) + "</a>";
        out += "</div>";
    }
    out += "</div>\n";
    return out;
}

}  // namespace

// ---------------------------------------------------------------- options
ExportOptions defaultExportOptions() { return ExportOptions{}; }

void enforcePublicOnlyMy(ExportOptions &options) {
    options.onlyMyPublicGroups = true;
    options.onlyMyPublicChannels = true;
}

int sizeLimitMbByIndex(int index) {
    if (index <= 0) return 1;
    if (index >= 99) return 4000;
    // The note's ranges, in order (see the UNVERIFIED note in
    // export.h: they yield 94 distinct values, not 100).
    static const int values[] = {
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10,  // 0-9: 1-10 MB by 1
        12, 14, 16, 18, 20, 22, 24, 26, 28, 30,  // 10-19: 12-30 by 2
        35, 40, 45, 50, 55, 60, 65, 70, 75, 80, 85, 90, 95,
        100,  // 20-33: 35-100 by 5
        110, 120, 130, 140, 150, 160, 170, 180, 190, 200, 210, 220,
        230, 240, 250, 260, 270, 280, 290, 300,  // 34-53: 110-300 by 10
        320, 340, 360, 380, 400, 420, 440, 460, 480,
        500,  // 54-63: 320-500 by 20
        550, 600, 650, 700, 750, 800, 850, 900, 950,
        1000,  // 64-73: 550-1000 by 50
        1100, 1200, 1300, 1400, 1500, 1600, 1700, 1800, 1900,
        2000,  // 74-83: 1100-2000 by 100
        2200, 2400, 2600, 2800, 3000, 3200, 3400, 3600, 3800,
        4000,  // 84-93: 2200-4000 by 200
    };
    static const int count = (int)(sizeof(values) / sizeof(values[0]));
    if (index >= count) return 4000;
    return values[index];
}

int sizeLimitIndexByMb(int mb) {
    if (mb <= 1) return 0;
    if (mb >= 4000) return 99;
    for (int i = 0; i < 99; i++)
        if (sizeLimitMbByIndex(i) >= mb) return i;
    return 99;
}

bool anyExportSelected(const ExportOptions &o) {
    return o.personalInfo || o.userpics || o.contacts || o.stories ||
           o.profileMusic || o.personalChats || o.botChats ||
           o.privateGroups || o.privateChannels || o.publicGroups ||
           o.publicChannels || o.sessions || o.otherData;
}

bool exportButtonVisible(const ExportOptions &o, ExportScope scope) {
    if (scope != ExportScope::Full) return true;  // single peer: always
    return anyExportSelected(o);
}

bool mediaBlockVisible(const ExportOptions &o) {
    return o.personalChats || o.botChats || o.privateGroups ||
           o.privateChannels || o.publicGroups || o.publicChannels ||
           o.profileMusic;
}

bool enforceExportRange(int64_t &fromDate, int64_t &tillDate) {
    if (fromDate == 0 || tillDate == 0) return false;
    if (fromDate < tillDate) return false;
    // Inverted range: shift the other end by 10 minutes (export.md
    // §2.3.7). The end the user just picked wins; without that
    // knowledge, shift till forward.
    tillDate = fromDate + 600;
    return true;
}

bool messageInExportRange(int64_t date, int64_t fromDate, int64_t tillDate) {
    if (fromDate != 0 && date < fromDate) return false;
    if (tillDate != 0 && date > tillDate) return false;
    return true;
}

bool messageIncluded(const ExportMessage &m, const ExportOptions &o,
                     const std::string &chatType, bool isPublic) {
    if (!messageInExportRange(m.date, o.fromDate, o.tillDate)) return false;
    // "Only my messages": public groups/channels are always only-my.
    bool onlyMy = false;
    if (chatType == "personal") onlyMy = o.onlyMyPersonal;
    else if (chatType == "bot") onlyMy = o.onlyMyBot;
    else if (chatType == "group") onlyMy = isPublic ? true : o.onlyMyPrivateGroups;
    else if (chatType == "channel")
        onlyMy = isPublic ? true : o.onlyMyPrivateChannels;
    if (onlyMy && !m.mine) return false;
    // Media-type selection + size limit (download filter).
    if (!m.mediaKind.empty()) {
        bool wanted = false;
        if (m.mediaKind == "photo") wanted = o.mediaPhotos;
        else if (m.mediaKind == "video") wanted = o.mediaVideos;
        else if (m.mediaKind == "voice") wanted = o.mediaVoice;
        else if (m.mediaKind == "videoNote") wanted = o.mediaVideoNotes;
        else if (m.mediaKind == "sticker") wanted = o.mediaStickers;
        else if (m.mediaKind == "gif") wanted = o.mediaGifs;
        else if (m.mediaKind == "file") wanted = o.mediaFiles;
        else wanted = true;  // unknown media kind: keep the message
        if (!wanted) return false;
        if (m.mediaSize > 0 &&
            m.mediaSize > (int64_t)o.sizeLimitMb * 1024 * 1024)
            return false;  // over the size limit: skipped, not failed
    }
    return true;
}

// ---------------------------------------------------------------- escaping
std::string exportJsonString(const std::string &s) {
    std::string out;
    Json::appendEscaped(out, s);
    return out;
}

std::string exportHtmlEscape(const std::string &s) {
    std::string out;
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string sanitizeExportFileName(const std::string &name) {
    std::string out;
    for (char c : name) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.')
            out += c;
        else if (c == ' ')
            out += '_';
        // other characters are dropped
    }
    if (out.empty()) out = "chat";
    return out;
}

// ---------------------------------------------------------------- writers
bool writeExportJson(const std::string &path, const ExportData &data,
                     std::string &error) {
    std::string out = "{\n";
    out += "\"about\":" + exportJsonString(data.about) + ",\n";
    if (!data.personalInformation.empty())
        out += "\"personal_information\":" + data.personalInformation +
               ",\n";
    out += "\"profile_pictures\":" + jsonList(data.profilePictures) + ",\n";
    out += "\"stories\":" + jsonList(data.stories) + ",\n";
    out += "\"profile_music\":" + jsonList(data.profileMusic) + ",\n";
    out += "\"contacts\":" +
           jsonStringList(data.contacts, "Your contacts list") + ",\n";
    out += "\"frequent_contacts\":" +
           jsonStringList(data.frequentContacts, "Frequent contacts") +
           ",\n";
    if (!data.otherData.empty())
        out += "\"other_data\":" + exportJsonString(data.otherData) + ",\n";
    out += "\"sessions\":" +
           jsonStringList(data.sessions, "Your active sessions") + ",\n";
    out += "\"web_sessions\":" +
           jsonStringList(data.webSessions, "Your web sessions") + ",\n";
    out += "\"chats\":[";
    for (size_t i = 0; i < data.chats.size(); i++) {
        if (i) out += ",";
        const ExportChat &c = data.chats[i];
        out += "{\"name\":" + exportJsonString(c.name) +
               ",\"type\":" + exportJsonString(c.type) +
               ",\"id\":" + std::to_string(c.id) + ",\"messages\":[";
        for (size_t j = 0; j < c.messages.size(); j++) {
            if (j) out += ",";
            const ExportMessage &m = c.messages[j];
            out += "{\"id\":" + std::to_string(m.id) +
                   ",\"date\":" + std::to_string(m.date) +
                   ",\"from\":" + exportJsonString(m.senderName) +
                   ",\"from_id\":" + std::to_string(m.senderId) +
                   ",\"text\":" + exportJsonString(m.text);
            if (!m.forwardedFrom.empty())
                out += ",\"forwarded_from\":" +
                       exportJsonString(m.forwardedFrom);
            if (m.replyToId != 0)
                out += ",\"reply_to_message_id\":" +
                       std::to_string(m.replyToId);
            if (!m.mediaKind.empty()) {
                out += ",\"media_type\":" + exportJsonString(m.mediaKind);
                if (!m.mediaPath.empty())
                    out += ",\"file\":" + exportJsonString(m.mediaPath);
            }
            out += "}";
        }
        out += "]}";
    }
    out += "],\n";
    out += "\"left_chats\":{\"about\":\"Chats you left\",\"list\":[";
    for (size_t i = 0; i < data.leftChats.size(); i++) {
        if (i) out += ",";
        out += "{\"name\":" + exportJsonString(data.leftChats[i].name) +
               ",\"type\":" + exportJsonString(data.leftChats[i].type) +
               ",\"id\":" + std::to_string(data.leftChats[i].id) +
               ",\"messages\":[]}";
    }
    out += "]}\n}\n";
    return writeFile(path, out, error);
}

bool writeExportHtml(const std::string &dir, const ExportData &data,
                     std::string &error) {
    if (!ensureDir(dir)) {
        error = "Cannot create directory " + dir;
        return false;
    }
    if (!ensureDir(dir + "/chats")) {
        error = "Cannot create directory " + dir + "/chats";
        return false;
    }
    // export_results.html at the root (export.md §4).
    std::string index =
        "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
        "<title>Exported Telegram data</title></head><body>\n"
        "<h1>Exported Telegram data</h1>\n";
    index += "<p>" + exportHtmlEscape(data.about) + "</p>\n";
    index += "<h2>Chats</h2>\n<ul>\n";
    for (const ExportChat &c : data.chats) {
        std::string safe = sanitizeExportFileName(c.name);
        index += "<li><a href=\"chats/" + safe +
                 "/messages.html\">" + exportHtmlEscape(c.name) + "</a> (" +
                 std::to_string(c.messages.size()) + " messages)</li>\n";
    }
    index += "</ul>\n</body></html>\n";
    if (!writeFile(dir + "/export_results.html", index, error)) return false;
    // One messages.html per chat under chats/ (export.md §4).
    for (const ExportChat &c : data.chats) {
        std::string safe = sanitizeExportFileName(c.name);
        std::string chatDir = dir + "/chats/" + safe;
        if (!ensureDir(chatDir)) {
            error = "Cannot create directory " + chatDir;
            return false;
        }
        std::string page =
            "<!DOCTYPE html>\n<html><head><meta charset=\"utf-8\">"
            "<title>" +
            exportHtmlEscape(c.name) + "</title></head><body>\n<h1>" +
            exportHtmlEscape(c.name) + "</h1>\n";
        for (const ExportMessage &m : c.messages) page += htmlMessage(m);
        page += "</body></html>\n";
        if (!writeFile(chatDir + "/messages.html", page, error))
            return false;
    }
    return true;
}

std::string exportOutputDir(const ExportOptions &options,
                            const std::string &defaultDownloadDir) {
    if (!options.path.empty()) return options.path;
    std::string dir = defaultDownloadDir;
    if (!dir.empty() && dir.back() != '/') dir += "/";
    dir += "Telegram Desktop";
    return dir;
}

// ---------------------------------------------------------------- run state
const char *exportStepLabel(ExportStep step) {
    switch (step) {
        case ExportStep::Initializing: return "Initializing...";
        case ExportStep::DialogsList: return "Processing chats...";
        case ExportStep::PersonalInfo: return "Account information";
        case ExportStep::Userpics: return "Profile photos";
        case ExportStep::Stories: return "Story archive";
        case ExportStep::ProfileMusic: return "Music on Profiles";
        case ExportStep::Contacts: return "Contacts list";
        case ExportStep::Sessions: return "Active sessions";
        case ExportStep::OtherData: return "Miscellaneous data";
        case ExportStep::Dialogs: return "Chats";
        case ExportStep::Topic: return "Topic";
        case ExportStep::Finished: return "Data export completed.";
        case ExportStep::Cancelled: return "Export cancelled.";
        case ExportStep::Error: return "Export failed.";
    }
    return "";
}

namespace {
// Step order for a full export (export.md §4). Single-chat runs
// start at Dialogs; single-topic runs at Topic.
const ExportStep kFullOrder[] = {
    ExportStep::Initializing, ExportStep::DialogsList,
    ExportStep::PersonalInfo, ExportStep::Userpics,
    ExportStep::Stories, ExportStep::ProfileMusic,
    ExportStep::Contacts, ExportStep::Sessions,
    ExportStep::OtherData, ExportStep::Dialogs,
    ExportStep::Finished};
}  // namespace

float ExportRunState::progress() const {
    if (step == ExportStep::Finished) return 1.0f;
    if (step == ExportStep::Cancelled || step == ExportStep::Error)
        return 0.0f;
    int total = (int)(sizeof(kFullOrder) / sizeof(kFullOrder[0]));
    int idx = 0;
    for (int i = 0; i < total; i++)
        if (kFullOrder[i] == step) idx = i;
    float base = (float)idx / (float)(total - 1);
    if (step == ExportStep::Dialogs && totalChats > 0)
        base += ((float)doneChats / (float)totalChats) /
                (float)(total - 1);
    if (step == ExportStep::Dialogs && currentChatTotal > 0)
        base += ((float)currentChatDone / (float)currentChatTotal) /
                (float)(total - 1) / (float)std::max(1, totalChats);
    return std::max(0.0f, std::min(1.0f, base));
}

bool ExportRunState::skipFileVisible(int64_t now) const {
    // The "Skip this file" link appears 5 s after a file download
    // starts (export.md §2.4, kShowSkipFileTimeout = 5 s).
    return running && !currentFile.empty() && fileDownloadStartedAt != 0 &&
           now - fileDownloadStartedAt >= 5;
}

bool advanceExportStep(ExportRunState &run) {
    if (run.step == ExportStep::Finished ||
        run.step == ExportStep::Cancelled || run.step == ExportStep::Error)
        return false;
    int total = (int)(sizeof(kFullOrder) / sizeof(kFullOrder[0]));
    for (int i = 0; i < total - 1; i++) {
        if (kFullOrder[i] == run.step) {
            run.step = kFullOrder[i + 1];
            if (run.step == ExportStep::Finished) run.running = false;
            return true;
        }
    }
    return false;
}

void cancelExportRun(ExportRunState &run) {
    run.running = false;
    run.step = ExportStep::Cancelled;
    // Partial output stays on disk (export.md §4: no cleanup in the
    // stop path).
}

void skipExportFile(ExportRunState &run) {
    run.skipRequested = true;
    run.currentFile.clear();
    run.fileDoneBytes = 0;
    run.fileTotalBytes = 0;
}

// ---------------------------------------------------------------- requests
int64_t requestChatHistory(TdClient &td, int64_t chatId,
                           int64_t fromMessageId, int32_t offset,
                           int32_t limit, bool onlyLocal) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getChatHistory"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("from_message_id", Json::makeInt(fromMessageId));
    r.set("offset", Json::makeInt(offset));
    r.set("limit", Json::makeInt(limit));
    r.set("only_local", Json::makeBool(onlyLocal));
    return td.send(r);
}

int64_t requestExportContacts(TdClient &td) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getContacts"));
    return td.send(r);
}

int64_t requestExportSessions(TdClient &td) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getActiveSessions"));
    return td.send(r);
}

int64_t requestChatMessageByDate(TdClient &td, int64_t chatId, int32_t date) {
    Json r = Json::makeObj();
    r.set("@type", Json::makeStr("getChatMessageByDate"));
    r.set("chat_id", Json::makeInt(chatId));
    r.set("date", Json::makeInt(date));
    return td.send(r);
}

// ---------------------------------------------------------------- dates
bool parseExportDate(const std::string &text, int64_t &out) {
    if (text.size() != 10 || text[4] != '-' || text[7] != '-') return false;
    auto digits = [&](size_t pos, size_t n) {
        for (size_t i = pos; i < pos + n; i++)
            if (!std::isdigit((unsigned char)text[i])) return -1;
        return std::atoi(text.substr(pos, n).c_str());
    };
    int year = digits(0, 4);
    int month = digits(5, 2);
    int day = digits(8, 2);
    if (year < 2013 || month < 1 || month > 12 || day < 1 || day > 31)
        return false;
    std::tm tmv{};
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_isdst = -1;
    std::time_t t = std::mktime(&tmv);
    if (t == (std::time_t)-1) return false;
    out = (int64_t)t;
    return exportDateInRange(out);
}

bool exportDateInRange(int64_t date) {
    // 2013-08-01 .. today (export.md §2.3.7).
    // NOTE: tm_isdst must be -1 here, matching parseExportDate: with the
    // default 0 (standard time) mktime disagrees with parseExportDate on
    // dates inside a DST period (e.g. 2013-08-01 in Asia/Tehran, then on
    // DST), and the earliest allowed date is wrongly rejected.
    std::tm tmv{};
    tmv.tm_year = 2013 - 1900;
    tmv.tm_mon = 7;
    tmv.tm_mday = 1;
    tmv.tm_isdst = -1;
    std::time_t minDate = std::mktime(&tmv);
    std::time_t now = std::time(nullptr);
    return date >= (int64_t)minDate && date <= (int64_t)now;
}

// ---------------------------------------------------------------- state + UI
void seedMockExport(ExportState &state) {
    state = ExportState{};
    state.scope = ExportScope::SingleChat;
    state.options.singleChatId = -2;
    state.options.singleChatTitle = "Alice";
    ExportMessage m1;
    m1.id = 101;
    m1.date = 1765238400;
    m1.senderId = 7;
    m1.senderName = "Alice";
    m1.text = "Hello from the mock export.";
    ExportMessage m2;
    m2.id = 102;
    m2.date = 1765238460;
    m2.senderId = 0;
    m2.senderName = "Me";
    m2.text = "A photo message.";
    m2.mine = true;
    m2.mediaKind = "photo";
    m2.mediaPath = "photos/photo_102.jpg";
    m2.mediaSize = 1024 * 512;
    ExportChat chat;
    chat.id = -2;
    chat.name = "Alice";
    chat.type = "personal";
    chat.messages = {m1, m2};
    state.run.totalChats = 1;
    state.run.currentChat = "Alice";
    state.run.currentChatTotal = 2;
    state.run.totalFiles = 1;
    state.run.totalBytes = m2.mediaSize;
    (void)state;
}

void drawExportPanel(cui_ctx *ui, ExportState &state,
                     data::Session &session, TdClient &td, bool mock) {
    (void)session;
    (void)td;
    if (!state.open) return;
    // The panel is a dialog, not in-flow content — in flow it landed
    // below the window edge and the options were clipped.
    const char *title = state.scope == ExportScope::Full
                            ? "Export Your Data"
                        : state.scope == ExportScope::SingleTopic
                            ? "Topic export settings"
                            : "Chat export settings";
    bool open = state.open;
    cui_dialog_opts dopts{};
    dopts.width = 720;
    if (!cui_dialog_begin(ui, title, &open, &dopts)) {
        state.open = false;
        return;
    }
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_scroll_opts so{};
    so.id = "export-panel";
    so.width = CUI_FILL;
    so.height = CUI_PX(560);
    cui_scroll_begin(ui, &so);
    enforcePublicOnlyMy(state.options);
    ExportOptions &o = state.options;
    // TODO(P3): takeout has no TDLib equivalent — product decision
    // needed before building it. This export reads history directly
    // via getChatHistory: no server delay, no device notification.
    note(ui, "Takeout note: Telegram Desktop exports through a server "
             "takeout session; TDLib has no takeout API, so Telim "
             "exports by reading history directly (getChatHistory). "
             "There is no security delay and no device notification. "
             "Takeout itself is pending a product decision (TODO(P3)).");

    if (state.showProgress) {
        // Progress screen (export.md §2.4).
        cui_heading(ui, "Exporting your data", 3);
        note(ui, "You can close this window now. Please don't quit "
                 "Telegram until the data export is completed.");
        std::time_t now = std::time(nullptr);
        if (state.run.skipFileVisible((int64_t)now) &&
            actionRow(ui, "Skip this file", false))
            skipExportFile(state.run);
        cui_label(ui, exportStepLabel(state.run.step));
        cui_progress_ex(ui, state.run.progress(), nullptr);
        if (!state.run.currentChat.empty()) {
            std::string row = state.run.currentChat + " — " +
                              std::to_string(state.run.currentChatDone) +
                              " / " +
                              std::to_string(state.run.currentChatTotal);
            cui_text_ex(ui, row.c_str(), nullptr);
        }
        if (!state.run.currentFile.empty()) {
            std::string row = state.run.currentFile + " — " +
                              std::to_string(state.run.fileDoneBytes) +
                              " of " +
                              std::to_string(state.run.fileTotalBytes) +
                              " bytes";
            cui_text_ex(ui, row.c_str(), nullptr);
        }
        if (state.run.step == ExportStep::Finished) {
            std::string done = "Data export completed. Total files: " +
                               std::to_string(state.run.totalFiles) +
                               ", Total size: " +
                               std::to_string(state.run.totalBytes) +
                               " bytes";
            cui_text_ex(ui, done.c_str(), nullptr);
            if (actionRow(ui, "Show my data", true))
                note(ui, ("Output folder: " + state.lastOutputPath).c_str());
            cui_scroll_end(ui);
            cui_dialog_end(ui);
            return;
        }
        if (state.run.step == ExportStep::Cancelled) {
            note(ui, "Export stopped. Partial files stay on disk.");
            if (actionRow(ui, "Back to settings", false)) {
                state.showProgress = false;
                state.run = ExportRunState{};
            }
            cui_scroll_end(ui);
            cui_dialog_end(ui);
            return;
        }
        if (state.confirmStop) {
            cui_label(ui, "Are you sure you want to stop exporting your "
                          "data? If you do, you'll need to start over.");
            if (actionRow(ui, "Stop", true)) {
                cancelExportRun(state.run);
                state.confirmStop = false;
            }
            if (actionRow(ui, "Cancel", false)) state.confirmStop = false;
            cui_scroll_end(ui);
            cui_dialog_end(ui);
            return;
        }
        if (state.run.running && actionRow(ui, "Stop", false))
            state.confirmStop = true;
        cui_scroll_end(ui);
        cui_dialog_end(ui);
        return;
    }

    // Settings screen (export.md §2.3).
    if (state.scope == ExportScope::Full) {
        cui_label(ui, "Account data");
        bool accountInfo = o.personalInfo;
        if (checkRow(ui, "Account information", &accountInfo)) {
            o.personalInfo = accountInfo;
            o.userpics = accountInfo;  // one checkbox, two flags
        }
        note(ui, "Your chosen display name, username, phone number and "
                 "profile photos.");
        checkRow(ui, "Contacts list", &o.contacts);
        checkRow(ui, "Story archive", &o.stories);
        note(ui, "All stories you posted from Telegram mobile apps.");
        checkRow(ui, "Music on Profiles", &o.profileMusic);
        cui_separator(ui);
        cui_label(ui, "Chat export settings");
        checkRow(ui, "Personal chats", &o.personalChats);
        checkRow(ui, "Bot chats", &o.botChats);
        checkRow(ui, "Private groups", &o.privateGroups);
        if (o.privateGroups)
            checkRow(ui, "  Only my messages", &o.onlyMyPrivateGroups);
        checkRow(ui, "Private channels", &o.privateChannels);
        if (o.privateChannels)
            checkRow(ui, "  Only my messages", &o.onlyMyPrivateChannels);
        checkRow(ui, "Public groups", &o.publicGroups);
        if (o.publicGroups)
            note(ui, "  Only my messages (forced on for public groups)");
        checkRow(ui, "Public channels", &o.publicChannels);
        if (o.publicChannels)
            note(ui, "  Only my messages (forced on for public channels)");
    } else {
        cui_label(ui, state.options.singleChatTitle.empty()
                           ? "Chat export"
                           : state.options.singleChatTitle.c_str());
        // Format + From:/to: limits line (export.md §2.3.7).
        const char *formats[] = {"Human-readable HTML",
                                 "Machine-readable JSON", "Both"};
        int fmt = (int)o.format;
        if (cui_select_ex(ui, "export-format", formats, 3, &fmt, nullptr))
            o.format = (ExportFormat)fmt;
        cui_input_opts io{};
        io.label = "From (YYYY-MM-DD, empty = oldest message)";
        if (cui_input_ex(ui, "export-from", state.fromBuf,
                         sizeof state.fromBuf, &io)) {
            int64_t d = 0;
            if (state.fromBuf[0] == '\0')
                o.fromDate = 0;
            else if (parseExportDate(state.fromBuf, d))
                o.fromDate = d;
        }
        io.label = "To (YYYY-MM-DD, empty = present)";
        if (cui_input_ex(ui, "export-till", state.tillBuf,
                         sizeof state.tillBuf, &io)) {
            int64_t d = 0;
            if (state.tillBuf[0] == '\0')
                o.tillDate = 0;
            else if (parseExportDate(state.tillBuf, d))
                o.tillDate = d;
        }
        enforceExportRange(o.fromDate, o.tillDate);
    }
    if (mediaBlockVisible(o)) {
        cui_separator(ui);
        cui_label(ui, "Media export settings");
        checkRow(ui, "Photos", &o.mediaPhotos);
        checkRow(ui, "Videos", &o.mediaVideos);
        checkRow(ui, "Voice messages", &o.mediaVoice);
        checkRow(ui, "Video messages", &o.mediaVideoNotes);
        checkRow(ui, "Stickers", &o.mediaStickers);
        checkRow(ui, "GIFs", &o.mediaGifs);
        checkRow(ui, "Files", &o.mediaFiles);
        // Size-limit slider (export.md §2.3.4): 0..99 -> 1..4000 MB.
        float slider = (float)o.sizeLimitIndex;
        if (cui_slider_ex(ui, "Size limit", &slider, 0, 99, nullptr)) {
            o.sizeLimitIndex = (int)(slider + 0.5f);
            o.sizeLimitMb = sizeLimitMbByIndex(o.sizeLimitIndex);
        }
        std::string limitLabel =
            "Size limit: " + std::to_string(o.sizeLimitMb) + " MB";
        cui_secondary(ui, limitLabel.c_str());
    }
    if (state.scope == ExportScope::Full) {
        cui_separator(ui);
        cui_label(ui, "Other");
        checkRow(ui, "Active sessions", &o.sessions);
        checkRow(ui, "Miscellaneous data", &o.otherData);
        cui_separator(ui);
        cui_label(ui, "Location and format");
        cui_input_opts io{};
        io.label = "Download path (empty = default download folder)";
        if (cui_input_ex(ui, "export-path", state.pathBuf,
                         sizeof state.pathBuf, &io))
            o.path = state.pathBuf;
        const char *formats[] = {"Human-readable HTML",
                                 "Machine-readable JSON", "Both"};
        int fmt = (int)o.format;
        if (cui_select_ex(ui, "export-format", formats, 3, &fmt, nullptr))
            o.format = (ExportFormat)fmt;
    }
    cui_separator(ui);
    if (exportButtonVisible(o, state.scope)) {
        if (actionRow(ui, "Export", true)) {
            state.showProgress = true;
            state.run = ExportRunState{};
            state.run.running = true;
            state.run.step = ExportStep::Initializing;
            state.run.totalChats =
                state.scope == ExportScope::Full ? 0 : 1;
            const char *home = std::getenv("HOME");
            std::string dl = home ? std::string(home) + "/Downloads"
                                  : "/tmp";
            state.lastOutputPath = exportOutputDir(o, dl);
            if (!mock) {
                // Live run: the parent drives getChatHistory /
                // getContacts / getActiveSessions through the request
                // helpers and advances the run state as pages land.
                (void)requestChatHistory;
            }
        }
    }
    if (actionRow(ui, "Cancel", false)) {
        state.showProgress = false;
        state.run = ExportRunState{};
    }
    if (!state.lastError.empty())
        note(ui, ("Error: " + state.lastError).c_str());
    cui_scroll_end(ui);
    cui_dialog_end(ui);
}

}  // namespace telim::exporter
