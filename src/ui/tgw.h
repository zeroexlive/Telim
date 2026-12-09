// Telim — tgw/ : Telegram Web Apps / games host + JS bridge surface.
//
// Behaviour reference: tdesktop `tgw/` as documented in
// ~/workspace/analysis/tdesktop-review/tgw.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the
// spec; §2–§4 are the layouts/buttons/functionality implemented here.
// TDLib names verified by grep against td_api.tl v1.8.71:
//   messageWidget :6165 (width/height/html/public_data/chat_data/
//   widget_id/caption/can_send_queries/can_send_background_queries),
//   inputMessageWidget :7200, inputMessageSharedWidget :7207,
//   getWidgetQueryAnswer :14819, widgetQueryTypeData/SignData/
//   SentTransaction :8811-8821, widgetQueryAnswer :8825,
//   getWebAppUrl :14750, openWebApp :14771, answerWebAppQuery :14779.
//
// THE SANDBOXED ENGINE IS OPEN CUSTOM WORK (TODO P3). tdesktop does
// NOT use a webview here: it renders widgets with a bespoke sandboxed
// Rust engine ("twidget") in a helper process and rasterises display
// lists with QPainter. The twidget crate and its protocol docs are
// NOT in this clone (empty submodules), so the engine's HTML/CSS/JS
// feature set, the exact JS bridge method list, and STORAGE_QUOTA_BYTES
// are UNVERIFIED (tgw.md §7). This module therefore builds the host
// scaffolding + bridge surface per the note — runtime states, start
// policy + crash counting, bridge method dispatch + validation,
// theme/storage handling, canvas limits, failure/offline behaviour —
// and marks the engine itself explicitly as the open item, with an
// honest placeholder in the UI. It NEVER fakes a rendered widget.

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

