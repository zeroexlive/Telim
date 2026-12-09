// Telim — inline_bots/ : inline bot results + attach-menu Mini Apps.
//
// Behaviour reference: tdesktop `inline_bots/` as documented in
// ~/workspace/analysis/tdesktop-review/inline_bots.md (behaviour
// reference only — tdesktop is GPLv3, no code copied). The note's §5 is
// the spec; §2–§4 are the layouts/buttons/functionality implemented
// here. TDLib function/field names were verified by grep against
// td_api.tl v1.8.71 (9 Dec 2026) before use:
//   getInlineQueryResults td_api.tl:14677, sendInlineQueryResultMessage
//   :13825 (query_id + result_id), getWebAppUrl :14750, openWebApp
//   :14771, answerWebAppQuery :14779, getMainWebApp :14744,
//   getWebAppLinkUrl :14737, getGuardBotWebAppUrl :14755,
//   getGrossingWebAppBots :14719, getAttachmentMenuBot :15711,
//   toggleBotIsAddedToAttachmentMenu :15717, getWidgetQueryAnswer
//   :14819, downloadFile (file fetching for Mini App downloads).
// There is NO TDLib plural getAttachMenuBots: Telim calls
// getAttachmentMenuBot per bot (note §5).
//
// Presentation: CUI rows per result type (§2.2) instead of the Qt
// mosaic; the floating panel sits above the composer (§2.1). The
// Mini App host panel itself (Ui::BotWebView::Panel in tdesktop) is
// NOT in this directory — this module owns the session/permission
// logic around it (note §6.2) plus the confirm boxes. The actual
// webview embedding + JS bridge is Telim custom work, shared with
// the tgw/ host (see ui/tgw.h); nothing here pretends to render a
// Web App.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::inline_bots {

// ---------------------------------------------------------------- constants
// tdesktop: 400 ms debounce (inline_results_widget.cpp:25), panel
// width 345px / heights 278–640px (chat_helpers.style), grid skip
// 3px, media height 96px, thumb 64px, file icon 44px (note §2.1–2.2).
inline constexpr int kInlineDebounceMs = 400;
inline constexpr int kInlinePanelWidthPx = 345;
inline constexpr int kInlinePanelMinHeightPx = 278;
inline constexpr int kInlinePanelMaxHeightPx = 640;
inline constexpr int kInlineMediaHeightPx = 96;
inline constexpr int kInlineThumbSizePx = 64;
inline constexpr int kInlineFileSizePx = 44;
// Device storage (Mini Apps): 5 MB cap per bot, single value or
// total over the cap makes write return false (note §4).
inline constexpr int64_t kDeviceStorageMaxBytes = 5 * 1024 * 1024;
// Downloads persistence caps (note §4): only completed downloads
// are persisted, 4,096 bots x 16,384 downloads per bot.
inline constexpr size_t kMaxPersistedBots = 4096;
inline constexpr size_t kMaxDownloadsPerBot = 16384;
// Prolong a Mini App session every 60 s while open (note §4).
inline constexpr int kWebViewProlongSeconds = 60;

// ---------------------------------------------------------------- result types
// TDLib inlineQueryResult* types (td_api.tl:8673-8735).
enum class ResultKind {
    Unknown,
    Article,    // inlineQueryResultArticle (also Geo/Venue/Widget rows)
    Photo,      // inlineQueryResultPhoto
    Animation,  // inlineQueryResultAnimation (GIF)
    Sticker,    // inlineQueryResultSticker
    Video,      // inlineQueryResultVideo
    VoiceNote,  // inlineQueryResultVoiceNote
    Audio,      // inlineQueryResultAudio
    Document,   // inlineQueryResultDocument
    Contact,    // inlineQueryResultContact
    Location,   // inlineQueryResultLocation
    Venue,      // inlineQueryResultVenue
    Game,       // inlineQueryResultGame
};

