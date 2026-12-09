// Telim Fluid — Telegram Fluid redesign on top of P1 (TDLib wiring).
//
// Shell: Fluid 4-column layout (rail 76 / chat list 320 / message area
// / inspector 306 at 1440x900, with the responsive rules in
// DESIGN_SYSTEM.md), Fluid light/dark themes from tokens.json, stories
// row omitted (no stories backend in P1 — see README "Not yet built"),
// pinned strip omitted (no pinned-message data in P1).
//
// Data: unchanged from P1. Two sources feed the same display model:
//   * --mock mode: the P0 hard-coded chats (dev only, clearly labelled).
//   * live mode (default): telim::TdClient over TDLib's JSON interface.
// Login screens (phone -> code -> 2FA -> registration, plus QR) are
// shown until authorizationStateReady; the session persists in TDLib's
// database. Credentials come ONLY from TELIM_API_ID / TELIM_API_HASH or
// ~/.config/telim/api.env — never hard-coded, never logged, never entered
// in the UI. Without them the app shows setup help instead of logging in.
//
// UI state (theme, filter, inspector, split ratios) lives in
// fluid::FluidState (src/ui/fluid/state.h) and persists to
// ~/.config/telim/fluid.conf. UI intents reach TDLib through ApiWrap
// (src/apiwrap/api_wrap.h); no network calls happen in paint callbacks.
//
// UI: CUI v1.5.0 (immediate-mode C99). This file is C++17, so it uses
// CUI's _ex / _begin / _end functions with options structs filled in
// by hand. Fluid modules live in src/ui/fluid/ (theme, layout, state,
// widgets, screens).

#include <cui/cui.h>
#include <cui/cui_app.h>
#include <cui/cui_icons.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "tdlib_client.h"
#include "ui/boxes/peer_list_box.h"
#include "ui/chat_helpers.h"
#include "ui/dialogs.h"
#include "ui/fluid/layout.h"
#include "ui/fluid/screens.h"
#include "ui/fluid/state.h"
#include "ui/fluid/theme.h"
#include "ui/fluid/widgets.h"
#include "ui/history.h"
#include "ui/kit.h"
#include "ui/menu.h"
#include "ui/qr.h"
#include "ui/shell.h"
#include "ui/tray.h"