namespace telim::tgw {

// ---------------------------------------------------------------- constants
// tgw_renderer.h:26-28; tgw.style:18; tgw_runtime.cpp:82-83;
// tgw_kept_budget.h:13; tgw_runtime.cpp:84-95; tgw_bridge.cpp:28.
inline constexpr int kWidgetMinWidthPx = 200;
inline constexpr int kWidgetMinHeightPx = 50;
inline constexpr int kWidgetMaxHeightPx = 600;
inline constexpr int kWidgetPageMaxHeightPx = 4000;
inline constexpr int kWidgetPlaceholderHeightPx = 160;
inline constexpr int kWidgetMaxAlive = 8;       // at most 8 live widgets
inline constexpr int kWidgetMaxCrashes = 2;     // 2 crashes in a row = stopped
inline constexpr int kKeptPictureLimitMB = 48;  // kept-still budget
inline constexpr int kWidgetLogMaxNotes = 100;
inline constexpr int kWidgetLogMaxLineChars = 240;
inline constexpr int64_t kWidgetLogMaxBytes = 128 * 1024;
inline constexpr int kWidgetQueryTimeoutSeconds = 30;
inline constexpr int kWidgetHelperMaxFailures = 3;  // in 60 s
inline constexpr int kWidgetHelperFailureRunSeconds = 60;
inline constexpr int kWidgetHelperIdleSeconds = 30;
// Canvas limits (tgw_canvas.cpp:16-27; tgw_renderer_rules.h:54-60).
inline constexpr int kCanvasMaxSidePx = 8192;
inline constexpr int kCanvasMaxCount = 128;
inline constexpr int64_t kCanvasMaxBitmapBytes = 128 * 1024 * 1024;
// Painter budgets (tgw_painter.h:36-39).
inline constexpr int kMaxRasterMs = 1000;
inline constexpr int kMaxRecordMs = 500;
inline constexpr int64_t kMaxPagePixels = 32 * 1024 * 1024;
// Hosted wire (tgw_hosted_wire.h:22-33).
inline constexpr int64_t kHostedMaxMessageBytes = 32 * 1024 * 1024;
inline constexpr int64_t kHostedMaxFrameBytes = 8 * 1024 * 1024;
// Storage quota: STORAGE_QUOTA_BYTES comes from the missing
// twidget/sdk_policy.h — UNVERIFIED (tgw.md §7). Telim's choice
// below is labelled as such and must be re-checked against the
// engine docs when they arrive.
inline constexpr int64_t kWidgetStorageQuotaBytes = 5 * 1024 * 1024;
// Menu-press answer deadline (tgw_renderer.h:31).
inline constexpr int kMenuAnswerDeadlineMs = 150;

// ---------------------------------------------------------------- engine status
// TODO(P3): the sandboxed HTML engine. Telim has no twidget engine
// yet — no helper process, no display-list rasteriser, no canvas
// backend. EngineNotAvailable is the only honest status until the
// engine work lands; the UI shows the placeholder + stopped badge
// text for it, never a pretend render.
enum class EngineStatus {
    NotAvailable,  // TODO(P3): no sandboxed engine in Telim yet
    Available,     // engine present (helper process + rasteriser)
};
EngineStatus engineStatus();
// What is still missing for the engine (TODO P3), for the report/UI.
std::vector<std::string> engineMissingPieces();

// ---------------------------------------------------------------- widget media
// messageWidget content (td_api.tl:6165). The payload is
// zlib/gzip-compressed HTML; UnpackPayload inflates it with no
// client-side size cap ("the server enforces payload limits").
struct WidgetMedia {
    int32_t width = 0;
    int32_t height = 0;
    std::string html;        // compressed payload (as received)
    std::string publicData;
    std::string chatData;
    int64_t widgetId = 0;
    std::string caption;
    bool showCaptionAboveMedia = false;
    bool isCopy = false;     // forwarded copy keeps the same fields
    bool canSendQueries = false;
    bool canSendBackgroundQueries = false;
    std::string chatType;    // Private / Group / Supergroup / Channel
    bool walletAvailable = false;
};
WidgetMedia parseWidgetMedia(const Json &j);  // j = messageWidget object
// Chat-list / notification stub text (lng_in_dlg_widget = "Widget").
const char *widgetStubText();
// Height protocol (§2.1): placeholder while unknown, clamped
// 50–600 for bubbles, up to 4000 for bot profile pages.
int clampWidgetHeight(int heightPx, bool isProfilePage);
int widgetPlaceholderHeight();
// Stored height is re-applied only within 50–600 px (§4).
bool storedHeightApplies(int heightPx);

// ---------------------------------------------------------------- runtime states
enum class RuntimeState {
    Idle, Waiting, Constructing, Live, Released, Stopped, Failed
};
const char *runtimeStateName(RuntimeState s);

// One widget instance in the runtime. Crash counting is per message
// content (same HTML), not per view; a healthy live run clears the
// count (breakCrashRun). Kept stills: when a live widget scrolls off
// screen or is released, its last picture is kept so the bubble does
// not go blank (budgeted at 48 MB total).
struct WidgetInstance {
    int64_t widgetId = 0;
    std::string contentKey;  // hash of the HTML payload (message memory)
    RuntimeState state = RuntimeState::Idle;
    int crashesInRow = 0;
    int heightPx = 0;
    bool hidden = false;     // scrolled off screen
    bool heavy = false;      // release candidate under pressure
    int64_t lastHiddenMs = 0;
    bool hasStill = false;   // kept last picture
    std::string stopReason;  // e.g. "2 crashes in a row."
};

struct WidgetRuntime {
    std::vector<WidgetInstance> widgets;
    int keptStillBytes = 0;
    int64_t nowMs = 0;
};

WidgetInstance *findWidget(WidgetRuntime &rt, int64_t widgetId);
int liveWidgetCount(const WidgetRuntime &rt);
// Start policy: at most 8 live; starts queue first-come; over
// capacity the least-recently-hidden heavy widget is released.
bool canStartWidget(const WidgetRuntime &rt);
const WidgetInstance *findVictim(const WidgetRuntime &rt);
// Crash counting: returns true when the widget must now be stopped
// (2 crashes in a row) with stopReason set.
bool recordWidgetCrash(WidgetRuntime &rt, int64_t widgetId);
void noteWidgetHealthyRun(WidgetRuntime &rt, int64_t widgetId);
std::string crashStopReason(int crashes);
// Helper process policy (tgw_remote.cpp): launched on demand,
// retried after failures (max 3 in 60 s), idles out after 30 s.
struct HelperState {
    int failuresInRun = 0;
    int64_t runStartedMs = 0;
    bool engineNowhere = false;  // no sandboxed helper can run at all
    std::string refusalReason;
};
bool recordHelperFailure(HelperState &h, int64_t nowMs);
void resetHelperFailures(HelperState &h);

// ---------------------------------------------------------------- theme
// BubbleTheme / ProfileTheme (tgw_theme.cpp:220-234): the chat theme
// converted into the widget theme the engine receives. Re-synced
// when the app palette changes (syncHostTheme).
struct WidgetTheme {
    std::string bgColor, textColor, hintColor, linkColor;
    std::string buttonColor, buttonTextColor, secondaryBgColor;
    std::string accentTextColor, subtitleTextColor;
    std::string destructiveTextColor, sectionBgColor;
    std::string sectionHeaderTextColor, headerBgColor, bottomBarBgColor;
};
WidgetTheme widgetThemeFromPalette(bool dark);
std::string widgetThemeJson(const WidgetTheme &theme);

// ---------------------------------------------------------------- bridge
// What the widget can ask the app (host side, tgw_bridge.cpp +
// tgw_renderer.h:100-113). The exact method names the page calls are
// engine-side and UNVERIFIED; the host implements this delegate
// surface. Wallet calls depend on the custom TON wallet work as well.
enum class BridgeMethod {
    Unknown,
    RequestBotQuery,   // opaque data + wallet flag -> bot (30 s timeout)
    OpenLink,          // external: confirmation box first
    OpenTelegramLink,  // t.me handling, no confirmation
    CopyText,          // clipboard + "Copied: {text}" toast (<= 4 lines)
    StorageRead, StorageWrite, StorageClear,
    SetEmojiStatus, ShareToStory, SendData, Close,
    RequestPhoneShare, CustomMethod, PreparedMessage,
    RequestChat, DownloadFile, ButtonEmoji, AgeVerification,
    TermsLink, PrivacyLink,
};
BridgeMethod bridgeMethodFromName(const std::string &name);
const char *bridgeMethodName(BridgeMethod m);

enum class BridgeOutcomeKind { Ok, Rejected, BadRequest, Failed,
                               RateLimited, Timeout, Refused };
struct BridgeOutcome {
    BridgeOutcomeKind kind = BridgeOutcomeKind::Ok;
    std::string response;  // data returned to the widget / bot
    std::string error;     // human-readable reason when not Ok
};
bool bridgeOutcomeOk(const BridgeOutcome &o);

// Validation the host applies before dispatching:
//  - openLink: refused when no window of the account is open, when
//    another dialog is already shown, or for passport/login links;
//    only http(s) URLs pass.
//  - copyText: refused when no window shows the widget; toast shows
//    at most 4 lines of the text.
//  - bot query: non-regular messages cannot query at all; data is
//    opaque bytes; exactly one wallet call may be active per session.
bool isOpenableExternalUrl(const std::string &url);
bool isPassportOrLoginUrl(const std::string &url);
std::string copyToastText(const std::string &text);  // "Copied: ..." <= 4 lines
BridgeOutcome dispatchBridgeMethod(BridgeMethod method,
                                   const std::string &arg,
                                   bool windowOpen, bool dialogShown,
                                   bool isRegularMessage,
                                   bool walletBusy);
// Bot-query error mapping (tgw_bridge.cpp:56-68): flood errors ->
// RateLimited, WIDGET_RESPONSE_TIMEOUT -> Timeout, else Failed.
BridgeOutcomeKind mapWidgetQueryError(const std::string &errorText);

// TDLib bot-query answer path (note §5): getWidgetQueryAnswer
// (td_api.tl:14819) with widgetQueryTypeData (with_wallet),
// widgetQueryTypeSignData or widgetQueryTypeSentTransaction.
// queryType is one of the widgetQueryType* objects built below
// (widgetQueryTypeData / SignData / SentTransaction).
Json buildGetWidgetQueryAnswer(int64_t chatId, int64_t messageId,
                               const Json &queryType,
                               const std::string &data);
Json buildWidgetQueryTypeData(bool withWallet);
Json buildWidgetQueryTypeSignData(const std::string &walletAddress,
                                  int64_t gramAmount,
                                  const std::string &signData);
Json buildWidgetQueryTypeSentTransaction(const std::string &walletAddress,
                                         int64_t gramAmount,
                                         const std::string &msgHash);
Json buildInputMessageWidget(int32_t width, int32_t height,
                             const std::string &html,
                             const std::string &publicData,
                             const std::string &chatData,
                             bool allowQueries, bool isShared);

// ---------------------------------------------------------------- storage
// Per-widget storage area keyed by message (or bot, for profile
// pages). Retired (kept but not started) when its message is
// deleted/edited/moved, when the chat is cleared, or when the
// account's data is erased.
enum class StorageRetireReason {
    None, MessageDeleted, MessageEdited, MessageMoved, ChatCleared,
    AccountDataErased
};
class WidgetStorage {
public:
    bool write(const std::string &key, const std::string &value);
    bool read(const std::string &key, std::string &value) const;
    bool erase(const std::string &key);
    void clear();
    void retire(StorageRetireReason reason) {
        retired_ = true;
        retireReason_ = reason;
    }
    bool retired() const { return retired_; }
    StorageRetireReason retireReason() const { return retireReason_; }
    int64_t totalBytes() const { return totalBytes_; }
    size_t size() const { return entries_.size(); }

private:
    std::map<std::string, std::string> entries_;
    int64_t totalBytes_ = 0;
    bool retired_ = false;
    StorageRetireReason retireReason_ = StorageRetireReason::None;
};

// ---------------------------------------------------------------- canvas
// 2D canvas executed by the engine (tgw_canvas.cpp): each canvas id
// owns a bitmap; ops run through the painter. Limits enforced here.
struct CanvasOp {
    std::string op;      // fill / stroke / text / image / ...
    int64_t textChars = 0;
    int gradientStops = 0;
    int dashes = 0;
    int clips = 0;
};
bool validateCanvasOp(const CanvasOp &op, std::string &reason);
bool canvasSizeAllowed(int widthPx, int heightPx);
bool canvasCountAllowed(int count);

// ---------------------------------------------------------------- log box
// Log accumulation is bounded: 100 notes max, per-note and
// per-section byte caps, total 128 KB; lines clipped to 240 chars.
// The log box itself is Debug/Canary-only in tdesktop — Telim keeps
// the accumulation, the box is shown only in debug builds.
class WidgetLog {
public:
    void append(const std::string &line);
    const std::vector<std::string> &lines() const { return lines_; }
    int64_t totalBytes() const { return totalBytes_; }
    std::string text() const;  // joined log text (for Copy)
    void clear();

private:
    std::vector<std::string> lines_;
    int64_t totalBytes_ = 0;
};

// ---------------------------------------------------------------- selection/copy
// Dragging inside a widget selects its text; "Copy Selected Text"
// obeys the peer copy restriction (chat's copy-restriction message),
// while the widget's own copy action always works (bot's text).
bool selectionCopyAllowed(bool peerForbidsCopy);
const char *copyRestrictionText(const std::string &peerKind);

// ---------------------------------------------------------------- input
// Pointer/finger arbitration (tgw_renderer.h:129-148): mouse and
// finger are distinct pointer kinds; a press first asks the engine
// whether the widget claims the gesture (menu press has a 150 ms
// answer deadline); if not claimed, the list scrolls/swipes instead.
enum class PointerKind { Mouse, Finger };
enum class TouchOwner { None, Pending, Widget, Menu, Swipe, Scroll, Lost };
const char *touchOwnerName(TouchOwner o);
bool gestureClaimDeadlineMet(int64_t elapsedMs);

// ---------------------------------------------------------------- profile page
// Bot profile widget page (info_profile_bot_widget_page.cpp): native
// chrome (back / close / more) over the widget + a bottom action
// button whose label depends on state: "Start" (never started),
// "Restart" (started before), "Open App" (open the Mini App).
// Hidden while the bot's full info is not loaded or while an
// unofficial security-risk warning has not been shown.
enum class ProfileWidgetAction { Hidden, Start, Restart, OpenApp };
struct BotWidgetPageState {
    bool open = false;
    std::string botName;
    int64_t botUserId = 0;
    bool fullInfoLoaded = false;
    bool botStarted = false;
    bool botBlocked = false;
    bool securityWarningShown = false;
    bool hasMiniApp = false;
};
ProfileWidgetAction profileWidgetAction(const BotWidgetPageState &s);
const char *profileWidgetActionLabel(ProfileWidgetAction a);

// ---------------------------------------------------------------- UI state
struct TgwState {
    WidgetRuntime runtime;
    HelperState helper;
    WidgetLog log;
    WidgetStorage storage;
    BotWidgetPageState profilePage;
    WidgetMedia current;       // widget shown in the bubble / page
    bool bubbleOpen = false;
    bool logBoxOpen = false;   // debug only
    bool mock = false;
    bool darkTheme = false;
};

void seedMockWebApp(TgwState &state);
void seedMockWidget(TgwState &state, int64_t widgetId);

// Draw the widget message bubble: rendered picture (or placeholder
// while no height is known) + standard message info row + "Widget
// stopped" pill when stopped. The picture area is an honest
// placeholder while the engine is TODO(P3) — never a fake render.
void drawWidgetBubble(cui_ctx *ui, TgwState &state,
                      data::Session &session, TdClient &td, bool mock);
// Bot profile widget page (chrome + bottom action button).
void drawBotWidgetPage(cui_ctx *ui, TgwState &state,
                       data::Session &session, TdClient &td, bool mock);
// "Widget log" box (debug only): selectable log text + Close / Copy.
bool drawWidgetLogDialog(cui_ctx *ui, TgwState &state);
// "Widget stopped" pill painter.
void drawWidgetStoppedBadge(cui_ctx *ui, const std::string &reason);

}  // namespace telim::tgw
