// Telim — tgw/ implementation. Fresh code; behaviour reference
// only (see tgw.h). The sandboxed engine is TODO(P3) — this module
// never fakes a rendered widget.

#include "ui/tgw.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace telim::tgw {

namespace {

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string lowerAscii(std::string s) {
    for (char &c : s) c = (char)std::tolower((unsigned char)c);
    return s;
}

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

}  // namespace

// ---------------------------------------------------------------- engine status
EngineStatus engineStatus() {
    // TODO(P3): no sandboxed HTML engine exists in Telim yet. The
    // engine work (twidget docs / protocol, helper process, display
    // list rasteriser, canvas backend) has not started.
    return EngineStatus::NotAvailable;
}

std::vector<std::string> engineMissingPieces() {
    return {
        "twidget engine docs / protocol (ThirdParty/twidget is an "
        "empty submodule in the reference clone)",
        "Sandboxed helper process (TelegramWidgetHelper equivalent) "
        "with launch / failure / idle policy",
        "Host<->helper wire protocol (tgw_hosted_wire.h kinds, 32 MB "
        "max message / 8 MB max frame)",
        "Display-list rasteriser on a dedicated render thread "
        "(budgets: 1000 ms raster / 500 ms record, 32 M pixels)",
        "2D canvas backend (8192 px side, 128 canvases, 128 MB bitmaps)",
        "Exact JS bridge method list (engine-side, UNVERIFIED)",
        "STORAGE_QUOTA_BYTES (from the missing twidget/sdk_policy.h)",
        "Emoji tile atlas + Intl provider for the engine",
    };
}

// ---------------------------------------------------------------- widget media
WidgetMedia parseWidgetMedia(const Json &j) {
    WidgetMedia m;
    const Json *w = j.find("width");
    if (w) m.width = (int32_t)w->asInt();
    const Json *h = j.find("height");
    if (h) m.height = (int32_t)h->asInt();
    const Json *html = j.find("html");
    if (html) m.html = html->asString();
    const Json *pub = j.find("public_data");
    if (pub) m.publicData = pub->asString();
    const Json *chat = j.find("chat_data");
    if (chat) m.chatData = chat->asString();
    const Json *id = j.find("widget_id");
    if (id) m.widgetId = id->asInt();
    const Json *cap = j.find("caption");
    if (cap && cap->isObject()) {
        const Json *text = cap->find("text");
        if (text) m.caption = text->asString();
    }
    auto flag = [&](const char *key) {
        const Json *v = j.find(key);
        return v ? v->asBool(false) : false;
    };
    m.showCaptionAboveMedia = flag("show_caption_above_media");
    m.isCopy = flag("is_copy");
    m.canSendQueries = flag("can_send_queries");
    m.canSendBackgroundQueries = flag("can_send_background_queries");
    return m;
}

const char *widgetStubText() { return "Widget"; }

int clampWidgetHeight(int heightPx, bool isProfilePage) {
    if (heightPx <= 0) return kWidgetPlaceholderHeightPx;
    int maxH = isProfilePage ? kWidgetPageMaxHeightPx : kWidgetMaxHeightPx;
    if (heightPx < kWidgetMinHeightPx) return kWidgetMinHeightPx;
    if (heightPx > maxH) return maxH;
    return heightPx;
}

int widgetPlaceholderHeight() { return kWidgetPlaceholderHeightPx; }

bool storedHeightApplies(int heightPx) {
    return heightPx >= kWidgetMinHeightPx && heightPx <= kWidgetMaxHeightPx;
}

// ---------------------------------------------------------------- runtime states
const char *runtimeStateName(RuntimeState s) {
    switch (s) {
        case RuntimeState::Idle: return "Idle";
        case RuntimeState::Waiting: return "Waiting";
        case RuntimeState::Constructing: return "Constructing";
        case RuntimeState::Live: return "Live";
        case RuntimeState::Released: return "Released";
        case RuntimeState::Stopped: return "Stopped";
        case RuntimeState::Failed: return "Failed";
    }
    return "Idle";
}

