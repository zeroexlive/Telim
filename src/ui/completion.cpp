// Telim — P2/P3 completion (worker A). See completion.h for the spec
// and the TDLib verification notes. Fresh code on CUI v1.5.0; no
// tdesktop code.

#include "ui/completion.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace telim::completion {

namespace {

// --- small text helpers (local; chat_helpers' fold helpers are not
// exported, and this module must not reach into its internals) --------
char foldChar(char c) {
    return (char)std::tolower((unsigned char)c);
}

// First case-insensitive byte offset of needle in hay, or npos.
size_t findFolded(const std::string &hay, const std::string &needle) {
    if (needle.empty() || hay.size() < needle.size()) return std::string::npos;
    for (size_t i = 0; i + needle.size() <= hay.size(); i++) {
        bool ok = true;
        for (size_t j = 0; j < needle.size(); j++) {
            if (foldChar(hay[i + j]) != foldChar(needle[j])) {
                ok = false;
                break;
            }
        }
        if (ok) return i;
    }
    return std::string::npos;
}

// Back off from a UTF-8 continuation byte so a snippet cut never
// splits a multi-byte character.
size_t utf8Start(const std::string &s, size_t pos) {
    while (pos > 0 && pos < s.size() &&
           ((unsigned char)s[pos] & 0xC0) == 0x80)
        pos--;
    return pos;
}

size_t utf8End(const std::string &s, size_t pos) {
    while (pos < s.size() && ((unsigned char)s[pos] & 0xC0) == 0x80)
        pos++;
    return pos;
}

std::string messageTextOf(const data::Message &m) {
    if (!m.text.empty()) return m.text;
    return m.media.caption;
}

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch())
        .count();
}

void text(cui_ctx *ui, const char *s, cui_font font, float size,
          cui_color color, bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

std::string baseName(const std::string &path) {
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string lowerExt(const std::string &path) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot + 1);
    for (char &c : ext) c = foldChar(c);
    return ext;
}

}  // namespace

// ------------------------------------------------------------ in-chat search

std::vector<ChatSearchMatch> searchMessageText(int64_t messageId,
                                               const std::string &text,
                                               const std::string &query) {
    std::vector<ChatSearchMatch> out;
    if (query.empty() || text.empty()) return out;
    size_t at = findFolded(text, query);
    if (at == std::string::npos) return out;
    // Snippet: ~40 bytes of context each side, cut on UTF-8 boundaries.
    size_t start = at > 40 ? utf8Start(text, at - 40) : 0;
    size_t end = std::min(text.size(), at + query.size() + 40);
    end = utf8End(text, end);
    ChatSearchMatch m;
    m.messageId = messageId;
    m.snippet = text.substr(start, end - start);
    m.matchAt = at - start;
    m.matchLen = query.size();
    out.push_back(std::move(m));
    return out;
}

std::vector<ChatSearchMatch> searchInWindow(const data::Chat &chat,
                                            const std::string &query) {
    std::vector<ChatSearchMatch> out;
    if (query.empty()) return out;
    // Newest first (the order searchChatMessages returns).
    for (auto it = chat.messages.rbegin(); it != chat.messages.rend(); ++it) {
        std::vector<ChatSearchMatch> hits =
            searchMessageText(it->id, messageTextOf(*it), query);
        out.insert(out.end(), hits.begin(), hits.end());
    }
    return out;
}

int searchNext(ChatSearchState &state) {
    if (state.results.empty()) {
        state.selected = -1;
        return -1;
    }
    state.selected = (state.selected + 1) % (int)state.results.size();
    return state.selected;
}

int searchPrev(ChatSearchState &state) {
    if (state.results.empty()) {
        state.selected = -1;
        return -1;
    }
    if (state.selected <= 0)
        state.selected = (int)state.results.size() - 1;
    else
        state.selected--;
    return state.selected;
}

int64_t searchCurrentMessageId(const ChatSearchState &state) {
    if (state.selected < 0 ||
        state.selected >= (int)state.results.size())
        return 0;
    return state.results[(size_t)state.selected].messageId;
}

std::string searchPositionLabel(const ChatSearchState &state) {
    if (!state.active || state.results.empty() || state.selected < 0)
        return "";
    return std::to_string(state.selected + 1) + " of " +
           std::to_string(state.results.size());
}

int64_t requestChatSearch(ApiWrap &api, ChatSearchState &state,
                          int64_t chatId) {
    std::string query = state.query;
    if (query.empty() || chatId == 0) return 0;
    state.lastRequestedQuery = query;
    int64_t extra = api.searchChatMessages(chatId, query,
                                           "searchMessagesFilterEmpty", 0, 50);
    state.pendingExtra = extra;
    return extra;
}

bool applyChatSearchResponse(ChatSearchState &state,
                             const data::Session &session,
                             const Json &frame) {
    if (state.pendingExtra == 0) return false;
    const Json *extra = frame.find("@extra");
    if (!extra || extra->asInt() != state.pendingExtra) return false;
    std::string t = frame.tdType();
    if (t == "error") {
        // Live search failed: keep any window matches, drop the
        // pending flag so a retry can be issued.
        state.pendingExtra = 0;
        state.live = false;
        return true;
    }
    if (t != "foundChatMessages") return false;
    (void)session;
    // The user may have typed a new query while this request was in
    // flight: only apply results for the query that is still current.
    if (state.lastRequestedQuery != state.query) {
        state.pendingExtra = 0;
        return true;
    }
    std::vector<ChatSearchMatch> results;
    const Json *msgs = frame.find("messages");
    if (msgs && msgs->isArray()) {
        // messageFromTl is the Session's own parser (data::Session is
        // non-const there, so parse the two fields we need directly
        // instead of mutating the session from a router).
        for (const Json &mj : msgs->arr) {
            int64_t id = 0;
            if (const Json *v = mj.find("id")) id = v->asInt();
            if (id == 0) continue;
            std::string text;
            const Json *content = mj.find("content");
            if (content) {
                const Json *txt = content->find("text");
                if (txt) {
                    const Json *s = txt->find("text");
                    if (s) text = s->asString();
                }
                if (text.empty()) {
                    const Json *cap = content->find("caption");
                    if (cap) {
                        const Json *s = cap->find("text");
                        if (s) text = s->asString();
                    }
                }
            }
            std::vector<ChatSearchMatch> hits =
                searchMessageText(id, text, state.query);
            results.insert(results.end(), hits.begin(), hits.end());
        }
    }
    state.results = std::move(results);
    state.selected = state.results.empty() ? -1 : 0;
    state.live = true;
    state.pendingExtra = 0;
    return true;
}

// ------------------------------------------------------------ jump-to-message

bool requestJump(int64_t &jumpToMessageId, int64_t &highlightMessageId,
                 int64_t targetMessageId) {
    if (targetMessageId == 0) return false;
    jumpToMessageId = targetMessageId;
    highlightMessageId = targetMessageId;
    return true;
}

// ----------------------------------------------------------------- reactions

const std::vector<std::string> &quickReactions() {
    static const std::vector<std::string> reactions = {
        "\xE2\x9D\xA4",  // ❤
        "\xF0\x9F\x91\x8D",  // 👍
        "\xF0\x9F\x91\x8E",  // 👎
        "\xF0\x9F\x98\x82",  // 😂
        "\xF0\x9F\x94\xA5",  // 🔥
        "\xF0\x9F\x98\xAE",  // 😮
        "\xF0\x9F\x98\xA2",  // 😢
        "\xF0\x9F\x99\x8F",  // 🙏
    };
    return reactions;
}

