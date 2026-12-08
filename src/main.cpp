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
// ~/.config/telim/fluid.conf. UI intents reach TDLib through the same
// adapter functions P1 introduced (onSelectChatLive, sendTextMessage,
// markChatRead); no network calls happen in paint callbacks.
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
#include <map>
#include <string>
#include <vector>

#include "tdlib_client.h"
#include "ui/fluid/layout.h"
#include "ui/fluid/screens.h"
#include "ui/fluid/state.h"
#include "ui/fluid/theme.h"
#include "ui/fluid/widgets.h"

namespace {

using telim::AuthState;
using telim::Json;
using telim::TdClient;
using fluid::FluidShell;
using fluid::InspectorMode;

// ---------------------------------------------------------------- display model
// (shared by mock and live mode; live mode fills it from TDLib objects)
struct MockMessage {
    int64_t id = 0;  // -1 = optimistic (sent, awaiting server echo)
    std::string text;
    bool mine = false;
    std::string time;
    std::string status;  // "Read" / "Sent", shown under your own last message
};

struct MockChat {
    int64_t id = 0;  // 0 in mock mode, TDLib chat id in live mode
    std::string name;
    std::string kind;  // "Saved", "Chat", "Group", "Channel", "Bot"
    std::string last;
    std::string time;
    int unread = 0;
    std::string status;  // e.g. "online", "last seen recently"
    bool typing = false;
    int64_t lastReadOutbox = 0;
    bool historyLoaded = false;
    std::vector<MockMessage> messages;
    bool pinned = false;  // TDLib chat position is_pinned (live) / mock flag
};

// ---------------------------------------------------------------- mock data (P0)
std::vector<MockChat> g_chats = {
    { 0, "Saved Messages", "Saved", "Note to self: pick up the design tokens", "09:12", 0, "Cloud storage",
      false, 0, true,
      { { 1, "Note to self: pick up the design tokens", true, "09:12", "Read" },
        { 2, "And the Telim roadmap draft", true, "09:13", "Read" } } },
    { 0, "Alice", "Chat", "Sounds good — see you at 6!", "10:41", 0, "online",
      false, 0, true,
      { { 1, "Did you see the new CUI release?", false, "10:32", "" },
        { 2, "The chat component looks perfect for Telim", false, "10:33", "" },
        { 3, "Yes! The composer grows as you type, too", true, "10:40", "Read" },
        { 4, "Sounds good — see you at 6!", true, "10:41", "Read" } } },
    { 0, "Family Group", "Group", "Mum: Who is bringing dessert?", "10:15", 3, "6 members, 2 online",
      true, 0, true,
      { { 1, "Sunday lunch is at 1pm, don't be late", false, "09:58", "" },
        { 2, "I can bring the salad", true, "10:02", "Read" },
        { 3, "Who is bringing dessert?", false, "10:15", "" } } },
    { 0, "Telegram News", "Channel", "Telegram Desktop 7.5 is out", "08:00", 12, "1.2M subscribers",
      false, 0, true,
      { { 1, "Telegram Desktop 7.5 is out", false, "08:00", "" },
        { 2, "New: collectible gifts, improved stories and faster media", false, "08:01", "" } } },
    { 0, "Bob", "Chat", "Sending the file now", "Yesterday", 1, "last seen recently",
      false, 0, true,
      { { 1, "Can you review the draft when you get a chance?", false, "Yesterday", "" },
        { 2, "Of course — sending the file now", true, "Yesterday", "Sent" } } },
    { 0, "Design Team", "Group", "Lena: new mockups are in Figma", "Yesterday", 5, "12 members",
      false, 0, true,
      { { 1, "New mockups are in Figma", false, "Yesterday", "" },
        { 2, "The chat list needs tighter spacing", false, "Yesterday", "" },
        { 3, "Agreed, I'll try 8px gaps", true, "Yesterday", "Read" } } },
    { 0, "BotFather", "Bot", "Choose a bot to manage", "Mon", 0, "bot",
      false, 0, true,
      { { 1, "Choose a bot to manage", false, "Mon", "" },
        { 2, "/newbot — create a new bot", false, "Mon", "" } } },
    { 0, "Carol", "Chat", "Happy birthday!", "Mon", 0, "online",
      false, 0, true,
      { { 1, "Happy birthday!", true, "Mon", "Read" },
        { 2, "Thank you!!", false, "Mon", "" } } },
    { 0, "Music Channel", "Channel", "New track: Midnight Drive", "Sun", 0, "48K subscribers",
      false, 0, true,
      { { 1, "New track: Midnight Drive", false, "Sun", "" },
        { 2, "Full album drops Friday", false, "Sun", "" } } },
    { 0, "Dave", "Chat", "Call me when you're free", "Sun", 2, "last seen 2 hours ago",
      false, 0, true,
      { { 1, "Call me when you're free", false, "Sun", "" },
        { 2, "Will do — after lunch", true, "Sun", "Read" } } },
};

int g_selected = 1;  // Alice (mock) / first chat (live)
int64_t g_selectedChatId = 0;
char g_search[128] = "";
char g_draft[1024] = "";
std::map<std::string, std::string> g_drafts;  // per-chat drafts (Fluid)

// ---------------------------------------------------------------- Fluid state
fluid::FluidState g_fluid;
bool g_focusSearch = false;   // Ctrl+K: focus the chat search next frame
float g_lastViewportW = 0;    // split ratios reset from tokens on resize
float g_savedListRatio = -1;  // ratios persisted when they move
float g_savedChatRatio = -1;

// ---------------------------------------------------------------- live mode state
TdClient g_td;
bool g_mock = false;
bool g_startAttempted = false;
bool g_chatsRequested = false;
bool g_wasReady = false;
std::map<int64_t, std::string> g_pending;  // @extra -> "chats" | "chat" | "history:<id>"
char g_phone[64] = "";
char g_code[32] = "";
char g_password[128] = "";
char g_firstName[64] = "";
char g_lastName[64] = "";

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
int findChatIndex(int64_t id) {
    for (int i = 0; i < (int)g_chats.size(); i++)
        if (g_chats[i].id == id) return i;
    return -1;
}

std::string chatKind(const Json &chat) {
    const Json *type = chat.find("type");
    std::string t = type ? type->tdType() : "";
    if (t == "chatTypePrivate") {
        const Json *uid = type->find("user_id");
        if (uid && uid->asInt() == g_td.myUserId()) return "Saved";
        return "Chat";
    }
    if (t == "chatTypeBasicGroup") return "Group";
    if (t == "chatTypeSupergroup") {
        const Json *ch = type->find("is_channel");
        return (ch && ch->asBool()) ? "Channel" : "Group";
    }
    if (t == "chatTypeSecret") return "Chat";
    return "Chat";
}

MockChat chatFromTl(const Json &chat) {
    MockChat c;
    c.id = chat.find("id") ? chat.find("id")->asInt() : 0;
    c.name = chat.find("title") ? chat.find("title")->asString() : "";
    c.kind = chatKind(chat);
    c.unread = chat.find("unread_count") ? (int)chat.find("unread_count")->asInt() : 0;
    c.lastReadOutbox = chat.find("last_read_outbox_message_id")
                           ? chat.find("last_read_outbox_message_id")->asInt()
                           : 0;
    const Json *lm = chat.find("last_message");
    if (lm && lm->isObject()) {
        const Json *content = lm->find("content");
        c.last = content ? telim::messageContentText(*content) : "";
        c.time = telim::displayTime(lm->find("date") ? lm->find("date")->asInt() : 0);
    }
    // Pinned state comes from the chat's position in the main list.
    const Json *pos = chat.find("positions");
    if (pos && pos->isArray()) {
        for (const Json &p : pos->arr) {
            const Json *list = p.find("list");
            if (list && list->tdType() == "chatListMain") {
                const Json *pin = p.find("is_pinned");
                c.pinned = pin && pin->asBool();
            }
        }
    }
    return c;
}

void upsertChat(const Json &chat) {
    MockChat c = chatFromTl(chat);
    if (c.id == 0) return;
    int i = findChatIndex(c.id);
    if (i >= 0) {
        MockChat &old = g_chats[i];
        old.name = c.name;
        old.kind = c.kind;
        old.unread = c.unread;
        old.lastReadOutbox = c.lastReadOutbox;
        old.pinned = c.pinned;
        if (!c.last.empty() || c.time.empty() == false) {
            old.last = c.last;
            old.time = c.time;
        }
    } else {
        g_chats.push_back(std::move(c));
    }
}

MockMessage messageFromTl(const Json &m) {
    MockMessage out;
    out.id = m.find("id") ? m.find("id")->asInt() : 0;
    out.mine = m.find("is_outgoing") ? m.find("is_outgoing")->asBool() : false;
    const Json *content = m.find("content");
    out.text = content ? telim::messageContentText(*content) : "";
    out.time = telim::displayTime(m.find("date") ? m.find("date")->asInt() : 0);
    if (out.mine) {
        int64_t chatId = m.find("chat_id") ? m.find("chat_id")->asInt() : 0;
        int ci = findChatIndex(chatId);
        int64_t lastRead = ci >= 0 ? g_chats[ci].lastReadOutbox : 0;
        out.status = (out.id != 0 && out.id <= lastRead) ? "Read" : "Sent";
    }
    return out;
}

void applyMessage(const Json &m) {
    int64_t chatId = m.find("chat_id") ? m.find("chat_id")->asInt() : 0;
    int i = findChatIndex(chatId);
    if (i < 0) return;
    MockChat &c = g_chats[i];
    MockMessage mm = messageFromTl(m);
    if (mm.mine) {
        // Replace the optimistic echo (id -1, same text) if one is pending.
        for (MockMessage &ex : c.messages) {
            if (ex.id == -1 && ex.text == mm.text) {
                ex.id = mm.id;
                ex.time = mm.time;
                ex.status = mm.status;
                c.last = mm.text;
                c.time = mm.time;
                return;
            }
        }
    }
    for (const MockMessage &ex : c.messages)
        if (ex.id != 0 && ex.id == mm.id) return;  // duplicate delivery
    if (c.messages.size() >= 100) c.messages.erase(c.messages.begin());
    c.messages.push_back(mm);
    c.last = mm.text;
    c.time = mm.time;
    if (i != g_selected) {
        c.unread++;
    } else {
        g_td.markChatRead(chatId, mm.id);
    }
}

void onSelectChatLive(int index) {
    if (g_mock || index < 0 || index >= (int)g_chats.size()) return;
    MockChat &c = g_chats[index];
    if (c.id == 0) return;  // placeholder rows have no live chat behind them
    g_selectedChatId = c.id;
    c.unread = 0;
    if (!c.messages.empty())
        g_td.markChatRead(c.id, c.messages.back().id);
    if (!c.historyLoaded) {
        c.historyLoaded = true;
        int64_t extra = g_td.requestHistory(c.id, 0, 50);
        g_pending[extra] = "history:" + std::to_string(c.id);
    }
}

void applyUpdates(const std::vector<Json> &updates) {
    for (const Json &u : updates) {
        std::string t = u.tdType();
        const Json *extra = u.find("@extra");
        int64_t ex = extra ? extra->asInt() : 0;
        if (t == "updateNewChat") {
            const Json *c = u.find("chat");
            if (c) upsertChat(*c);
        } else if (t == "updateChatTitle") {
            int64_t id = u.find("chat_id") ? u.find("chat_id")->asInt() : 0;
            int i = findChatIndex(id);
            if (i >= 0 && u.find("title")) g_chats[i].name = u.find("title")->asString();
        } else if (t == "updateChatLastMessage") {
            int64_t id = u.find("chat_id") ? u.find("chat_id")->asInt() : 0;
            int i = findChatIndex(id);
            if (i >= 0) {
                const Json *lm = u.find("last_message");
                if (lm && lm->isObject()) {
                    const Json *content = lm->find("content");
                    g_chats[i].last = content ? telim::messageContentText(*content) : "";
                    g_chats[i].time = telim::displayTime(lm->find("date") ? lm->find("date")->asInt() : 0);
                }
                const Json *un = u.find("unread_count");
                if (un) g_chats[i].unread = (int)un->asInt();
                // New activity moves the chat to the top of the list.
                MockChat moved = g_chats[i];
                g_chats.erase(g_chats.begin() + i);
                g_chats.insert(g_chats.begin(), std::move(moved));
                if (g_selectedChatId != 0) g_selected = findChatIndex(g_selectedChatId);
            }
        } else if (t == "updateChatReadInbox") {
            int64_t id = u.find("chat_id") ? u.find("chat_id")->asInt() : 0;
            int i = findChatIndex(id);
            const Json *un = u.find("unread_count");
            if (i >= 0 && un) g_chats[i].unread = (int)un->asInt();
        } else if (t == "updateNewMessage") {
            const Json *m = u.find("message");
            if (m) applyMessage(*m);
        } else if (t == "updateMessageContent") {
            int64_t chatId = u.find("chat_id") ? u.find("chat_id")->asInt() : 0;
            int64_t msgId = u.find("message_id") ? u.find("message_id")->asInt() : 0;
            int i = findChatIndex(chatId);
            if (i >= 0) {
                const Json *nc = u.find("new_content");
                std::string txt = nc ? telim::messageContentText(*nc) : "";
                for (MockMessage &mm : g_chats[i].messages)
                    if (mm.id == msgId) mm.text = txt;
                if (!g_chats[i].messages.empty() &&
                    g_chats[i].messages.back().id == msgId)
                    g_chats[i].last = txt;
            }
        } else if (t == "updateDeleteMessages") {
            int64_t chatId = u.find("chat_id") ? u.find("chat_id")->asInt() : 0;
            int i = findChatIndex(chatId);
            const Json *ids = u.find("message_ids");
            if (i >= 0 && ids && ids->isArray()) {
                for (const Json &idv : ids->arr) {
                    int64_t mid = idv.asInt();
                    auto &msgs = g_chats[i].messages;
                    msgs.erase(std::remove_if(msgs.begin(), msgs.end(),
                                              [&](const MockMessage &m) { return m.id == mid; }),
                               msgs.end());
                }
            }
        } else if (t == "chats") {
            auto it = g_pending.find(ex);
            if (it != g_pending.end() && it->second == "chats") {
                g_pending.erase(it);
                const Json *ids = u.find("chat_ids");
                if (ids && ids->isArray()) {
                    for (const Json &idv : ids->arr) {
                        int64_t extra2 = g_td.requestChat(idv.asInt());
                        g_pending[extra2] = "chat";
                    }
                }
            }
        } else if (t == "chat") {
            auto it = g_pending.find(ex);
            if (it != g_pending.end() && it->second == "chat") {
                g_pending.erase(it);
                upsertChat(u);
            }
        } else if (t == "messages") {
            auto it = g_pending.find(ex);
            if (it != g_pending.end() && it->second.rfind("history:", 0) == 0) {
                int64_t chatId = std::stoll(it->second.substr(8));
                g_pending.erase(it);
                int i = findChatIndex(chatId);
                const Json *arr = u.find("messages");
                if (i >= 0 && arr && arr->isArray()) {
                    g_chats[i].messages.clear();
                    // TDLib returns newest first; display oldest first.
                    for (auto rit = arr->arr.rbegin(); rit != arr->arr.rend(); ++rit)
                        g_chats[i].messages.push_back(messageFromTl(*rit));
                }
            }
        } else if (t == "message") {
            // sendMessage echo (also delivered via updateNewMessage).
            applyMessage(u);
        }
        // "error" responses are captured by the wrapper (lastError) and
        // shown on the login screens; other updates are ignored in P1.
    }
    if (g_selectedChatId != 0) {
        int idx = findChatIndex(g_selectedChatId);
        if (idx >= 0) g_selected = idx;
    }
}

void restartClient() {
    g_td.stop();
    g_startAttempted = false;
    g_chatsRequested = false;
    g_wasReady = false;
    g_chats.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_pending.clear();
    g_code[0] = '\0';
    g_password[0] = '\0';
}

// ------------------------------------------------------- Fluid selection/drafts
void clearLiveState();  // defined below (login section); used by the titlebar

std::string draftKey(int index) {
    if (index < 0 || index >= (int)g_chats.size()) return "";
    if (g_mock) return "mock:" + std::to_string(index);
    return "live:" + std::to_string(g_chats[index].id);
}

bool chatMatchesFilter(const MockChat &c, fluid::ChatFilter f) {
    using fluid::ChatFilter;
    switch (f) {
        case ChatFilter::All: return true;
        case ChatFilter::Unread: return c.unread > 0;
        case ChatFilter::Groups: return c.kind == "Group";
        case ChatFilter::Channels: return c.kind == "Channel";
        case ChatFilter::Personal: return c.kind == "Chat";
        case ChatFilter::Bots: return c.kind == "Bot";
        case ChatFilter::Saved: return c.kind == "Saved";
        case ChatFilter::Archive: return false;  // P1 has no archive flag
    }
    return true;
}

int unreadForFilter(fluid::ChatFilter f) {
    int total = 0;
    for (const MockChat &c : g_chats)
        if (chatMatchesFilter(c, f)) total += c.unread;
    return total;
}

void selectChat(int index) {
    if (index < 0 || index >= (int)g_chats.size() || index == g_selected) return;
    // Stash the outgoing chat's draft, restore the incoming chat's.
    std::string oldKey = draftKey(g_selected);
    if (!oldKey.empty()) g_drafts[oldKey] = g_draft;
    g_selected = index;
    std::string key = draftKey(index);
    auto it = g_drafts.find(key);
    std::snprintf(g_draft, sizeof g_draft, "%s",
                  it == g_drafts.end() ? "" : it->second.c_str());
    g_selectedChatId = g_chats[index].id;
    g_chats[index].unread = 0;
    if (!g_mock) onSelectChatLive(index);
}

void toggleInspector() {
    g_fluid.inspectorOpen = !g_fluid.inspectorOpen;
    g_fluid.save();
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

    // List header: title + new-message button.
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
    nbo.tooltip = "New message (P2 — contacts are not wired yet)";
    if (cui_icon_button_ex(ui, CUI_ICON_PENCIL, &nbo))
        cui_toast_ex(ui, "Starting a new chat arrives in P2", nullptr);
    cui_box_end(ui);

    // Search (Ctrl+K focuses it).
    cui_input_opts so{};
    so.placeholder = "Search chats";
    so.size = CUI_SIZE_SM;
    so.autofocus = g_focusSearch;
    cui_search_ex(ui, "chat-search", g_search, sizeof g_search, &so);
    g_focusSearch = false;

    // Tabs: All / Unread / Groups / Channels.
    const char *tabs[4] = { "All", "Unread", "Groups", "Channels" };
    int activeTab = -1;
    switch (g_fluid.filter) {
        case fluid::ChatFilter::All: activeTab = 0; break;
        case fluid::ChatFilter::Unread: activeTab = 1; break;
        case fluid::ChatFilter::Groups: activeTab = 2; break;
        case fluid::ChatFilter::Channels: activeTab = 3; break;
        default: activeTab = -1; break;  // rail-only filter: no tab active
    }
    int clickedTab = fluid::fluid_tab_bar(ui, tabs, 4, activeTab);
    if (clickedTab >= 0) {
        g_fluid.filter = fluid::fluid_tab_filter(clickedTab);
        g_fluid.save();
    }

    // Rows. With filter All and no search text, pinned chats group under
    // PINNED and the rest under RECENT; otherwise a flat filtered list.
    auto drawRow = [&](int i) {
        MockChat &chat = g_chats[i];
        cui_push_id_int(ui, i);
        if (fluid::fluid_chat_row(ui, chat.name.c_str(), chat.last.c_str(),
                                  chat.time.c_str(), chat.unread,
                                  chat.status.c_str(), i == g_selected,
                                  g_fluid.compactDensity)) {
            selectChat(i);
            if (shell.singlePane) g_fluid.singleShowChat = true;
        }
        cui_pop_id(ui);
    };
    auto visible = [&](int i) {
        const MockChat &chat = g_chats[i];
        return chatMatchesFilter(chat, g_fluid.filter) &&
               ci_contains(chat.name + " " + chat.last, g_search);
    };

    cui_scroll_opts sc{};
    sc.id = "chat-list";
    sc.width = CUI_FILL;
    sc.height = CUI_FILL;
    sc.gap = 4;
    cui_scroll_begin(ui, &sc);
    int shown = 0;
    bool showSections = g_fluid.filter == fluid::ChatFilter::All && g_search[0] == '\0';
    if (showSections) {
        for (int pass = 0; pass < 2; pass++) {
            bool any = false;
            for (int i = 0; i < (int)g_chats.size(); i++) {
                if (!visible(i)) continue;
                if (g_chats[i].pinned != (pass == 0)) continue;
                if (!any) {
                    fluid::fluid_section_label(ui, pass == 0 ? "PINNED" : "RECENT");
                    any = true;
                }
                drawRow(i);
                shown++;
            }
        }
    } else {
        for (int i = 0; i < (int)g_chats.size(); i++) {
            if (!visible(i)) continue;
            drawRow(i);
            shown++;
        }
    }
    if (shown == 0) {
        cui_empty_opts eo{};
        eo.icon = CUI_ICON_MESSAGE_SQUARE;
        eo.description = g_fluid.filter == fluid::ChatFilter::Archive
                             ? "Nothing archived yet. Archiving arrives in P2."
                             : "No chats match this filter.";
        cui_empty_state_ex(ui, "No chats here", &eo);
    }
    cui_scroll_end(ui);
    cui_box_end(ui);  // col
}

// ------------------------------------------------------------- Fluid chat view
void draw_chat_view(cui_ctx *ui, const FluidShell &shell) {
    const fluid::FluidPalette &pal = fluid::fluid_palette(g_fluid.dark);
    if (g_chats.empty()) {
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
    MockChat &chat = g_chats[g_selected];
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
    cui_avatar_ex(ui, chat.name.c_str(), &ao);
    cui_box c2{};
    c2.width = CUI_FILL;
    c2.gap = 0;
    cui_column_begin(ui, &c2);
    text(ui, chat.name.c_str(), CUI_FONT_MEDIUM, 15, CUI_COLOR_FOREGROUND, true, CUI_FILL);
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
                d.title = chat.name.c_str();
                d.kind = chat.kind.c_str();
                d.status = chat.status.c_str();
                d.avatarName = chat.name.c_str();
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
    // Overflow menu: only actions that are real, plus one honestly
    // disabled item (mute has no backend call in P1).
    cui_menu_opts mo{};
    mo.icon_only = true;
    mo.width = 220;
    if (cui_menu_begin(ui, "More actions", &mo)) {
        cui_menu_item_opts io{};
        if (cui_menu_item_ex(ui, g_fluid.inspectorOpen ? "Close info panel" : "Open info panel", &io))
            toggleInspector();
        if (cui_menu_item_ex(ui, "Mark as read", &io)) {
            if (!g_mock && chat.id != 0 && !chat.messages.empty())
                g_td.markChatRead(chat.id, chat.messages.back().id);
            chat.unread = 0;
        }
        cui_menu_separator(ui);
        cui_menu_item_opts dis{};
        dis.disabled = true;
        cui_menu_item_ex(ui, "Mute notifications (no backend yet)", &dis);
        cui_menu_end(ui);
    }
    cui_box_end(ui);  // hdr
    cui_separator(ui);

    // Messages.
    cui_scroll_opts sc{};
    sc.id = "messages";
    sc.width = CUI_FILL;
    sc.height = CUI_FILL;
    sc.pad = 16;
    sc.gap = 2;
    sc.fade_edges = true;
    cui_scroll_begin(ui, &sc);
    cui_chat_divider(ui, "Today");
    for (int i = 0; i < (int)chat.messages.size(); i++) {
        const MockMessage &m = chat.messages[i];
        bool grouped = i > 0 && chat.messages[i - 1].mine == m.mine;
        bool last_in_group =
            i + 1 >= (int)chat.messages.size() ||
            chat.messages[i + 1].mine != m.mine;
        cui_chat_opts o{};
        o.mine = m.mine;
        o.author = (!m.mine && !grouped) ? chat.name.c_str() : nullptr;
        o.time = m.time.c_str();
        o.status = (m.mine && last_in_group) ? m.status.c_str() : nullptr;
        o.grouped = grouped;
        o.last_in_group = last_in_group;
        cui_chat_message_ex(ui, m.text.c_str(), &o);
    }
    if (chat.typing) cui_typing_indicator(ui, chat.name.c_str());
    cui_scroll_end(ui);

    // Composer: Enter sends. Live: TDLib sendMessage + optimistic echo.
    // Mock: appends locally only.
    cui_composer_opts co{};
    co.placeholder = "Message";
    int ev = cui_chat_composer_ex(ui, "composer", g_draft, sizeof g_draft, &co);
    if (ev & CUI_COMPOSER_SEND) {
        if (g_draft[0] != '\0') {
            if (!g_mock && chat.id != 0) {
                g_td.sendTextMessage(chat.id, g_draft);
                if (chat.messages.size() >= 100) chat.messages.erase(chat.messages.begin());
                chat.messages.push_back(MockMessage{ -1, g_draft, true, "now", "Sent" });
            } else {
                if (chat.messages.size() >= 100) chat.messages.erase(chat.messages.begin());
                chat.messages.push_back(MockMessage{ 0, g_draft, true, "now", "Sent" });
            }
            chat.last = g_draft;
            chat.time = "now";
        }
        g_drafts.erase(draftKey(g_selected));
        g_draft[0] = '\0';
    }
    cui_box_end(ui);  // col
}

// ------------------------------------------------------- inspector (docked)
void draw_inspector_column(cui_ctx *ui) {
    cui_box col{};
    col.width = CUI_FILL;
    col.height = CUI_FILL;
    col.bg = CUI_COLOR_SURFACE;
    cui_column_begin(ui, &col);
    if (g_chats.empty()) {
        fluid::FluidInspectorData d;
        if (fluid::fluid_draw_inspector(ui, d, g_fluid.inspectorTab))
            toggleInspector();
    } else {
        MockChat &chat = g_chats[g_selected];
        fluid::FluidInspectorData d;
        d.title = chat.name.c_str();
        d.kind = chat.kind.c_str();
        d.status = chat.status.c_str();
        d.avatarName = chat.name.c_str();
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
        if (g_fluid.singleShowChat && !g_chats.empty())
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

void draw_login(cui_ctx *ui, AuthState auth) {
    std::string err = g_td.lastError();
    switch (auth) {
        case AuthState::WaitPhoneNumber: {
            draw_centered_card(ui, "Log in to Telegram",
                               "Enter your phone number with its country code.");
            cui_input_opts io{};
            io.placeholder = "+1 555 123 4567";
            io.autofocus = true;
            int ev = cui_input_ex(ui, "phone", g_phone, sizeof g_phone, &io);
            bool clicked = draw_button(ui, "Continue", true);
            bool go = (ev & CUI_SUBMITTED) || clicked;
            if (go && g_phone[0] != '\0') g_td.sendPhoneNumber(g_phone);
            if (draw_button(ui, "Log in with QR code", false)) g_td.requestQrCode();
            if (!err.empty()) draw_error(ui);
            draw_card_end(ui);
            break;
        }
        case AuthState::WaitCode: {
            draw_centered_card(ui, "Enter the code",
                               "Telegram sent a login code to your account.");
            cui_input_opts io{};
            io.placeholder = "12345";
            io.autofocus = true;
            int ev = cui_input_ex(ui, "code", g_code, sizeof g_code, &io);
            bool clicked = draw_button(ui, "Continue", true);
            bool go = (ev & CUI_SUBMITTED) || clicked;
            if (go && g_code[0] != '\0') g_td.checkCode(g_code);
            if (draw_button(ui, "Back to phone number", false)) restartClient();
            if (!err.empty()) draw_error(ui);
            draw_card_end(ui);
            break;
        }
        case AuthState::WaitOtherDevice: {
            std::string link = g_td.qrLink();
            draw_centered_card(ui, "Scan the QR code",
                               "Open Telegram on your phone, go to Settings → Devices → "
                               "Link Desktop Device, and scan the code for this link:");
            if (!link.empty())
                text(ui, link.c_str(), CUI_FONT_BODY, 13, CUI_COLOR_ACCENT, false, CUI_FILL);
            text(ui, "Waiting for your phone to confirm…", CUI_FONT_BODY, 13,
                 CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
            if (draw_button(ui, "Back to phone number", false)) restartClient();
            draw_card_end(ui);
            break;
        }
        case AuthState::WaitPassword: {
            draw_centered_card(ui, "Two-step verification",
                               "This account has two-step verification enabled. "
                               "Enter your Telegram password.");
            cui_input_opts io{};
            io.placeholder = "Password";
            io.password = true;
            io.autofocus = true;
            int ev = cui_input_ex(ui, "password", g_password, sizeof g_password, &io);
            bool clicked = draw_button(ui, "Continue", true);
            bool go = (ev & CUI_SUBMITTED) || clicked;
            if (go && g_password[0] != '\0') {
                g_td.checkPassword(g_password);
                g_password[0] = '\0';
            }
            if (!err.empty()) draw_error(ui);
            draw_card_end(ui);
            break;
        }
        case AuthState::WaitRegistration: {
            draw_centered_card(ui, "Create your account",
                               "This phone number is not registered yet. "
                               "Enter your name to create the account.");
            cui_input_opts io{};
            io.placeholder = "First name";
            io.autofocus = true;
            cui_input_ex(ui, "first-name", g_firstName, sizeof g_firstName, &io);
            cui_input_opts io2{};
            io2.placeholder = "Last name (optional)";
            cui_input_ex(ui, "last-name", g_lastName, sizeof g_lastName, &io2);
            if (draw_button(ui, "Create account", true) && g_firstName[0] != '\0')
                g_td.registerUser(g_firstName, g_lastName);
            if (!err.empty()) draw_error(ui);
            draw_card_end(ui);
            break;
        }
        case AuthState::Error: {
            draw_centered_card(ui, "Something went wrong", nullptr);
            if (!err.empty()) draw_error(ui);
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

void clearLiveState() {
    g_chats.clear();
    g_selected = 0;
    g_selectedChatId = 0;
    g_chatsRequested = false;
    g_wasReady = false;
    g_pending.clear();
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
    text(ui,
         "Calls, stories, folders, notification and account settings arrive "
         "in later phases; they are not shown here until they have a backend.",
         CUI_FONT_BODY, 12, CUI_COLOR_TEXT_SECONDARY, false, CUI_FILL);
    cui_dialog_end(ui);
}

// ---------------------------------------------------------------- frame
void frame(cui_ctx *ui, void *) {
    fluid::fluid_apply_theme(ui, g_fluid.dark);
    cui_set_reduced_motion(ui, g_fluid.reducedMotion);

    cui_vec2 vp = cui_viewport_size(ui);
    FluidShell shell = fluid::fluid_shell(vp.x, g_fluid.inspectorOpen);
    syncSplitRatios(vp.x, shell);
    if (cui_shortcut(ui, CUI_MOD_PRIMARY, CUI_KEY_K)) g_focusSearch = true;

    cui_box root{};
    root.width = CUI_FILL;
    root.height = CUI_FILL;
    root.bg = CUI_COLOR_BACKGROUND;
    cui_column_begin(ui, &root);

    draw_titlebar(ui);

    if (g_mock) {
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
        if (creds.present) g_td.start(creds, telim::defaultDataDir());
    }

    std::vector<Json> updates = g_td.pollUpdates();
    if (!updates.empty()) applyUpdates(updates);

    AuthState auth = g_td.authState();
    if (auth == AuthState::Ready) {
        if (!g_wasReady) {
            // First Ready: drop the P0 placeholder chats (P1 left them in
            // the list alongside live chats); live chats arrive via
            // updateNewChat from here on.
            g_chats.clear();
            g_selected = 0;
            g_selectedChatId = 0;
            g_drafts.clear();
            g_draft[0] = '\0';
        }
        g_wasReady = true;
        if (!g_chatsRequested) {
            g_chatsRequested = true;
            g_pending[g_td.requestChats()] = "chats";
        }
        draw_chat_layout(ui, shell);
    } else {
        if (g_wasReady) clearLiveState();  // logged out / session ended
        if (auth == AuthState::MissingCredentials || auth == AuthState::Unstarted)
            draw_setup(ui);
        else
            draw_login(ui, auth);
    }

    draw_settings(ui);
    cui_box_end(ui);  // root
}

}  // namespace

int main(int argc, char **argv) {
    g_fluid.load();
    // Mock dev data: two pinned chats so the PINNED section is visible.
    g_chats[2].pinned = true;  // Family Group
    g_chats[3].pinned = true;  // Telegram News
    for (int i = 1; i < argc; i++)
        if (std::strcmp(argv[i], "--mock") == 0) g_mock = true;
    cui_app_desc desc{};
    desc.title = "Telim";
    desc.width = 1440;   // Fluid reference size
    desc.height = 900;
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
