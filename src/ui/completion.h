// Telim — P2/P3 completion (worker A): in-chat search + jump-to-message,
// reactions sending, multi-line composer support, GIF/masks picker tabs,
// schedule-date + custom-mute pickers, and the remaining boxes
// (send-files, share, pin-message, delete-with-options).
//
// Behaviour reference: tdesktop `history/`, `chat_helpers/`, `menu/` and
// `boxes/` as documented in ~/workspace/analysis/tdesktop-review/
// (history-part-view.md §5, chat_helpers.md §2.1/§2.4/§5,
// boxes-part-r-z.md §7/§10, boxes.md §16/§32 — own words; tdesktop is
// GPLv3, no code copied). TDLib names verified by grep against
// td_api.tl v1.8.71 before use:
//   * searchChatMessages :13406 (also used by global search + shared
//     media); searchMessagesFilterEmpty :7274.
//   * setMessageReactions :14487, addMessageReaction :14441,
//     removeMessageReaction :14447 (history §5's "setMessageReactions
//     family" — the note's singular `setMessageReaction` does not exist).
//   * Scheduling is messageSendOptions.scheduling_state
//     (messageSchedulingStateSendAtDate :6876, send_date + repeat_period;
//     messageSchedulingStateSendWhenOnline :6879) — ApiWrap::SendOptions
//     already carries scheduleDate / sendWhenOnline.
//   * Mute is setChatNotificationSettings :15225 via
//     ApiWrap::setChatMute (chatNotificationSettings.mute_for :2960).
//   * GIFs come from inline-bot results: getInlineQueryResults :14677
//     with the bot named by option "animation_search_bot_username"
//     (td_api.tl:7490 comment); saved GIFs are getSavedAnimations :16583.
//     Masks are sticker sets whose stickerType is "stickerTypeMask"
//     (model.h carries stickerType per set already).
//   * Forward/share is forwardMessages (ApiWrap already wraps it);
//     pin is pinChatMessage :15299; delete is deleteMessages :13884.
//   * Report has NO getChatReportOptions: the options arrive inside the
//     ReportChatResult of reportChat itself (:17706, :10373) — the
//     multi-step result parsing lives in this module (boxes-A):
//     reportChatResultOk / OptionRequired / TextRequired /
//     MessagesRequired (:10367-:10378), reportOption :4116.
//   * Pin/unpin: pinChatMessage :15299, unpinChatMessage :15305,
//     updateMessageIsPinned :11705, message.is_pinned (td_api.tl:7232).
//   * Calendar jump: getChatMessageCalendar :13535 (NOT
//     getChatHistoryCalendar — that name does not exist in td_api.tl);
//     returns MessageCalendar :4010, each day's `message` is the FIRST
//     message sent on the day (:4005), so jumping to a date means
//     jumping to that day's first message id.
//   * Saved GIFs: getSavedAnimations :16583 -> `animations` :8372.
//
// This module never calls ApiWrap or TDLib itself: the pure helpers
// build values / state, the draw functions return actions, and main.cpp
// executes them (same split as menu/ and PeerListBox). Nothing here
// invents server data: live search/GIF results arrive only through the
// response routers below; mock mode uses the local window / seeded rows.

#pragma once

#include <cui/cui.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "ui/boxes/peer_list_box.h"
#include "ui/inline_bots.h"

