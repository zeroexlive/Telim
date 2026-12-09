// Telim — history/: the message list widget + composer.
//
// Behaviour reference: tdesktop `history/` as documented in
// ~/workspace/analysis/tdesktop-review/history.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec:
//   * History pages via getChatHistory (30 first, 50 after), single
//     message via getMessage, by date via getChatMessageByDate.
//   * Send / edit / delete via sendMessage / editMessageText /
//     deleteMessages; in-chat search via searchChatMessages.
//   * Pinned strip via getChatPinnedMessage (one message at a time;
//     the full pinned section is a separate screen — history.md §7.10).
//   * Mark read via viewMessages / readAllChatMentions; reactions via
//     setMessageReactions / addMessageReaction / removeMessageReaction.
//   * Scroll / preload / jump-to-bottom / unread bar / swipe-back /
//     pull-to-next-channel / toasts / selection / keyboard nav are pure
//     client UI with no TDLib equivalent (history.md §5).
//
// Composer-location correction (INDEX.md verification note + history
// §5): the review's "composer file (7,022 lines)" claim is UNCONFIRMED
// — no `*composer*` file exists under `history/` or `ui/chat/` in the
// clone. The composer behaviour in this tranche is located in
// `history/history_widget.cpp` (12,137 lines: `HistoryWidget`, which
// owns the message field and the send path) plus the `view/controls/`
// satellites the note inventories; Telim's composer is built from that
// description, not from a file that does not exist.
//
// Model gaps (honest, not faked): Telim's data::Message (model.h) does
// not yet carry forward_info, edit flags, or reactions — TDLib delivers
// all three inside the `message` object, but Session::messageFromTl
// drops them. The view model below exposes forwardedFrom / edited /
// reactions fields so the rendering is ready; they stay empty/false
// until the model grows (P2 model work). Nothing here invents a
// forwarded sender, an edit mark, or a reaction count.
//
// (Updated 9 Dec 2026, core-messaging integration: the model DOES carry
// them now — Message::forwardedFrom / edited / reactions are parsed in
// messageFromTl — and buildMessageViews fills the view fields from
// them.)
//
// The composer itself never calls ApiWrap: drawHistory returns the text
// to send in HistoryAction::sendText and main.cpp calls
// ApiWrap::sendText (local-echo contract: the echo is inserted first,
// then the request is sent).

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "ui/chat_helpers.h"
#include "ui/completion.h"