namespace {

using telim::AuthState;
using telim::Json;
using telim::TdClient;
using fluid::FluidShell;
using fluid::InspectorMode;

// Client, session and facade. Construction order matters: ApiWrap holds
// references to both, so it is declared last.
telim::TdClient g_td;
telim::data::Session g_session;
telim::ApiWrap g_api(g_td, g_session);

// ---------------------------------------------------------------- display model
// The display model IS the data model now (foundation tranche): the
// Session in src/data/model.h owns peers, chats, messages, drafts,
// folders, stickers, stories and options, fed by TDLib via ApiWrap
// (src/apiwrap/api_wrap.h). Mock mode seeds the same Session with
// local data, so the UI cannot tell the two apart.

// ---------------------------------------------------------------- mock data (P0)
int64_t mockDate(int daysAgo, int hour, int minute) {
    std::time_t now = std::time(nullptr);
    std::tm local = *std::localtime(&now);
    local.tm_hour = hour;
    local.tm_min = minute;
    local.tm_sec = 0;
    local.tm_mday -= daysAgo;
    return (int64_t)std::mktime(&local);
}

// Days back to the most recent weekday (0=Sun..6=Sat), at least 2 so the
// list shows the weekday name instead of a time.
int daysSinceWeekday(int targetWday) {
    std::time_t now = std::time(nullptr);
    std::tm local = *std::localtime(&now);
    int ago = (local.tm_wday - targetWday + 7) % 7;
    if (ago < 2) ago += 7;
    return ago;
}

telim::data::Message mockMsg(int64_t id, const char *text, bool mine,
                             int64_t date, const char *status) {
    telim::data::Message m;
    m.id = id;
    m.text = text;
    m.mine = mine;
    m.date = date;
    m.status = (std::string(status) == "Read")
                   ? telim::data::Message::Status::Read
                   : telim::data::Message::Status::Sent;
    return m;
}

void addMockChat(int64_t id, const char *title, const char *kind,
                 const char *status, int unread, bool pinned, bool typing,
                 std::vector<telim::data::Message> msgs) {
    telim::data::Chat c;
    c.id = id;
    c.title = title;
    c.kind = kind;
    c.status = status;
    c.unread = unread;
    c.pinned = pinned;
    c.typing = typing;
    c.historyLoaded = true;
    g_session.addChat(c);
    for (auto &m : msgs) g_session.addMessage(id, m);
}

void seedMockData() {
    int64_t mon = daysSinceWeekday(1);  // Monday
    int64_t sun = daysSinceWeekday(0);  // Sunday
    addMockChat(-1, "Saved Messages", "Saved", "Cloud storage", 0, false,
                false,
                { mockMsg(1, "Note to self: pick up the design tokens", true,
                          mockDate(0, 9, 12), "Read"),
                  mockMsg(2, "And the Telim roadmap draft", true,
                          mockDate(0, 9, 13), "Read") });
    addMockChat(-2, "Alice", "Chat", "online", 0, false, false,
                { mockMsg(1, "Did you see the new CUI release?", false,
                          mockDate(0, 10, 32), ""),
                  mockMsg(2, "The chat component looks perfect for Telim",
                          false, mockDate(0, 10, 33), ""),
                  mockMsg(3, "Yes! The composer grows as you type, too",
                          true, mockDate(0, 10, 40), "Read"),
                  mockMsg(4, "Sounds good — see you at 6!", true,
                          mockDate(0, 10, 41), "Read") });
    addMockChat(-3, "Family Group", "Group", "6 members, 2 online", 3, true,
                true,
                { mockMsg(1, "Sunday lunch is at 1pm, don't be late", false,
                          mockDate(0, 9, 58), ""),
                  mockMsg(2, "I can bring the salad", true,
                          mockDate(0, 10, 2), "Read"),
                  mockMsg(3, "Who is bringing dessert?", false,
                          mockDate(0, 10, 15), "") });
    addMockChat(-4, "Telegram News", "Channel", "1.2M subscribers", 12, true,
                false,
                { mockMsg(1, "Telegram Desktop 7.5 is out", false,
                          mockDate(0, 8, 0), ""),
                  mockMsg(2,
                          "New: collectible gifts, improved stories and "
                          "faster media",
                          false, mockDate(0, 8, 1), "") });
    addMockChat(-5, "Bob", "Chat", "last seen recently", 1, false, false,
                { mockMsg(1,
                          "Can you review the draft when you get a chance?",
                          false, mockDate(1, 10, 0), ""),
                  mockMsg(2, "Of course — sending the file now", true,
                          mockDate(1, 10, 5), "Sent") });
    addMockChat(-6, "Design Team", "Group", "12 members", 5, false, false,
                { mockMsg(1, "New mockups are in Figma", false,
                          mockDate(1, 9, 0), ""),
                  mockMsg(2, "The chat list needs tighter spacing", false,
                          mockDate(1, 9, 5), ""),
                  mockMsg(3, "Agreed, I'll try 8px gaps", true,
                          mockDate(1, 9, 10), "Read") });
    addMockChat(-7, "BotFather", "Bot", "bot", 0, false, false,
                { mockMsg(1, "Choose a bot to manage", false,
                          mockDate(mon, 9, 0), ""),
                  mockMsg(2, "/newbot — create a new bot", false,
                          mockDate(mon, 9, 1), "") });
    addMockChat(-8, "Carol", "Chat", "online", 0, false, false,
                { mockMsg(1, "Happy birthday!", true, mockDate(mon, 10, 0),
                          "Read"),
                  mockMsg(2, "Thank you!!", false, mockDate(mon, 10, 1),
                          "") });
    addMockChat(-9, "Music Channel", "Channel", "48K subscribers", 0, false,
                false,
                { mockMsg(1, "New track: Midnight Drive", false,
                          mockDate(sun, 9, 0), ""),
                  mockMsg(2, "Full album drops Friday", false,
                          mockDate(sun, 9, 1), "") });
    addMockChat(-10, "Dave", "Chat", "last seen 2 hours ago", 2, false, false,
                { mockMsg(1, "Call me when you're free", false,
                          mockDate(sun, 10, 0), ""),
                  mockMsg(2, "Will do — after lunch", true,
                          mockDate(sun, 10, 5), "Read") });

    // Core-messaging demo data, so the history view shows the reply
    // quote, edited mark and forwarded header in mock mode: a reply
    // and a forwarded message in the Alice chat, and one archived
    // chat (Music Channel) so the archive band renders.
    if (telim::data::Chat *alice = g_session.chat(-2)) {
        telim::data::Message reply;
        reply.id = 5;
        reply.text = "The composer part is my favourite";
        reply.mine = true;
        reply.date = mockDate(0, 10, 42);
        reply.status = telim::data::Message::Status::Read;
        reply.replyToId = 2;  // replies to "The chat component..."
        g_session.addMessage(-2, reply);
        telim::data::Message fwd;
        fwd.id = 6;
        fwd.text = "Forwarded: Telegram Desktop 7.5 is out";
        fwd.mine = false;
        fwd.date = mockDate(0, 10, 43);
        fwd.forwardedFrom = "Telegram News";
        g_session.addMessage(-2, fwd);
        for (telim::data::Message &m : alice->messages)
            if (m.id == 3) m.edited = true;
    }
    if (telim::data::Chat *mc = g_session.chat(-9)) mc->archived = true;
}

int g_selected = 1;  // Alice (mock) / first chat (live)
int64_t g_selectedChatId = 0;

// Core-messaging state (owned here, rendered by the dialogs/history/
// boxes modules). Drafts live in the Session now (history module) —
// the old g_draft/g_drafts stash is gone.
telim::dialogs::DialogsState g_dialogsState;
telim::history::HistoryState g_historyState;
bool g_globalSearchActive = false;  // list column shows search results
int64_t g_forwardMessageId = 0;     // message being forwarded (0 = none)
telim::boxes::PeerListBoxState g_forwardBoxState;
bool g_forwardBoxOpen = false;
telim::boxes::PeerListBoxState g_newChatBoxState;
bool g_newChatBoxOpen = false;
int64_t g_pendingDeleteMessageId = 0;  // message awaiting delete confirm
bool g_deleteConfirmOpen = false;
int64_t g_pendingSelectChatId = 0;  // select once it arrives (new chat)
fluid::ChatFilter g_lastSyncedFilter = fluid::ChatFilter::All;
bool g_dialogsFilterSynced = false;

// ---------------------------------------------------------------- Fluid state
fluid::FluidState g_fluid;
bool g_focusSearch = false;   // Ctrl+K: focus the chat search next frame
float g_lastViewportW = 0;    // split ratios reset from tokens on resize
float g_savedListRatio = -1;  // ratios persisted when they move
float g_savedChatRatio = -1;

// Forward declarations (defined with frame() at the end of the file;
// the rail's menu button calls activateMenuRow).
void activateMenuRow(cui_ctx *ui, const std::string &id);
void handleTrayAction(cui_ctx *ui, const telim::tray::Action &a);
void selectChat(int index);  // defined with the Fluid selection helpers

// ---------------------------------------------------------------- live mode state
bool g_mock = false;
bool g_startAttempted = false;
bool g_chatsRequested = false;
bool g_wasReady = false;
char g_phone[64] = "";
char g_code[32] = "";
char g_password[128] = "";
char g_firstName[64] = "";
char g_lastName[64] = "";
telim::Credentials g_creds;  // kept for auth resets (never logged)

// ------------------------------------------------------------- login + shell
// QR-first login (review: intro_start.cpp:34): the welcome screen goes to
// the QR screen; phone is the fallback. The local screen is separate from
// the TDLib auth state: TDLib 1.8.71 has no call to return from
// WaitOtherDeviceConfirmation to WaitPhoneNumber, so going QR -> phone
// after the token arrived uses TdClient::resetAuth() (fresh database).
telim::shell::Shell g_shell;
telim::tray::Tray g_tray;
bool g_trayStarted = false;
bool g_windowVisible = true;
bool g_firstFrame = true;
bool g_welcomeDone = false;    // user pressed "Start Messaging"
bool g_qrRequested = false;    // requestQrCodeAuthentication sent
bool g_phoneChosen = false;    // user picked the phone fallback
char g_countryCode[8] = "+1";  // dial code for the phone screen
char g_countryName[64] = "United States";
char g_pendingPhone[64] = "";   // phone to submit after a QR->phone reset
bool g_phonePending = false;    // reset done, submit g_pendingPhone next frame
char g_email[128] = "";
bool g_passwordRecoveryMode = false;
char g_recoveryCode[32] = "";
bool g_resetConfirmOpen = false;   // reset-account confirm box
bool g_termsOpen = false;          // terms modal (registration / pushed)
bool g_termsAgreed = false;        // registration terms agreed this run
bool g_termsDeclineOpen = false;   // terms-decline second box
bool g_termsDeleteOpen = false;    // terms-decline delete confirm
bool g_logoutConfirmOpen = false;
bool g_mainMenuOpen = false;
bool g_lockSetupOpen = false;      // set-passcode dialog
char g_newPasscode[128] = "";
char g_passcodeTry[128] = "";
char g_passcodeError[128] = "";
char g_setupEmail[128] = "";
char g_setupEmailCode[32] = "";
char g_setupEmailError[128] = "";
telim::kit::QrCache g_qrCache;
telim::qr::Matrix g_qrMatrix;
std::string g_qrMatrixLink;
int g_codeLength = 5;              // from CodeInfo, default 5
int64_t g_codeDeadline = 0;        // unix time the SMS timeout ends
bool g_callTriggered = false;      // voice-call resend already sent
bool g_codeSubmitted = false;      // a code check is in flight
char g_codeError[128] = "";
// Dev-only (mock mode): TELIM_LOGIN_SCREEN=qr|phone|code|email|password|
// registration renders that login screen with fake data for screenshots.
std::string g_mockLoginScreen;

// Static country data for the phone screen (public dial-code facts,
// re-derived — not copied from tdesktop's countries/ data).
struct Country {
    const char *name;
    const char *code;
};
const Country kCountries[] = {
    {"United States", "+1"}, {"Canada", "+1"}, {"United Kingdom", "+44"},
    {"Germany", "+49"}, {"France", "+33"}, {"Italy", "+39"}, {"Spain", "+34"},
    {"Netherlands", "+31"}, {"Sweden", "+46"}, {"Poland", "+48"},
    {"Ukraine", "+380"}, {"Russia", "+7"}, {"Turkey", "+90"},
    {"Iran", "+98"}, {"India", "+91"}, {"Pakistan", "+92"},
    {"China", "+86"}, {"Japan", "+81"}, {"South Korea", "+82"},
    {"Brazil", "+55"}, {"Mexico", "+52"}, {"Australia", "+61"},
    {"United Arab Emirates", "+971"}, {"Saudi Arabia", "+966"},
    {"Israel", "+972"}, {"Egypt", "+20"}, {"Nigeria", "+234"},
    {"South Africa", "+27"},
};

bool ci_contains(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    std::string h = hay, n = needle;
    std::transform(h.begin(), h.end(), h.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    std::transform(n.begin(), n.end(), n.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return h.find(n) != std::string::npos;
}

void text(cui_ctx *ui, const char *s, cui_font font, float size, cui_color color,
          bool nowrap, cui_size width) {
    cui_text_opts o{};
    o.font = font;
    o.size = size;
    o.color = color;
    o.nowrap = nowrap;
    o.width = width;
    cui_text_ex(ui, s, &o);
}

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ------------------------------------------------------- live store (TDLib -> UI)
// The Session (src/data/model.h) owns the store; ApiWrap (src/apiwrap/)
// routes TDLib updates into it and sends requests. This file keeps only
// the UI-side glue: which chat is selected and when to mark it read.

int findChatIndex(int64_t id) {
    const auto &chats = g_session.chats();
    for (int i = 0; i < (int)chats.size(); i++)
        if (chats[i].id == id) return i;
    return -1;
}

void onSelectChatLive(int index) {
    if (g_mock || index < 0 || index >= (int)g_session.chats().size()) return;
    telim::data::Chat *c = g_session.chat(g_session.chats()[index].id);
    if (!c || c->id == 0) return;  // placeholder rows have no live chat
    g_selectedChatId = c->id;
    c->unread = 0;
    if (!c->messages.empty())
        g_api.viewMessages(c->id, {c->messages.back().id}, true);
    if (!c->historyLoaded) {
        c->historyLoaded = true;
        g_api.requestHistory(c->id, 0, 50);
    }
}

void applyUpdates(const std::vector<Json> &updates) {
    // Some frames are responses owned by the core-messaging modules,
    // not updates: route them first and keep them out of handleUpdates
    // (which would ignore the pinned `message` response and has no
    // branch for foundMessages / chats).
    std::vector<Json> rest;
    rest.reserve(updates.size());
    for (const Json &frame : updates) {
        if (telim::dialogs::applyGlobalSearchResponse(
                telim::dialogs::globalSearchResults(), g_session, frame))
            continue;
        int64_t pinnedChatId = g_selectedChatId;
        if (const Json *cid = frame.find("chat_id"))
            pinnedChatId = cid->asInt();
        if (telim::history::applyPinnedMessageResponse(
                g_historyState, pinnedChatId, frame))
            continue;
        rest.push_back(frame);
    }
    if (!rest.empty()) g_api.handleUpdates(rest, g_selectedChatId);
    if (g_selectedChatId != 0) {
        int idx = findChatIndex(g_selectedChatId);
        if (idx >= 0) g_selected = idx;
    }
    // New-chat flow: the chat we asked for has arrived — select it.
    if (g_pendingSelectChatId != 0) {
        int idx = findChatIndex(g_pendingSelectChatId);
        if (idx >= 0) {
            g_pendingSelectChatId = 0;
            selectChat(idx);
            g_fluid.singleShowChat = true;
        }
    }
}

void restartClient() {
    g_td.stop();
    g_startAttempted = false;
    g_chatsRequested = false;
    g_wasReady = false;
    g_session.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_code[0] = '\0';
    g_password[0] = '\0';
}

// ------------------------------------------------------- Fluid selection/drafts
void clearLiveState();  // defined below (login section); used by the titlebar

bool chatMatchesFilter(const telim::data::Chat &c, fluid::ChatFilter f) {
    using fluid::ChatFilter;
    switch (f) {
        case ChatFilter::All: return true;
        case ChatFilter::Unread: return c.unread > 0;
        case ChatFilter::Groups: return c.kind == "Group";
        case ChatFilter::Channels: return c.kind == "Channel";
        case ChatFilter::Personal: return c.kind == "Chat";
        case ChatFilter::Bots: return c.kind == "Bot";
        case ChatFilter::Saved: return c.kind == "Saved";
        case ChatFilter::Archive: return c.archived;  // model carries it now
    }
    return true;
}

int unreadForFilter(fluid::ChatFilter f) {
    int total = 0;
    for (const telim::data::Chat &c : g_session.chats())
        if (chatMatchesFilter(c, f)) total += c.unread;
    return total;
}

void selectChat(int index) {
    if (index < 0 || index >= (int)g_session.chats().size() || index == g_selected) return;
    g_shell.noteActivity();  // auto-lock idle timer
    // Drafts are parked/restored by the history module through the
    // Session (per-chat Local drafts); this function only moves the
    // selection.
    g_selected = index;
    g_selectedChatId = g_session.chats()[index].id;
    if (telim::data::Chat *sel = g_session.chat(g_selectedChatId))
        sel->unread = 0;
    if (!g_mock) onSelectChatLive(index);
}

void toggleInspector() {
    g_fluid.inspectorOpen = !g_fluid.inspectorOpen;
    g_fluid.save();
}

// Map the rail filter (g_fluid.filter) into the dialogs module state
// when it changes. Tabs All/Unread/Groups/Channels map to DialogsTab;
// Personal/Bots/Saved map to a kind filter; Archive lists archived
// chats as the main list. Tab clicks inside the module persist until
// the rail filter moves again.
void syncDialogsFilter() {
    using fluid::ChatFilter;
    if (g_dialogsFilterSynced && g_fluid.filter == g_lastSyncedFilter)
        return;
    g_dialogsFilterSynced = true;
    g_lastSyncedFilter = g_fluid.filter;
    g_dialogsState.showArchiveOnly = false;
    g_dialogsState.kindFilter.clear();
    switch (g_fluid.filter) {
        case ChatFilter::All:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            break;
        case ChatFilter::Unread:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Unread;
            break;
        case ChatFilter::Groups:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Groups;
            break;
        case ChatFilter::Channels:
            g_dialogsState.tab = telim::dialogs::DialogsTab::Channels;
            break;
        case ChatFilter::Personal:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Chat";
            break;
        case ChatFilter::Bots:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Bot";
            break;
        case ChatFilter::Saved:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.kindFilter = "Saved";
            break;
        case ChatFilter::Archive:
            g_dialogsState.tab = telim::dialogs::DialogsTab::All;
            g_dialogsState.showArchiveOnly = true;
            break;
    }
}

// Send text, live or mock. Live: ApiWrap::sendText inserts the local
// echo first (foundation contract). Mock: append a sent message to the
// Session locally only (the old composer path, kept for --mock).
// Fresh ids for mock-mode messages created locally (mock sends and
// mock forwards). TDLib ids are positive; 1000+ never collides with
// the seeded mock ids (1..6) or with 0 ("no message" —
// findMessageInWindow refuses it and the model ignores it).
int64_t nextMockMsgId() {
    static int64_t next = 1000;
    return ++next;
}

void sendTextOrMock(int64_t chatId, const std::string &text,
                    int64_t replyToId) {
    if (text.empty() || chatId == 0) return;
    if (!g_mock) {
        telim::SendOptions opts;
        opts.replyToMessageId = replyToId;
        g_api.sendText(chatId, text, opts);
        return;
    }
    telim::data::Message m;
    m.id = nextMockMsgId();
    m.text = text;
    m.mine = true;
    m.date = (int64_t)std::time(nullptr);
    m.status = telim::data::Message::Status::Sent;
    m.replyToId = replyToId;
    g_session.addMessage(chatId, m);
}

// Execute one chat context-menu action (menu::MenuAction), returned by
// the dialogs module. Archive can never arrive (the item is disabled)
// but is handled defensively.
void executeChatMenuAction(cui_ctx *ui, int action, int64_t chatId) {
    using telim::menu::MenuAction;
    telim::data::Chat *chat = g_session.chat(chatId);
    if (!chat) return;
    auto act = static_cast<MenuAction>(action);
    switch (act) {
        case MenuAction::kMute:
        case MenuAction::kMuteForever:
        case MenuAction::kMute1Hour:
        case MenuAction::kMute8Hours:
        case MenuAction::kMute2Days: {
            int64_t seconds = telim::menu::muteActionSeconds(act);
            if (g_mock) {
                cui_toast_ex(ui, "Muting needs a live connection", nullptr);
                return;
            }
            g_api.setChatMute(chatId, seconds);
            chat->mute = telim::data::Chat::Mute::Muted;
            cui_toast_ex(ui, "Chat muted", nullptr);
            break;
        }
        case MenuAction::kMuteCustom:
            cui_toast_ex(ui, "Custom mute duration picker arrives in P2",
                         nullptr);
            break;
        case MenuAction::kUnmute:
        case MenuAction::kUnmuteAction:
            if (!g_mock) g_api.setChatMute(chatId, 0);
            chat->mute = telim::data::Chat::Mute::Unmuted;
            cui_toast_ex(ui, "Chat unmuted", nullptr);
            break;
        case MenuAction::kMarkRead:
            if (!g_mock && !chat->messages.empty())
                g_api.viewMessages(chatId, {chat->messages.back().id}, true);
            chat->unread = 0;
            chat->unreadMentions = 0;
            chat->unreadReactions = 0;
            chat->unreadPollVotes = 0;
            break;
        case MenuAction::kPin:
            if (!g_mock) g_api.toggleChatIsPinned(chatId, true);
            chat->pinned = true;
            break;
        case MenuAction::kUnpin:
            if (!g_mock) g_api.toggleChatIsPinned(chatId, false);
            chat->pinned = false;
            break;
        case MenuAction::kArchive: {
            const char *reason = telim::menu::disabledReason(
                telim::menu::chatContextMenu(*chat), MenuAction::kArchive);
            cui_toast_ex(ui,
                         reason ? reason : "Archiving is not available",
                         nullptr);
            break;
        }
        default:
            break;
    }
}

// Execute one message context-menu action (menu::MenuAction), returned
// by the history module. Forward opens the PeerListBox; Edit arms the
// composer's edit mode; Delete opens the confirm box (drawn by
// drawOverlayBoxes); React has no picker yet.
void executeMessageMenuAction(cui_ctx *ui, int action, int64_t chatId,
                              int64_t messageId) {
    using telim::menu::MenuAction;
    auto act = static_cast<MenuAction>(action);
    switch (act) {
        case MenuAction::kReply:
            g_historyState.replyToId = messageId;
            break;
        case MenuAction::kForward:
            g_forwardMessageId = messageId;
            g_forwardBoxState = telim::boxes::PeerListBoxState{};
            g_forwardBoxOpen = true;
            break;
        case MenuAction::kCopy: {
            const telim::data::Message *m = nullptr;
            if (const telim::data::Chat *c = g_session.chat(chatId))
                m = telim::history::findMessageInWindow(*c, messageId);
            if (m && !m->text.empty()) {
                cui_set_clipboard_text(ui, m->text.c_str());
                cui_toast_ex(ui, "Copied", nullptr);
            }
            break;
        }
        case MenuAction::kEdit: {
            const telim::data::Message *m = nullptr;
            if (const telim::data::Chat *c = g_session.chat(chatId))
                m = telim::history::findMessageInWindow(*c, messageId);
            if (!m) break;
            g_historyState.editingMessageId = messageId;
            g_historyState.editingChatId = chatId;
            std::snprintf(g_historyState.draftBuf,
                          sizeof g_historyState.draftBuf, "%s",
                          m->text.c_str());
            break;
        }
        case MenuAction::kDelete:
            g_pendingDeleteMessageId = messageId;
            g_deleteConfirmOpen = true;
            break;
        case MenuAction::kReact:
            cui_toast_ex(ui, "Reactions picker arrives in P2", nullptr);
            break;
        default:
            break;
    }
}

// Execute one bot-keyboard button press (chathelpers::KeyboardAction),
// returned by the history module. Callback answers go through the
// BotsManager; URLs are copied (there is no in-app browser); a custom
// keyboard's text button sends as a message.
void executeKeyboardAction(cui_ctx *ui,
                           const telim::chathelpers::KeyboardAction &ka,
                           int64_t chatId, int64_t messageId) {
    if (!ka.pressed) return;
    const telim::chathelpers::InlineButton &b = ka.button;
    if (b.type == "callback" || b.type == "callbackWithPassword") {
        if (g_mock) {
            cui_toast_ex(ui, "Bot buttons need a live connection", nullptr);
            return;
        }
        telim::Json payload = telim::Json::makeObj();
        payload.set("@type",
                    telim::Json::makeStr("callbackQueryPayloadData"));
        payload.set("data", telim::Json::makeStr(b.data));
        g_api.bots().getCallbackQueryAnswer(chatId, messageId, payload);
    } else if (b.type == "url" || b.type == "webApp" ||
               b.type == "loginUrl") {
        if (!b.url.empty()) {
            cui_set_clipboard_text(ui, b.url.c_str());
            cui_toast_ex(ui, "Link copied to clipboard", nullptr);
        }
    } else if (b.type == "text") {
        sendTextOrMock(chatId, b.text, 0);
    } else if (b.type == "copyText") {
        if (!b.data.empty()) {
            cui_set_clipboard_text(ui, b.data.c_str());
            cui_toast_ex(ui, "Copied", nullptr);
        }
    } else if (b.type == "switchInline") {
        cui_toast_ex(ui, "Inline mode arrives in P2", nullptr);
    } else if (b.type == "buy" || b.type == "game") {
        cui_toast_ex(ui, "Not available yet", nullptr);
    } else {
        cui_toast_ex(ui, "This button type is not implemented yet", nullptr);
    }
}

// Modal overlays owned by main.cpp: the PeerListBox flows (forward,
// new chat) and the delete-message confirm box. Drawn once per frame
// at the end of draw_chat_layout, so they render in both panes.
void drawOverlayBoxes(cui_ctx *ui) {
    if (g_forwardBoxOpen) {
        telim::boxes::PeerListBoxOpts opts;
        opts.title = "Forward to…";
        opts.confirmLabel = "Forward";
        opts.mode = telim::boxes::PeerListMode::Single;
        telim::boxes::PeerListBoxResult r = telim::boxes::drawPeerListBox(
            ui, g_session, g_forwardBoxState, opts);
        if (r.confirmed && !r.selectedIds.empty() &&
            g_forwardMessageId != 0) {
            int64_t target = r.selectedIds[0];
            if (!g_mock) {
                g_api.forwardMessages(target, g_selectedChatId,
                                      {g_forwardMessageId},
                                      telim::SendOptions(), false, false);
            } else {
                // Mock: copy the message into the target chat locally.
                // The copy needs a fresh id (id 0 is the "no message"
                // sentinel — findMessageInWindow refuses it), mine /
                // sent / now, and the source chat as its
                // forwarded-from.
                const telim::data::Message *m = nullptr;
                if (const telim::data::Chat *c =
                        g_session.chat(g_selectedChatId))
                    m = telim::history::findMessageInWindow(
                        *c, g_forwardMessageId);
                if (m) {
                    telim::data::Message copy = *m;
                    copy.id = nextMockMsgId();
                    copy.mine = true;
                    copy.date = (int64_t)std::time(nullptr);
                    copy.status = telim::data::Message::Status::Sent;
                    copy.replyToId = 0;
                    if (const telim::data::Chat *sc =
                            g_session.chat(g_selectedChatId))
                        copy.forwardedFrom = sc->title;
                    g_session.addMessage(target, copy);
                }
            }
            cui_toast_ex(ui, "Forwarded", nullptr);
            g_forwardBoxOpen = false;
            g_forwardMessageId = 0;
        } else if (r.cancelled) {
            g_forwardBoxOpen = false;
            g_forwardMessageId = 0;
        }
    }
    if (g_newChatBoxOpen) {
        telim::boxes::PeerListBoxOpts opts;
        opts.title = "New message";
        opts.confirmLabel = "Open chat";
        opts.mode = telim::boxes::PeerListMode::Single;
        telim::boxes::PeerListBoxResult r = telim::boxes::drawPeerListBox(
            ui, g_session, g_newChatBoxState, opts);
        if (r.confirmed && !r.selectedIds.empty()) {
            int64_t target = r.selectedIds[0];
            int idx = findChatIndex(target);
            if (idx >= 0) {
                selectChat(idx);
                g_fluid.singleShowChat = true;
            } else if (!g_mock) {
                // No chat row yet: ask TDLib for the chat; it arrives
                // via updateNewChat and applyUpdates selects it.
                g_api.requestChat(target);
                g_pendingSelectChatId = target;
            } else {
                cui_toast_ex(ui, "No chat with that peer yet", nullptr);
            }
            g_newChatBoxOpen = false;
        } else if (r.cancelled) {
            g_newChatBoxOpen = false;
        }
    }
    if (g_deleteConfirmOpen) {
        bool mine = false;
        if (const telim::data::Chat *c = g_session.chat(g_selectedChatId)) {
            if (const telim::data::Message *m =
                    telim::history::findMessageInWindow(
                        *c, g_pendingDeleteMessageId))
                mine = m->mine;
        }
        int res = telim::kit::confirmBox(
            ui, "Delete message?",
            mine ? "Delete this message for everyone?"
                 : "Delete this message?",
            "Delete", "Cancel", true, false, &g_deleteConfirmOpen);
        if (res == 1 && g_pendingDeleteMessageId != 0) {
            if (!g_mock) {
                g_api.deleteMessages(g_selectedChatId,
                                     {g_pendingDeleteMessageId}, mine);
            } else if (g_session.chat(g_selectedChatId)) {
                g_session.applyDeleteMessages(
                    g_selectedChatId, {g_pendingDeleteMessageId});
            }
            g_pendingDeleteMessageId = 0;
            g_deleteConfirmOpen = false;
        } else if (res == -1) {
            g_pendingDeleteMessageId = 0;
            g_deleteConfirmOpen = false;
        }
    }
}

// ------------------------------------------------------------- Fluid titlebar
void draw_titlebar(cui_ctx *ui) {
    cui_box top{};
    top.dir = CUI_ROW;
    top.gap = 10;
    top.pad_x = 16;
    top.height = CUI_PX(44);
    top.width = CUI_FILL;
    top.align = CUI_ALIGN_CENTER;
    top.bg = CUI_COLOR_SURFACE;
    cui_row_begin(ui, &top);
    cui_heading(ui, "Telim", 3);
    cui_spacer(ui);
    if (g_mock) {
        text(ui, "MOCK MODE (dev only, --mock)", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    } else if (g_td.available() && g_td.authState() == AuthState::Ready) {
        text(ui, "LIVE — Telegram", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
        cui_button_opts bo{};
        if (cui_button_ex(ui, "Log out", &bo)) {
            g_td.logout();
            clearLiveState();
        }
    } else if (g_td.available()) {
        text(ui, "Log in to Telegram", CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    } else {
        text(ui, "TDLib not linked — mock mode only", CUI_FONT_BODY, 12,
             CUI_COLOR_TEXT_SECONDARY, true, CUI_FIT);
    }
    cui_box_end(ui);
    cui_separator(ui);
}

// ---------------------------------------------------------------- Fluid rail
void draw_rail(cui_ctx *ui, const FluidShell &shell) {
    const fluid::FluidPalette &pal = fluid::fluid_palette(g_fluid.dark);
    cui_box rail{};
    rail.width = CUI_PX(shell.railW);
    rail.height = CUI_FILL;
    rail.bg = fluid::fluid_rgb(pal.rail);
    rail.pad_y = 8;
    rail.gap = 2;
    cui_column_begin(ui, &rail);

    // Profile avatar (display only — account switching arrives in P3).
    cui_box av{};
    av.width = CUI_FILL;
    av.align = CUI_ALIGN_CENTER;
    cui_column_begin(ui, &av);
    cui_avatar_opts ao{};
    ao.size = 44;
    ao.status = "online";
    cui_avatar_ex(ui, "Me", &ao);
    cui_box_end(ui);
    cui_tooltip(ui, "Your account — switching arrives in P3");
    cui_gap(ui, 6);

    using fluid::ChatFilter;
    struct NavItem {
        const char *icon;
        const char *label;
        ChatFilter filter;
    };
    // CUI has no megaphone/bot glyphs: Channels uses Radio (broadcast),
    // Bots uses At-sign (bots are addressed via @).
    const NavItem items[] = {
        { CUI_ICON_MESSAGE_SQUARE, "Chats", ChatFilter::All },
        { CUI_ICON_USER, "Personal", ChatFilter::Personal },
        { CUI_ICON_USERS, "Groups", ChatFilter::Groups },
        { CUI_ICON_RADIO, "Channels", ChatFilter::Channels },
        { CUI_ICON_AT_SIGN, "Bots", ChatFilter::Bots },
        { CUI_ICON_BOOKMARK, "Saved", ChatFilter::Saved },
        { CUI_ICON_ARCHIVE, "Archive", ChatFilter::Archive },
    };
    for (const NavItem &item : items) {
        bool active = false;
        if (item.filter == ChatFilter::All) {
            active = g_fluid.filter == ChatFilter::All ||
                     g_fluid.filter == ChatFilter::Unread ||
                     g_fluid.filter == ChatFilter::Groups ||
                     g_fluid.filter == ChatFilter::Channels;
        } else {
            active = g_fluid.filter == item.filter;
        }
        int badge = unreadForFilter(item.filter);
        if (fluid::fluid_rail_item(ui, item.icon, item.label, badge, active,
                                   shell.railW)) {
            g_fluid.filter = item.filter;
            g_fluid.save();
        }
    }

    cui_spacer(ui);
    cui_box bottom{};
    bottom.width = CUI_FILL;
    bottom.align = CUI_ALIGN_CENTER;
    bottom.gap = 4;
    cui_column_begin(ui, &bottom);
    // Main menu (mainwindow/mainwidget notes): hamburger at the rail
    // bottom, above the theme toggle. Rows without a backend are shown
    // disabled with a toast explaining why; "Lock Telim" enables once a
    // passcode exists.
    {
        cui_menu_opts mmo{};
        mmo.icon = CUI_ICON_MENU;
        mmo.icon_only = true;
        mmo.width = 280;
        if (cui_menu_begin(ui, "Menu", &mmo)) {
            for (const telim::shell::MenuRow &row : telim::shell::mainMenuRows()) {
                bool enabled = row.enabled ||
                               (std::string(row.id) == "lock" && g_shell.hasPasscode());
                cui_menu_item_opts io{};
                io.disabled = !enabled;
                if (cui_menu_item_ex(ui, row.label, &io)) {
                    if (enabled) activateMenuRow(ui, row.id);
                    else if (row.disabledNote) cui_toast_ex(ui, row.disabledNote, nullptr);
                }
            }
            cui_menu_end(ui);
        }
    }
    cui_button_opts tbo{};
    tbo.tooltip = g_fluid.dark ? "Switch to light theme" : "Switch to dark theme";
    if (cui_icon_button_ex(ui, g_fluid.dark ? CUI_ICON_SUN : CUI_ICON_MOON, &tbo)) {
        g_fluid.dark = !g_fluid.dark;
        g_fluid.save();
    }
    cui_button_opts sbo{};
    sbo.tooltip = "Settings";
    if (cui_icon_button_ex(ui, CUI_ICON_SETTINGS, &sbo)) g_fluid.settingsOpen = true;
    cui_box_end(ui);  // bottom
    cui_box_end(ui);  // rail
}

// ------------------------------------------------------------- Fluid chat list
void draw_chat_list(cui_ctx *ui, const FluidShell &shell) {
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.gap = 8;
    col.pad = 12;
    col.bg = CUI_COLOR_SURFACE;
    cui_column_begin(ui, &col);

    // List header: title + new-message button (PeerListBox flow).
    cui_box hr{};
    hr.dir = CUI_ROW;
    hr.width = CUI_FILL;
    hr.align = CUI_ALIGN_CENTER;
    hr.gap = 8;
    cui_row_begin(ui, &hr);
    const char *heading = g_fluid.filter == fluid::ChatFilter::All
                              ? "Chats"
                              : fluid::fluid_filter_name(g_fluid.filter);
    text(ui, heading, CUI_FONT_MEDIUM, 18, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    cui_spacer(ui);
    cui_button_opts nbo{};
    nbo.variant = CUI_BUTTON_PRIMARY;
    nbo.tooltip = "New message";
    if (cui_icon_button_ex(ui, CUI_ICON_PENCIL, &nbo)) {
        g_newChatBoxState = telim::boxes::PeerListBoxState{};
        g_newChatBoxOpen = true;
    }
    cui_box_end(ui);

    // Sync the rail filter into the dialogs state when it changes; tab
    // clicks inside the module persist until the rail moves again.
    syncDialogsFilter();

    if (g_focusSearch) {
        g_dialogsState.focusSearch = true;
        g_focusSearch = false;
    }

    if (g_globalSearchActive) {
        // Global-search results replace the list until the user goes back.
        cui_box brow{};
        brow.dir = CUI_ROW;
        brow.width = CUI_FILL;
        brow.gap = 8;
        brow.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &brow);
        cui_button_opts bbo{};
        bbo.variant = CUI_BUTTON_GHOST;
        bbo.size = CUI_SIZE_SM;
        bbo.icon = CUI_ICON_CHEVRON_LEFT;
        if (cui_button_ex(ui, "Back to chats", &bbo))
            g_globalSearchActive = false;
        cui_box_end(ui);
        int64_t picked = telim::dialogs::drawGlobalSearchResults(
            ui, telim::dialogs::globalSearchResults(), g_selectedChatId);
        if (picked != 0) {
            int idx = findChatIndex(picked);
            if (idx >= 0) {
                selectChat(idx);
                if (shell.singlePane) g_fluid.singleShowChat = true;
            }
            g_globalSearchActive = false;
        }
        cui_box_end(ui);  // col
        return;
    }

    // The list itself is the dialogs/ module: search, folder strip,
    // tabs, archive band, PINNED / RECENT sections, 62px rows.
    telim::dialogs::DialogsAction action = telim::dialogs::drawDialogs(
        ui, g_session, g_dialogsState, g_selectedChatId,
        g_fluid.compactDensity);
    if (action.selectedChatId != 0) {
        int idx = findChatIndex(action.selectedChatId);
        if (idx >= 0) {
            selectChat(idx);
            if (shell.singlePane) g_fluid.singleShowChat = true;
        }
    }
    if (action.chatMenuAction != 0 && action.contextMenuChatId != 0)
        executeChatMenuAction(ui, action.chatMenuAction,
                              action.contextMenuChatId);
    if (action.requestMoreChats && !g_mock) g_api.requestMoreChats(100);

    // Global search: the module's list search is local-only; "Search
    // everywhere" sends searchMessages + searchChats (live only — in
    // mock mode there is no server to answer, so it toasts instead).
    if (!g_dialogsState.query.empty()) {
        cui_button_opts sbo{};
        sbo.variant = CUI_BUTTON_GHOST;
        sbo.size = CUI_SIZE_SM;
        if (cui_button_ex(ui, "Search everywhere", &sbo)) {
            if (g_mock) {
                cui_toast_ex(ui, "Global search needs a live connection",
                             nullptr);
            } else {
                telim::dialogs::requestGlobalSearch(g_api,
                                                     g_dialogsState.query);
                g_globalSearchActive = true;
            }
        }
    }
    cui_box_end(ui);  // col
}

// ------------------------------------------------------------- Fluid chat view
void draw_chat_view(cui_ctx *ui, const FluidShell &shell) {
    const fluid::FluidPalette &pal = fluid::fluid_palette(g_fluid.dark);
    if (g_session.chats().empty()) {
        cui_box col{};
        col.width = CUI_FILL;
        col.height = CUI_FILL;
        col.bg = fluid::fluid_rgb(pal.chat);
        cui_column_begin(ui, &col);
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_MESSAGE_SQUARE;
        eo.description = "They will appear here once Telegram sends them.";
        cui_empty_state_ex(ui, "No chats yet", &eo);
        cui_box_end(ui);
        return;
    }
    const telim::data::Chat &chat = g_session.chats()[g_selected];
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.bg = fluid::fluid_rgb(pal.chat);
    cui_column_begin(ui, &col);

    // Header (66px): back (single pane), avatar, name/status, actions.
    cui_box hdr{};
    hdr.dir = CUI_ROW;
    hdr.gap = 10;
    hdr.pad_x = 16;
    hdr.height = CUI_PX(66);
    hdr.width = CUI_FILL;
    hdr.align = CUI_ALIGN_CENTER;
    hdr.bg = CUI_COLOR_SURFACE;
    cui_row_begin(ui, &hdr);
    if (shell.singlePane) {
        cui_button_opts bbo{};
        bbo.tooltip = "Back to chats";
        if (cui_icon_button_ex(ui, CUI_ICON_CHEVRON_LEFT, &bbo))
            g_fluid.singleShowChat = false;
    }
    cui_avatar_opts ao{};
    ao.size = 40;
    ao.status = chat.status == "online" ? "online" : nullptr;
    cui_avatar_ex(ui, chat.title.c_str(), &ao);
    cui_box c2{};
    c2.width = CUI_FILL;
    c2.gap = 0;
    cui_column_begin(ui, &c2);
    text(ui, chat.title.c_str(), CUI_FONT_MEDIUM, 15, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    text(ui, chat.status.c_str(), CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, true,
         CUI_FILL);
    cui_box_end(ui);
    cui_button_opts bo{};
    bo.tooltip = "Search in this chat (P2)";
    if (cui_icon_button_ex(ui, CUI_ICON_SEARCH, &bo))
        cui_toast_ex(ui, "Search in chat", nullptr);
    bo.tooltip = "Voice call (P3)";
    if (cui_icon_button_ex(ui, CUI_ICON_PHONE, &bo))
        cui_toast_ex(ui, "Voice calls arrive in P3", nullptr);
    bo.tooltip = "Video call (P3)";
    if (cui_icon_button_ex(ui, CUI_ICON_VIDEO, &bo))
        cui_toast_ex(ui, "Video calls arrive in P3", nullptr);
    bo.tooltip = "Toggle info panel";
    bo.selected = g_fluid.inspectorOpen;
    if (cui_icon_button_ex(ui, CUI_ICON_PANEL_LEFT, &bo)) {
        toggleInspector();
        if (shell.inspector == InspectorMode::Overlay) {
            if (g_fluid.inspectorOpen)
                cui_popover_open(ui, "inspector-popover");
            else
                cui_popover_close(ui, "inspector-popover");
        }
    }
    // Overlay inspector (below 1180px): a popover anchored to the panel
    // button, 306px wide, on top of the chat area.
    if (shell.inspector == InspectorMode::Overlay) {
        if (!cui_popover_is_open(ui, "inspector-popover") && g_fluid.inspectorOpen) {
            // The popover was dismissed (Esc / outside click): sync state.
            g_fluid.inspectorOpen = false;
            g_fluid.save();
        } else if (g_fluid.inspectorOpen) {
            cui_popover_opts po{};
            po.placement = CUI_PLACE_LEFT_START;
            po.width = 306;
            po.pad = 0;
            po.gap = 0;
            if (cui_popover_begin(ui, "inspector-popover", &po)) {
                fluid::FluidInspectorData d;
                d.title = chat.title.c_str();
                d.kind = chat.kind.c_str();
                d.status = chat.status.c_str();
                d.avatarName = chat.title.c_str();
                d.hasChat = true;
                if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab)) {
                    g_fluid.inspectorOpen = false;
                    g_fluid.save();
                    cui_popover_close(ui, "inspector-popover");
                }
                cui_popover_end(ui);
            }
        }
    }
    // Overflow menu: only actions that are real. Mute now has a
    // backend (ApiWrap::setChatMute, added this tranche).
    cui_menu_opts mo{};
    mo.icon_only = true;
    mo.width = 220;
    if (cui_menu_begin(ui, "More actions", &mo)) {
        cui_menu_item_opts io{};
        if (cui_menu_item_ex(ui, g_fluid.inspectorOpen ? "Close info panel" : "Open info panel", &io))
            toggleInspector();
        if (cui_menu_item_ex(ui, "Mark as read", &io)) {
            if (!g_mock && chat.id != 0 && !chat.messages.empty())
                g_api.viewMessages(chat.id, {chat.messages.back().id}, true);
            if (telim::data::Chat *sel = g_session.chat(chat.id)) sel->unread = 0;
        }
        cui_menu_separator(ui);
        bool muted = chat.mute == telim::data::Chat::Mute::Muted;
        if (cui_menu_item_ex(ui, muted ? "Unmute notifications"
                                       : "Mute notifications",
                             &io)) {
            if (g_mock) {
                cui_toast_ex(ui, "Muting needs a live connection", nullptr);
            } else {
                g_api.setChatMute(chat.id, muted ? 0 : -1);
                if (telim::data::Chat *sel = g_session.chat(chat.id))
                    sel->mute = muted ? telim::data::Chat::Mute::Unmuted
                                      : telim::data::Chat::Mute::Muted;
            }
        }
        cui_menu_end(ui);
    }
    cui_box_end(ui);  // hdr
    cui_separator(ui);

    // Messages + composer (history/ module). The header above stays
    // here; the list, pinned bar, bubbles, keyboards and composer are
    // drawn by drawHistory, which returns the actions for main.cpp.
    // Mock dev override (TELIM_DEBUG_PINNED=1): pin the first message
    // so the pinned bar renders in mock mode — the live path fills it
    // from getChatPinnedMessage instead.
    if (g_mock && std::getenv("TELIM_DEBUG_PINNED") &&
        g_historyState.pinnedRequestedForChat != chat.id &&
        !chat.messages.empty()) {
        g_historyState.pinnedRequestedForChat = chat.id;
        g_historyState.pinnedMessageId = chat.messages.front().id;
        g_historyState.pinnedText = chat.messages.front().text;
    }
    g_historyState.connected =
        !g_mock && g_td.authState() == AuthState::Ready;
    telim::history::HistoryAction action = telim::history::drawHistory(
        ui, g_session, chat.id, g_historyState, g_api);
    if (!action.sendText.empty()) {
        if (action.sendIsEdit) {
            if (!g_mock) {
                g_api.editMessageText(chat.id, action.sendEditMessageId,
                                      action.sendText);
            } else if (telim::data::Chat *c = g_session.chat(chat.id)) {
                for (telim::data::Message &m : c->messages)
                    if (m.id == action.sendEditMessageId) {
                        m.text = action.sendText;
                        m.edited = true;
                    }
            }
        } else {
            sendTextOrMock(chat.id, action.sendText, action.sendReplyToId);
        }
    }
    if (action.retryMessageId != 0) {
        // No resend API exists: retry sends the failed text again as a
        // new message (the failed echo stays, marked Failed).
        const telim::data::Message *m = nullptr;
        if (const telim::data::Chat *c = g_session.chat(chat.id))
            m = telim::history::findMessageInWindow(*c,
                                                    action.retryMessageId);
        if (m) sendTextOrMock(chat.id, m->text, 0);
    }
    if (action.menuAction != 0 && action.contextMenuMessageId != 0)
        executeMessageMenuAction(ui, action.menuAction, chat.id,
                                 action.contextMenuMessageId);
    if (action.keyboardAction.pressed)
        executeKeyboardAction(ui, action.keyboardAction, chat.id,
                              action.keyboardMessageId);
    cui_box_end(ui);  // col
}

// ------------------------------------------------------- inspector (docked)
void draw_inspector_column(cui_ctx *ui) {
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.bg = CUI_COLOR_SURFACE;
    cui_column_begin(ui, &col);
    if (g_session.chats().empty()) {
        fluid::FluidInspectorData d;
        if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab))
            toggleInspector();
    } else {
        const telim::data::Chat &chat = g_session.chats()[g_selected];
        fluid::FluidInspectorData d;
        d.title = chat.title.c_str();
        d.kind = chat.kind.c_str();
        d.status = chat.status.c_str();
        d.avatarName = chat.title.c_str();
        d.hasChat = true;
        if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab))
            toggleInspector();
    }
    cui_box_end(ui);
}

// ------------------------------------------------------------- Fluid shell
void syncSplitRatios(float viewportW, const FluidShell &shell) {
    if (std::fabs(viewportW - g_lastViewportW) < 1.0f) return;
    g_lastViewportW = viewportW;
    float avail = viewportW - shell.railW;
    if (avail <= 0) return;
    // Re-derive ratios from the token widths on resize (design:
    // "clamp widths first" on resize); user drags persist otherwise.
    float listW = fluid::fluid_list_width(viewportW);
    g_fluid.listRatio = clampf(listW / avail, 260 / avail, 420 / avail);
    float rest = avail - listW;
    if (shell.inspector == InspectorMode::Docked && rest > 0)
        g_fluid.chatRatio = clampf((rest - 306) / rest, 420 / rest, (rest - 260) / rest);
}

void draw_chat_layout(cui_ctx *ui, const FluidShell &shell) {
    cui_box body{};
    body.dir = CUI_ROW;
    body.width = CUI_FILL;
    body.height = CUI_FILL;
    cui_row_begin(ui, &body);
    if (shell.railW > 0) draw_rail(ui, shell);
    if (shell.singlePane) {
        if (g_fluid.singleShowChat && !g_session.chats().empty())
            draw_chat_view(ui, shell);
        else
            draw_chat_list(ui, shell);
    } else {
        cui_split_opts sp{};
        sp.min_first = 260;
        sp.min_second = 420;
        cui_split_begin(ui, "fluid-list", &g_fluid.listRatio, &sp);
        draw_chat_list(ui, shell);
        cui_split_next(ui);
        if (shell.inspector == InspectorMode::Docked) {
            cui_split_opts sp2{};
            sp2.min_first = 420;
            sp2.min_second = 260;
            cui_split_begin(ui, "fluid-chat", &g_fluid.chatRatio, &sp2);
            draw_chat_view(ui, shell);
            cui_split_next(ui);
            draw_inspector_column(ui);
            cui_split_end(ui);
        } else {
            draw_chat_view(ui, shell);
        }
        cui_split_end(ui);
    }
    cui_box_end(ui);  // body

    // Persist split ratios when the user drags them.
    if (std::fabs(g_fluid.listRatio - g_savedListRatio) > 0.005f ||
        std::fabs(g_fluid.chatRatio - g_savedChatRatio) > 0.005f) {
        g_savedListRatio = g_fluid.listRatio;
        g_savedChatRatio = g_fluid.chatRatio;
        g_fluid.save();
    }

    // Modal overlays (PeerListBox flows, delete confirm) render last,
    // on top of the layout, in both panes.
    drawOverlayBoxes(ui);
}

// ------------------------------------------------------- login / setup screens
void draw_centered_card(cui_ctx *ui, const char *heading, const char *sub) {
    cui_box row{};
    row.dir = CUI_ROW;
    row.width = CUI_FILL;
    row.height = CUI_FILL;
    cui_row_begin(ui, &row);
    cui_spacer(ui);
    cui_box card{};
    card.width = CUI_PX(440);
    card.gap = 12;
    card.pad = 24;
    cui_column_begin(ui, &card);
    cui_heading(ui, heading, 2);
    if (sub) text(ui, sub, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    // The caller adds fields/buttons, then ends the column and row.
}

void draw_card_end(cui_ctx *ui) {
    cui_box_end(ui);  // card column
    cui_spacer(ui);
    cui_box_end(ui);  // row
}

void draw_error(cui_ctx *ui) {
    std::string err = g_td.lastError();
    if (!err.empty())
        text(ui, err.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false, CUI_FILL);
}

bool draw_button(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts bo{};
    bo.full_width = true;
    if (primary) bo.variant = CUI_BUTTON_PRIMARY;
    return cui_button_ex(ui, label, &bo);
}

void draw_setup(cui_ctx *ui) {
    draw_centered_card(ui, "Set up Telegram login",
                       "Telim needs your own Telegram api_id and api_hash to log in. "
                       "Get them free at my.telegram.org (takes a minute), then either "
                       "set TELIM_API_ID and TELIM_API_HASH in the environment, or write "
                       "them to ~/.config/telim/api.env as TELIM_API_ID=... and "
                       "TELIM_API_HASH=... — never share them with anyone.");
    if (draw_button(ui, "Retry", true)) g_startAttempted = false;
    if (draw_button(ui, "Continue with mock data", false)) g_mock = true;
    draw_card_end(ui);
}

// QR-first login screens (intro/ note). The welcome screen goes to the QR
// screen; phone is the fallback. The code screen has four variants driven
// by CodeInfo.typeShort: TelegramMessage (resend link), Sms (call
// countdown), Fragment (Next opens the URL), Email (masked pattern).
// There is no per-step loading spinner in tdesktop — only the connection
// state and the QR "preparing" text — so none is invented here.

void draw_welcome(cui_ctx *ui) {
    draw_centered_card(ui, "Telim",
                       "Log in to Telegram to access your chats.");
    if (draw_button(ui, "Start Messaging", true)) {
        g_welcomeDone = true;
        if (!g_qrRequested) {
            g_qrRequested = true;
            g_td.requestQrCode();
        }
    }
    if (draw_button(ui, "Log in by phone number", false)) {
        g_welcomeDone = true;
        g_phoneChosen = true;
    }
    draw_card_end(ui);
}

void draw_qr_screen(cui_ctx *ui, const std::string &link) {
    draw_centered_card(ui, "Scan From Mobile Telegram",
                       "Open Telegram on your phone, go to Settings → Devices → "
                       "Link Desktop Device, and point your phone at the code.");
    if (link.empty()) {
        text(ui, "Preparing your QR code…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    } else {
        if (link != g_qrMatrixLink) {
            g_qrMatrixLink = link;
            if (!telim::qr::encode(link, telim::qr::Level::M, g_qrMatrix)) {
                g_qrMatrix = telim::qr::Matrix{};
                text(ui, "Could not build the QR code for this link.",
                     CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false, CUI_FILL);
            }
        }
        if (g_qrMatrix.size > 0) {
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            cui_spacer(ui);
            telim::kit::qrImage(ui, g_qrMatrix, link, 180, g_qrCache);
            cui_spacer(ui);
            cui_box_end(ui);
        }
        text(ui, "1. Open Telegram on your phone", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "2. Go to Settings → Devices → Link Desktop Device",
             CUI_FONT_BODY, 13, CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "3. Point your phone at the code", CUI_FONT_BODY, 13,
             CUI_COLOR_FOREGROUND, false, CUI_FILL);
        text(ui, "Waiting for your phone to confirm…", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    }
    // No passkey link: the platform WebAuthn ceremony does not exist yet
    // (P3), so the link stays hidden exactly as tdesktop hides it when
    // unsupported (intro_qr.cpp:375).
    if (draw_button(ui, "Log in by phone number", false)) {
        g_phoneChosen = true;
        if (g_td.authState() == AuthState::WaitOtherDevice) {
            // TDLib 1.8.71 cannot go QR -> phone in-session: reset the
            // (still unauthorized) auth state and start over at the
            // phone screen. See TdClient::resetAuth().
            g_qrRequested = false;
            g_qrMatrixLink.clear();
            g_td.resetAuth(g_creds);
        }
    }
    draw_card_end(ui);
}

void draw_phone_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Your Phone Number",
                       "Enter your phone number with its country code.");
    // Country picker (static public dial-code data, see kCountries).
    cui_menu_opts mo{};
    mo.width = 300;
    if (cui_menu_begin(ui, g_countryName, &mo)) {
        for (const Country &c : kCountries) {
            cui_menu_item_opts io{};
            if (cui_menu_item_ex(ui, (std::string(c.name) + "  " + c.code).c_str(), &io)) {
                std::snprintf(g_countryName, sizeof g_countryName, "%s", c.name);
                std::snprintf(g_countryCode, sizeof g_countryCode, "%s", c.code);
            }
        }
        cui_menu_end(ui);
    }
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    cui_row_begin(ui, &row);
    telim::kit::FieldOpts co{};
    co.placeholder = "+1";
    co.autofocus = false;
    telim::kit::field(ui, "country-code", g_countryCode, sizeof g_countryCode, co);
    telim::kit::FieldOpts po{};
    po.placeholder = "555 123 4567";
    po.autofocus = true;
    int ev = telim::kit::field(ui, "phone", g_phone, sizeof g_phone, po);
    cui_box_end(ui);
    std::string err = g_td.lastError();
    bool clicked = draw_button(ui, "Continue", true);
    bool go = (ev & CUI_SUBMITTED) || clicked;
    if (go) {
        std::string digits;
        for (char c : std::string(g_phone))
            if (c >= '0' && c <= '9') digits += c;
        if (digits.size() <= 1) {
            err = "Enter a valid phone number.";
        } else {
            std::string full = std::string(g_countryCode) + digits;
            if (g_td.authState() == AuthState::WaitOtherDevice) {
                // Same QR -> phone reset as the QR screen's link.
                g_qrRequested = false;
                g_qrMatrixLink.clear();
                std::snprintf(g_pendingPhone, sizeof g_pendingPhone, "%s", full.c_str());
                g_phonePending = true;
                g_td.resetAuth(g_creds);
            } else {
                g_td.sendPhoneNumber(full);
            }
        }
    }
    if (draw_button(ui, "Log in with QR code", false)) {
        g_phoneChosen = false;
        if (!g_qrRequested) {
            g_qrRequested = true;
            g_td.requestQrCode();
        }
    }
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
}

void draw_code_screen(cui_ctx *ui, const telim::CodeInfo &info, bool emailCode) {
    int length = info.length > 0 ? info.length : 5;
    if (length != g_codeLength) {
        g_codeLength = length;
        g_code[0] = '\0';
        g_codeDeadline = 0;
        g_callTriggered = false;
        g_codeSubmitted = false;
        g_codeError[0] = '\0';
    }
    bool fragment = info.typeShort == "Fragment";
    std::string title = fragment ? "Fragment"
                        : info.phoneNumber.empty() ? "Enter the code" : info.phoneNumber;
    std::string desc;
    if (emailCode) {
        desc = "We sent the code to " +
               (info.emailPattern.empty() ? "your email address" : info.emailPattern) + ".";
    } else if (info.typeShort == "TelegramMessage") {
        desc = "We sent the code to your Telegram account.";
    } else if (info.typeShort == "Sms") {
        desc = "We sent the code by SMS to " +
               (info.phoneNumber.empty() ? "your phone" : info.phoneNumber) + ".";
    } else if (info.typeShort == "Call") {
        desc = "Telegram is calling you now.";
    } else if (fragment) {
        desc = "Open the Fragment link to confirm this login, then enter the code below.";
    } else {
        desc = "Telegram sent a login code to your account.";
    }
    draw_centered_card(ui, title.c_str(), desc.c_str());
    int ev = telim::kit::codeInput(ui, "login-code", g_code, sizeof g_code,
                                   length, true, g_codeError);
    bool complete = (ev & telim::kit::KitCodeComplete) != 0;
    bool submitted = (ev & telim::kit::KitCodeSubmitted) != 0;
    if ((complete || submitted) && !g_codeSubmitted && g_code[0] != '\0') {
        g_codeSubmitted = true;
        if (emailCode)
            g_td.checkEmailCode(g_code);
        else
            g_td.checkCode(g_code);
    }
    // SMS + call countdown: "Telegram will call you in M:SS", then
    // "Calling…" and a resend triggers the voice call (intro_code.cpp:301).
    if (info.typeShort == "Sms" && info.nextType == "Call" && info.timeout > 0) {
        int64_t now = (int64_t)std::time(nullptr);
        if (g_codeDeadline == 0) g_codeDeadline = now + info.timeout;
        int64_t left = g_codeDeadline - now;
        if (left > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "Telegram will call you in %lld:%02lld",
                          (long long)(left / 60), (long long)(left % 60));
            text(ui, buf, CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        } else if (!g_callTriggered) {
            g_callTriggered = true;
            g_td.resendCode();
            text(ui, "Calling…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        } else {
            text(ui, "Calling…", CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false,
                 CUI_FILL);
        }
    }
    if (fragment && !info.fragmentUrl.empty()) {
        if (draw_button(ui, "Open Fragment", true))
            cui_app_open_url(info.fragmentUrl.c_str());
    }
    if (info.typeShort == "TelegramMessage") {
        if (draw_button(ui, "Didn't get the code?", false)) {
            g_td.resendCode();
            cui_toast_ex(ui, "Code re-sent", nullptr);
        }
    }
    // Back: TDLib has no cancelAuthenticationCode (verified absent from
    // td_api.tl), so leaving just navigates locally — the code stays
    // valid server-side.
    if (draw_button(ui, "Back to phone number", false)) {
        g_phoneChosen = true;
        g_code[0] = '\0';
        g_codeSubmitted = false;
        g_codeError[0] = '\0';
    }
    draw_card_end(ui);
}

void draw_email_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Log in by email",
                       "Enter the email address for this account.");
    telim::kit::FieldOpts eo{};
    eo.placeholder = "you@example.com";
    eo.autofocus = true;
    int ev = telim::kit::field(ui, "email", g_email, sizeof g_email, eo);
    bool clicked = draw_button(ui, "Continue", true);
    if (((ev & CUI_SUBMITTED) || clicked) && g_email[0] != '\0')
        g_td.setEmailAddress(g_email);
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
}

void draw_password_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Two-step verification",
                       "This account has two-step verification enabled.");
    if (!g_passwordRecoveryMode) {
        text(ui, "Enter your Telegram password.", CUI_FONT_BODY, 13,
             CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        // No hint line: TDLib's auth state does not carry the password
        // hint (it needs getPasswordState — P2).
        telim::kit::FieldOpts po{};
        po.placeholder = "Password";
        po.password = true;
        po.autofocus = true;
        int ev = telim::kit::field(ui, "password", g_password, sizeof g_password, po);
        bool clicked = draw_button(ui, "Continue", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_password[0] != '\0') {
            g_td.checkPassword(g_password);
            g_password[0] = '\0';
        }
        if (draw_button(ui, "Forgot password?", false)) {
            g_passwordRecoveryMode = true;
            g_td.requestPasswordRecovery();
        }
    } else {
        text(ui, "We sent a recovery code to your email. Enter it below.",
             CUI_FONT_BODY, 13, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        telim::kit::FieldOpts ro{};
        ro.placeholder = "Recovery code";
        ro.autofocus = true;
        int ev = telim::kit::field(ui, "recovery-code", g_recoveryCode,
                                   sizeof g_recoveryCode, ro);
        bool clicked = draw_button(ui, "Submit", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_recoveryCode[0] != '\0') {
            g_td.checkPasswordRecoveryCode(g_recoveryCode);
            g_recoveryCode[0] = '\0';
        }
        if (draw_button(ui, "Try password instead", false))
            g_passwordRecoveryMode = false;
    }
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    // Reset account: confirm box, then deleteAccount("Forgot password").
    // TDLib deletes the account after a week (td_api.tl note).
    if (draw_button(ui, "Reset account", false)) g_resetConfirmOpen = true;
    if (g_resetConfirmOpen) {
        int r = telim::kit::confirmBox(
            ui, "Reset account",
            "This deletes your Telegram account. The deletion takes effect "
            "after a week, and cannot be undone. Are you sure?",
            "Reset account", "Cancel", true, false, &g_resetConfirmOpen);
        if (r == 1) {
            g_td.deleteAccount("Forgot password", "");
            cui_toast_ex(ui, "Account reset requested", nullptr);
        }
    }
    draw_card_end(ui);
}

void draw_registration_screen(cui_ctx *ui, const telim::TermsInfo &terms) {
    draw_centered_card(ui, "Create your account",
                       "This phone number is not registered yet. "
                       "Enter your name to create the account.");
    // Terms gate: the terms box is shown on entry and submission waits
    // for agreement (intro_signup.cpp:201).
    if (!terms.text.empty() && !g_termsAgreed && !g_termsOpen) g_termsOpen = true;
    telim::kit::FieldOpts fo{};
    fo.placeholder = "First name";
    fo.autofocus = true;
    telim::kit::field(ui, "first-name", g_firstName, sizeof g_firstName, fo);
    telim::kit::FieldOpts lo{};
    lo.placeholder = "Last name (optional)";
    telim::kit::field(ui, "last-name", g_lastName, sizeof g_lastName, lo);
    // Profile photo: chosen after login via setProfilePhoto (P2); the
    // sign-up photo button is not faked here.
    if (draw_button(ui, "Create account", true) && g_firstName[0] != '\0') {
        if (!terms.text.empty() && !g_termsAgreed) {
            g_termsOpen = true;
        } else {
            g_td.registerUser(g_firstName, g_lastName);
        }
    }
    std::string err = g_td.lastError();
    if (!err.empty()) draw_error(ui);
    draw_card_end(ui);
    if (g_termsOpen && !terms.text.empty()) {
        int r = telim::kit::confirmBox(ui, "Terms of Service", terms.text.c_str(),
                                       "Agree", "Decline", false, true,
                                       &g_termsOpen);
        if (r == 1) g_termsAgreed = true;
        // Decline just closes the box; creating the account re-opens it.
    }
}

void draw_login(cui_ctx *ui, AuthState auth) {
    switch (auth) {
        case AuthState::WaitPhoneNumber:
            if (!g_welcomeDone) {
                draw_welcome(ui);
            } else if (g_phoneChosen) {
                draw_phone_screen(ui);
            } else {
                // QR-first: request the code once, then show the QR screen
                // ("Preparing…" until the link arrives).
                if (!g_qrRequested) {
                    g_qrRequested = true;
                    g_td.requestQrCode();
                }
                draw_qr_screen(ui, g_td.qrLink());
            }
            break;
        case AuthState::WaitOtherDevice:
            draw_qr_screen(ui, g_td.qrLink());
            break;
        case AuthState::WaitCode:
            draw_code_screen(ui, g_td.codeInfo(), false);
            break;
        case AuthState::WaitEmailAddress:
            draw_email_screen(ui);
            break;
        case AuthState::WaitEmailCode:
            draw_code_screen(ui, g_td.codeInfo(), true);
            break;
        case AuthState::WaitPassword:
            draw_password_screen(ui);
            break;
        case AuthState::WaitRegistration:
            draw_registration_screen(ui, g_td.registrationTerms());
            break;
        case AuthState::Error: {
            draw_centered_card(ui, "Something went wrong", nullptr);
            draw_error(ui);
            if (draw_button(ui, "Retry", true)) restartClient();
            draw_card_end(ui);
            break;
        }
        default:  // WaitTdlibParameters / WaitEncryptionKey / LoggingOut
            draw_centered_card(ui, "Connecting to Telegram…", nullptr);
            draw_card_end(ui);
            break;
    }
}

// Mock-mode dev override (TELIM_LOGIN_SCREEN): renders one login screen
// with fake data so the screens can be screenshotted without a network.
void draw_login_mock(cui_ctx *ui) {
    if (g_mockLoginScreen == "qr") {
        draw_qr_screen(ui, "tg://login?token=MOCKQR1234567890abcdefghij");
    } else if (g_mockLoginScreen == "phone") {
        g_welcomeDone = true;
        g_phoneChosen = true;
        draw_phone_screen(ui);
    } else if (g_mockLoginScreen == "code") {
        telim::CodeInfo info;
        info.phoneNumber = "+1 555 123 4567";
        info.type = "authenticationCodeTypeTelegramMessage";
        info.typeShort = "TelegramMessage";
        info.length = 5;
        draw_code_screen(ui, info, false);
    } else if (g_mockLoginScreen == "code-sms") {
        telim::CodeInfo info;
        info.phoneNumber = "+1 555 123 4567";
        info.type = "authenticationCodeTypeSms";
        info.typeShort = "Sms";
        info.length = 5;
        info.timeout = 60;
        info.nextType = "Call";
        draw_code_screen(ui, info, false);
    } else if (g_mockLoginScreen == "email") {
        telim::CodeInfo info;
        info.type = "authenticationCodeTypeEmail";
        info.typeShort = "Email";
        info.length = 6;
        info.emailPattern = "j***@example.com";
        draw_code_screen(ui, info, true);
    } else if (g_mockLoginScreen == "password") {
        draw_password_screen(ui);
    } else if (g_mockLoginScreen == "registration") {
        telim::TermsInfo terms;
        terms.text = "Mock terms of service for the registration screen.";
        draw_registration_screen(ui, terms);
    } else {
        draw_welcome(ui);
    }
}

void clearLiveState() {
    g_session.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_chatsRequested = false;
    g_wasReady = false;
}

// ------------------------------------------------------------- settings dialog
// Real, working appearance settings only. Everything else the design
// system lists for Settings (language, notifications, storage, account)
// has no backend in P1/P2 and is therefore not shown as a control.
void draw_settings(cui_ctx *ui) {
    if (!g_fluid.settingsOpen) return;
    cui_dialog_opts do_{};
    do_.width = 440;
    if (!cui_dialog_begin(ui, "Settings", &g_fluid.settingsOpen, &do_)) return;
    text(ui, "Appearance", CUI_FONT_MEDIUM, 14, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    int themeVal = g_fluid.dark ? 1 : 0;
    cui_check_opts co{};
    cui_radio_ex(ui, "Light", &themeVal, 0, &co);
    cui_radio_ex(ui, "Dark", &themeVal, 1, &co);
    if (themeVal != (g_fluid.dark ? 1 : 0)) {
        g_fluid.dark = themeVal == 1;
        g_fluid.save();
    }
    if (cui_checkbox_ex(ui, "Compact density (56px chat rows)", &g_fluid.compactDensity, &co))
        g_fluid.save();
    if (cui_checkbox_ex(ui, "Reduced motion", &g_fluid.reducedMotion, &co))
        g_fluid.save();

    // Passcode lock (window/ note): set or clear the local passcode.
    text(ui, "Passcode lock", CUI_FONT_MEDIUM, 14, CUI_COLOR_FOREGROUND, true, CUI_FILL);
    if (g_shell.hasPasscode()) {
        text(ui, "A passcode is set. Lock Telim from the main menu.",
             CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
        if (draw_button(ui, "Clear passcode", false)) {
            g_shell.setPasscode("");
            g_lockSetupOpen = false;
        }
    } else {
        if (draw_button(ui, "Set a passcode…", false)) g_lockSetupOpen = true;
    }
    if (g_lockSetupOpen) {
        telim::kit::FieldOpts po{};
        po.placeholder = "New passcode (at least 4 characters)";
        po.password = true;
        po.autofocus = true;
        telim::kit::field(ui, "new-passcode", g_newPasscode, sizeof g_newPasscode, po);
        if (draw_button(ui, "Save passcode", true) && std::strlen(g_newPasscode) >= 4) {
            g_shell.setPasscode(g_newPasscode);
            g_newPasscode[0] = '\0';
            g_lockSetupOpen = false;
            cui_toast_ex(ui, "Passcode set", nullptr);
        }
    }
    // Auto-lock: 0 = off, else minutes of inactivity.
    {
        int minutes = g_shell.autoLockMinutes();
        int lockVal = minutes == 0 ? 0 : minutes == 1 ? 1 : minutes == 5 ? 2 : minutes == 15 ? 3 : 4;
        cui_radio_ex(ui, "Never lock", &lockVal, 0, &co);
        cui_radio_ex(ui, "Lock after 1 minute", &lockVal, 1, &co);
        cui_radio_ex(ui, "Lock after 5 minutes", &lockVal, 2, &co);
        cui_radio_ex(ui, "Lock after 15 minutes", &lockVal, 3, &co);
        cui_radio_ex(ui, "Lock after 1 hour", &lockVal, 4, &co);
        int newMinutes = lockVal == 0 ? 0 : lockVal == 1 ? 1 : lockVal == 2 ? 5
                         : lockVal == 3 ? 15 : 60;
        if (newMinutes != minutes) g_shell.setAutoLockMinutes(newMinutes);
    }
    // Work mode (mainwindow/ note): where the app lives.
    {
        int modeVal = g_shell.workMode() == telim::shell::WorkMode::WindowAndTray ? 0
                    : g_shell.workMode() == telim::shell::WorkMode::TrayOnly ? 1 : 2;
        cui_radio_ex(ui, "Window and tray", &modeVal, 0, &co);
        cui_radio_ex(ui, "Tray only (start hidden)", &modeVal, 1, &co);
        cui_radio_ex(ui, "Window only (no tray)", &modeVal, 2, &co);
        telim::shell::WorkMode newMode =
            modeVal == 0 ? telim::shell::WorkMode::WindowAndTray
            : modeVal == 1 ? telim::shell::WorkMode::TrayOnly
                           : telim::shell::WorkMode::WindowOnly;
        if (newMode != g_shell.workMode()) {
            g_shell.setWorkMode(newMode);
            if (newMode == telim::shell::WorkMode::WindowOnly) g_tray.stop();
        }
    }
    // Login email (setup-email lock entry point): the server promo that
    // asks for it is not exposed by TDLib, so it opens from here.
    if (draw_button(ui, "Set up a login email…", false))
        g_shell.setEmailLock(telim::shell::Shell::EmailLock::WantEmail);

    text(ui,
         "Calls, stories, folders, notification and account settings arrive "
         "in later phases; they are not shown here until they have a backend.",
         CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- frame
// ------------------------------------------------------- shell helpers
std::string g_lastSeenError;  // last TDLib error already surfaced
std::string g_lastTitle;      // last window title set (avoid re-setting)

void activateMenuRow(cui_ctx *ui, const std::string &id) {
    g_shell.noteActivity();
    if (id == "saved") {
        const auto &chats = g_session.chats();
        for (int i = 0; i < (int)chats.size(); i++) {
            if (chats[i].kind == "Saved") {
                selectChat(i);
                return;
            }
        }
        cui_toast_ex(ui, "Saved Messages is empty", nullptr);
    } else if (id == "settings") {
        g_fluid.settingsOpen = true;
    } else if (id == "night-mode") {
        g_fluid.dark = !g_fluid.dark;
        g_fluid.save();
    } else if (id == "lock") {
        if (g_shell.hasPasscode()) g_shell.lock();
    } else if (id == "logout") {
        g_logoutConfirmOpen = true;
    }
}

void handleTrayAction(cui_ctx *ui, const telim::tray::Action &a) {
    using telim::tray::ActionKind;
    switch (a.kind) {
        case ActionKind::ToggleShowHide:
            if (g_windowVisible) {
                cui_app_minimize(nullptr);
                g_windowVisible = false;
            } else {
                cui_app_restore(nullptr);
                g_windowVisible = true;
            }
            break;
        case ActionKind::Quit:
            g_td.stop();
            std::exit(0);
        case ActionKind::ToggleNotifications:
            g_shell.toggleNotifications();
            break;
        case ActionKind::ActivateAccount:
            // Single account in this tranche: just re-show the window.
            cui_app_restore(nullptr);
            g_windowVisible = true;
            break;
        case ActionKind::OpenAccountNewWindow:
            cui_toast_ex(ui, "Multiple windows arrive in P3", nullptr);
            break;
    }
}

void updateWindowTitle() {
    std::string active;
    int chatUnread = 0;
    if (g_selected >= 0 && g_selected < (int)g_session.chats().size()) {
        const telim::data::Chat &c = g_session.chats()[g_selected];
        active = c.title;
        chatUnread = c.unread;
    }
    // Account name is not fetched yet (P2 profiles); single account.
    std::string title = telim::shell::windowTitle(
        active, chatUnread, "", false, unreadForFilter(fluid::ChatFilter::All),
        g_shell.locked());
    if (title != g_lastTitle) {
        g_lastTitle = title;
        cui_app_set_title(nullptr, title.c_str());
    }
}

void draw_lock_screen(cui_ctx *ui) {
    draw_centered_card(ui, "Telim is locked",
                       "Enter your passcode to unlock Telim.");
    telim::kit::FieldOpts po{};
    po.placeholder = "Passcode";
    po.password = true;
    po.autofocus = true;
    int ev = telim::kit::field(ui, "unlock-passcode", g_passcodeTry,
                               sizeof g_passcodeTry, po);
    bool clicked = draw_button(ui, "Unlock", true);
    if (((ev & CUI_SUBMITTED) || clicked) && g_passcodeTry[0] != '\0') {
        std::string err;
        if (g_shell.verifyPasscode(g_passcodeTry, err)) {
            g_shell.unlock();
            g_passcodeTry[0] = '\0';
            g_passcodeError[0] = '\0';
        } else {
            std::snprintf(g_passcodeError, sizeof g_passcodeError, "%s", err.c_str());
            g_passcodeTry[0] = '\0';
        }
    }
    if (g_passcodeError[0] != '\0')
        text(ui, g_passcodeError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER, false,
             CUI_FILL);
    draw_card_end(ui);
}

void draw_setup_email_screen(cui_ctx *ui) {
    using telim::shell::Shell;
    Shell::EmailLock st = g_shell.emailLock();
    if (st == Shell::EmailLock::WantEmail) {
        draw_centered_card(ui, "Set up a login email",
                           "Add an email address so you can recover this "
                           "account if you forget your password.");
        telim::kit::FieldOpts eo{};
        eo.placeholder = "you@example.com";
        eo.autofocus = true;
        int ev = telim::kit::field(ui, "setup-email", g_setupEmail,
                                   sizeof g_setupEmail, eo);
        bool clicked = draw_button(ui, "Send code", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_setupEmail[0] != '\0') {
            g_shell.startEmailCodeRequest(g_td, g_setupEmail);
            g_setupEmailError[0] = '\0';
        }
        if (g_setupEmailError[0] != '\0')
            text(ui, g_setupEmailError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER,
                 false, CUI_FILL);
        if (draw_button(ui, "Not now", false)) g_shell.setEmailLock(Shell::EmailLock::Done);
        draw_card_end(ui);
    } else if (st == Shell::EmailLock::WantCode) {
        std::string confirmDesc = "We sent a code to " + g_shell.emailPattern() + ".";
        draw_centered_card(ui, "Confirm your email", confirmDesc.c_str());
        telim::kit::FieldOpts co{};
        co.placeholder = "Code";
        co.autofocus = true;
        int ev = telim::kit::field(ui, "setup-email-code", g_setupEmailCode,
                                   sizeof g_setupEmailCode, co);
        bool clicked = draw_button(ui, "Confirm", true);
        if (((ev & CUI_SUBMITTED) || clicked) && g_setupEmailCode[0] != '\0') {
            g_shell.submitEmailCode(g_td, g_setupEmailCode);
            g_setupEmailCode[0] = '\0';
        }
        if (g_setupEmailError[0] != '\0')
            text(ui, g_setupEmailError, CUI_FONT_BODY, 13, CUI_COLOR_DANGER,
                 false, CUI_FILL);
        if (draw_button(ui, "Back", false)) g_shell.setEmailLock(Shell::EmailLock::WantEmail);
        draw_card_end(ui);
    }
}

// Connecting bubble (display-only: TDLib has no "Try now" action).
// Drawn as a bottom status strip inside the root column, under the chat
// layout, whenever the connection is not Ready.
void draw_connecting_strip(cui_ctx *ui) {
    const char *msg = nullptr;
    switch (g_td.connectionState()) {
        case telim::ConnectionState::WaitingForNetwork:
            msg = "Waiting for network…";
            break;
        case telim::ConnectionState::ConnectingToProxy:
            msg = "Connecting to proxy…";
            break;
        case telim::ConnectionState::Connecting:
            msg = "Connecting to Telegram…";
            break;
        case telim::ConnectionState::Updating:
            msg = "Updating…";
            break;
        default:
            return;
    }
    cui_box strip{};
    strip.width = CUI_FILL;
    strip.height = CUI_PX(28);
    strip.bg = CUI_COLOR_SURFACE;
    strip.pad_x = 12;
    strip.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &strip);
    text(ui, msg, CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_box_end(ui);
}

// Terms lock (server-pushed updateTermsOfService): a persistent modal
// that cannot be closed by Escape or outside click. Agree accepts the
// terms; Decline goes through a second box and a delete confirm.
void draw_terms_lock(cui_ctx *ui) {
    telim::TermsInfo terms = g_td.pendingTerms();
    if (terms.id.empty()) return;
    if (g_termsDeleteOpen) {
        int r = telim::kit::confirmBox(
            ui, "Decline terms and delete account",
            "Declining the new terms deletes your Telegram account. "
            "Are you sure?",
            "Delete account", "Back", true, false, &g_termsDeleteOpen);
        if (r == 1) {
            g_td.deleteAccount("Decline ToS update", "");
            g_termsDeclineOpen = false;
        } else if (r == -1) {  // "Back" (cancel button)
            g_termsDeleteOpen = false;
            g_termsDeclineOpen = true;
        }
        return;
    }
    if (g_termsDeclineOpen) {
        int r = telim::kit::confirmBox(
            ui, "New terms of service",
            "Sorry, but you cannot continue using Telegram without "
            "accepting the new terms.",
            "Decline and delete account", "Back", true, false,
            &g_termsDeclineOpen);
        if (r == 1) {
            g_termsDeleteOpen = true;
            g_termsDeclineOpen = false;
        } else if (r == -1) {  // "Back" (cancel button)
            g_termsDeclineOpen = false;
        }
        return;
    }
    int r = telim::kit::confirmBox(ui, "New terms of service", terms.text.c_str(),
                                   "Agree", "Decline", false, true, &g_termsOpen);
    if (r == 1) g_td.acceptTerms(terms.id);
    else if (r == -1) g_termsDeclineOpen = true;  // "Decline" (cancel button)
}

void frame(cui_ctx *ui, void *) {
    fluid::fluid_apply_theme(ui, g_fluid.dark);
    cui_set_reduced_motion(ui, g_fluid.reducedMotion);

    // UI-loop wake fix (the event-block this tranche fixes): the CUI loop
    // only redraws on X events, so auth/network updates never appeared
    // under Xvfb without synthetic input. Request a timed wake every
    // frame while login is in flight (0.25 s) and while Ready (0.5 s,
    // for presence/typing refresh). Mock mode polls nothing, so it
    // needs no wake.
    if (!g_mock) {
        AuthState a0 = g_td.authState();
        cui_request_wakeup(ui, a0 == AuthState::Ready ? 0.5f : 0.25f);
    }

    // First frame: apply the shell's first-show work mode.
    if (g_firstFrame) {
        g_firstFrame = false;
        telim::shell::Shell::Geometry geo = g_shell.geometry();
        if (geo.maximized) cui_app_maximize(nullptr);
        else if (g_shell.startMinimized()) cui_app_minimize(nullptr);
        if (g_shell.workMode() == telim::shell::WorkMode::TrayOnly) {
            // The window starts hidden (desc.hidden in main()); the tray
            // icon re-shows it.
            g_windowVisible = false;
        }
        // Start the tray (unless the work mode is window-only). The
        // native window only exists once the app is running, so this
        // happens on the first frame, not in main().
        if (g_shell.workMode() != telim::shell::WorkMode::WindowOnly &&
            !g_trayStarted) {
            void *win = cui_app_native_window(nullptr);
            if (win) {
                g_tray.start((uintptr_t)win);
                g_trayStarted = true;
            }
        }
    }

    // Tray actions (show/hide/quit/menu rows) arrive on the tray thread.
    for (const telim::tray::Action &a : g_tray.pollActions())
        handleTrayAction(ui, a);

    cui_vec2 vp = cui_viewport_size(ui);
    // Persist the window geometry when the viewport changes (resizes and
    // moves); there is no close hook in CUI 1.5.0 to save it on exit.
    {
        static int lastVpW = 0, lastVpH = 0;
        if ((int)vp.x != lastVpW || (int)vp.y != lastVpH) {
            lastVpW = (int)vp.x;
            lastVpH = (int)vp.y;
            cui_window_placement pl{};
            if (cui_app_placement(nullptr, &pl)) {
                telim::shell::Shell::Geometry g;
                g.x = pl.x;
                g.y = pl.y;
                g.width = pl.width;
                g.height = pl.height;
                g.maximized = pl.state == CUI_WINDOW_MAXIMIZED;
                g.hasPosition = pl.has_position;
                g_shell.setGeometry(g);
            }
        }
    }
    FluidShell shell = fluid::fluid_shell(vp.x, g_fluid.inspectorOpen);
    syncSplitRatios(vp.x, shell);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)) g_focusSearch = true;

    cui_box root{};
    root.width = CUI_FILL;
    root.height = CUI_FILL;
    root.bg = CUI_COLOR_BACKGROUND;
    cui_column_begin(ui, &root);

    draw_titlebar(ui);

    // Backstop (runs in mock and live mode alike): the initial
    // selection (g_selected) is established without a selectChat()
    // call, so g_selectedChatId starts at 0 — sync it from the index
    // so dialogs/history/forward all see the selected chat.
    // (Forwarding from the initial chat was silently a no-op before
    // this: chat(0) is null, so the source lookup missed. It cannot
    // live in applyUpdates — that only runs when TDLib updates
    // arrive — or after the mock early-return below.)
    if (g_selectedChatId == 0 && !g_session.chats().empty() &&
        g_selected >= 0 && g_selected < (int)g_session.chats().size())
        g_selectedChatId = g_session.chats()[g_selected].id;

    if (g_mock) {
        if (!g_mockLoginScreen.empty())
            draw_login_mock(ui);
        else
            draw_chat_layout(ui, shell);
        draw_settings(ui);
        cui_box_end(ui);  // root
        return;
    }
    if (!g_td.available()) {
        draw_setup(ui);
        draw_settings(ui);
        cui_box_end(ui);  // root
        return;
    }
    if (!g_startAttempted) {
        g_startAttempted = true;
        telim::Credentials creds = telim::readCredentials();
        if (creds.present) {
            g_creds = creds;
            g_td.start(creds, telim::defaultDataDir());
        }
    }

    std::vector<Json> updates = g_td.pollUpdates();
    if (!updates.empty()) applyUpdates(updates);

    // Setup-email lock flow: match the server replies by @extra id.
    {
        std::string emailErr = g_shell.pumpEmailFlow(updates);
        if (!emailErr.empty())
            std::snprintf(g_setupEmailError, sizeof g_setupEmailError, "%s",
                          emailErr.c_str());
    }

    // Phone submit pending after a QR -> phone auth reset: the client
    // has restarted by now, so send the number.
    if (g_phonePending && g_td.authState() == AuthState::WaitPhoneNumber) {
        g_phonePending = false;
        g_td.sendPhoneNumber(g_pendingPhone);
    }

    // Code-screen error: a fresh lastError after a code submit means the
    // code was rejected — clear the boxes and show the error inline.
    if (g_codeSubmitted) {
        std::string err = g_td.lastError();
        if (!err.empty() && err != g_lastSeenError) {
            g_lastSeenError = err;
            g_codeSubmitted = false;
            g_code[0] = '\0';
            std::snprintf(g_codeError, sizeof g_codeError, "%s", err.c_str());
        }
    }

    // Passcode lock replaces the whole content (top overlay slot).
    if (g_shell.locked()) {
        draw_lock_screen(ui);
        draw_settings(ui);
        cui_box_end(ui);  // root
        return;
    }
    // Setup-email lock, same slot.
    if (g_shell.emailLock() == telim::shell::Shell::EmailLock::WantEmail ||
        g_shell.emailLock() == telim::shell::Shell::EmailLock::WantCode) {
        draw_setup_email_screen(ui);
        draw_settings(ui);
        cui_box_end(ui);  // root
        return;
    }

    AuthState auth = g_td.authState();
    if (auth == AuthState::Ready) {
        if (!g_wasReady) {
            // First Ready: drop the P0 placeholder chats (P1 left them in
            // the list alongside live chats); live chats arrive via
            // updateNewChat from here on.
            g_session.clear();
            g_selected = 0;
            g_selectedChatId = 0;
        }
        g_wasReady = true;
        if (!g_chatsRequested) {
            g_chatsRequested = true;
            g_api.requestChats();
        }
        if (g_shell.autoLockDue()) g_shell.lock();
        updateWindowTitle();
        // Tray badge + menu snapshot (main thread pushes, tray reads).
        g_tray.setUnread(unreadForFilter(fluid::ChatFilter::All));
        telim::tray::MenuState ms;
        ms.windowVisible = g_windowVisible;
        ms.locked = g_shell.locked();
        ms.notificationsOn = g_shell.notificationsOn();
        g_tray.setMenu(ms);
        draw_chat_layout(ui, shell);
        draw_connecting_strip(ui);
    } else {
        if (g_wasReady) clearLiveState();  // logged out / session ended
        if (auth == AuthState::MissingCredentials || auth == AuthState::Unstarted)
            draw_setup(ui);
        else
            draw_login(ui, auth);
    }

    // Terms lock modal (over the content, persistent). confirmBox only
    // renders while *open is true, so raise the flag when terms arrive.
    if (auth == AuthState::Ready) {
        if (!g_td.pendingTerms().id.empty() && !g_termsOpen &&
            !g_termsDeclineOpen && !g_termsDeleteOpen)
            g_termsOpen = true;
        draw_terms_lock(ui);
    }

    // Log-out confirm (from the main menu).
    if (g_logoutConfirmOpen) {
        int r = telim::kit::confirmBox(
            ui, "Log out",
            "Logging out ends this session on this device. Your chats "
            "stay on Telegram's servers.",
            "Log out", "Cancel", true, false, &g_logoutConfirmOpen);
        if (r == 1) g_td.logout();
    }

    draw_settings(ui);
    cui_box_end(ui);  // root
}

}  // namespace

int main(int argc, char **argv) {
    g_fluid.load();
    g_shell.load();
    // Mock dev override: TELIM_LOGIN_SCREEN=qr|phone|code|code-sms|email|
    // password|registration renders that login screen with fake data.
    if (const char *ls = std::getenv("TELIM_LOGIN_SCREEN"))
        g_mockLoginScreen = ls;
    // Mock dev data: two pinned chats so the PINNED section is visible.
    seedMockData();
    for (int i = 1; i < argc; i++)
        if (std::strcmp(argv[i], "--mock") == 0) g_mock = true;
    cui_app_desc desc{};
    desc.title = "Telim";
    desc.width = 1440;   // Fluid reference size
    desc.height = 900;
    // Restore the saved window geometry (shell.conf).
    cui_window_placement savedPlacement{};
    {
        telim::shell::Shell::Geometry geo = g_shell.geometry();
        if (geo.hasPosition && geo.width >= 560 && geo.height >= 460) {
            savedPlacement.x = geo.x;
            savedPlacement.y = geo.y;
            savedPlacement.width = geo.width;
            savedPlacement.height = geo.height;
            savedPlacement.state = geo.maximized ? CUI_WINDOW_MAXIMIZED : CUI_WINDOW_NORMAL;
            savedPlacement.has_position = true;
            desc.placement = &savedPlacement;
        }
    }
    // Tray-only work mode starts with the window hidden.
    if (g_shell.workMode() == telim::shell::WorkMode::TrayOnly) desc.hidden = true;
    // Dev override for responsive screenshots: TELIM_WINDOW=1024x768.
    const char *winSize = std::getenv("TELIM_WINDOW");
    if (winSize) {
        int w = 0, h = 0;
        if (std::sscanf(winSize, "%dx%d", &w, &h) == 2 && w >= 560 && h >= 460) {
            desc.width = w;
            desc.height = h;
        }
    }
    desc.min_width = 560;  // DESIGN_SYSTEM.md suggested minimum
    desc.min_height = 460;
    desc.accent = CUI_ACCENT_BLUE;
    desc.theme = g_fluid.dark ? CUI_THEME_DARK : CUI_THEME_LIGHT;
    desc.app_id = "org.zeroexlive.Telim";
    int rc = cui_app_run(&desc, frame, nullptr);
    // Close the TDLib client while all statics are still alive: leaving
    // this to the global TdClient destructor races TDLib's own static
    // teardown (its ClientManager can be destroyed first, and a
    // td_receive racing that destruction aborts/segfaults the process).
    g_td.stop();
    return rc;
}