Json reactionTypeJson(const std::string &emoji) {
    Json r = obj("reactionTypeEmoji");
    r.set("emoji", Json::makeStr(emoji));
    return r;
}

std::vector<std::string> toggleReactionList(
    const std::vector<std::string> &mineEmoji, const std::string &emoji) {
    std::vector<std::string> out = mineEmoji;
    auto it = std::find(out.begin(), out.end(), emoji);
    if (it != out.end())
        out.erase(it);
    else
        out.push_back(emoji);
    return out;
}

std::string drawReactionPicker(cui_ctx *ui, ReactionPickerState &state) {
    std::string chosen;
    if (!ui || !state.open) return chosen;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 340;
    if (!cui_dialog_begin(ui, "React", &open, &do_)) {
        state.open = false;
        return chosen;
    }
    state.open = open;
    text(ui, "Tap a reaction to send it. Tap your own reaction again to remove it.",
         CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_gap(ui, 8);
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 4;
    row.wrap = true;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    // Buttons are labelled with the reaction's short name, not the
    // emoji glyph: colour-emoji codepoints render blank in the CUI
    // font (same known limitation as the call-fingerprint emoji row),
    // so eight emoji-only buttons would be eight identical blanks.
    // The sent value is still the emoji.
    static const char *names[] = {"Heart", "Like",   "Dislike", "Laugh",
                                  "Fire",  "Wow",    "Sad",     "Thanks"};
    const std::vector<std::string> &reactions = quickReactions();
    for (size_t i = 0; i < reactions.size(); i++) {
        const std::string &emoji = reactions[i];
        bool mine = std::find(state.mineEmoji.begin(), state.mineEmoji.end(),
                              emoji) != state.mineEmoji.end();
        cui_button_opts bo{};
        bo.selected = mine;
        bo.tooltip = mine ? "Remove this reaction" : "Send this reaction";
        if (cui_button_ex(ui, names[i], &bo)) {
            chosen = emoji;
            state.open = false;
            break;
        }
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    if (!state.open) return chosen;
    return chosen;
}

// ------------------------------------------------------- multi-line composer

bool stripInsertedNewline(const std::string &before,
                          const std::string &after, std::string &out) {
    // The textarea inserts exactly one '\n' (or replaces the selection
    // with one '\n'). Find the first differing byte; the inserted
    // newline must sit there, and removing it must reproduce `before`
    // — or, for the selection case, removing it must reproduce `before`
    // with the selected span deleted (length check below).
    size_t i = 0;
    while (i < before.size() && i < after.size() && before[i] == after[i])
        i++;
    if (i >= after.size() || after[i] != '\n') return false;
    std::string stripped = after.substr(0, i) + after.substr(i + 1);
    if (stripped == before) {
        out = stripped;
        return true;
    }
    // Selection-replacement case: `before` minus the selected span
    // equals `stripped`. The span is the bytes between the diff point
    // and the point where the tails re-align.
    if (stripped.size() > before.size()) return false;
    size_t tail = 0;
    while (tail < stripped.size() && tail < before.size() &&
           stripped[stripped.size() - 1 - tail] ==
               before[before.size() - 1 - tail])
        tail++;
    size_t strippedPrefix = stripped.size() - tail;
    size_t beforePrefix = before.size() - tail;
    if (strippedPrefix == i && beforePrefix >= i) {
        out = stripped;
        return true;
    }
    return false;
}

float composerHeightFor(const std::string &draft) {
    int lines = 1;
    for (char c : draft)
        if (c == '\n') lines++;
    if (lines < 1) lines = 1;
    if (lines > 5) lines = 5;
    return (float)(lines * 26 + 12);
}

// ------------------------------------------------------------- schedule pick

int daysInMonth(int year, int month) {
    static const int days[] = {31, 28, 31, 30, 31, 30,
                               31, 31, 30, 31, 30, 31};
    if (month < 1 || month > 12) return 0;
    if (month == 2) {
        bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
        return leap ? 29 : 28;
    }
    return days[month - 1];
}

namespace {

void localParts(int64_t unixSeconds, int &year, int &month, int &day,
                int &hour, int &minute, int &weekday) {
    std::time_t t = (std::time_t)unixSeconds;
    std::tm local = *std::localtime(&t);
    year = local.tm_year + 1900;
    month = local.tm_mon + 1;
    day = local.tm_mday;
    hour = local.tm_hour;
    minute = local.tm_min;
    weekday = local.tm_wday;  // 0 = Sunday
}

int64_t makeLocalTime(int year, int month, int day, int hour, int minute) {
    std::tm tm_{};
    tm_.tm_year = year - 1900;
    tm_.tm_mon = month - 1;
    tm_.tm_mday = day;
    tm_.tm_hour = hour;
    tm_.tm_min = minute;
    tm_.tm_sec = 0;
    tm_.tm_isdst = -1;
    std::time_t t = std::mktime(&tm_);
    return t == (std::time_t)-1 ? 0 : (int64_t)t;
}

}  // namespace

int64_t presetScheduleDate(SchedulePreset preset, int64_t now) {
    int year, month, day, hour, minute, weekday;
    localParts(now, year, month, day, hour, minute, weekday);
    switch (preset) {
        case SchedulePreset::InOneHour:
            return now + 3600;
        case SchedulePreset::TomorrowMorning: {
            std::tm tm_{};
            tm_.tm_year = year - 1900;
            tm_.tm_mon = month - 1;
            tm_.tm_mday = day + 1;
            tm_.tm_hour = 9;
            tm_.tm_min = 0;
            tm_.tm_sec = 0;
            tm_.tm_isdst = -1;
            std::time_t t = std::mktime(&tm_);
            return t == (std::time_t)-1 ? 0 : (int64_t)t;
        }
        case SchedulePreset::NextMondayMorning: {
            // Days until next Monday (weekday 1); today-is-Monday
            // means 7 days out, not today.
            int add = (8 - weekday) % 7;
            if (add == 0) add = 7;
            std::tm tm_{};
            tm_.tm_year = year - 1900;
            tm_.tm_mon = month - 1;
            tm_.tm_mday = day + add;
            tm_.tm_hour = 9;
            tm_.tm_min = 0;
            tm_.tm_sec = 0;
            tm_.tm_isdst = -1;
            std::time_t t = std::mktime(&tm_);
            return t == (std::time_t)-1 ? 0 : (int64_t)t;
        }
        case SchedulePreset::None:
        case SchedulePreset::Custom:
            return 0;
    }
    return 0;
}

int64_t scheduleDate(SchedulePickerState &state, int64_t now) {
    if (state.preset != SchedulePreset::Custom) {
        int64_t d = presetScheduleDate(state.preset, now);
        return d > now ? d : 0;
    }
    if (!state.customInitialised) {
        int year, month, day, hour, minute, weekday;
        localParts(now + 86400, year, month, day, hour, minute, weekday);
        state.year = year;
        state.month = month;
        state.day = day;
        state.hour = 9;
        state.minute = 0;
        state.customInitialised = true;
    }
    if (state.month < 1 || state.month > 12) return 0;
    if (state.day < 1 || state.day > daysInMonth(state.year, state.month))
        return 0;
    if (state.hour < 0 || state.hour > 23) return 0;
    if (state.minute < 0 || state.minute > 59) return 0;
    int64_t d = makeLocalTime(state.year, state.month, state.day, state.hour,
                              state.minute);
    return d > now ? d : 0;
}

int64_t drawSchedulePicker(cui_ctx *ui, SchedulePickerState &state) {
    int64_t chosen = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 380;
    if (!cui_dialog_begin(ui, "Schedule message", &open, &do_)) {
        state.open = false;
        return 0;
    }
    state.open = open;
    int64_t now = (int64_t)std::time(nullptr);
    // Short labels: the segmented control clips long ones in this
    // dialog width ("Tomorrow 09:00" rendered as "Tomorro…"). The
    // preview line below shows the full date and time.
    const char *presets[] = {"1 hour", "Tomorrow", "Monday", "Custom"};
    int presetIndex = (int)state.preset - 1;
    if (presetIndex < 0) presetIndex = 1;  // default: tomorrow morning
    cui_segmented_opts so{};
    if (cui_segmented_ex(ui, "schedule-presets", presets, 4, &presetIndex, &so))
        state.preset = (SchedulePreset)(presetIndex + 1);
    cui_gap(ui, 8);
    if (state.preset == SchedulePreset::Custom) {
        // Number fields for the custom date/time (local time).
        double year = state.customInitialised ? state.year : 0;
        double month = state.customInitialised ? state.month : 0;
        double day = state.customInitialised ? state.day : 0;
        double hour = state.hour;
        double minute = state.minute;
        if (!state.customInitialised) {
            // Initialise from tomorrow 09:00 so the fields are valid
            // before the user edits them.
            (void)scheduleDate(state, now);
            year = state.year;
            month = state.month;
            day = state.day;
            hour = state.hour;
            minute = state.minute;
        }
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 6;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_number_opts no{};
        no.decimals = 0;
        if (cui_number_ex(ui, "sched-year", &year, 2026, 2100, &no))
            state.year = (int)year;
        text(ui, "-", CUI_FONT_BODY, 14, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        if (cui_number_ex(ui, "sched-month", &month, 1, 12, &no))
            state.month = (int)month;
        text(ui, "-", CUI_FONT_BODY, 14, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        if (cui_number_ex(ui, "sched-day", &day, 1, 31, &no))
            state.day = (int)day;
        cui_box_end(ui);
        cui_row_begin(ui, &row);
        if (cui_number_ex(ui, "sched-hour", &hour, 0, 23, &no))
            state.hour = (int)hour;
        text(ui, ":", CUI_FONT_BODY, 14, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        if (cui_number_ex(ui, "sched-minute", &minute, 0, 59, &no))
            state.minute = (int)minute;
        text(ui, "(local time)", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY,
             true, CUI_FIT);
        cui_box_end(ui);
    }
    int64_t date = scheduleDate(state, now);
    if (date == 0) {
        text(ui, "Pick a date and time in the future.", CUI_FONT_BODY, 12,
             CUI_COLOR_DANGER, false, CUI_FILL);
    } else {
        char buf[96];
        std::time_t t = (std::time_t)date;
        std::tm local = *std::localtime(&t);
        std::strftime(buf, sizeof buf, "Will send on %a %e %b %Y at %H:%M",
                      &local);
        text(ui, buf, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false,
             CUI_FILL);
    }
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) state.open = false;
    cui_button_opts sbo{};
    sbo.variant = CUI_BUTTON_PRIMARY;
    sbo.disabled = date == 0;
    if (cui_button_ex(ui, "Schedule", &sbo)) {
        chosen = date;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return chosen;
}

// ------------------------------------------------------------ custom-mute pick

int64_t mutePickerSeconds(const MutePickerState &state) {
    if (!state.useCustom) return state.presetSeconds;
    if (state.customValue <= 0) return -2;
    int64_t unit = 60;
    switch (state.customUnit) {
        case MuteUnit::Minutes: unit = 60; break;
        case MuteUnit::Hours: unit = 3600; break;
        case MuteUnit::Days: unit = 86400; break;
        case MuteUnit::Weeks: unit = 7 * 86400; break;
    }
    return (int64_t)state.customValue * unit;
}

std::string muteDurationLabel(int64_t seconds) {
    if (seconds == -1) return "Forever";
    if (seconds < 0) return "";
    if (seconds == 0) return "Unmuted";
    if (seconds % (7 * 86400) == 0)
        return std::to_string(seconds / (7 * 86400)) + " week" +
               (seconds / (7 * 86400) == 1 ? "" : "s");
    if (seconds % 86400 == 0)
        return std::to_string(seconds / 86400) + " day" +
               (seconds / 86400 == 1 ? "" : "s");
    if (seconds % 3600 == 0)
        return std::to_string(seconds / 3600) + " hour" +
               (seconds / 3600 == 1 ? "" : "s");
    if (seconds % 60 == 0)
        return std::to_string(seconds / 60) + " minute" +
               (seconds / 60 == 1 ? "" : "s");
    return std::to_string(seconds) + " seconds";
}

int64_t drawMutePicker(cui_ctx *ui, MutePickerState &state) {
    int64_t chosen = -2;
    if (!ui || !state.open) return -2;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 360;
    if (!cui_dialog_begin(ui, "Mute for…", &open, &do_)) {
        state.open = false;
        return -2;
    }
    state.open = open;
    // Short labels: six items share one segmented row, so anything
    // longer than ~7 chars clips ("8 hours" rendered as "8 h…"). The
    // preview line below spells out the chosen duration in full.
    const char *presets[] = {"1h", "8h", "2d", "1w", "Forever", "Custom"};
    int presetIndex = 1;  // default 8 hours
    if (state.presetSeconds == 3600) presetIndex = 0;
    if (state.presetSeconds == 8 * 3600) presetIndex = 1;
    if (state.presetSeconds == 2 * 86400) presetIndex = 2;
    if (state.presetSeconds == 7 * 86400) presetIndex = 3;
    if (state.presetSeconds == -1) presetIndex = 4;
    if (state.useCustom) presetIndex = 5;
    cui_segmented_opts so{};
    if (cui_segmented_ex(ui, "mute-presets", presets, 6, &presetIndex, &so)) {
        state.useCustom = presetIndex == 5;
        if (!state.useCustom) {
            static const int64_t secs[] = {3600, 8 * 3600, 2 * 86400,
                                           7 * 86400, -1};
            state.presetSeconds = secs[presetIndex];
        }
    }
    cui_gap(ui, 8);
    if (state.useCustom) {
        double value = state.customValue;
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 6;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_number_opts no{};
        no.decimals = 0;
        if (cui_number_ex(ui, "mute-value", &value, 1, 10000, &no))
            state.customValue = (int)value;
        const char *units[] = {"minutes", "hours", "days", "weeks"};
        int unitIndex = (int)state.customUnit;
        cui_segmented_opts uso{};
        if (cui_segmented_ex(ui, "mute-units", units, 4, &unitIndex, &uso))
            state.customUnit = (MuteUnit)unitIndex;
        cui_box_end(ui);
    }
    int64_t seconds = mutePickerSeconds(state);
    if (seconds >= -1) {
        std::string label = "Mute for " + muteDurationLabel(seconds) + ".";
        text(ui, label.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY,
             false, CUI_FILL);
    }
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) state.open = false;
    cui_button_opts mbo{};
    mbo.variant = CUI_BUTTON_PRIMARY;
    mbo.disabled = seconds < -1;
    if (cui_button_ex(ui, "Mute", &mbo)) {
        chosen = seconds;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return chosen;
}

// ------------------------------------------------------------ send-files box

bool pathIsPhoto(const std::string &path) {
    std::string ext = lowerExt(path);
    return ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "gif" ||
           ext == "webp" || ext == "bmp" || ext == "mp4" || ext == "mov" ||
           ext == "mkv" || ext == "webm" || ext == "avi";
}

bool sendFilesAdd(SendFilesState &state, const std::string &path) {
    if (path.empty()) return false;
    for (const SendFileItem &f : state.files)
        if (f.path == path) return false;  // already staged
    SendFileItem item;
    item.path = path;
    item.name = baseName(path);
    item.isPhoto = pathIsPhoto(path);
    // Size when the file exists on disk (0 = unknown / not on disk).
    FILE *f = std::fopen(path.c_str(), "rb");
    if (f) {
        std::fseek(f, 0, SEEK_END);
        long sz = std::ftell(f);
        std::fclose(f);
        if (sz > 0) item.size = sz;
    }
    state.files.push_back(std::move(item));
    return true;
}

bool sendFilesRemove(SendFilesState &state, size_t index) {
    if (index >= state.files.size()) return false;
    state.files.erase(state.files.begin() + (ptrdiff_t)index);
    return true;
}

bool sendFilesMove(SendFilesState &state, size_t from, size_t to) {
    if (from >= state.files.size() || to >= state.files.size() ||
        from == to)
        return false;
    SendFileItem item = state.files[from];
    state.files.erase(state.files.begin() + (ptrdiff_t)from);
    state.files.insert(state.files.begin() + (ptrdiff_t)to, item);
    return true;
}

std::string sendFilesTitle(const SendFilesState &state) {
    size_t n = state.files.size();
    if (n == 0) return "Send files";
    size_t photos = 0;
    for (const SendFileItem &f : state.files)
        if (f.isPhoto) photos++;
    size_t docs = n - photos;
    std::string label;
    if (photos > 0 && docs == 0)
        label = "Send " + std::to_string(n) +
                (n == 1 ? " photo" : " photos");
    else if (docs > 0 && photos == 0)
        label = "Send " + std::to_string(n) +
                (n == 1 ? " file" : " files");
    else
        label = "Send " + std::to_string(n) + " items";
    return label;
}

std::vector<AlbumItemInput> sendFilesAlbumItems(
    const SendFilesState &state) {
    std::vector<AlbumItemInput> items;
    for (size_t i = 0; i < state.files.size(); i++) {
        AlbumItemInput in;
        in.path = state.files[i].path;
        in.isPhoto = state.files[i].isPhoto;
        // Caption goes on the first item only (tdesktop behaviour).
        if (i == 0) in.caption = state.caption;
        items.push_back(std::move(in));
    }
    return items;
}

namespace {

std::string fmtSize(int64_t bytes) {
    if (bytes <= 0) return "";
    if (bytes < 1024) return std::to_string(bytes) + " B";
    if (bytes < 1024 * 1024) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%.1f KB", bytes / 1024.0);
        return buf;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%.1f MB", bytes / (1024.0 * 1024.0));
    return buf;
}

}  // namespace

bool drawSendFilesBox(cui_ctx *ui, SendFilesState &state) {
    bool send = false;
    if (!ui || !state.open) return false;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 480;
    if (!cui_dialog_begin(ui, sendFilesTitle(state).c_str(), &open, &do_)) {
        state.open = false;
        return false;
    }
    state.open = open;
    if (state.replyToId != 0) {
        text(ui, "Sending as a reply.", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    cui_scroll_opts sc{};
    sc.id = "send-files-list";
    sc.width = CUI_FILL;
    sc.height = CUI_PX(220);
    cui_scroll_begin(ui, &sc);
    if (state.files.empty()) {
        cui_muted(ui, "No files yet — use Add files below.");
    } else {
        for (size_t i = 0; i < state.files.size(); i++) {
            const SendFileItem &f = state.files[i];
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            std::string label = f.name;
            if (!fmtSize(f.size).empty())
                label += " · " + fmtSize(f.size);
            if (f.spoiler) label += " · spoiler";
            if (f.ttlSeconds == 1) label += " · view once";
            if (f.ttlSeconds > 1)
                label += " · " + std::to_string(f.ttlSeconds) + "s";
            text(ui, label.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_FOREGROUND,
                 true, CUI_FILL);
            cui_spacer(ui);
            // Reorder: up/down arrows (drag-reorder is a CUI gap; the
            // buttons give the same result).
            cui_button_opts ubo{};
            ubo.size = CUI_SIZE_SM;
            ubo.disabled = i == 0;
            if (cui_button_ex(ui, "↑", &ubo)) sendFilesMove(state, i, i - 1);
            cui_button_opts dbo{};
            dbo.size = CUI_SIZE_SM;
            dbo.disabled = i + 1 >= state.files.size();
            if (cui_button_ex(ui, "↓", &dbo)) sendFilesMove(state, i, i + 1);
            cui_button_opts rbo{};
            rbo.size = CUI_SIZE_SM;
            if (cui_button_ex(ui, "Remove", &rbo)) {
                sendFilesRemove(state, i);
                cui_box_end(ui);
                break;
            }
            cui_box_end(ui);
        }
    }
    cui_scroll_end(ui);
    // Caption (multi-line) + send-way checkboxes.
    cui_input_opts io{};
    io.placeholder = "Add a caption…";
    io.height = 52;
    cui_textarea_ex(ui, "send-files-caption", state.caption,
                    sizeof state.caption, &io);
    cui_gap(ui, 6);
    cui_box cbox{};
    cbox.dir = CUI_ROW;
    cbox.width = CUI_FILL;
    cbox.gap = 16;
    cui_row_begin(ui, &cbox);
    cui_check_opts ko{};
    cui_checkbox_ex(ui, "Group media", &state.grouped, &ko);
    cui_checkbox_ex(ui, "Send as documents", &state.asDocuments, &ko);
    cui_box_end(ui);
    cui_gap(ui, 6);
    // Spoiler toggle applies to the first photo/video item (per-item
    // spoiler toggles live in the item menu in tdesktop; Telim offers
    // the single toggle here and records it on the first item).
    if (!state.files.empty() && state.files[0].isPhoto) {
        bool spoiler = state.files[0].spoiler;
        if (cui_checkbox_ex(ui, "Spoiler effect (first item)", &spoiler, &ko))
            state.files[0].spoiler = spoiler;
    }
    cui_gap(ui, 8);
    // Footer: Add files (CUI file picker) / Cancel / Send.
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_button_opts abo{};
    if (cui_button_ex(ui, "Add files…", &abo)) state.pickerOpen = true;
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) state.open = false;
    cui_button_opts sbo{};
    sbo.variant = CUI_BUTTON_PRIMARY;
    sbo.disabled = state.files.empty();
    if (cui_button_ex(ui, "Send", &sbo)) {
        send = true;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    // The CUI file picker is a dialog of its own: draw it AFTER the
    // send-files dialog closes for the frame, never nested inside it.
    if (state.pickerOpen) {
        cui_file_picker_opts fpo{};
        fpo.title = "Add files";
        if (cui_file_picker_ex(ui, "send-files-picker", &state.pickerOpen,
                               state.pickerPath, sizeof state.pickerPath,
                               &fpo)) {
            sendFilesAdd(state, state.pickerPath);
            state.pickerPath[0] = '\0';
        }
    }
    return send;
}

// ----------------------------------------------------------------- share box

// The share box is its own dialog (not drawPeerListBox's modal): the
// comment field and forward options must live in the SAME dialog as
// the recipient list (boxes-part-r-z.md §10: comment shown once
// something is selected). It reuses the PeerListBox controller
// (filterPeers) and selection state (PeerListBoxState::toggleSelect)
// so the rows/search/sections match the forward box exactly.
bool drawShareBox(cui_ctx *ui, data::Session &session, ShareState &state) {
    bool send = false;
    if (!ui || !state.open) return false;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 440;
    if (!cui_dialog_begin(ui, "Share to…", &open, &do_)) {
        state.open = false;
        return false;
    }
    state.open = open;
    cui_search_ex(ui, "share-search", state.peers.query,
                  sizeof state.peers.query, nullptr);
    cui_gap(ui, 6);
    std::vector<boxes::PeerRow> rows = boxes::filterPeers(
        session, state.peers.query, boxes::PeerListMode::Multi);
    cui_scroll_opts sc{};
    sc.id = "share-list";
    sc.width = CUI_FILL;
    sc.height = CUI_PX(260);
    cui_scroll_begin(ui, &sc);
    if (rows.empty()) {
        cui_muted(ui, "No chats match");
    } else {
        boxes::PeerSection section = rows[0].section;
        auto sectionName = [](boxes::PeerSection s) {
            switch (s) {
                case boxes::PeerSection::Contacts: return "Contacts";
                case boxes::PeerSection::Groups: return "Groups";
                case boxes::PeerSection::Channels: return "Channels";
            }
            return "";
        };
        for (const boxes::PeerRow &row : rows) {
            if (row.section != section) {
                section = row.section;
                text(ui, sectionName(section), CUI_FONT_BODY, 11,
                     CUI_COLOR_TEXT_SECONDARY, true, CUI_FILL);
            }
            bool selected = state.peers.isSelected(row.id);
            cui_box rrow{};
            rrow.dir = CUI_ROW;
            rrow.width = CUI_FILL;
            rrow.gap = 8;
            rrow.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &rrow);
            std::string label = (selected ? "✓ " : "") + row.name;
            if (!row.subtitle.empty()) label += " · " + row.subtitle;
            cui_button_opts bo{};
            bo.variant = CUI_BUTTON_GHOST;
            bo.size = CUI_SIZE_SM;
            if (cui_button_ex(ui, label.c_str(), &bo))
                state.peers.toggleSelect(row.id,
                                         boxes::PeerListMode::Multi);
            cui_box_end(ui);
        }
    }
    cui_scroll_end(ui);
    // Comment + forward options are always visible (Desktop shows
    // them with the picker, not only after a target is chosen — hiding
    // them until then made the comment undiscoverable).
    cui_gap(ui, 6);
    cui_input_opts io{};
    io.placeholder = "Add a comment…";
    io.height = 52;
    cui_textarea_ex(ui, "share-comment", state.comment,
                    sizeof state.comment, &io);
    cui_gap(ui, 4);
    cui_check_opts ko{};
    cui_checkbox_ex(ui, "Send as a copy (hide sender)", &state.sendCopy,
                    &ko);
    cui_checkbox_ex(ui, "Remove caption", &state.removeCaption, &ko);
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) state.open = false;
    cui_button_opts sbo{};
    sbo.variant = CUI_BUTTON_PRIMARY;
    sbo.disabled = state.peers.selectedIds.empty();
    if (cui_button_ex(ui, "Send", &sbo)) {
        send = true;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return send;
}

// ------------------------------------------------------------ pin-message box

int drawPinMessageBox(cui_ctx *ui, PinMessageState &state) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 360;
    if (!cui_dialog_begin(ui, "Pin message", &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;
    text(ui, "Pin this message at the top of the chat?", CUI_FONT_BODY, 13,
         CUI_COLOR_FOREGROUND, false, CUI_FILL);
    cui_gap(ui, 8);
    cui_check_opts ko{};
    cui_checkbox_ex(ui, "Don't notify members", &state.disableNotification,
                    &ko);
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) {
        result = -1;
        state.open = false;
    }
    cui_button_opts pbo{};
    pbo.variant = CUI_BUTTON_PRIMARY;
    if (cui_button_ex(ui, "Pin", &pbo)) {
        result = 1;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return result;
}

// ------------------------------------------------------- unpin-message box
// Boxes-A: confirm unpinning one message. No notify option —
// unpinChatMessage takes only the two ids (td_api.tl:15305).
int drawUnpinMessageBox(cui_ctx *ui, UnpinMessageState &state) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 360;
    if (!cui_dialog_begin(ui, "Unpin message", &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;
    text(ui, "Unpin this message? It will no longer be shown at the top "
             "of the chat.",
         CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) {
        result = -1;
        state.open = false;
    }
    cui_button_opts ubo{};
    ubo.variant = CUI_BUTTON_PRIMARY;
    if (cui_button_ex(ui, "Unpin", &ubo)) {
        result = 1;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return result;
}

// ------------------------------------------------------- delete-message box

int drawDeleteMessageBox(cui_ctx *ui, DeleteMessageState &state) {
    int result = 0;
    if (!ui || !state.open) return 0;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 380;
    if (!cui_dialog_begin(ui, "Delete message?", &open, &do_)) {
        state.open = false;
        return -1;
    }
    state.open = open;
    text(ui,
         state.mine
             ? "Delete this message for everyone, or just for you?"
             : "Delete this message for yourself? Only the chat admins "
               "can delete it for everyone.",
         CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
    cui_gap(ui, 8);
    if (state.revokeOffered) {
        cui_check_opts ko{};
        cui_checkbox_ex(ui, "Also delete for everyone", &state.revoke, &ko);
        cui_gap(ui, 4);
    }
    cui_gap(ui, 4);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Cancel", &cbo)) {
        result = -1;
        state.open = false;
    }
    cui_button_opts dbo{};
    dbo.variant = CUI_BUTTON_PRIMARY;
    if (cui_button_ex(ui, "Delete", &dbo)) {
        result = 1;
        state.open = false;
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
    return result;
}

// ------------------------------------------------------------------ GIF tab

void seedMockGifResults(GifTabState &state) {
    if (state.mockSeeded) return;
    state.mockSeeded = true;
    inline_bots::InlineResult a;
    a.id = "mock-gif-1";
    a.kind = inline_bots::ResultKind::Animation;
    a.title = "Celebration GIF";
    a.description = "Mock GIF result (offline demo)";
    a.valid = true;
    a.isSavedGif = false;
    inline_bots::InlineResult b;
    b.id = "mock-gif-2";
    b.kind = inline_bots::ResultKind::Animation;
    b.title = "Thumbs up GIF";
    b.description = "Mock GIF result (offline demo)";
    b.valid = true;
    inline_bots::InlineResult c;
    c.id = "mock-gif-3";
    c.kind = inline_bots::ResultKind::Animation;
    c.title = "Cat GIF";
    c.description = "Mock GIF result (offline demo)";
    c.valid = true;
    state.mockResults = {a, b, c};
}

bool gifSearchNeedsRequest(const GifTabState &state,
                           const std::string &query, int64_t nowMs) {
    if (state.botUserId == 0) return false;  // unresolved bot: no request
    if (state.pendingExtra != 0) return false;  // one already in flight
    return inline_bots::queryNeedsRequest(state.query, query, nowMs);
}

Json buildGifSearchRequest(const GifTabState &state, const std::string &query,
                           const std::string &offset) {
    if (state.botUserId == 0) return Json();
    return inline_bots::buildGetInlineQueryResults(state.botUserId,
                                                   state.query.chatId, query,
                                                   offset);
}

bool applyGifSearchResponse(GifTabState &state, const Json &frame) {
    if (state.pendingExtra == 0) return false;
    const Json *extra = frame.find("@extra");
    if (!extra || extra->asInt() != state.pendingExtra) return false;
    std::string t = frame.tdType();
    if (t == "error") {
        state.pendingExtra = 0;
        inline_bots::onInlineQueryFailed(state.query);
        return true;
    }
    if (t != "inlineQueryResults") return false;
    inline_bots::InlineResults results =
        inline_bots::parseInlineQueryResults(frame);
    inline_bots::applyInlineResults(state.query, state.query.query,
                                    std::move(results), nowMs());
    state.pendingExtra = 0;
    return true;
}

const std::vector<inline_bots::InlineResult> *gifResultsFor(
    const GifTabState &state, const std::string &query) {
    const inline_bots::CacheEntry *entry =
        inline_bots::queryCacheLookup(state.query, query);
    if (entry) return &entry->results.results;
    if (state.mockSeeded && !state.mockResults.empty())
        return &state.mockResults;
    return nullptr;
}

// ---------------------------------------------------------------- report box
// Boxes-A: multi-step reportChat flow (boxes-part-r-z.md §2). Pure
// parsing first, then the request/router/draw split used by the other
// boxes in this module (main.cpp issues requests, this module owns
// state + rendering).

ReportResult parseReportChatResult(const Json &frame) {
    ReportResult out;
    std::string t = frame.tdType();
    if (t == "error") {
        out.kind = ReportResult::Kind::Error;
        const Json *msg = frame.find("message");
        out.error = msg ? msg->asString() : "Report failed";
        if (out.error.empty()) out.error = "Report failed";
        return out;
    }
    if (t == "reportChatResultOk") {
        out.kind = ReportResult::Kind::Ok;
        return out;
    }
    if (t == "reportChatResultOptionRequired") {
        out.kind = ReportResult::Kind::OptionRequired;
        const Json *title = frame.find("title");
        out.title = title ? title->asString() : "";
        const Json *opts = frame.find("options");
        if (opts && opts->isArray()) {
            for (const Json &o : opts->arr) {
                if (!o.isObject() || o.tdType() != "reportOption") continue;
                ReportOption ro;
                const Json *id = o.find("id");
                // Option ids are bytes: TDLib JSON carries them as a
                // base64 string; pass it back verbatim.
                ro.id = id ? id->asString() : "";
                const Json *text = o.find("text");
                ro.text = text ? text->asString() : "";
                if (!ro.text.empty()) out.options.push_back(ro);
            }
        }
        return out;
    }
    if (t == "reportChatResultTextRequired") {
        out.kind = ReportResult::Kind::TextRequired;
        const Json *id = frame.find("option_id");
        out.optionId = id ? id->asString() : "";
        const Json *opt = frame.find("is_optional");
        out.textOptional = opt ? opt->asBool(false) : false;
        return out;
    }
    if (t == "reportChatResultMessagesRequired") {
        out.kind = ReportResult::Kind::MessagesRequired;
        return out;
    }
    // Anything else (including a mistyped frame) is an error, never a
    // fake success.
    out.kind = ReportResult::Kind::Error;
    out.error = "Unexpected report response";
    return out;
}

std::vector<int64_t> reportSelectedMessageIds(
    const ReportBoxState &state) {
    std::vector<int64_t> ids;
    for (size_t i = 0; i < state.messageChoices.size() &&
                      i < state.messageSelected.size();
         i++) {
        if (state.messageSelected[i])
            ids.push_back(state.messageChoices[i].first);
    }
    return ids;
}

int64_t requestReport(ApiWrap &api, ReportBoxState &state) {
    if (state.chatId == 0) return 0;
    std::string optionId = state.optionId;
    std::vector<int64_t> ids;
    std::string text;
    if (state.step == ReportStep::Options && optionId.empty()) {
        // Initial request: no option yet, report the given messages.
        ids = state.messageIds;
    } else if (state.step == ReportStep::Text) {
        text = state.details;
    } else if (state.step == ReportStep::Messages) {
        ids = reportSelectedMessageIds(state);
    }
    int64_t extra = api.reportChat(state.chatId, optionId, ids, text);
    state.pendingExtra = extra;
    state.requestSent = true;
    return extra;
}

bool applyReportResponse(ReportBoxState &state, const Json &frame) {
    if (state.pendingExtra == 0) return false;
    const Json *extra = frame.find("@extra");
    if (!extra || extra->asInt() != state.pendingExtra) return false;
    state.pendingExtra = 0;
    ReportResult r = parseReportChatResult(frame);
    if (r.kind == ReportResult::Kind::Error) {
        state.step = ReportStep::Failed;
        state.error = r.error;
        return true;
    }
    switch (r.kind) {
        case ReportResult::Kind::Ok:
            state.step = ReportStep::Done;
            break;
        case ReportResult::Kind::OptionRequired:
            state.step = ReportStep::Options;
            state.options = r.options;
            state.title = r.title;
            break;
        case ReportResult::Kind::TextRequired:
            state.step = ReportStep::Text;
            state.optionId = r.optionId;
            state.textOptional = r.textOptional;
            state.detailsError = false;
            break;
        case ReportResult::Kind::MessagesRequired:
            state.step = ReportStep::Messages;
            // The caller fills messageChoices from the chat window
            // (main.cpp); selections start empty here.
            state.messageSelected.assign(state.messageChoices.size(),
                                         false);
            break;
        case ReportResult::Kind::Error:
            break;  // handled above; unreachable
    }
    return true;
}

ReportBoxAction drawReportBox(cui_ctx *ui, ReportBoxState &state) {
    ReportBoxAction action;
    if (!ui || !state.open) return action;
    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 400;
    if (!cui_dialog_begin(ui, "Report", &open, &do_)) {
        state.open = false;
        action.close = true;
        return action;
    }
    state.open = open;

    if (state.step == ReportStep::Done) {
        text(ui, "Thanks — your report was sent to the Telegram "
                 "moderators.",
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        cui_gap(ui, 12);
        cui_box frow{};
        frow.dir = CUI_ROW;
        frow.gap = 8;
        frow.width = CUI_FILL;
        frow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &frow);
        cui_spacer(ui);
        cui_button_opts cbo{};
        cbo.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Close", &cbo)) {
            state.open = false;
            action.close = true;
        }
        cui_box_end(ui);
        cui_dialog_end(ui);
        return action;
    }
    if (state.step == ReportStep::Failed) {
        text(ui, "The report could not be sent:", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        cui_gap(ui, 4);
        text(ui, state.error.empty() ? "Unknown error" : state.error.c_str(),
             CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false, CUI_FILL);
        cui_gap(ui, 12);
        cui_box frow{};
        frow.dir = CUI_ROW;
        frow.gap = 8;
        frow.width = CUI_FILL;
        frow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &frow);
        cui_spacer(ui);
        cui_button_opts cbo{};
        cbo.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Close", &cbo)) {
            state.open = false;
            action.close = true;
        }
        cui_box_end(ui);
        cui_dialog_end(ui);
        return action;
    }

    if (state.pendingExtra != 0) {
        // A reportChat is in flight: show the wait, no submit buttons.
        text(ui, "Sending report…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        cui_dialog_end(ui);
        return action;
    }

    if (state.step == ReportStep::Options) {
        if (state.options.empty() && !state.requestSent) {
            text(ui, "Loading report options…", CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
            cui_dialog_end(ui);
            return action;
        }
        std::string heading = state.title.empty()
                                  ? "Why are you reporting this?"
                                  : state.title;
        text(ui, heading.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND,
             false, CUI_FILL);
        cui_gap(ui, 8);
        for (const ReportOption &opt : state.options) {
            cui_button_opts obo{};
            obo.variant = CUI_BUTTON_GHOST;
            obo.width = CUI_FILL;
            if (cui_button_ex(ui, opt.text.c_str(), &obo)) {
                state.optionId = opt.id;
                action.submit = true;
            }
        }
        if (state.options.empty()) {
            text(ui, "No report options were returned.",
                 CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        }
        cui_gap(ui, 8);
        cui_box frow{};
        frow.dir = CUI_ROW;
        frow.gap = 8;
        frow.width = CUI_FILL;
        frow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &frow);
        cui_spacer(ui);
        cui_button_opts cbo{};
        if (cui_button_ex(ui, "Cancel", &cbo)) {
            state.open = false;
            action.close = true;
        }
        cui_box_end(ui);
        cui_dialog_end(ui);
        return action;
    }

    if (state.step == ReportStep::Text) {
        text(ui, state.textOptional
                     ? "Add details about the report (optional):"
                     : "Add details about the report:",
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        cui_gap(ui, 8);
        cui_input_opts io{};
        io.placeholder = "Details (up to 1024 characters)";
        io.height = 96;
        if (state.detailsError) io.error = "Details are required.";
        (void)cui_textarea_ex(ui, "report-details", state.details,
                              sizeof state.details, &io);
        cui_gap(ui, 8);
        cui_box frow{};
        frow.dir = CUI_ROW;
        frow.gap = 8;
        frow.width = CUI_FILL;
        frow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &frow);
        cui_button_opts bbo{};
        if (cui_button_ex(ui, "Back", &bbo)) {
            // Back to the options list (the chosen option stays
            // selected only until re-picked — the server re-issues
            // options on the next request).
            state.step = ReportStep::Options;
            state.optionId.clear();
            state.detailsError = false;
        }
        cui_spacer(ui);
        if (state.textOptional) {
            cui_button_opts sbo{};
            if (cui_button_ex(ui, "Skip", &sbo)) {
                state.details[0] = '\0';
                action.submit = true;
            }
        }
        cui_button_opts rbo{};
        rbo.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Report", &rbo)) {
            if (!state.textOptional && state.details[0] == '\0') {
                state.detailsError = true;
            } else {
                action.submit = true;
            }
        }
        cui_box_end(ui);
        cui_dialog_end(ui);
        return action;
    }

    // Messages step: pick which messages to report (the server asked
    // for them — report_messages_box.cpp:105-130). The caller fills
    // messageChoices from the chat window.
    text(ui, "Choose the messages to report:", CUI_FONT_BODY, 13,
         CUI_COLOR_FOREGROUND, false, CUI_FILL);
    cui_gap(ui, 8);
    if (state.messageChoices.empty()) {
        text(ui, "No messages to choose from in this chat.",
             CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else {
        for (size_t i = 0; i < state.messageChoices.size(); i++) {
            if (i >= state.messageSelected.size())
                state.messageSelected.push_back(false);
            std::string label = state.messageChoices[i].second;
            if (label.size() > 80) label = label.substr(0, 80) + "…";
            if (label.empty()) label = "(message)";
            // vector<bool> is bit-packed: no addressable element, so
            // go through a local copy.
            bool checked = state.messageSelected[i];
            cui_check_opts ko{};
            cui_checkbox_ex(ui, label.c_str(), &checked, &ko);
            state.messageSelected[i] = checked;
        }
    }
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    cui_button_opts bbo{};
    if (cui_button_ex(ui, "Back", &bbo)) {
        state.step = ReportStep::Options;
        state.optionId.clear();
    }
    cui_spacer(ui);
    cui_button_opts rbo{};
    rbo.variant = CUI_BUTTON_PRIMARY;
    rbo.disabled = reportSelectedMessageIds(state).empty();
    if (cui_button_ex(ui, "Report", &rbo)) action.submit = true;
    cui_box_end(ui);
    cui_dialog_end(ui);
    return action;
}

// ------------------------------------------------------------- calendar jump
// Boxes-A: jump to a date via getChatMessageCalendar (td_api.tl:13535).

void calendarDateParts(int64_t unixTime, int &year, int &month, int &day) {
    std::time_t t = (std::time_t)unixTime;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    year = tmv.tm_year + 1900;
    month = tmv.tm_mon + 1;
    day = tmv.tm_mday;
}

int64_t calendarDayKey(int64_t unixTime) {
    int y = 0, m = 0, d = 0;
    calendarDateParts(unixTime, y, m, d);
    // Injective key for a valid local date (YYYYMMDD).
    return (int64_t)y * 10000 + (int64_t)m * 100 + d;
}

int64_t calendarDayStart(int year, int month, int day) {
    if (month < 1 || month > 12) return 0;
    if (day < 1 || day > daysInMonth(year, month)) return 0;
    std::tm tmv{};
    tmv.tm_year = year - 1900;
    tmv.tm_mon = month - 1;
    tmv.tm_mday = day;
    tmv.tm_hour = 0;
    tmv.tm_min = 0;
    tmv.tm_sec = 0;
    tmv.tm_isdst = -1;
    std::time_t t = std::mktime(&tmv);
    return t == (std::time_t)-1 ? 0 : (int64_t)t;
}

ParsedCalendar parseMessageCalendar(const Json &frame) {
    ParsedCalendar out;
    if (frame.tdType() != "messageCalendar") return out;
    const Json *total = frame.find("total_count");
    out.totalCount = total ? total->asInt() : 0;
    const Json *days = frame.find("days");
    if (!days || !days->isArray()) return out;
    for (const Json &d : days->arr) {
        if (!d.isObject() || d.tdType() != "messageCalendarDay") continue;
        CalendarDay cd;
        const Json *tc = d.find("total_count");
        cd.totalCount = tc ? (int32_t)tc->asInt() : 0;
        const Json *msg = d.find("message");
        if (!msg || !msg->isObject()) continue;
        const Json *id = msg->find("id");
        cd.firstMessageId = id ? id->asInt() : 0;
        const Json *date = msg->find("date");
        cd.date = date ? date->asInt() : 0;
        if (cd.firstMessageId == 0 || cd.date == 0) continue;
        out.days.push_back(cd);
    }
    return out;
}

std::vector<CalendarCell> calendarMonthGrid(
    int year, int month, const std::map<int64_t, CalendarDay> &days) {
    std::vector<CalendarCell> cells;
    if (month < 1 || month > 12 || year < 1) return cells;
    int64_t first = calendarDayStart(year, month, 1);
    if (first == 0) return cells;
    std::time_t t = (std::time_t)first;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    // Monday-first grid: Sunday (wday 0) pads 6 blanks.
    int leading = (tmv.tm_wday + 6) % 7;
    for (int i = 0; i < leading; i++) cells.push_back(CalendarCell{});
    int count = daysInMonth(year, month);
    for (int d = 1; d <= count; d++) {
        CalendarCell cell;
        cell.day = d;
        int64_t start = calendarDayStart(year, month, d);
        cell.dayKey = calendarDayKey(start);
        auto it = days.find(cell.dayKey);
        if (it != days.end()) {
            cell.hasMessages = true;
            cell.firstMessageId = it->second.firstMessageId;
        }
        cells.push_back(cell);
    }
    return cells;
}

int64_t requestCalendar(ApiWrap &api, CalendarState &state, int64_t chatId,
                        int64_t fromMessageId) {
    if (chatId == 0 || state.pendingExtra != 0) return 0;
    int64_t extra = api.getChatMessageCalendar(
        chatId, "searchMessagesFilterEmpty", fromMessageId);
    state.pendingExtra = extra;
    state.chatId = chatId;
    return extra;
}

bool applyCalendarResponse(CalendarState &state, const Json &frame) {
    if (state.pendingExtra == 0) return false;
    const Json *extra = frame.find("@extra");
    if (!extra || extra->asInt() != state.pendingExtra) return false;
    state.pendingExtra = 0;
    if (frame.tdType() == "error") {
        const Json *msg = frame.find("message");
        state.error = msg ? msg->asString() : "Could not load the calendar";
        if (state.error.empty())
            state.error = "Could not load the calendar";
        return true;
    }
    if (frame.tdType() != "messageCalendar") return false;
    ParsedCalendar parsed = parseMessageCalendar(frame);
    state.totalCount = parsed.totalCount;
    // Days arrive newest first; merge into the map (a later page may
    // overlap the last day of the previous page — the doc warns the
    // last returned day can be partial).
    for (const CalendarDay &d : parsed.days)
        state.days[calendarDayKey(d.date)] = d;
    if (!parsed.days.empty())
        state.oldestLoadedMessageId = parsed.days.back().firstMessageId;
    // A page that returned days may have older ones behind it; an
    // empty page means the calendar is exhausted.
    state.morePages = !parsed.days.empty();
    state.loaded = true;
    state.error.clear();
    return true;
}

void seedCalendarDays(CalendarState &state,
                      const std::vector<data::Message> &messages) {
    state.days.clear();
    state.totalCount = (int64_t)messages.size();
    // The window is oldest first: the first message seen for a local
    // day is that day's first message (the calendar's jump target).
    for (const data::Message &m : messages) {
        if (m.date == 0 || m.id == 0) continue;
        int64_t key = calendarDayKey(m.date);
        auto it = state.days.find(key);
        if (it == state.days.end()) {
            CalendarDay cd;
            cd.totalCount = 1;
            cd.firstMessageId = m.id;
            cd.date = m.date;
            state.days[key] = cd;
        } else {
            it->second.totalCount++;
        }
    }
    if (!messages.empty()) {
        int d = 0;
        calendarDateParts(messages.back().date, state.year, state.month,
                          d);
    }
    state.loaded = true;
    state.morePages = false;
    state.error.clear();
}

int64_t drawCalendarDialog(cui_ctx *ui, CalendarState &state) {
    if (!ui || !state.open) return 0;
    // Default to the current local month on first open.
    if (state.year == 0 || state.month == 0) {
        int64_t now = (int64_t)std::time(nullptr);
        int d = 0;
        calendarDateParts(now, state.year, state.month, d);
    }    bool open = state.open;
    cui_dialog_opts do_{};
    do_.width = 380;
    if (!cui_dialog_begin(ui, "Jump to date", &open, &do_)) {
        state.open = false;
        return 0;
    }
    state.open = open;

    static const char *kMonthNames[] = {
        "January", "February", "March",     "April",
        "May",     "June",     "July",      "August",
        "September", "October", "November", "December",
    };
    cui_box hrow{};
    hrow.dir = CUI_ROW;
    hrow.gap = 8;
    hrow.width = CUI_FILL;
    hrow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &hrow);
    cui_button_opts nbo{};
    nbo.size = CUI_SIZE_SM;
    if (cui_button_ex(ui, "‹", &nbo)) {
        if (--state.month < 1) {
            state.month = 12;
            state.year--;
        }
    }
    std::string title = std::string(kMonthNames[state.month - 1]) + " " +
                        std::to_string(state.year);
    text(ui, title.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false,
         CUI_FILL);
    cui_spacer(ui);
    if (cui_button_ex(ui, "›", &nbo)) {
        if (++state.month > 12) {
            state.month = 1;
            state.year++;
        }
    }
    cui_box_end(ui);
    cui_gap(ui, 4);
    text(ui, "Days with messages are clickable — the jump goes to the "
             "first message of that day.",
         CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_gap(ui, 8);

    if (state.pendingExtra != 0) {
        text(ui, "Loading days…", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else if (!state.error.empty()) {
        text(ui, state.error.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_DANGER,
             false, CUI_FILL);
    } else {
        // Weekday header (Monday-first).
        cui_box wrow{};
        wrow.dir = CUI_ROW;
        wrow.gap = 4;
        wrow.width = CUI_FILL;
        cui_row_begin(ui, &wrow);
        static const char *kWeekdays[] = {"Mo", "Tu", "We", "Th",
                                          "Fr", "Sa", "Su"};
        for (int i = 0; i < 7; i++)
            text(ui, kWeekdays[i], CUI_FONT_BODY, 11,
                 CUI_COLOR_TEXT_SECONDARY, true, CUI_PX(44));
        cui_box_end(ui);
        std::vector<CalendarCell> cells =
            calendarMonthGrid(state.year, state.month, state.days);
        int64_t picked = 0;
        for (size_t i = 0; i < cells.size(); i++) {
            if (i % 7 == 0) {
                cui_box r{};
                r.dir = CUI_ROW;
                r.gap = 4;
                r.width = CUI_FILL;
                cui_row_begin(ui, &r);
            }
            if (cells[i].day == 0) {
                text(ui, "", CUI_FONT_BODY, 12, CUI_COLOR_FOREGROUND, true,
                     CUI_PX(44));
            } else {
                cui_button_opts dbo{};
                dbo.size = CUI_SIZE_SM;
                dbo.disabled = !cells[i].hasMessages;
                dbo.selected = cells[i].hasMessages;
                if (cui_button_ex(ui,
                                  std::to_string(cells[i].day).c_str(),
                                  &dbo))
                    picked = cells[i].firstMessageId;
            }
            if (i % 7 == 6 || i + 1 == cells.size()) cui_box_end(ui);
        }
        if (picked != 0) {
            state.jumpMessageId = picked;
            state.open = false;
            cui_dialog_end(ui);
            return picked;
        }
    }
    cui_gap(ui, 8);
    cui_box frow{};
    frow.dir = CUI_ROW;
    frow.gap = 8;
    frow.width = CUI_FILL;
    frow.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &frow);
    if (state.morePages && state.pendingExtra == 0) {
        cui_button_opts lbo{};
        if (cui_button_ex(ui, "Load earlier days", &lbo))
            state.loadMoreRequested = true;
    }
    cui_spacer(ui);
    cui_button_opts cbo{};
    if (cui_button_ex(ui, "Close", &cbo)) state.open = false;
    cui_box_end(ui);
    cui_dialog_end(ui);
    return 0;
}

}  // namespace telim::completion