namespace telim::completion {

// ------------------------------------------------------------ in-chat search
// One match in the open chat's loaded window (or in a live
// foundChatMessages page): the message id plus a snippet of its text
// with the query's position, for the results list.
struct ChatSearchMatch {
    int64_t messageId = 0;
    std::string snippet;    // text around the match ("" when no text)
    size_t matchAt = 0;     // byte offset of the match inside snippet
    size_t matchLen = 0;    // byte length of the matched query
};

// Pure: matches of `query` in one message's text (case-insensitive
// ASCII fold; empty query matches nothing). The snippet is at most
// ~80 chars centred on the first match.
std::vector<ChatSearchMatch> searchMessageText(int64_t messageId,
                                               const std::string &text,
                                               const std::string &query);
// Pure: all matches in the chat's loaded window, newest first (the
// order searchChatMessages returns). Text-only: media captions are
// searched too (a photo's caption is its text).
std::vector<ChatSearchMatch> searchInWindow(const data::Chat &chat,
                                            const std::string &query);

// In-chat search state, owned by HistoryState (one per open chat view).
// `live` is true once a searchChatMessages request is in flight or has
// answered: live results replace the window matches. `pendingExtra` is
// the @extra of the in-flight request (0 = none).
struct ChatSearchState {
    bool active = false;
    char query[128] = "";
    std::vector<ChatSearchMatch> results;
    int selected = -1;  // index into results (-1 = none)
    bool live = false;
    int64_t pendingExtra = 0;
    std::string lastRequestedQuery;
};

// Pure navigation: next/prev with wraparound; no-op (returns -1) when
// there are no results. `selected` is updated in place.
int searchNext(ChatSearchState &state);
int searchPrev(ChatSearchState &state);
// Pure: the currently selected match's message id (0 = none).
int64_t searchCurrentMessageId(const ChatSearchState &state);
// Pure: "n of N" label for the search bar ("" when inactive/empty).
std::string searchPositionLabel(const ChatSearchState &state);

// Issue a live in-chat search (searchChatMessages, limit 50) through
// ApiWrap and record the @extra in the state. Returns the @extra (0
// when the query is empty — nothing is sent). The response is routed
// by applyChatSearchResponse below; ApiWrap::handleUpdates ignores
// untagged foundChatMessages frames, so the frame reaches the router.
int64_t requestChatSearch(ApiWrap &api, ChatSearchState &state,
                          int64_t chatId);
// Route one TDLib frame into a search state. Consumes the
// foundChatMessages response whose @extra matches state.pendingExtra
// (fills results from the `messages` array, newest first, live=true)
// and the matching `error` frame (clears pending, keeps any window
// matches). Returns true when consumed.
bool applyChatSearchResponse(ChatSearchState &state,
                             const data::Session &session,
                             const Json &frame);

// ------------------------------------------------------------ jump-to-message
// One jump request, shared by in-chat search results, the pinned bar
// and global-search message rows: scroll the history to the target
// message id and highlight it. `requestJump` records the target in the
// HistoryState fields (history.h owns them); the history view reveals
// the row with cui_scroll_reveal when the message is in the loaded
// window, and asks for history around it (getChatHistory from the
// target id) when it is not. Returns false when the target id is 0.
bool requestJump(int64_t &jumpToMessageId, int64_t &highlightMessageId,
                 int64_t targetMessageId);

// ----------------------------------------------------------------- reactions
// The quick-reaction strip (history.md §5: the reactions strip UI is
// Telim work; the strip contents are the chat's available reactions
// when TDLib delivers them, else this default set — the same emoji
// tdesktop offers first). Emoji only: custom-emoji / paid reactions
// have no renderable glyph in this tranche (same limit as the model).
const std::vector<std::string> &quickReactions();
// Pure: the reactionTypeEmoji JSON object for one emoji
// (td_api.tl:3700 reactionTypeEmoji).
Json reactionTypeJson(const std::string &emoji);
// Pure: toggle one emoji in the caller's own reaction list (the
// `mine` emoji of a message): present -> removed, absent -> added.
// The result is the full new list for setMessageReactions.
std::vector<std::string> toggleReactionList(
    const std::vector<std::string> &mineEmoji, const std::string &emoji);

// Reaction picker state, owned by main.cpp (one picker at a time).
struct ReactionPickerState {
    bool open = false;
    int64_t chatId = 0;
    int64_t messageId = 0;
    std::vector<std::string> mineEmoji;  // reactions already mine
};
// Draw the picker (small dialog of quick-reaction buttons). Returns
// the chosen emoji ("" = nothing chosen this frame / still open).
// Closing without choosing returns "" with open=false.
std::string drawReactionPicker(cui_ctx *ui, ReactionPickerState &state);

// ------------------------------------------------------- multi-line composer
// CUI's textarea inserts "\n" on plain Enter as well as Shift+Enter,
// and only reports CUI_SUBMITTED on Ctrl+Enter (cui_textedit.c:718,
// :832). Telim's composer contract is the tdesktop one (history §2.3
// as read: Enter sends, Shift+Enter inserts a newline): the history
// view snapshots the buffer before the textarea call and, when Enter
// was pressed without Shift/Ctrl, strips the one newline the textarea
// just inserted and treats the frame as a send. This pure helper does
// the strip: returns true and fills `out` (== before, newline removed)
// when `after` is exactly `before` with one '\n' inserted (or one
// '\n' replacing a selection — the selection case is detected by the
// length falling); false otherwise (text kept, no send).
bool stripInsertedNewline(const std::string &before,
                          const std::string &after, std::string &out);
// Pure: composer height in points for the draft: one line per visual
// line, clamped to 1..5 lines (26 pt per line + chrome). Keeps the
// composer from growing without bound on long pastes.
float composerHeightFor(const std::string &draft);

// ------------------------------------------------------------- schedule pick
// Schedule-date picker state (send-menu "Schedule message").
// Presets are computed from `now`; the custom date/time fields are
// validated by scheduleDate(). All pure.
enum class SchedulePreset {
    None = 0,
    InOneHour,
    TomorrowMorning,  // tomorrow 09:00 local
    NextMondayMorning,
    Custom,
};
struct SchedulePickerState {
    bool open = false;
    int64_t chatId = 0;
    std::string text;  // draft snapshot to schedule ("" = none pending)
    int64_t replyToId = 0;
    SchedulePreset preset = SchedulePreset::TomorrowMorning;
    int year = 0, month = 0, day = 0, hour = 9, minute = 0;  // custom
    bool customInitialised = false;
};
// Days in a month (Gregorian; `month` 1..12, else 0).
int daysInMonth(int year, int month);
// Pure: unix time of a preset relative to `now` (local time).
int64_t presetScheduleDate(SchedulePreset preset, int64_t now);
// Pure: unix time of the picker's custom fields, or 0 when invalid
// (bad month/day/hour/minute, or not in the future relative to `now`).
// Also initialises the custom fields from `now` + 1 day when called
// with customInitialised == false (fills year/month/day, keeps hour).
int64_t scheduleDate(SchedulePickerState &state, int64_t now);
// Draw the picker dialog. Returns the chosen send date (unix seconds)
// once, on confirm (0 = still open / cancelled). Cancel closes the
// picker and returns 0. A date in the past cannot be confirmed
// (the confirm button is disabled with an error note).
int64_t drawSchedulePicker(cui_ctx *ui, SchedulePickerState &state);

// ------------------------------------------------------------ custom-mute pick
// Custom-mute-duration picker state (mute submenu "Custom duration…").
// Presets + a custom value/unit pair; all pure.
enum class MuteUnit { Minutes = 0, Hours, Days, Weeks };
struct MutePickerState {
    bool open = false;
    int64_t chatId = 0;
    int64_t presetSeconds = 8 * 3600;  // 0 = none chosen yet
    bool useCustom = false;
    int customValue = 1;
    MuteUnit customUnit = MuteUnit::Hours;
};
// Pure: seconds for the picker (preset, custom value*unit, or -1 for
// forever when presetSeconds == -1). Returns -2 when nothing valid is
// chosen yet (custom value <= 0).
int64_t mutePickerSeconds(const MutePickerState &state);
// Pure: human label for a mute duration ("8 hours", "2 days",
// "Forever", "1 week").
std::string muteDurationLabel(int64_t seconds);
// Draw the picker dialog. Returns the chosen seconds once, on confirm
// (-1 = forever; -2 = still open / cancelled).
int64_t drawMutePicker(cui_ctx *ui, MutePickerState &state);

// ------------------------------------------------------------ send-files box
// One file staged in the send-files box (boxes-part-r-z.md §7).
struct SendFileItem {
    std::string path;
    std::string name;       // basename (editable via rename)
    int64_t size = 0;       // bytes, 0 = unknown (path may not exist yet)
    bool isPhoto = true;    // photo/video vs document
    bool spoiler = false;   // spoiler effect (photos/videos only)
    int ttlSeconds = 0;     // self-destruct: 0 = keep, 1 = view once,
                            // else seconds (3/10/30/custom)
};
struct SendFilesState {
    bool open = false;
    int64_t chatId = 0;
    int64_t replyToId = 0;
    std::vector<SendFileItem> files;
    char caption[1025] = "";
    bool grouped = true;       // "Group media" (album vs singles)
    bool asDocuments = false;  // "Send as documents" (unchecked = photos)
    bool rememberChoice = false;  // persist grouped/asDocuments
    bool pickerOpen = false;   // CUI file picker sub-dialog
    char pickerPath[1024] = "";
};
// Pure: file kind from extension (photo/video extensions -> photo;
// anything else -> document). Extension list is Telim's own (common
// image/video suffixes); unknown extensions are documents, never
// guessed as photos.
bool pathIsPhoto(const std::string &path);
// Pure: add a file (dedupe by path; "" path rejected). Returns false
// when rejected.
bool sendFilesAdd(SendFilesState &state, const std::string &path);
// Pure: remove / move an item. Returns false for a bad index.
bool sendFilesRemove(SendFilesState &state, size_t index);
bool sendFilesMove(SendFilesState &state, size_t from, size_t to);
// Pure: box title ("Send photo", "Send 3 photos", "Send file", …).
std::string sendFilesTitle(const SendFilesState &state);
// Pure: album inputs for ApiWrap::sendAlbum (grouped photos only;
// caption goes on the first item, as tdesktop does).
std::vector<AlbumItemInput> sendFilesAlbumItems(const SendFilesState &state);
// Draw the box. Returns true on Send (caller sends via ApiWrap / mock
// from the state and closes it), false while open/cancelled. Cancel
// closes without sending.
bool drawSendFilesBox(cui_ctx *ui, SendFilesState &state);

// ----------------------------------------------------------------- share box
// The share/forward box (boxes-part-r-z.md §10): multi-select
// PeerListBox + comment + forward options. State owned by main.cpp.
struct ShareState {
    bool open = false;
    int64_t fromChatId = 0;
    int64_t messageId = 0;  // 0 = share a link/text instead (not used yet)
    boxes::PeerListBoxState peers;
    char comment[1025] = "";
    bool sendCopy = false;      // drop sender names (forward copy)
    bool removeCaption = false;
};
// Draw the box. Returns true on Send (caller forwards to every
// selected chat, then sends the comment as a message to each target
// when non-empty). Cancel closes without sending. Send is disabled
// while nothing is selected.
bool drawShareBox(cui_ctx *ui, data::Session &session, ShareState &state);

// ------------------------------------------------------------ pin-message box
// Pin-message confirm (boxes.md §32, pin_messages_box.cpp: 141 lines):
// confirm pinning one message, optionally without notifying members.
// State owned by main.cpp.
struct PinMessageState {
    bool open = false;
    int64_t chatId = 0;
    int64_t messageId = 0;
    bool disableNotification = false;
};
// Draw the box. Returns 1 on confirm, -1 on cancel, 0 while open.
int drawPinMessageBox(cui_ctx *ui, PinMessageState &state);

// ---------------------------------------------------------- unpin-message box
// Unpin-message confirm (boxes-A): the message menu offers "Unpin"
// only when the message is pinned (menu.cpp flips the label on
// Message::isPinned). Unpinning needs no notify option —
// unpinChatMessage takes only chat/message ids (td_api.tl:15305).
// State owned by main.cpp.
struct UnpinMessageState {
    bool open = false;
    int64_t chatId = 0;
    int64_t messageId = 0;
};
// Draw the box. Returns 1 on confirm, -1 on cancel, 0 while open.
int drawUnpinMessageBox(cui_ctx *ui, UnpinMessageState &state);

// ---------------------------------------------------------------- report box
// Multi-step report flow (boxes-part-r-z.md §2, report_messages_box.cpp):
// the server drives the steps — each reportChat call returns a
// ReportChatResult (td_api.tl:10364-10378) that is either Ok, an
// options list to choose from, a free-text details step, or a
// request to pick the messages to report. There is no local reason
// list: every option comes from the server. The box never invents a
// reason, and a flow that would touch a live service ends in an
// honest disabled/unavailable state when offline.
enum class ReportStep {
    Options = 0,  // server-supplied reason options (first step)
    Text,         // free-text details (server asked for them)
    Messages,     // pick the messages to report (server asked)
    Done,         // server said Ok — thanks + close
    Failed,       // error frame — show the error + close
};

// One server-supplied report option (td_api.tl:4116 reportOption):
// `id` is bytes — in TDLib JSON it arrives as a base64 string and is
// passed back verbatim as reportChat's option_id.
struct ReportOption {
    std::string id;
    std::string text;
};

// Pure: parse one reportChat response frame into its step. An `error`
// frame yields Kind::Error with the server's message; anything that
// is not a ReportChatResult yields Kind::Error with "Unexpected
// response" (never a fake success).
struct ReportResult {
    enum class Kind { Ok, OptionRequired, TextRequired, MessagesRequired,
                      Error } kind = Kind::Error;
    std::string title;  // OptionRequired: title for the option choice
    std::vector<ReportOption> options;
    std::string optionId;   // TextRequired: id for the next reportChat
    bool textOptional = false;  // TextRequired: the user may skip text
    std::string error;  // Error: server error text
};
ReportResult parseReportChatResult(const Json &frame);

// Report-box state, owned by main.cpp. `requestSent` tracks whether
// the current step's reportChat is in flight (pendingExtra is its
// @extra); the caller (main.cpp) issues the request — the draw
// function only renders and reports what the user picked.
struct ReportBoxState {
    bool open = false;
    int64_t chatId = 0;
    std::vector<int64_t> messageIds;  // messages being reported
    ReportStep step = ReportStep::Options;
    std::string title;  // server title for the options step ("" = use
                        // the chosen option's text, per the note)
    std::vector<ReportOption> options;  // current options step's list
    std::string optionId;  // chosen option id, for the next request
    bool textOptional = false;
    char details[1025] = "";  // report text: 0-1024 chars (td_api.tl
                              // reportChat docs; the note's 512 is the
                              // tdesktop field cap, not the TDLib one)
    bool detailsError = false;  // mandatory text missing on submit
    std::string error;          // Failed step: server error text
    int64_t pendingExtra = 0;   // @extra of the in-flight reportChat
    bool requestSent = false;   // a reportChat is in flight / answered
    // Messages step: candidate messages to pick from (id + short text),
    // filled by the caller from the chat window, with selection flags.
    std::vector<std::pair<int64_t, std::string>> messageChoices;
    std::vector<bool> messageSelected;
};
// Issue the reportChat for the state's current step through ApiWrap
// and record the @extra (initial call: option "", ids, text "").
// Returns the @extra (0 when nothing was sent).
int64_t requestReport(ApiWrap &api, ReportBoxState &state);
// Route one TDLib frame into the report state. Consumes the
// ReportChatResult / error frame whose @extra matches
// pendingExtra and advances the step (options -> text -> done, or
// messages -> done). Returns true when consumed.
bool applyReportResponse(ReportBoxState &state, const Json &frame);
// Pure: the message ids selected in the Messages step (empty when
// none selected — the caller must not submit then).
std::vector<int64_t> reportSelectedMessageIds(const ReportBoxState &state);

// What the user did in the report box this frame. `submit` means the
// caller should call requestReport() for the next step (the state
// already holds the chosen option / text / message selection);
// `close` means the box is done (Done/Failed acknowledged, or the
// user cancelled). Both false while the box is just open.
struct ReportBoxAction {
    bool submit = false;
    bool close = false;
};
// Draw the box for the current step. Options: one button per server
// option (clicking submits that option). Text: multi-line details
// field + Report button (mandatory text blocks submit with a field
// error). Messages: checkbox list + Report button (disabled while
// nothing is selected). Done: thanks text + Close. Failed: the
// server error + Close. Back (left button, once an option was
// chosen) returns to the options list.
ReportBoxAction drawReportBox(cui_ctx *ui, ReportBoxState &state);

// ------------------------------------------------------------- calendar jump
// Jump to a date in history (history-part-view.md §5: the search bar's
// jump-to-date). TDLib call is getChatMessageCalendar (td_api.tl
// :13535 — the note's `getChatHistoryCalendar` does NOT exist); it
// returns MessageCalendar (:4010): days in reverse chronological
// order, each day carrying total_count and `message` — the FIRST
// message sent on the day (:4005). Jumping to a date therefore means
// jumping to that day's first message id; a day with no entry has no
// message to jump to and its cell is disabled, never faked.
// UNVERIFIED (td_api.tl doc on getChatMessageCalendar): day
// boundaries follow the TDLib option "utc_time_offset", which Telim
// does not read here — days are keyed by the device's LOCAL timezone,
// so a day's first message can land on the adjacent local day when
// the two offsets differ. The code says so where it matters.
struct CalendarDay {
    int32_t totalCount = 0;
    int64_t firstMessageId = 0;  // the day's first message (jump target)
    int64_t date = 0;            // unix seconds of that message
};
struct CalendarState {
    bool open = false;
    int64_t chatId = 0;
    int year = 0, month = 0;  // displayed month, local time (0 = unset)
    // Days with messages, keyed by local days-since-epoch.
    std::map<int64_t, CalendarDay> days;
    int64_t totalCount = 0;  // MessageCalendar.total_count
    int64_t pendingExtra = 0;  // @extra of the in-flight calendar call
    bool loaded = false;       // at least one page arrived
    int64_t oldestLoadedMessageId = 0;  // from_message_id for paging
    bool morePages = false;    // the last page may not be the oldest
    std::string error;
    int64_t jumpMessageId = 0;  // set once when a day is picked (the
                                // caller jumps, then clears it)
    // Set by the "Load earlier days" button: the caller (history.cpp)
    // issues requestCalendar with oldestLoadedMessageId and clears it.
    bool loadMoreRequested = false;
};
// Pure: local-time parts of a unix time (localtime_r; month 1..12).
void calendarDateParts(int64_t unixTime, int &year, int &month, int &day);
// Pure: days since the local epoch for a unix time (local-time day
// key used by CalendarState::days).
int64_t calendarDayKey(int64_t unixTime);
// Pure: unix time of local midnight for a Y/M/D (mktime), or 0 when
// the date is invalid.
int64_t calendarDayStart(int year, int month, int day);
// Pure: parse a `messageCalendar` frame into its days (newest first)
// plus total_count. A non-calendar frame yields an empty result.
struct ParsedCalendar {
    int64_t totalCount = 0;
    std::vector<CalendarDay> days;
};
ParsedCalendar parseMessageCalendar(const Json &frame);
// Pure: one month-grid cell. day == 0 is a blank (padding) cell.
struct CalendarCell {
    int day = 0;  // 1..31, 0 = blank
    bool hasMessages = false;
    int64_t dayKey = 0;
    int64_t firstMessageId = 0;
};
// Pure: the month grid for (year, month): leading blanks for the
// weekday of the 1st (Monday-first), then one cell per day, flagged
// from `days`. Empty when the month is invalid.
std::vector<CalendarCell> calendarMonthGrid(
    int year, int month, const std::map<int64_t, CalendarDay> &days);
// Issue a getChatMessageCalendar request (filter
// searchMessagesFilterEmpty — all messages) and record the @extra.
// fromMessageId == 0 starts from the last message; otherwise pages
// older days. Returns the @extra (0 when nothing was sent).
int64_t requestCalendar(ApiWrap &api, CalendarState &state, int64_t chatId,
                        int64_t fromMessageId);
// Route one TDLib frame into the calendar state. Consumes the
// messageCalendar response / error frame whose @extra matches
// pendingExtra (merges the page's days, sets loaded / morePages).
// Returns true when consumed.
bool applyCalendarResponse(CalendarState &state, const Json &frame);
// Draw the calendar dialog (month grid + prev/next month + "Load
// earlier days" paging). Returns the jump target message id once,
// when a day is picked (0 while open / cancelled). Cancel closes
// the dialog and returns 0.
int64_t drawCalendarDialog(cui_ctx *ui, CalendarState &state);
// Mock seeding (mock mode only): build the calendar days from a
// chat's loaded messages (first message per local day), so the dialog
// is demonstrable offline. Live mode never calls this.
void seedCalendarDays(CalendarState &state,
                      const std::vector<data::Message> &messages);

// ------------------------------------------------------- delete-message box
// Delete-message confirm (boxes.md §16, delete_messages_box.cpp):
// revoke (delete for everyone) vs delete-for-self, plus "clear this
// chat's history" is NOT offered here (that is the separate clear-
// history flow — the box never claims to do it). State owned by
// main.cpp; replaces the plain kit::confirmBox for messages.
struct DeleteMessageState {
    bool open = false;
    int64_t chatId = 0;
    int64_t messageId = 0;
    bool mine = false;
    bool revoke = true;  // delete for everyone (only meaningful when mine
                         // or an admin; the caller sets the default)
    bool revokeOffered = true;  // false -> the checkbox is hidden
};
// Draw the box. Returns 1 on confirm (state.revoke is the choice),
// -1 on cancel, 0 while open.
int drawDeleteMessageBox(cui_ctx *ui, DeleteMessageState &state);

// ------------------------------------------------------------------ GIF tab
// GIF-tab data for the picker: the inline-bot query state (debounce +
// cache live in inline_bots::InlineQueryState) plus the resolved GIF
// search bot. The picker reads `query.results`; main.cpp drives the
// requests (requestGifSearch) and routes `inlineQueryResults` frames
// (applyGifSearchResponse). Mock mode seeds `mockResults` directly —
// no bot, no network — and the tab shows those.
struct GifTabState {
    inline_bots::InlineQueryState query;
    int64_t botUserId = 0;  // 0 = unresolved
    std::string botUsername;  // from option animation_search_bot_username
    bool botRequested = false;  // getOption sent (live) / N/A (mock)
    int64_t pendingExtra = 0;  // @extra of the in-flight query (0 = none)
    std::vector<inline_bots::InlineResult> mockResults;
    bool mockSeeded = false;
    // Saved GIFs (boxes-A): getSavedAnimations is requested once per
    // picker open (live) and lands in Session::savedAnimations via
    // ApiWrap; this only tracks the request so it is not re-issued.
    bool savedRequested = false;  // getSavedAnimations sent (live)
    int64_t savedPendingExtra = 0;  // @extra of the in-flight request
};
// Seed mock GIF rows (mock mode only): three named animations so the
// tab is demonstrable offline. Live mode never calls this.
void seedMockGifResults(GifTabState &state);
// Pure: should a request be issued for `query` now (debounce +
// cache rules from inline_bots, plus "bot unresolved" guard)?
bool gifSearchNeedsRequest(const GifTabState &state,
                           const std::string &query, int64_t nowMs);
// Build the getInlineQueryResults request for the GIF bot (uses
// inline_bots::buildGetInlineQueryResults). Returns null Json when
// the bot is unresolved.
Json buildGifSearchRequest(const GifTabState &state, const std::string &query,
                           const std::string &offset);
// Route one TDLib frame into the GIF state. Consumes the
// inlineQueryResults response whose @extra matches pendingExtra
// (applies it into query via applyInlineResults) and the matching
// `error` frame. Returns true when consumed.
bool applyGifSearchResponse(GifTabState &state, const Json &frame);
// Pure: the GIF results to show for `query` (live cache first, else
// the seeded mock rows; empty when neither has anything).
const std::vector<inline_bots::InlineResult> *gifResultsFor(
    const GifTabState &state, const std::string &query);

}  // namespace telim::completion