const char *resultKindName(ResultKind kind);
ResultKind resultKindFromTdType(const std::string &tdType);
// Gallery flag flips rendering mode (note §6.3): with gallery off,
// Photo/Sticker/Animation render as Article list rows; with gallery
// on, Article/Geo/Venue/Video/Audio/File/Contact/Game render as
// Thumbnail grid cells. Returns true when this result is a grid cell.
bool isGalleryCell(ResultKind kind, bool gallery);
// Full-line rows stack vertically; grid cells flow into the mosaic.
bool isFullLineRow(ResultKind kind, bool gallery);
// Per-type send restriction checked before sending (note §4.7):
// photos -> SendPhotos, games -> SendGames, files -> the document's
// required right, everything else -> SendOther. Returns the
// restriction key ("SendPhotos" / "SendGames" / "SendDocuments" /
// "SendOther" / "" for unknown kinds).
std::string sendRestrictionFor(ResultKind kind);

struct InlineResult {
    std::string id;
    ResultKind kind = ResultKind::Unknown;
    std::string title;
    std::string description;
    std::string url;         // article / content URL (click opens it)
    std::string thumbUrl;    // thumbnail URL when the bot supplied one
    std::string fileName;    // file / audio rows
    int64_t fileSize = 0;
    int32_t duration = 0;    // video / audio / voice seconds
    std::string phone;       // contact rows
    double latitude = 0;     // location / venue rows
    double longitude = 0;
    bool thumbLoaded = false;  // photo/GIF clicks are swallowed until
                               // the thumbnail is loaded (note §3)
    bool isSavedGif = false;   // saved-GIF variant: hover delete button
    // True when the result must be dropped: unknown type, missing
    // required photo/document, or invalid send-data (note §4.3).
    bool valid = false;
};

// Parse one TDLib inlineQueryResult object. Unknown types, results
// missing their required photo/document, and `text/html` content
// documents (never turned into documents, note §4.9) return
// valid == false. audio/ogg is always a voice message; GIF results
// get the synthetic filename animation.gif(.mp4) + animated flag.
InlineResult parseInlineResult(const Json &j);
// Thumbnail letter: first letter of the second-to-last domain part
// of the result URL, else the first letter of the title (note §2.2).
char thumbnailLetter(const std::string &url, const std::string &title);
// Static map thumbnail centre/zoom for geo/venue results (zoom 15).
std::string mapThumbnailUrl(double latitude, double longitude);

enum class SwitchButtonType { None, StartBot, WebApp };

struct InlineResults {
    int64_t inlineQueryId = 0;
    std::vector<InlineResult> results;
    std::string nextOffset;  // "" = no more pages
    std::string buttonText;  // switch-PM / switch-webview button text
    SwitchButtonType buttonType = SwitchButtonType::None;
    std::string buttonParameter;  // StartBot start token
    std::string buttonUrl;        // WebApp URL
    bool gallery = false;
    bool hasMore() const { return !nextOffset.empty(); }
};

// Parse a TDLib inlineQueryResults object (td_api.tl:8762).
InlineResults parseInlineQueryResults(const Json &j);

// ---------------------------------------------------------------- query flow
// Composer prefix: "@botname query" (note §2.1). Returns false when
// the text is not an inline query (no leading '@', no bot token).
struct InlinePrefix {
    bool isInline = false;
    std::string botUsername;  // without '@'
    std::string query;        // text after "@bot " (may be empty)
    bool botResolved = false; // "looking up bot" while resolving
};
InlinePrefix parseComposerInlinePrefix(const std::string &text);

// One cached query: results + pagination offset + switch button
// (note §4.3 — _inlineCache keyed by query text).
struct CacheEntry {
    InlineResults results;
    int64_t fetchedAtMs = 0;
};

struct InlineQueryState {
    int64_t botUserId = 0;
    std::string botUsername;
    int64_t chatId = 0;
    std::string query;
    bool loading = false;
    bool restricted = false;      // peer forbids inline content
    std::string restrictedText;   // Data::RestrictionError text
    bool restrictedBoostLink = false;  // boosts can lift it
    int selectedIndex = -1;
    std::map<std::string, CacheEntry> cache;  // query text -> entry
    int64_t lastKeystrokeMs = 0;  // debounce clock (ms)
    int64_t lastRequestMs = 0;
    std::string pendingOffset;    // pagination offset for next page
    std::string toast;            // send-error toast ("" = none)
};

// Debounce: a new bot or changed query cancels any in-flight request;
// a cached query is shown immediately; otherwise the request fires
// after kInlineDebounceMs (note §4.1).
bool queryNeedsRequest(const InlineQueryState &state,
                       const std::string &newQuery, int64_t nowMs);