WidgetInstance *findWidget(WidgetRuntime &rt, int64_t widgetId) {
    for (auto &w : rt.widgets)
        if (w.widgetId == widgetId) return &w;
    return nullptr;
}

int liveWidgetCount(const WidgetRuntime &rt) {
    int n = 0;
    for (const auto &w : rt.widgets)
        if (w.state == RuntimeState::Live) n++;
    return n;
}

bool canStartWidget(const WidgetRuntime &rt) {
    return liveWidgetCount(rt) < kWidgetMaxAlive;
}

const WidgetInstance *findVictim(const WidgetRuntime &rt) {
    // Least-recently-hidden heavy widget is released first.
    const WidgetInstance *victim = nullptr;
    for (const auto &w : rt.widgets) {
        if (!w.hidden || !w.heavy) continue;
        if (w.state != RuntimeState::Live &&
            w.state != RuntimeState::Released)
            continue;
        if (!victim || w.lastHiddenMs < victim->lastHiddenMs)
            victim = &w;
    }
    return victim;
}

std::string crashStopReason(int crashes) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%d crashes in a row.", crashes);
    return buf;
}

bool recordWidgetCrash(WidgetRuntime &rt, int64_t widgetId) {
    WidgetInstance *w = findWidget(rt, widgetId);
    if (!w) return false;
    w->crashesInRow++;
    if (w->crashesInRow >= kWidgetMaxCrashes) {
        w->state = RuntimeState::Stopped;
        w->stopReason = crashStopReason(w->crashesInRow);
        return true;
    }
    w->state = RuntimeState::Failed;
    return false;
}

void noteWidgetHealthyRun(WidgetRuntime &rt, int64_t widgetId) {
    WidgetInstance *w = findWidget(rt, widgetId);
    if (!w) return;
    w->crashesInRow = 0;  // breakCrashRun: a healthy live run clears it
    if (w->state == RuntimeState::Failed) w->state = RuntimeState::Live;
}

bool recordHelperFailure(HelperState &h, int64_t nowMs) {
    if (h.failuresInRun == 0 ||
        nowMs - h.runStartedMs >
            (int64_t)kWidgetHelperFailureRunSeconds * 1000) {
        h.failuresInRun = 1;
        h.runStartedMs = nowMs;
    } else {
        h.failuresInRun++;
    }
    if (h.failuresInRun >= kWidgetHelperMaxFailures) {
        h.engineNowhere = true;
        h.refusalReason = "Widget helper failed to start 3 times in 60 s.";
        return true;
    }
    return false;
}

void resetHelperFailures(HelperState &h) {
    h.failuresInRun = 0;
    h.engineNowhere = false;
    h.refusalReason.clear();
}

// ---------------------------------------------------------------- theme
WidgetTheme widgetThemeFromPalette(bool dark) {
    WidgetTheme t;
    t.bgColor = dark ? "#17212b" : "#ffffff";
    t.textColor = dark ? "#ffffff" : "#000000";
    t.hintColor = dark ? "#7f91a4" : "#999999";
    t.linkColor = dark ? "#6ab3f3" : "#168acd";
    t.buttonColor = dark ? "#5288c1" : "#40a7e3";
    t.buttonTextColor = "#ffffff";
    t.secondaryBgColor = dark ? "#232e3c" : "#f4f4f5";
    t.accentTextColor = dark ? "#6ab3f3" : "#168acd";
    t.subtitleTextColor = dark ? "#7f91a4" : "#999999";
    t.destructiveTextColor = "#e53935";
    t.sectionBgColor = dark ? "#232e3c" : "#ffffff";
    t.sectionHeaderTextColor = dark ? "#6ab3f3" : "#168acd";
    t.headerBgColor = dark ? "#17212b" : "#ffffff";
    t.bottomBarBgColor = dark ? "#17212b" : "#ffffff";
    return t;
}