namespace telim::history {

// Day label for a date divider ("Today" / "Yesterday" / weekday /
// date). The 2-arg form takes `now` explicitly so tests can pin it;
// the 1-arg form uses the current local time. Days are compared in
// local time, like tdesktop's date dividers.
std::string formatDayLabel(int64_t unixSeconds, int64_t nowUnixSeconds);
std::string formatDayLabel(int64_t unixSeconds);

// Status text for one message (history.md §2.11 bottom info line):
// "Sending…", "Sent", "Read", "Failed" (+ the failure error when set).
std::string statusTextFor(const data::Message &message);

// One reaction on a message, for the reactions row under a bubble
// (history.md §5: setMessageReactions family). Empty in this tranche:
// the model carries no reactions yet — see the header note.
struct ReactionView {
    std::string emoji;
    int count = 0;
    bool mine = false;
};

// One message, prepared for rendering. Built by buildMessageViews from
// the chat window (oldest first, as Session stores it).
struct MessageView {
    const data::Message *message = nullptr;
    bool showDateDivider = false;  // first message of a new local day
    std::string dateLabel;         // divider label when shown
    bool showSender = false;       // first bubble of a sender group
    bool grouped = false;          // continues the previous bubble
    bool lastInGroup = false;      // last bubble of the group (avatar /
                                   // status go here, like cui_chat_opts)
    const data::Message *replyTo = nullptr;  // resolved quote target,
                                             // or nullptr when it is not
                                             // in the window (dangling)
    std::string replyQuote;        // quoted text ("" when unresolved)
    std::string forwardedFrom;     // "" — model gap, see header note
    bool edited = false;           // false — model gap, see header note
    std::vector<ReactionView> reactions;  // empty — model gap
    std::string statusText;        // statusTextFor(*message)
};

// Build the view models for a chat window: date-divider insertion,
// sender grouping (consecutive messages from the same sender collapse
// the avatar/name — a new day breaks a group), reply-quote lookup
// (resolve replyToId against the chat window), status text.
// Grouping follows the existing main.cpp rule (same sender + same
// mine-ness) extended with the day break.
std::vector<MessageView> buildMessageViews(const data::Chat &chat);

// Look a message id up in a chat window (the reply-quote lookup).
const data::Message *findMessageInWindow(const data::Chat &chat,
                                         int64_t messageId);

// ------------------------------------------------------------ composer state
// Per-open-chat composer state, owned by main.cpp. The draft buffer is
// the live composer text; it is restored from Session::draft (Local)
// when the chat changes and saved back on every change, so a draft
// survives leaving the chat (history.md §2.3 field states; drafts in
// model.h: the 7-way DraftKey space — the composer uses Local here).
struct HistoryState {
    char draftBuf[4097] = "";  // TDLib messageLength default limit 4096
    int64_t draftChatId = 0;   // chat the buffer currently holds
    bool draftLoaded = false;
    int64_t replyToId = 0;     // message being replied to (0 = none)
    int64_t editingChatId = 0;  // chat the edit in progress belongs to
    int64_t historyRequestedForChat = 0;  // getChatHistory sent once
    int64_t pinnedRequestedForChat = 0;   // getChatPinnedMessage sent once
    int64_t pinnedRequestExtra = 0;       // @extra of the pinned request
    int64_t pinnedMessageId = 0;          // 0 = none / not yet known
    std::string pinnedText;               // pinned message text ("")
    bool pinnedBarDismissed = false;
    // Composer helpers (wired by main.cpp): emoji/sticker picker panel
    // state, whether the panel is open, whether the live connection is
    // up (bot keyboards are inert while offline), and the message being
    // edited (0 = composing new).
    chathelpers::PickerState picker;
    bool pickerOpen = false;
    bool connected = false;
    int64_t editingMessageId = 0;
    // In-chat search (completion tranche, history-part-view.md §5:
    // searchChatMessages + jump-to-date via getChatMessageCalendar —
    // boxes-A: the calendar dialog lives in completion::CalendarState
    // and jumps to the picked day's first message id) + jump-to-message
    // state, shared by search results, the pinned bar and global-search
    // rows.
    completion::ChatSearchState search;
    completion::CalendarState calendar;  // jump-to-date dialog (boxes-A)
    int64_t searchChatId = 0;  // chat the search state belongs to
    int64_t jumpToMessageId = 0;  // pending scroll target (0 = none)
    int64_t highlightMessageId = 0;  // current jump/search target
    int64_t jumpHistoryRequestedFor = 0;  // target already paged for
    // GIF tab data for the picker (owned by main.cpp): the live query
    // state + resolved bot. Null until main.cpp wires it (picker then
    // shows the GIF tab with mock rows only in mock mode).
    completion::GifTabState *gifTab = nullptr;
    // Live-search debounce clock (ms since epoch) for the query field.
    int64_t searchLastChangeMs = 0;
    // mediaThumbnailFor returns a CACHED cui_texture for a message's
    // media (0 when not downloaded / not an image). The cache lives in
    // main.cpp because cui_image_load decodes from disk on every call
    // and must not run per frame. Unset = no thumbnails drawn.
    std::function<cui_texture(cui_ctx *ui, const data::Message &m)>
        mediaThumbnailFor;
    // Pre-edit draft (profiles tranche polish): the composer's draft
    // before an edit started. While editing, typing must NOT clobber
    // the Session Local draft (saveDraftFromState is skipped), so
    // cancel restores exactly this text — not the edited text.
    std::string preEditDraft;
};

// Pure draft helpers (testable without CUI). restoreDraftIntoState
// saves the buffer back to the previous chat first when the chat
// changed, then loads the new chat's Local draft. saveDraftFromState
// writes the buffer (or clears it when empty). clearDraftForChat
// clears the stored Local draft and the buffer.
// beginEditDraft stashes the composer's current draft in preEditDraft
// and loads the message text into the buffer; cancelEditDraft restores
// the stashed draft (the pre-edit draft, never the edited text) and
// clears the edit state. Both are pure and testable.
void restoreDraftIntoState(data::Session &session, int64_t chatId,
                           HistoryState &state);
void saveDraftFromState(data::Session &session, int64_t chatId,
                        const HistoryState &state);
void clearDraftForChat(data::Session &session, int64_t chatId,
                       HistoryState &state);
void beginEditDraft(HistoryState &state, int64_t chatId, int64_t messageId,
                    const std::string &messageText);
void cancelEditDraft(HistoryState &state);

// What drawHistory reports. The composer never calls ApiWrap: the text
// to send comes back in sendText (main.cpp calls ApiWrap::sendText,
// which inserts the local echo first). replyToId is the message the
// user chose to reply to (also applied to state.replyToId so the
// composer bar shows immediately); contextMenuMessageId is the message
// whose menu was opened (main.cpp builds the full menu —
// edit/delete/forward — from it); retryMessageId is a failed message
// the user asked to retry.
struct HistoryAction {
    int64_t replyToId = 0;
    int64_t contextMenuMessageId = 0;
    int64_t retryMessageId = 0;
    // Media (P2 tranche): the user clicked a photo/video/document
    // attachment (open the media viewer), pressed play on a
    // voice/audio message (play via the audio engine), or asked to
    // download a not-yet-downloaded file. main.cpp acts on these.
    int64_t openMediaMessageId = 0;
    int64_t playVoiceMessageId = 0;
    int64_t downloadMediaMessageId = 0;
    std::string sendText;
    int64_t sendReplyToId = 0;
    int menuAction = 0;  // a menu::MenuAction value, or 0 (see ui/menu.h)
    bool sendIsEdit = false;  // sendText edits editingMessageId
    int64_t sendEditMessageId = 0;  // message id when sendIsEdit
    chathelpers::KeyboardAction keyboardAction;  // bot-keyboard press
    int64_t keyboardMessageId = 0;  // message the keyboard belongs to
    // Completion tranche: the composer's send-options ("⋯") menu choice
    // (a MenuAction: kSendSilent / kSchedule / kSendWhenOnline), the
    // attach button (opens the send-files box), and a GIF-tab pick
    // (inline result id + the query it came from, for
    // sendInlineQueryResultMessage).
    int sendMenuAction = 0;
    bool attachRequested = false;
    bool gifChosen = false;
    std::string gifResultId;
    int64_t gifQueryId = 0;
    int64_t gifBotUserId = 0;
    // Boxes-A: a per-sticker cell pick (sticker file id + emoji, from
    // the picker) and a saved-GIF pick (animation file id). main.cpp
    // sends them via ApiWrap::sendSticker / sendAnimation (live) or a
    // local echo (mock). A set-level pick (stickerFileId == 0) is not
    // reported — the picker toasts about it instead.
    bool stickerChosen = false;
    int64_t stickerFileId = 0;
    std::string stickerEmoji;
    bool savedGifChosen = false;
    int32_t savedGifFileId = 0;
};

// Draw the message list + composer for one chat: pinned-message bar at
// the top (wired from ApiWrap::getChatPinnedMessage where data exists;
// honest empty state — no bar — where it does not), date dividers,
// bubbles (incoming/outgoing, grouped, with reply quotes, forwarded
// headers, edited marks, reactions row, and status — Sending / Sent /
// Read / Failed with a retry affordance on Failed), typing indicator,
// reply-to bar in the composer, and the composer itself (kit::field,
// per-chat draft restore/save, send on Enter via the action return).
// Requests history once per chat (getChatHistory, 50) when the window
// is not loaded yet. The pinned request is sent once per chat; its
// response is routed by applyPinnedMessageResponse below.
HistoryAction drawHistory(cui_ctx *ui, data::Session &session, int64_t chatId,
                          HistoryState &state, ApiWrap &api);

// Pinned-message response routing. ApiWrap::handleUpdates has no
// pinned-message store (the `message` response to getChatPinnedMessage
// is ignored there unless it is a send echo), so the caller invokes
// this from the update pump for every frame. It consumes the `message`
// frame whose @extra matches state.pinnedRequestExtra (fills
// pinnedMessageId / pinnedText) and the matching `error` frame (no
// pinned message: clears the bar). Returns true when consumed.
bool applyPinnedMessageResponse(HistoryState &state, int64_t chatId,
                                const Json &frame);

}  // namespace telim::history