bool queryHasCache(const InlineQueryState &state,
                   const std::string &query);
const CacheEntry *queryCacheLookup(const InlineQueryState &state,
                                   const std::string &query);
void applyInlineResults(InlineQueryState &state, const std::string &query,
                        InlineResults results, int64_t nowMs);
// Scrolling to the bottom re-issues the request with the cached
// next_offset; an empty page clears the offset (note §4.4).
bool queryNeedsNextPage(const InlineQueryState &state,
                        const std::string &query);
// A failed request only clears the loading state — no error UI is
// shown (note §4.5, `// show error?`).
void onInlineQueryFailed(InlineQueryState &state);
// Send gating: photo/GIF clicks are swallowed until the thumbnail
// is loaded; restricted peers show the restricted label instead of
// results; unknown/invalid results are never sent.
bool canChooseResult(const InlineQueryState &state,
                     const InlineResult &result);

// TDLib request builders (sent via TdClient::send; BotsManager
// already wraps getInlineQueryResults / sendInlineQueryResultMessage
// — these builders are the JSON the wrappers send, kept here so the
// UI can also issue them directly without touching ApiWrap).
Json buildGetInlineQueryResults(int64_t botUserId, int64_t chatId,
                                const std::string &query,
                                const std::string &offset);
Json buildSendInlineQueryResultMessage(int64_t chatId, int64_t queryId,
                                       const std::string &resultId,
                                       bool hideViaBot);
// Switch-to-PM: with a switch_webview URL open the Mini App
// (WebViewSourceSwitch); otherwise open the bot chat with the start
// token and record the current chat as the inline-return destination.
enum class SwitchAction { None, OpenBotChat, OpenWebApp };
SwitchAction resolveSwitchAction(const InlineResults &results);

// ---------------------------------------------------------------- attach menu
// Per-bot attach-menu info (attachmentMenuBot, td_api.tl:8470).
struct AttachMenuBot {
    int64_t botUserId = 0;
    std::string name;
    bool supportsSelfChat = false;
    bool supportsUserChats = false;
    bool supportsBotChats = false;
    bool supportsGroupChats = false;
    bool supportsChannelChats = false;
    bool requestWriteAccess = false;
    bool isAdded = false;
    bool showInAttachMenu = false;
    bool showInSideMenu = false;
    bool showDisclaimerInSideMenu = false;
    bool iconLoaded = false;  // a loading icon keeps the menu open
};
AttachMenuBot parseAttachmentMenuBot(const Json &j);
// Attach-menu entry visibility (note §2.7/§3): omitted when the peer
// type does not match the bot's declared choose types, when inline
// sending is forbidden, or when the chat has a per-message Stars
// price. peerKind: "user" / "group" / "channel" / "self" / "bot".
bool attachMenuEntryVisible(const AttachMenuBot &bot,
                            const std::string &peerKind,
                            bool inlineForbidden, bool hasStarsPrice);
// Attach-menu order (note §2.7): Photo or video, Document, Poll,
// To-do, Article, Location, Music, then one entry per attach-menu
// bot. Returns the fixed (non-bot) entries for the peer's send rights.
std::vector<std::string> attachMenuFixedEntries(bool canSendPhotos,
                                                bool canSendDocs,
                                                bool canSendPolls,
                                                bool canAuthorArticles,
                                                bool hasMapsProvider);

Json buildGetAttachmentMenuBot(int64_t botUserId);
Json buildToggleBotInAttachmentMenu(int64_t botUserId, bool isAdded,
                                    bool allowWriteAccess);
Json buildGetGrossingWebAppBots(const std::string &offset, int32_t limit);

// ---------------------------------------------------------------- Mini App open
// Open paths dispatch on the source (note §4.2): button, switch,
// t.me/bot/app link, ?startattach, bot-profile link, main menu,
// attach menu, bot menu, game, bot profile, age verification,
// join-chat. Each ends in one of getWebAppUrl / getMainWebApp /
// getWebAppLinkUrl / getGuardBotWebAppUrl (tdesktop's
// requestSimpleWebView / requestAppWebView / requestChatJoinWebView
// have no same-named TDLib equivalents — use the get*WebApp* family).
enum class WebViewSource {
    Button, Switch, AppLink, StartAttach, BotProfileLink, MainMenu,
    AttachMenu, BotMenu, Game, BotProfile, AgeVerification, JoinChat
};
// Theme params are built by buildThemeParameters() (themeParameters,
// td_api.tl:1235 — int32 0xRRGGBB colours); webAppThemeJson() is the
// same object serialised, for logging / the tgw/ theme bridge.
Json buildThemeParameters(bool dark);
Json buildGetWebAppUrl(int64_t botUserId, const std::string &url,
                       bool dark, const std::string &applicationName);