std::string widgetThemeJson(const WidgetTheme &t) {
    char buf[1024];
    std::snprintf(buf, sizeof buf,
                  "{\"bg_color\":\"%s\",\"text_color\":\"%s\","
                  "\"hint_color\":\"%s\",\"link_color\":\"%s\","
                  "\"button_color\":\"%s\",\"button_text_color\":\"%s\","
                  "\"secondary_bg_color\":\"%s\","
                  "\"accent_text_color\":\"%s\","
                  "\"subtitle_text_color\":\"%s\","
                  "\"destructive_text_color\":\"%s\","
                  "\"section_bg_color\":\"%s\","
                  "\"section_header_text_color\":\"%s\","
                  "\"header_bg_color\":\"%s\",\"bottom_bar_bg_color\":\"%s\"}",
                  t.bgColor.c_str(), t.textColor.c_str(),
                  t.hintColor.c_str(), t.linkColor.c_str(),
                  t.buttonColor.c_str(), t.buttonTextColor.c_str(),
                  t.secondaryBgColor.c_str(), t.accentTextColor.c_str(),
                  t.subtitleTextColor.c_str(),
                  t.destructiveTextColor.c_str(), t.sectionBgColor.c_str(),
                  t.sectionHeaderTextColor.c_str(), t.headerBgColor.c_str(),
                  t.bottomBarBgColor.c_str());
    return buf;
}

// ---------------------------------------------------------------- bridge
BridgeMethod bridgeMethodFromName(const std::string &name) {
    std::string n = lowerAscii(name);
    if (n == "requestbotquery" || n == "request" || n == "botquery")
        return BridgeMethod::RequestBotQuery;
    if (n == "openlink") return BridgeMethod::OpenLink;
    if (n == "opentelegramlink") return BridgeMethod::OpenTelegramLink;
    if (n == "copytext" || n == "copy") return BridgeMethod::CopyText;
    if (n == "storageread") return BridgeMethod::StorageRead;
    if (n == "storagewrite") return BridgeMethod::StorageWrite;
    if (n == "storageclear") return BridgeMethod::StorageClear;
    if (n == "setemojistatus") return BridgeMethod::SetEmojiStatus;
    if (n == "sharetostory") return BridgeMethod::ShareToStory;
    if (n == "senddata") return BridgeMethod::SendData;
    if (n == "close") return BridgeMethod::Close;
    if (n == "requestphoneshare") return BridgeMethod::RequestPhoneShare;
    if (n == "custommethod") return BridgeMethod::CustomMethod;
    if (n == "preparedmessage") return BridgeMethod::PreparedMessage;
    if (n == "requestchat") return BridgeMethod::RequestChat;
    if (n == "downloadfile") return BridgeMethod::DownloadFile;
    if (n == "buttonemoji") return BridgeMethod::ButtonEmoji;
    if (n == "ageverification") return BridgeMethod::AgeVerification;
    if (n == "termslink" || n == "terms") return BridgeMethod::TermsLink;
    if (n == "privacylink" || n == "privacy")
        return BridgeMethod::PrivacyLink;
    return BridgeMethod::Unknown;
}

