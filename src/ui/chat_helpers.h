// Telim — chat helpers: emoji/sticker picker, composer autocomplete,
// bot commands and bot reply keyboards (chat_helpers/ tranche).
//
// Behaviour reference: tdesktop `Telegram/SourceFiles/chat_helpers/` as
// documented in ~/workspace/analysis/tdesktop-review/chat_helpers.md
// (own words; no tdesktop code copied, tdesktop is GPLv3). The note's §5
// is the spec:
//   * Picker panel (TabbedSelector, tabs Emoji/Stickers/Gifs/Masks):
//     Telim builds the panel on CUI. GIFs and Masks tabs are BUILT in
//     the completion tranche: GIFs from inline-bot results (the GIF
//     search bot from option "animation_search_bot_username", via
//     inline_bots::buildGetInlineQueryResults; saved GIFs come from
//     getSavedAnimations into Session::savedAnimations — boxes-A) and
//     masks from mask sticker sets (stickerType "stickerTypeMask",
//     filterMaskStickerSets). Per-sticker cells are boxes-A: the picker
//     renders one cell per sticker in a set (Session::StickerSet::
//     stickers) and hands the caller the sticker file id.
//   * Autocomplete (FieldAutocomplete, four types Mentions/Hashtags/
//     BotCommands/Stickers): pure logic here, no CUI dependency.
//   * Bot reply keyboard (BotKeyboard): rendered from the reply-markup
//     model above the composer; buttons are inert without a live
//     connection.
//   * Emoji keywords: TDLib serves no keyword list, so Telim carries its
//     own small keyword/shortcode table (emojiTable()). It is a starter
//     table, not the full language-pack list — see the comment there.
//
// Nothing in this module calls ApiWrap or TDLib. The picker and the
// keyboards return action structs; main.cpp (the caller) inserts the
// chosen emoji into the composer, sends the chosen sticker, or answers
// the callback query via the BotsManager.

#pragma once

#include <cui/cui.h>

#include <cstdint>
#include <string>
#include <vector>

#include "data/model.h"
#include "ui/inline_bots.h"