Json buildGetMainWebApp(int64_t chatId, int64_t botUserId,
                        const std::string &startParameter, bool dark);
Json buildGetWebAppLinkUrl(int64_t chatId, int64_t botUserId,
                           const std::string &shortName,
                           const std::string &startParameter,
                           bool allowWriteAccess, bool dark);
Json buildGetGuardBotWebAppUrl(int64_t queryId, bool dark);
Json buildOpenWebApp(int64_t chatId, int64_t botUserId,
                     const std::string &url, bool dark);
Json buildAnswerWebAppQuery(const std::string &webAppQueryId,
                            const Json &result);
// "tdesktop" is tdesktop's platform string; Telim passes its own.
const char *webAppPlatformString();
// Theme params passed with every Web App open call: the chat theme
// as a JSON object (tgw_theme fields; see ui/tgw.h).
std::string webAppThemeJson(bool dark);

// Mini App confirmations (note §2.6). Trust is sticky per bot: once
// confirmed, the bot never asks again (bot_attach_web_view.cpp:1149).
enum class MiniAppConfirmKind {
    None, OpenApp, WriteAccess, Disclaimer, EmojiStatusAccess,
    SetEmojiStatus, RemoveFromMenu
};
struct MiniAppConfirmState {
    MiniAppConfirmKind kind = MiniAppConfirmKind::None;
    std::string botName;
    int64_t botUserId = 0;
    bool botVerified = false;
    bool botTrusted = false;   // sticky trust — skips future confirms
    bool allowWriteAccess = false;  // write-access checkbox
    bool agreed = false;       // disclaimer checkbox (OK gated on it)
    std::string emojiSetName;
    int32_t emojiDurationSeconds = 0;
    bool open = false;
};
// Open-app confirmation is skipped for verified / already-trusted
// bots (and the old wallet bot — Telim has no wallet bot, so that
// exemption does not apply here).
bool miniAppNeedsOpenConfirm(const MiniAppConfirmState &state);
bool miniAppConfirmOkEnabled(const MiniAppConfirmState &state);
void miniAppConfirmAccepted(MiniAppConfirmState &state);  // marks trusted

// ---------------------------------------------------------------- prepared msg
// "Share Message" preview box (note §2.4): live preview + the line
// "{bot} mini app suggests you to send this message to a chat you
// select." Buttons: "Share With..." -> recipient picker, then "Send"
// + Cancel once a recipient is picked. Closes itself if the previewed
// message is deleted while open.
struct PreparedPreviewState {
    bool open = false;
    std::string botName;
    std::string previewText;
    int64_t previewMessageId = 0;
    bool messageDeleted = false;  // -> box closes itself
    int64_t recipientChatId = 0;
    std::string recipientTitle;
    bool hasRecipient() const { return recipientChatId != 0; }
};
bool preparedPreviewShouldClose(const PreparedPreviewState &state);
std::string preparedPreviewAbout(const std::string &botName);

// ---------------------------------------------------------------- downloads
// Mini App file downloads (note §4): per-bot entries, aggregated
// progress, Open / Cancel / Retry actions; only completed downloads
// are persisted (version 1 store).
enum class DownloadState { Loading, Ready, Failed, Cancelled };
struct DownloadEntry {
    int64_t botUserId = 0;
    std::string botName;
    std::string url;
    std::string fileName;
    std::string localPath;
    DownloadState state = DownloadState::Loading;
    int64_t totalBytes = 0;
    int64_t readyBytes = 0;
    double progress() const {
        return totalBytes > 0 ? (double)readyBytes / (double)totalBytes
                              : 0.0;
    }
};
struct DownloadsProgress {
    int64_t totalBytes = 0;
    int64_t readyBytes = 0;
    int loading = 0;
    int ready = 0;
};
DownloadsProgress aggregateDownloads(
    const std::vector<DownloadEntry> &entries);