const char *bridgeMethodName(BridgeMethod m) {
    switch (m) {
        case BridgeMethod::RequestBotQuery: return "requestBotQuery";
        case BridgeMethod::OpenLink: return "openLink";
        case BridgeMethod::OpenTelegramLink: return "openTelegramLink";
        case BridgeMethod::CopyText: return "copyText";
        case BridgeMethod::StorageRead: return "storageRead";
        case BridgeMethod::StorageWrite: return "storageWrite";
        case BridgeMethod::StorageClear: return "storageClear";
        case BridgeMethod::SetEmojiStatus: return "setEmojiStatus";
        case BridgeMethod::ShareToStory: return "shareToStory";
        case BridgeMethod::SendData: return "sendData";
        case BridgeMethod::Close: return "close";
        case BridgeMethod::RequestPhoneShare: return "requestPhoneShare";
        case BridgeMethod::CustomMethod: return "customMethod";
        case BridgeMethod::PreparedMessage: return "preparedMessage";
        case BridgeMethod::RequestChat: return "requestChat";
        case BridgeMethod::DownloadFile: return "downloadFile";
        case BridgeMethod::ButtonEmoji: return "buttonEmoji";
        case BridgeMethod::AgeVerification: return "ageVerification";
        case BridgeMethod::TermsLink: return "termsLink";
        case BridgeMethod::PrivacyLink: return "privacyLink";
        case BridgeMethod::Unknown: return "unknown";
    }
    return "unknown";
}

bool bridgeOutcomeOk(const BridgeOutcome &o) {
    return o.kind == BridgeOutcomeKind::Ok;
}

bool isPassportOrLoginUrl(const std::string &url) {
    std::string u = lowerAscii(url);
    return u.find("passport") != std::string::npos ||
           u.find("login") != std::string::npos;
}

bool isOpenableExternalUrl(const std::string &url) {
    if (url.empty()) return false;
    std::string u = lowerAscii(url);
    if (u.rfind("https://", 0) != 0 && u.rfind("http://", 0) != 0)
        return false;
    if (isPassportOrLoginUrl(url)) return false;
    return true;
}

std::string copyToastText(const std::string &text) {
    // "Copied: {text}" toast, up to 4 lines (tgw_bridge.cpp:245).
    std::string out = "Copied: ";
    int lines = 1;
    for (char c : text) {
        if (c == '\n') {
            lines++;
            if (lines > 4) {
                out += "…";
                break;
            }
        }
        out += c;
    }
    return out;
}

BridgeOutcome dispatchBridgeMethod(BridgeMethod method,
                                   const std::string &arg,
                                   bool windowOpen, bool dialogShown,
                                   bool isRegularMessage,
                                   bool walletBusy) {
    BridgeOutcome out;
    switch (method) {
        case BridgeMethod::Unknown:
            out.kind = BridgeOutcomeKind::BadRequest;
            out.error = "Unknown bridge method.";
            return out;
        case BridgeMethod::OpenLink:
            if (!windowOpen) {
                out.kind = BridgeOutcomeKind::Refused;
                out.error = "No window of the account is open.";
                return out;
            }
            if (dialogShown) {
                out.kind = BridgeOutcomeKind::Refused;
                out.error = "Another dialog is already shown.";
                return out;
            }
            if (!isOpenableExternalUrl(arg)) {
                out.kind = BridgeOutcomeKind::Refused;
                out.error = "This link cannot be opened from a widget.";
                return out;
            }
            // External links show a confirmation box ("Open this
            // link?") before opening — the caller draws it.
            out.response = arg;
            return out;
        case BridgeMethod::OpenTelegramLink:
            out.response = arg;  // passed to the app's t.me handling
            return out;
        case BridgeMethod::CopyText:
            if (!windowOpen) {
                out.kind = BridgeOutcomeKind::Refused;
                out.error = "No window of the account shows the widget.";
                return out;
            }
            // Allowed even in protected chats: the text is the bot's.
            out.response = copyToastText(arg);
            return out;
        case BridgeMethod::RequestBotQuery:
            if (!isRegularMessage) {
                out.kind = BridgeOutcomeKind::Refused;
                out.error = "Non-regular messages cannot query the bot.";
                return out;
            }
            if (walletBusy) {
                out.kind = BridgeOutcomeKind::Rejected;
                out.error = "A wallet call is already active.";
                return out;
            }
            out.response = arg;  // opaque data forwarded to the bot
            return out;
        case BridgeMethod::StorageRead:
        case BridgeMethod::StorageWrite:
        case BridgeMethod::StorageClear:
        case BridgeMethod::SetEmojiStatus:
        case BridgeMethod::ShareToStory:
        case BridgeMethod::SendData:
        case BridgeMethod::Close:
        case BridgeMethod::RequestPhoneShare:
        case BridgeMethod::CustomMethod:
        case BridgeMethod::PreparedMessage:
        case BridgeMethod::RequestChat:
        case BridgeMethod::DownloadFile:
        case BridgeMethod::ButtonEmoji:
        case BridgeMethod::AgeVerification:
        case BridgeMethod::TermsLink:
        case BridgeMethod::PrivacyLink:
            // Host delegate surface: validated by the owning feature
            // (Mini App confirmations live in ui/inline_bots.h).
            out.response = arg;
            return out;
    }
    out.kind = BridgeOutcomeKind::BadRequest;
    out.error = "Unhandled bridge method.";
    return out;
}