namespace telim::chathelpers {

// ---------------------------------------------------------------- emoji table
// One row of Telim's own emoji keyword table (chat_helpers.md §4:
// TDLib does not serve emoji keywords). Starter table only (~40 common
// emoji across the note's 7 categories); the full language-pack list
// arrives with the language-pack work, not here.
struct EmojiEntry {
    std::string emoji;     // UTF-8, e.g. "\xF0\x9F\x98\x80"
    std::string name;      // e.g. "grinning face"
    std::string shortcode; // e.g. "grin"
    std::string category;  // one of the 7 category names below
};
const std::vector<EmojiEntry> &emojiTable();
// The 7 category headings (chat_helpers.md §2.2: lng_emoji_category1..7).
const char *emojiCategoryName(int index);  // 0..6, else nullptr

// ---------------------------------------------------------------- picker
// Tabs (chat_helpers.md §2.1: SelectorTab { Emoji, Stickers, Gifs,
// Masks }). All four are built now; the GIF tab needs a GifTabInput
// (null = the tab shows its empty state), the Masks tab filters the
// caller's set ids by stickerType.
enum class PickerTab { Emoji = 0, Stickers = 1, Gifs = 2, Masks = 3 };

// GIF-tab input for the picker (completion tranche): the results to
// show for the current picker search text (live inline-bot results
// or mock rows, owned by the caller), whether a request is in flight,
// and the query/bot the results came from (needed to send the pick).
// Boxes-A: `saved` is the Session's saved animations
// (getSavedAnimations) shown above the inline results while the
// search is empty; `savedLoading` is true while that request is in
// flight.
struct GifTabInput {
    const std::vector<inline_bots::InlineResult> *results = nullptr;
    bool loading = false;
    int64_t queryId = 0;
    int64_t botUserId = 0;
    const std::vector<data::SavedAnimation> *saved = nullptr;
    bool savedLoading = false;
};

struct PickerState {
    PickerTab tab = PickerTab::Emoji;
    char search[128] = "";
    // Recent emoji, most-recent first, capped at kMaxRecent. Seeded by
    // the caller (persisted with the Fluid/appearance settings in a
    // later tranche); noteRecentEmoji() maintains the order/cap.
    std::vector<std::string> recentEmoji;
    bool open = true;
    static constexpr size_t kMaxRecent = 16;
};

// What the caller does with a picker choice:
//   - emoji chosen: insert `emoji` into the composer at the cursor.
//   - sticker chosen (boxes-A): `isSticker` is true and `stickerFileId`
//     names the individual sticker (from Session::StickerSet::stickers,
//     plumbed per-sticker through the model); `stickerSetId` still
//     names the set it came from. The caller sends it with
//     ApiWrap::sendSticker. A set-level choice (stickerFileId == 0)
//     only happens when the set arrived without per-sticker data.
//   - GIF chosen: `isGif` is true and `gifResultId` names the inline
//     result; the caller sends it with sendInlineQueryResultMessage
//     (queryId/botUserId come from the GifTabInput that supplied it).
//   - saved GIF chosen (boxes-A): `isSavedGif` is true and
//     `savedGifFileId` is the animation file id; the caller sends it
//     with ApiWrap::sendAnimation.
struct PickerChoice {
    bool chosen = false;
    bool isSticker = false;
    bool isGif = false;
    bool isSavedGif = false;
    std::string emoji;        // emoji choice: the UTF-8 emoji to insert
    int64_t stickerSetId = 0; // sticker choice: the set id
    std::string stickerSetName;
    int64_t stickerFileId = 0;  // sticker choice: the sticker file id
    std::string stickerEmoji;   // sticker choice: the sticker's emoji
    std::string gifResultId;  // GIF choice: the inline result id
    int32_t savedGifFileId = 0;  // saved-GIF choice: animation file id
};

// Pure: maintain the recent-emoji list (prepend, dedupe, cap).
void noteRecentEmoji(PickerState &state, const std::string &emoji);
// Pure: emoji matching `query` (name/shortcode substring, case-insensitive),
// recent first, then table order. Empty query returns the recent list
// followed by the table.
std::vector<EmojiEntry> filterEmoji(const PickerState &state,
                                    const std::string &query);
// Pure: sticker sets (looked up in the Session by id) matching `query`
// (title/name substring, case-insensitive). Empty query returns all.
std::vector<data::StickerSet> filterStickerSets(
    const data::Session &session, const std::vector<int64_t> &setIds,
    const std::string &query);
// Pure: mask sticker sets only (stickerType "stickerTypeMask" —
// chat_helpers.md §2.1 SelectorTab::Masks), matching `query` the same
// way. Empty query returns all mask sets.
std::vector<data::StickerSet> filterMaskStickerSets(
    const data::Session &session, const std::vector<int64_t> &setIds,
    const std::string &query);

// Render the picker panel. `setIds` are the sticker-set ids the caller
// tracks (from StickerSetUpdated events) — Session has no enumerate-all
// sticker-sets accessor, so the caller owns the id list. `gif` supplies
// the GIF tab's results (nullptr = GIF tab shows its empty state).
// Returns the choice made this frame (chosen=false while the picker is
// just open). The picker never writes into the composer itself.
PickerChoice drawEmojiPicker(cui_ctx *ui, data::Session &session,
                             PickerState &state,
                             const std::vector<int64_t> &setIds,
                             const GifTabInput *gif = nullptr);

// ---------------------------------------------------------------- autocomplete
// The four FieldAutocomplete types (chat_helpers.md §2.5). `:` maps to
// the sticker/emoji-shortcode type: the candidate is an emoji to insert.
enum class TriggerKind { None, Mention, Hashtag, BotCommand, EmojiShortcode };

struct BotCommand {
    std::string command;      // without leading '/', e.g. "start"
    std::string description;  // bot's description of the command
    int64_t botId = 0;
    std::string botUsername;  // without '@'
};

struct AutocompleteCandidate {
    std::string display;     // row text, e.g. "@alice" or ":grin: 😀"
    std::string insertText;  // text replacing the trigger word
    int64_t peerId = 0;      // mentions only
    int score = 0;           // higher ranks first
};

struct AutocompleteResult {
    TriggerKind kind = TriggerKind::None;
    std::string query;        // text after the trigger char, up to cursor
    size_t replaceStart = 0;  // byte offset of the trigger char
    size_t replaceEnd = 0;    // byte offset of the cursor
    std::vector<AutocompleteCandidate> matches;  // ranked, capped at 8
};

// Pure, no CUI. Detects the trigger at `cursor` (byte offset into
// `text`): `@` mentions, `#` hashtags, `/` bot commands, `:`
// emoji shortcodes. The trigger word must start at the beginning of the
// text or after whitespace; anything else yields kind None. Ranking:
// prefix matches outrank substring matches (see the .cpp).
AutocompleteResult suggest(const std::string &text, size_t cursor,
                           const std::vector<data::Peer> &peers,
                           const std::vector<std::string> &hashtags,
                           const std::vector<BotCommand> &commands);

// Pure: WrapCommandInChat (chat_helpers.md §3 row 20) — in a group, a
// command with no '@' gets "@bot" appended so the right bot answers;
// in a 1:1 chat (or when the command already has one) it is unchanged.
std::string wrapCommandInChat(const std::string &command,
                              const std::string &botUsername, bool isGroup);

// Pure: the emoji-suggestions popup (chat_helpers.md §2.6) — emoji whose
// name/shortcode matches a typed word, for replacing the word.
std::vector<AutocompleteCandidate> suggestEmojiForWord(const std::string &word);

// ---------------------------------------------------------------- bot keyboards
// One button of an inline keyboard (td_api.tl:4615 inlineKeyboardButton)
// or a custom keyboard (td_api.tl:4550 keyboardButton). `type` is the
// TDLib type name without the prefix, e.g. "callback", "url",
// "switchInline", "copyText", "user", "buy", "game", "webApp",
// "loginUrl", "callbackWithPassword", "disabled" (inline) or "text",
// "requestPhoneNumber", "requestLocation", "requestPoll",
// "requestUsers", "requestChat", "requestManagedBot", "webApp"
// (custom). `data` holds the callback payload (bytes as received —
// base64 in TDLib JSON) for callback types, the query for switchInline,
// the text for copyText. `url` holds the URL for url/webApp/loginUrl.
struct InlineButton {
    std::string text;
    std::string type;  // see above; "" when unknown
    std::string data;
    std::string url;
    int64_t userId = 0;
    bool disabled = false;
};

struct InlineKeyboard {
    std::vector<std::vector<InlineButton>> rows;
    bool forceReply = false;
};

// Pure: parse a message's stored replyMarkupJson. "" / null / malformed
// JSON yields an empty keyboard. replyMarkupRemoveKeyboard and
// replyMarkupForceReply yield empty rows (nothing to render); only
// replyMarkupInlineKeyboard and replyMarkupShowKeyboard produce rows.
// The reply-markup model lives in history/, not chat_helpers/ — the
// per-type behaviour in the note is UNVERIFIED there, so this parser
// preserves the type + payload verbatim and lets the caller decide.
InlineKeyboard parseReplyMarkup(const std::string &replyMarkupJson);
// Pure: which kind of markup this is: "inline", "keyboard",
// "remove", "force_reply", or "" (none / unknown).
std::string replyMarkupKind(const std::string &replyMarkupJson);

// What a keyboard-button press returns to main.cpp. `pressed` is false
// when nothing was pressed this frame (including when the buttons are
// inert for lack of a live connection). main.cpp handles the button by
// type: callback → BotsManager/getCallbackQueryAnswer, url/webApp →
// open link, text (custom keyboard) → send as a message, copyText →
// copy to clipboard, request* → the request flow (not implemented yet).
struct KeyboardAction {
    bool pressed = false;
    int row = -1;
    int col = -1;
    InlineButton button;
};

// Render the inline keyboard attached to `msg` (below the message, in
// the chat view). Renders nothing when msg.replyMarkupJson is empty or
// not an inline keyboard. When `connected` is false the buttons are
// drawn disabled and can never report pressed — a tap must never claim
// to have done something it did not.
KeyboardAction drawInlineKeyboard(cui_ctx *ui, const data::Message &msg,
                                  bool connected);
// Render a bot's custom keyboard (replyMarkupShowKeyboard) above the
// composer. Same inert-when-offline rule as drawInlineKeyboard.
// Renders nothing when there is no custom keyboard.
KeyboardAction drawReplyKeyboard(cui_ctx *ui, const data::Message &msg,
                                 bool connected);

}  // namespace telim::chathelpers