std::vector<DownloadEntry> pruneDownloads(
    const std::vector<DownloadEntry> &entries,
    const std::function<bool(const std::string &path, int64_t size)> &exists);
// Download-file confirm box (note §2.5): "{bot} suggests you
// download the following file:" + Download / Cancel. Closing without
// choosing completes with an empty path; if the owning Mini App
// closed while the native dialog was open, nothing is sent.
struct DownloadFileBoxState {
    bool open = false;
    std::string botName;
    std::string fileName;
    std::string chosenPath;   // "" = cancelled / no choice
    bool ownerAppClosed = false;
    bool shouldSend() const { return open && !ownerAppClosed; }
};

// ---------------------------------------------------------------- device storage
// Per-bot key/value device storage (note §4): keys hashed, values
// capped at 5 MB total per bot; a single value over 5 MB or a total
// over 5 MB makes write return false.
class DeviceStorage {
public:
    bool write(const std::string &key, const std::string &value);
    bool read(const std::string &key, std::string &value) const;
    bool erase(const std::string &key);
    void clear();
    int64_t totalBytes() const { return totalBytes_; }
    size_t size() const { return entries_.size(); }

private:
    std::map<std::string, std::string> entries_;
    int64_t totalBytes_ = 0;
};

// ---------------------------------------------------------------- UI state
struct InlineBotsState {
    InlineQueryState query;
    std::vector<AttachMenuBot> attachBots;
    bool attachMenuOpen = false;
    MiniAppConfirmState confirm;
    PreparedPreviewState prepared;
    DownloadFileBoxState downloadBox;
    std::vector<DownloadEntry> downloads;
    bool downloadsPanelOpen = false;  // Mini App downloads panel (dialog)
    DeviceStorage storage;  // per-bot store for the open Mini App
    int64_t openBotUserId = 0;
    std::string openBotName;
    bool webAppPanelOpen = false;
    bool resultsPanelOpen = false;  // floating results panel (dialog)
    std::string webAppUrl;
    int64_t lastProlongMs = 0;  // 60 s prolong clock
    bool mock = false;
};

void seedMockInlineResults(InlineBotsState &state, int64_t chatId);
void seedMockAttachBots(InlineBotsState &state);
void seedMockDownloads(InlineBotsState &state);

// Draw the floating results panel above the composer. Returns true
// when a result was chosen (caller sends it via
// buildSendInlineQueryResultMessage). `mock` = mock data.
bool drawInlineResultsPanel(cui_ctx *ui, InlineBotsState &state,
                            data::Session &session, TdClient &td,
                            bool mock);
// One result row (grid cell or full-line row per isGalleryCell).
// Returns true when the row was clicked.
bool drawInlineResultRow(cui_ctx *ui, const InlineResult &result,
                         bool gallery, bool selected);
// Attach-menu bot entries (paperclip menu), in menu order.
void drawAttachMenuBots(cui_ctx *ui, InlineBotsState &state,
                        const std::string &peerKind,
                        bool inlineForbidden, bool hasStarsPrice);
// Mini App confirmation dialogs (open / write-access / disclaimer /
// emoji-status / remove-from-menu). Returns true while a dialog is open.
bool drawMiniAppConfirmDialog(cui_ctx *ui, InlineBotsState &state);
// "Share Message" prepared-message preview box.
bool drawPreparedPreviewDialog(cui_ctx *ui, InlineBotsState &state);
// "Download File" confirm box.
bool drawDownloadFileDialog(cui_ctx *ui, InlineBotsState &state);
// Per-bot Mini App downloads list (Open / Cancel / Retry).
void drawInlineDownloadsPanel(cui_ctx *ui, InlineBotsState &state);
// The Mini App host panel chrome (bot name + verified badge, Open Bot
// / Remove from menu). The rendered Web App itself is the tgw/ host
// surface — see ui/tgw.h; this draws only the native chrome, and an
// honest placeholder while no engine exists (TODO P3).
void drawMiniAppPanel(cui_ctx *ui, InlineBotsState &state, TdClient &td,
                      bool mock);

}  // namespace telim::inline_bots