BridgeOutcomeKind mapWidgetQueryError(const std::string &errorText) {
    std::string e = lowerAscii(errorText);
    if (e.find("flood") != std::string::npos ||
        e.find("too many") != std::string::npos ||
        e.find("429") != std::string::npos)
        return BridgeOutcomeKind::RateLimited;
    if (e.find("widget_response_timeout") != std::string::npos ||
        e.find("timeout") != std::string::npos)
        return BridgeOutcomeKind::Timeout;
    return BridgeOutcomeKind::Failed;
}

Json buildGetWidgetQueryAnswer(int64_t chatId, int64_t messageId,
                               const Json &queryType,
                               const std::string &data) {
    Json req = obj("getWidgetQueryAnswer");
    req.set("chat_id", Json::makeInt(chatId));
    req.set("message_id", Json::makeInt(messageId));
    req.set("query_type", queryType);
    req.set("data", Json::makeStr(data));
    return req;
}

Json buildWidgetQueryTypeData(bool withWallet) {
    Json q = obj("widgetQueryTypeData");
    q.set("with_wallet", Json::makeBool(withWallet));
    return q;
}

Json buildWidgetQueryTypeSignData(const std::string &walletAddress,
                                  int64_t gramAmount,
                                  const std::string &signData) {
    Json q = obj("widgetQueryTypeSignData");
    Json w = obj("widgetQueryWallet");
    w.set("address", Json::makeStr(walletAddress));
    w.set("gram_amount", Json::makeInt(gramAmount));
    q.set("wallet", w);
    q.set("sign_data", Json::makeStr(signData));
    return q;
}

Json buildWidgetQueryTypeSentTransaction(const std::string &walletAddress,
                                         int64_t gramAmount,
                                         const std::string &msgHash) {
    Json q = obj("widgetQueryTypeSentTransaction");
    Json w = obj("widgetQueryWallet");
    w.set("address", Json::makeStr(walletAddress));
    w.set("gram_amount", Json::makeInt(gramAmount));
    q.set("wallet", w);
    q.set("msg_hash", Json::makeStr(msgHash));
    return q;
}

Json buildInputMessageWidget(int32_t width, int32_t height,
                             const std::string &html,
                             const std::string &publicData,
                             const std::string &chatData,
                             bool allowQueries, bool isShared) {
    Json m = obj(isShared ? "inputMessageSharedWidget"
                          : "inputMessageWidget");
    m.set("width", Json::makeInt(width));
    m.set("height", Json::makeInt(height));
    m.set("html", Json::makeStr(html));
    m.set("public_data", Json::makeStr(publicData));
    m.set("chat_data", Json::makeStr(chatData));
    Json caption = obj("formattedText");
    caption.set("text", Json::makeStr(""));
    m.set("caption", caption);
    m.set("show_caption_above_media", Json::makeBool(false));
    m.set("allow_queries", Json::makeBool(allowQueries));
    if (isShared) m.set("is_shared", Json::makeBool(true));
    return m;
}

// ---------------------------------------------------------------- storage
bool WidgetStorage::write(const std::string &key,
                          const std::string &value) {
    if (retired_) return false;
    if ((int64_t)value.size() > kWidgetStorageQuotaBytes) return false;
    auto it = entries_.find(key);
    int64_t old = it == entries_.end() ? 0 : (int64_t)it->second.size();
    if (totalBytes_ - old + (int64_t)value.size() >
        kWidgetStorageQuotaBytes)
        return false;
    entries_[key] = value;
    totalBytes_ = totalBytes_ - old + (int64_t)value.size();
    return true;
}

bool WidgetStorage::read(const std::string &key,
                         std::string &value) const {
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    value = it->second;
    return true;
}

bool WidgetStorage::erase(const std::string &key) {
    auto it = entries_.find(key);
    if (it == entries_.end()) return false;
    totalBytes_ -= (int64_t)it->second.size();
    entries_.erase(it);
    return true;
}

void WidgetStorage::clear() {
    entries_.clear();
    totalBytes_ = 0;
}

// ---------------------------------------------------------------- canvas
bool validateCanvasOp(const CanvasOp &op, std::string &reason) {
    if (op.textChars > 4096) {
        reason = "canvas op text exceeds 4,096 chars";
        return false;
    }
    if (op.gradientStops > 256) {
        reason = "canvas op exceeds 256 gradient stops";
        return false;
    }
    if (op.dashes > 128) {
        reason = "canvas op exceeds 128 dashes";
        return false;
    }
    if (op.clips > 1025) {
        reason = "canvas op exceeds 1,025 clips";
        return false;
    }
    reason.clear();
    return true;
}

bool canvasSizeAllowed(int widthPx, int heightPx) {
    return widthPx > 0 && heightPx > 0 && widthPx <= kCanvasMaxSidePx &&
           heightPx <= kCanvasMaxSidePx;
}

bool canvasCountAllowed(int count) {
    return count >= 0 && count <= kCanvasMaxCount;
}

// ---------------------------------------------------------------- log box
void WidgetLog::append(const std::string &line) {
    std::string clipped = line.substr(0, kWidgetLogMaxLineChars);
    if (lines_.size() >= (size_t)kWidgetLogMaxNotes) {
        totalBytes_ -= (int64_t)lines_.front().size();
        lines_.erase(lines_.begin());
    }
    // Total log is bounded at 128 KB; drop the oldest lines first.
    while (!lines_.empty() &&
           totalBytes_ + (int64_t)clipped.size() > kWidgetLogMaxBytes) {
        totalBytes_ -= (int64_t)lines_.front().size();
        lines_.erase(lines_.begin());
    }
    if ((int64_t)clipped.size() > kWidgetLogMaxBytes) return;
    lines_.push_back(clipped);
    totalBytes_ += (int64_t)clipped.size();
}

std::string WidgetLog::text() const {
    std::string out;
    for (size_t i = 0; i < lines_.size(); i++) {
        if (i) out += '\n';
        out += lines_[i];
    }
    return out;
}

void WidgetLog::clear() {
    lines_.clear();
    totalBytes_ = 0;
}

// ---------------------------------------------------------------- selection/copy
bool selectionCopyAllowed(bool peerForbidsCopy) {
    return !peerForbidsCopy;
}

const char *copyRestrictionText(const std::string &peerKind) {
    std::string k = lowerAscii(peerKind);
    if (k == "channel")
        return "Sorry, copying from this channel is disabled by admins.";
    if (k == "group")
        return "Sorry, copying from this group is disabled by admins.";
    return "Sorry, copying from this chat is disabled.";
}

// ---------------------------------------------------------------- input
const char *touchOwnerName(TouchOwner o) {
    switch (o) {
        case TouchOwner::None: return "None";
        case TouchOwner::Pending: return "Pending";
        case TouchOwner::Widget: return "Widget";
        case TouchOwner::Menu: return "Menu";
        case TouchOwner::Swipe: return "Swipe";
        case TouchOwner::Scroll: return "Scroll";
        case TouchOwner::Lost: return "Lost";
    }
    return "None";
}

bool gestureClaimDeadlineMet(int64_t elapsedMs) {
    return elapsedMs <= kMenuAnswerDeadlineMs;
}

// ---------------------------------------------------------------- profile page
ProfileWidgetAction profileWidgetAction(const BotWidgetPageState &s) {
    if (!s.open) return ProfileWidgetAction::Hidden;
    if (!s.fullInfoLoaded) return ProfileWidgetAction::Hidden;
    if (!s.securityWarningShown) return ProfileWidgetAction::Hidden;
    if (s.hasMiniApp) return ProfileWidgetAction::OpenApp;
    if (s.botStarted) return ProfileWidgetAction::Restart;
    return ProfileWidgetAction::Start;
}

const char *profileWidgetActionLabel(ProfileWidgetAction a) {
    switch (a) {
        case ProfileWidgetAction::Hidden: return "";
        case ProfileWidgetAction::Start: return "Start";
        case ProfileWidgetAction::Restart: return "Restart";
        case ProfileWidgetAction::OpenApp: return "Open App";
    }
    return "";
}

// ---------------------------------------------------------------- mock seeds
void seedMockWebApp(TgwState &state) {
    state.mock = true;
    state.current.widgetId = 9001;
    state.current.width = 400;
    state.current.height = 300;
    state.current.html = "<!-- mock widget payload (compressed in live) -->";
    state.current.publicData = "{\"theme\":\"dark\"}";
    state.current.chatData = "{}";
    state.current.canSendQueries = true;
    state.current.chatType = "Private";
    state.current.walletAvailable = false;
    WidgetInstance w;
    w.widgetId = 9001;
    w.contentKey = "mock-widget-9001";
    w.state = RuntimeState::Live;
    w.heightPx = 300;
    state.runtime.widgets.push_back(w);
    state.bubbleOpen = true;
}

void seedMockWidget(TgwState &state, int64_t widgetId) {
    seedMockWebApp(state);
    state.current.widgetId = widgetId;
    state.runtime.widgets[0].widgetId = widgetId;
    state.runtime.widgets[0].contentKey =
        "mock-widget-" + std::to_string(widgetId);
}

// ---------------------------------------------------------------- drawing
void drawWidgetStoppedBadge(cui_ctx *ui, const std::string &reason) {
    // Centred pill reading "Widget stopped" (+ reason when given).
    std::string text = "Widget stopped";
    if (!reason.empty()) text += " — " + reason;
    cui_badge_opts bo{};
    cui_badge_ex(ui, text.c_str(), &bo);
}

// Shared widget-bubble body (in-flow): the placeholder + info row.
// drawWidgetBubble shows it in its own dialog; drawBotWidgetPage
// shows it inside the profile page dialog.
static void drawWidgetBubbleBody(cui_ctx *ui, TgwState &state) {
    int height = clampWidgetHeight(state.current.height, false);
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 4;
    cui_column_begin(ui, &col);
    WidgetInstance *w = findWidget(state.runtime, state.current.widgetId);
    bool stopped = w && w->state == RuntimeState::Stopped;
    bool failed = state.helper.engineNowhere;
    if (engineStatus() == EngineStatus::NotAvailable) {
        // TODO(P3): honest placeholder — the widget picture cannot
        // be rendered without the sandboxed engine. Keep the last
        // picture if one exists (kept still), else the placeholder.
        char buf[256];
        std::snprintf(buf, sizeof buf,
                      "Widget  ·  %dx%d  ·  placeholder height %d px",
                      state.current.width, height,
                      kWidgetPlaceholderHeightPx);
        cui_muted(ui, buf);
        cui_label(ui, "Widget content is not rendered yet — the "
                      "sandboxed HTML engine is open custom work "
                      "(TODO P3).");
        if (state.current.canSendQueries)
            cui_muted(ui, "This widget can send queries to its bot.");
    }
    if (stopped && w) drawWidgetStoppedBadge(ui, w->stopReason);
    if (failed) drawWidgetStoppedBadge(ui, state.helper.refusalReason);
    // Standard message info row (time, checkmarks) sits below the
    // picture in tdesktop; Telim draws it as muted text.
    cui_muted(ui, "Widget  ·  10:41");
    cui_box_end(ui);
}

void drawWidgetBubble(cui_ctx *ui, TgwState &state,
                      data::Session &session, TdClient &td, bool mock) {
    (void)session;
    (void)td;
    (void)mock;
    if (!state.bubbleOpen) return;
    // The bubble is a dialog, not in-flow content — in flow it landed
    // below the window edge and only its top rows were visible.
    bool open = state.bubbleOpen;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, "Web App widget", &open, &dopts)) {
        state.bubbleOpen = false;
        return;
    }
    state.bubbleOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    drawWidgetBubbleBody(ui, state);
    cui_dialog_end(ui);
}

void drawBotWidgetPage(cui_ctx *ui, TgwState &state,
                       data::Session &session, TdClient &td, bool mock) {
    (void)session;
    (void)td;
    (void)mock;
    BotWidgetPageState &p = state.profilePage;
    if (!p.open) return;
    // The page is a dialog, not in-flow content — in flow it landed
    // below the window edge and the chrome was clipped.
    bool open = p.open;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    std::string title = p.botName.empty() ? "Bot widget" : p.botName;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) {
        p.open = false;
        return;
    }
    p.open = open;
    if (!open) {
        cui_dialog_end(ui);
        return;
    }
    cui_box col{};
    col.width = CUI_FILL;
    col.gap = 4;
    cui_column_begin(ui, &col);
    // Native chrome over the widget: back / close / more.
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.gap = 8;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    if (cui_button_ex(ui, "< Back", nullptr)) p.open = false;
    cui_label(ui, p.botName.c_str());
    if (cui_button_ex(ui, "Close", nullptr)) p.open = false;
    if (cui_button_ex(ui, "More", nullptr)) {
        // More menu: "View profile" + standard peer menu incl.
        // Restart (note §2.2).
    }
    cui_box_end(ui);
    // The widget body (same Runtime, RuntimePage descriptor) — the
    // shared body, not the bubble's own dialog (no nested dialogs).
    drawWidgetBubbleBody(ui, state);
    // Bottom action button: Start / Restart / Open App.
    ProfileWidgetAction act = profileWidgetAction(p);
    if (act != ProfileWidgetAction::Hidden) {
        if (actionRow(ui, profileWidgetActionLabel(act), true)) {
            if (act == ProfileWidgetAction::Start ||
                act == ProfileWidgetAction::Restart) {
                // Start/Restart sends /start to the bot (Restart
                // first runs the unblock-with-restart flow if the
                // bot is blocked or risky).
                p.botStarted = true;
            } else if (act == ProfileWidgetAction::OpenApp) {
                state.bubbleOpen = true;
            }
        }
    }
    cui_box_end(ui);
    cui_dialog_end(ui);
}

bool drawWidgetLogDialog(cui_ctx *ui, TgwState &state) {
    if (!state.logBoxOpen) return false;
    bool open = true;
    cui_dialog_opts o{};
    o.width = 640;  // wide box (st::boxWideWidth)
    if (!cui_dialog_begin(ui, "Widget log", &open, &o)) {
        state.logBoxOpen = false;
        return false;
    }
    cui_label(ui, state.log.text().c_str());
    cui_dialog_footer_begin(ui);
    if (cui_button_ex(ui, "Copy", nullptr)) {
        // Copies the log and shows a "Text copied" toast.
    }
    if (cui_button_ex(ui, "Close", nullptr)) state.logBoxOpen = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    if (!open) state.logBoxOpen = false;
    return true;
}

}  // namespace telim::tgw
