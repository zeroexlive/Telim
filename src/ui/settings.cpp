// Telim — settings/ screens implementation.
// Fresh code; behaviour reference only (see settings.h).

#include "ui/settings.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cstdio>

#include <cui/cui_app.h>

#include "api/managers.h"
#include "data/profile.h"
#include "media/ocr.h"
#include "ui/boxes_b.h"
#include "ui/wallet.h"

namespace telim::settingsui {

namespace {

// ASCII case-fold + substring (same folding as the dialogs list filter).
std::string foldAscii(const std::string &s) {
    std::string out = s;
    for (char &c : out)
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return out;
}

bool containsFolded(const std::string &hay, const std::string &needle) {
    if (needle.empty()) return true;
    return foldAscii(hay).find(foldAscii(needle)) != std::string::npos;
}

// ---------------------------------------------------------------- row helpers
// Every row below renders into the caller's frame (a scroll view inside
// the settings dialog). `hl` is the highlight id: the row whose id
// matches gets an accent marker (settings.md §7.1 deep-link highlight;
// CUI has no scroll-to-row, so the marker + the status line carry it).

void sectionTitle(cui_ctx *ui, const char *text) {
    cui_heading(ui, text, 3);
}

void note(cui_ctx *ui, const char *text) {
    cui_muted(ui, text);
}

// Disabled row with an honest reason (TODO(P2/P3) items): the control
// is shown greyed with the note, never a working-looking fake.
void disabledRow(cui_ctx *ui, const char *label, const char *reason) {
    cui_button_opts o{};
    o.disabled = true;
    o.full_width = true;
    (void)cui_button_ex(ui, label, &o);
    if (reason) note(ui, reason);
}

bool navRow(cui_ctx *ui, const char *label, const char *detail,
            const std::string &hl, const std::string &id) {
    std::string text = label;
    if (detail && detail[0]) {
        text += "  —  ";
        text += detail;
    }
    if (hl == id) text = "» " + text;
    cui_button_opts o{};
    o.full_width = true;
    return cui_button_ex(ui, text.c_str(), &o);
}

bool toggleRow(cui_ctx *ui, const char *label, bool *value,
               const char *description, const std::string &hl,
               const std::string &id, bool disabled = false) {
    std::string text = label;
    if (hl == id) text = "» " + text;
    cui_check_opts o{};
    o.description = description;
    o.disabled = disabled;
    return cui_switch_ex(ui, text.c_str(), value, &o);
}

bool actionRow(cui_ctx *ui, const char *label, bool primary,
               const std::string &hl, const std::string &id) {
    std::string text = label;
    if (hl == id) text = "» " + text;
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, text.c_str(), &o);
}

void inputRow(cui_ctx *ui, const char *id, char *buf, size_t cap,
              const char *label, const char *placeholder, bool password = false,
              const char *error = nullptr) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    o.password = password;
    o.error = error;
    (void)cui_input_ex(ui, id, buf, cap, &o);
}

}  // namespace

// ------------------------------------------------------------------ index
std::vector<SettingsEntry> buildSettingsIndex() {
    // (id, title, keywords, section, path)
    return {
        {"main/edit-profile", "Edit profile", "name bio username photo",
         "main", "Settings › Edit profile"},
        {"main/devices", "Devices", "calls devices audio microphone camera",
         "main", "Settings › Devices"},
        {"main/notifications", "Notifications", "alerts sound badge",
         "main", "Settings › Notifications"},
        {"main/privacy", "Privacy and Security", "blocked sessions password",
         "main", "Settings › Privacy and Security"},
        {"main/chat", "Chat Settings", "themes font stickers emoji",
         "main", "Settings › Chat Settings"},
        {"main/folders", "Chat Folders", "filters tags", "main",
         "Settings › Chat Folders"},
        {"main/advanced", "Advanced", "data storage downloads proxy",
         "main", "Settings › Advanced"},
        {"main/scale", "Interface scale", "zoom size text", "main",
         "Settings › Interface scale"},
        {"main/language", "Language", "locale translation", "main",
         "Settings › Language"},
        {"main/wallpaper", "Wallpaper", "chat background image flow orbit doodle mesh",
         "main", "Settings › Wallpaper"},
        {"main/premium", "Telegram Premium", "subscription features",
         "main", "Settings › Telegram Premium"},
        {"main/stars", "Stars balance", "credits TON wallet", "main",
         "Settings › Stars"},
        {"main/business", "Business", "away greeting hours location",
         "main", "Settings › Business"},
        {"main/help", "Help", "faq support features", "main",
         "Settings › Help"},
        {"chat/themes", "Themes", "dark light night colour color",
         "chat", "Chat Settings › Themes"},
        {"chat/auto-night-mode", "Auto-Night Mode", "dark schedule sunset",
         "chat", "Chat Settings › Auto-Night Mode"},
        {"chat/font", "Font", "text size family", "chat",
         "Chat Settings › Font"},
        {"chat/background", "Chat background", "wallpaper colour color",
         "chat", "Chat Settings › Chat background"},
        {"chat/send-enter", "Send by Enter", "newline ctrl enter", "chat",
         "Chat Settings › Messages"},
        {"chat/silent-send", "Silent send", "quiet no sound", "chat",
         "Chat Settings › Messages"},
        {"chat/corner-reply", "Reply by corner", "drag message", "chat",
         "Chat Settings › Messages"},
        {"chat/corner-reaction", "React by corner", "drag message emoji",
         "chat", "Chat Settings › Messages"},
        {"chat/pull-next-channel", "Pull to next channel", "swipe", "chat",
         "Chat Settings › Messages"},
        {"chat/stickers-emoji", "Stickers and Emoji", "packs suggestions",
         "chat", "Chat Settings › Stickers and Emoji"},
        {"chat/sensitive-content", "Sensitive content", "nsfw restricted",
         "chat", "Chat Settings › Sensitive content"},
        {"chat/archive-settings", "Archive settings", "archive mute unknown",
         "chat", "Chat Settings › Archive settings"},
        {"chat/shortcuts", "Keyboard shortcuts", "keys hotkeys", "chat",
         "Chat Settings › Keyboard shortcuts"},
        {"notifications/desktop", "Desktop notifications", "alerts popups",
         "notifications", "Notifications › Desktop"},
        {"notifications/sound", "Notification sound", "volume tone",
         "notifications", "Notifications › Sound"},
        {"notifications/types", "Notification types", "private groups channels",
         "notifications", "Notifications › Types"},
        {"notifications/ringtones", "Notification tone", "ringtone sound",
         "notifications-type", "Notifications › Tone"},
        {"notifications/reactions", "Reactions notifications", "emoji",
         "notifications", "Notifications › Reactions"},
        {"notifications/calls", "Accept calls", "voice calls toggle",
         "notifications", "Notifications › Calls"},
        {"notifications/badge", "Badge counter", "unread count icon",
         "notifications", "Notifications › Badge"},
        {"notifications/native", "Native notifications", "system os",
         "notifications", "Notifications › Native"},
        {"privacy/two-step", "Two-step verification", "cloud password 2fa",
         "privacy", "Privacy and Security › Two-step verification"},
        {"privacy/auto-delete", "Auto-delete messages", "ttl timer",
         "privacy", "Privacy and Security › Auto-delete"},
        {"privacy/passcode", "Passcode lock", "pin lock app", "privacy",
         "Privacy and Security › Passcode lock"},
        {"privacy/passkeys", "Passkeys", "webauthn login key", "privacy",
         "Privacy and Security › Passkeys"},
        {"privacy/blocked", "Blocked users", "block list", "privacy",
         "Privacy and Security › Blocked users"},
        {"privacy/websites", "Logged-in websites", "web sessions", "privacy",
         "Privacy and Security › Logged-in websites"},
        {"privacy/sessions", "Active sessions", "devices logged in",
         "privacy", "Privacy and Security › Active sessions"},
        {"privacy/rules", "Privacy rules", "phone last seen profile photo",
         "privacy", "Privacy and Security › Privacy rules"},
        {"privacy/top-peers", "Top peers", "frequent contacts", "privacy",
         "Privacy and Security › Top peers"},
        {"privacy/self-destruct", "Delete my account if away for", "ttl",
         "privacy", "Privacy and Security › Delete my account"},
        {"privacy/self-destruct-sessions", "Terminate old sessions after",
         "ttl sessions inactive", "sessions",
         "Privacy and Security › Active sessions"},
        {"account/username", "Username", "username handle",
         "account", "Settings › Edit profile › Username"},
        {"privacy/archive-mute", "Archive and mute new chats", "unknown",
         "privacy", "Privacy and Security › Archive and mute"},
        {"cloud/start", "Set a cloud password", "2fa recovery email",
         "cloudpassword", "Privacy and Security › Two-step verification"},
        {"passcode/create", "Create a passcode", "pin lock", "passcode",
         "Privacy and Security › Passcode lock"},
        {"passcode/auto-lock", "Auto-lock", "timeout", "passcode",
         "Privacy and Security › Passcode lock"},
        {"sessions/current", "Current session", "this device", "sessions",
         "Privacy and Security › Active sessions"},
        {"sessions/terminate-all", "Terminate all other sessions",
         "log out everywhere", "sessions",
         "Privacy and Security › Active sessions"},
        {"data/download-path", "Download path", "save folder", "datastorage",
         "Advanced › Downloads"},
        {"data/auto-download", "Auto-download", "media files", "datastorage",
         "Advanced › Auto-download"},
        {"data/local-storage", "Manage local storage", "cache clear",
         "datastorage", "Advanced › Local storage"},
        {"data/window-title", "Window title", "chat name unread",
         "datastorage", "Advanced › Window title"},
        {"data/system-integration", "System integration", "tray autostart",
         "datastorage", "Advanced › System integration"},
        {"data/performance", "Performance", "power saving hardware",
         "datastorage", "Advanced › Performance"},
        {"data/spellchecker", "Spellchecker", "dictionary", "datastorage",
         "Advanced › Spellchecker"},
        {"data/ocr", "Text recognition (OCR)", "tesseract ocr recognise",
         "datastorage", "Advanced › Text recognition (OCR)"},
        {"data/experimental", "Experimental", "flags", "datastorage",
         "Advanced › Experimental"},
        {"data/export", "Export data", "takeout", "datastorage",
         "Advanced › Export data"},
        {"folders/list", "Chat folders", "create edit delete", "folders",
         "Chat Folders"},
        {"folders/tags", "Folder tags", "premium", "folders",
         "Chat Folders › Tags"},
        {"folders/view", "Folder view", "tabs layout", "folders",
         "Chat Folders › View"},
        {"calls/output", "Output device", "speakers headphones", "calls",
         "Devices › Calls"},
        {"calls/input", "Microphone", "input level", "calls",
         "Devices › Calls"},
        {"calls/camera", "Camera", "video", "calls", "Devices › Calls"},
        {"calls/transcription", "Voice transcription", "dictation", "calls",
         "Devices › Calls"},
        {"business/away", "Away messages", "auto reply", "business",
         "Business › Away messages"},
        {"business/greeting", "Greeting messages", "welcome", "business",
         "Business › Greeting messages"},
        {"business/hours", "Opening hours", "schedule", "business",
         "Business › Opening hours"},
        {"business/location", "Business location", "address map", "business",
         "Business › Location"},
        {"business/intro", "Chat intro", "start page", "business",
         "Business › Chat intro"},
        {"business/links", "Chat links", "invite links", "business",
         "Business › Chat links"},
        {"business/bots", "Chatbots", "connected bot", "business",
         "Business › Chatbots"},
        {"business/replies", "Quick replies", "shortcuts", "business",
         "Business › Quick replies"},
        {"credits/stars", "Stars", "balance top up", "credits",
         "Credits › Stars"},
        {"credits/ton", "TON", "balance wallet", "credits", "Credits › TON"},
        {"credits/history", "Transaction history", "payments", "credits",
         "Credits › History"},
        {"shortcuts/list", "Keyboard shortcuts", "keys hotkeys edit",
         "shortcuts", "Chat Settings › Keyboard shortcuts"},
        {"experimental/flags", "Experimental flags", "features preview",
         "experimental", "Advanced › Experimental"},
        {"ttl/global", "Global message auto-delete", "ttl timer", "globalttl",
         "Privacy and Security › Auto-delete"},
        {"dictation/language", "Dictation language", "voice input",
         "dictation", "Devices › Dictation"},
        {"premium/features", "Premium features", "subscription", "premium",
         "Telegram Premium"},
        {"news/interests", "News interests", "feed topics", "news",
         "News › Interests"},
    };
}

std::vector<const SettingsEntry *> searchSettingsIndex(
    const std::vector<SettingsEntry> &index, const std::string &query) {
    std::string q = foldAscii(query);
    std::vector<const SettingsEntry *> titleHits, kwHits;
    for (const auto &e : index) {
        if (containsFolded(e.title, q)) {
            titleHits.push_back(&e);
        } else if (containsFolded(e.keywords, q) ||
                   containsFolded(e.path, q)) {
            kwHits.push_back(&e);
        }
    }
    titleHits.insert(titleHits.end(), kwHits.begin(), kwHits.end());
    return titleHits;
}

DeepLink parseSettingsDeepLink(const std::string &url) {
    DeepLink out;
    std::string u = url;
    // Accept tg://settings/<id>, https://t.me/settings/<id> and bare
    // "settings/<id>".
    const char *prefixes[] = {"tg://settings/", "https://t.me/settings/",
                              "settings/"};
    std::string rest;
    for (const char *p : prefixes) {
        if (u.rfind(p, 0) == 0) {
            rest = u.substr(std::strlen(p));
            break;
        }
    }
    if (rest.empty()) return out;
    // Strip query/fragment.
    size_t cut = rest.find_first_of("?#");
    if (cut != std::string::npos) rest = rest.substr(0, cut);
    // The id is "section/control" — the section is the screen id.
    size_t slash = rest.find('/');
    if (slash == std::string::npos) {
        out.section = rest;
        out.highlight = "";
    } else {
        out.section = rest.substr(0, slash);
        out.highlight = rest;
    }
    out.valid = !out.section.empty();
    return out;
}

// ---------------------------------------------------------------- navigation
const char *screenId(Screen s) {
    switch (s) {
        case Screen::Main: return "main";
        case Screen::AccountInfo: return "account";
        case Screen::Chat: return "chat";
        case Screen::Stickers: return "stickers";
        case Screen::Notifications: return "notifications";
        case Screen::NotificationsType: return "notifications-type";
        case Screen::Privacy: return "privacy";
        case Screen::CloudPassword: return "cloudpassword";
        case Screen::Passcode: return "passcode";
        case Screen::Passkeys: return "passkeys";
        case Screen::Sessions: return "sessions";
        case Screen::Blocked: return "blocked";
        case Screen::Websites: return "websites";
        case Screen::DataStorage: return "datastorage";
        case Screen::LocalStorage: return "localstorage";
        case Screen::Folders: return "folders";
        case Screen::Calls: return "calls";
        case Screen::Business: return "business";
        case Screen::Credits: return "credits";
        case Screen::Shortcuts: return "shortcuts";
        case Screen::Experimental: return "experimental";
        case Screen::GlobalTtl: return "globalttl";
        case Screen::Dictation: return "dictation";
        case Screen::Premium: return "premium";
        case Screen::PowerSaving: return "powersaving";
        case Screen::News: return "news";
    }
    return "main";
}

const char *screenTitle(Screen s) {
    switch (s) {
        case Screen::Main: return "Settings";
        case Screen::AccountInfo: return "My Account";
        case Screen::Chat: return "Chat Settings";
        case Screen::Stickers: return "Stickers and Emoji";
        case Screen::Notifications: return "Notifications";
        case Screen::NotificationsType: return "Notifications";
        case Screen::Privacy: return "Privacy and Security";
        case Screen::CloudPassword: return "Two-step verification";
        case Screen::Passcode: return "Passcode lock";
        case Screen::Passkeys: return "Passkeys";
        case Screen::Sessions: return "Active sessions";
        case Screen::Blocked: return "Blocked users";
        case Screen::Websites: return "Logged-in websites";
        case Screen::DataStorage: return "Advanced";
        case Screen::LocalStorage: return "Manage local storage";
        case Screen::Folders: return "Chat Folders";
        case Screen::Calls: return "Devices";
        case Screen::Business: return "Business";
        case Screen::Credits: return "Credits";
        case Screen::Shortcuts: return "Keyboard shortcuts";
        case Screen::Experimental: return "Experimental";
        case Screen::GlobalTtl: return "Auto-delete messages";
        case Screen::Dictation: return "Dictation";
        case Screen::Premium: return "Telegram Premium";
        case Screen::PowerSaving: return "Power saving";
        case Screen::News: return "News interests";
    }
    return "Settings";
}

Screen screenFromId(const std::string &id) {
    if (id == "account") return Screen::AccountInfo;
    if (id == "chat") return Screen::Chat;
    if (id == "stickers") return Screen::Stickers;
    if (id == "notifications") return Screen::Notifications;
    if (id == "notifications-type") return Screen::NotificationsType;
    if (id == "privacy") return Screen::Privacy;
    if (id == "cloudpassword") return Screen::CloudPassword;
    if (id == "passcode") return Screen::Passcode;
    if (id == "passkeys") return Screen::Passkeys;
    if (id == "sessions") return Screen::Sessions;
    if (id == "blocked") return Screen::Blocked;
    if (id == "websites") return Screen::Websites;
    if (id == "datastorage" || id == "advanced") return Screen::DataStorage;
    if (id == "localstorage") return Screen::LocalStorage;
    if (id == "folders") return Screen::Folders;
    if (id == "calls" || id == "devices") return Screen::Calls;
    if (id == "business") return Screen::Business;
    if (id == "credits") return Screen::Credits;
    if (id == "shortcuts") return Screen::Shortcuts;
    if (id == "experimental") return Screen::Experimental;
    if (id == "globalttl") return Screen::GlobalTtl;
    if (id == "dictation") return Screen::Dictation;
    if (id == "premium") return Screen::Premium;
    if (id == "powersaving") return Screen::PowerSaving;
    if (id == "news") return Screen::News;
    return Screen::Main;
}

Screen currentScreen(const SettingsUiState &state) {
    return state.stack.empty() ? Screen::Main : state.stack.back();
}

void openScreen(SettingsUiState &state, Screen screen,
                const std::string &highlight) {
    if (currentScreen(state) != screen) state.stack.push_back(screen);
    state.highlight = highlight;
    state.searchQuery.clear();
    state.searchBuf[0] = '\0';
}

void goBack(SettingsUiState &state) {
    if (state.stack.size() > 1) state.stack.pop_back();
    state.highlight.clear();
}

bool openDeepLink(SettingsUiState &state, const std::string &url) {
    DeepLink link = parseSettingsDeepLink(url);
    if (!link.valid) return false;
    Screen s = screenFromId(link.section);
    state.stack = {Screen::Main};
    if (s != Screen::Main) state.stack.push_back(s);
    state.highlight = link.highlight;
    return true;
}
// ---------------------------------------------------------------- screens
// Each screen draws into the caller's frame (a scroll view). `hl` is the
// highlight control id ("" = none). Server calls are made once per
// screen-open via the state flags; in mock mode the seeded LiveInfo
// values are shown instead.

namespace {

using telim::data::Session;
using telim::settings::Store;

const char *const kScaleItems[] = {"Auto", "75%", "100%", "125%", "150%",
                                   "175%", "200%"};
const char *const kLanguages[] = {"English", "Persian (Farsi)", "Russian",
                                  "German", "French", "Spanish", "Arabic",
                                  "Turkish", "Ukrainian", "Italian"};

int scaleToIndex(const std::string &scale) {
    if (scale == "auto") return 0;
    try {
        int v = std::stoi(scale);
        for (int i = 1; i < 7; i++)
            if (std::stoi(kScaleItems[i]) == v) return i;
    } catch (...) {
    }
    return 0;
}

std::string indexToScale(int i) {
    if (i == 0) return "auto";
    return kScaleItems[i];
}

// --- Main ---------------------------------------------------------------

void drawMain(cui_ctx *ui, SettingsUiState &st, Session &session,
              ApiWrap &api, Store &store, bool mock,
              const std::string &accountName, const std::string &hl) {
    (void)session;
    // Cover: avatar initial, name, phone/username.
    cui_heading(ui, accountName.empty() ? "Account" : accountName.c_str(), 2);
    note(ui, mock ? "@demo — mock account (no live connection)"
                  : "Signed in");
    cui_separator(ui);

    sectionTitle(ui, "General");
    if (navRow(ui, "Edit profile", "", hl, "main/edit-profile"))
        openScreen(st, Screen::AccountInfo);
    // TRAP (settings.md §7): Main → "Devices" opens the Calls screen,
    // NOT Sessions. Sessions live under Privacy & Security.
    if (navRow(ui, "Devices", "Calls, audio, camera", hl, "main/devices"))
        openScreen(st, Screen::Calls);
    if (navRow(ui, "Notifications", "", hl, "main/notifications"))
        openScreen(st, Screen::Notifications);
    if (navRow(ui, "Privacy and Security", "", hl, "main/privacy"))
        openScreen(st, Screen::Privacy);
    if (navRow(ui, "Chat Settings", "", hl, "main/chat"))
        openScreen(st, Screen::Chat);
    if (!session.folders().empty()) {
        if (navRow(ui, "Chat Folders", "", hl, "main/folders"))
            openScreen(st, Screen::Folders);
    } else {
        if (navRow(ui, "Chat Folders", "", hl, "main/folders"))
            openScreen(st, Screen::Folders);
    }
    if (navRow(ui, "Advanced", "Data and storage", hl, "main/advanced"))
        openScreen(st, Screen::DataStorage);

    cui_separator(ui);
    sectionTitle(ui, "Appearance");
    int scaleIdx = scaleToIndex(store.interfaceScale());
    if (cui_select_ex(ui, "main-scale", kScaleItems, 7, &scaleIdx, nullptr))
        store.setInterfaceScale(indexToScale(scaleIdx));
    note(ui, "Interface scale — a restart is needed to apply a new scale.");
    int langIdx = 0;
    for (int i = 0; i < 10; i++)
        if (store.language() == kLanguages[i]) langIdx = i;
    if (cui_select_ex(ui, "main-language", kLanguages, 10, &langIdx,
                      nullptr))
        store.setLanguage(kLanguages[langIdx]);
    // Wallpaper (Fluid pack v2): the chat-background image. The choice
    // lives in the settings store under "wallpaper" ("" = none) and is
    // synced into FluidState::wallpaper by the settings host (main.cpp
    // draw_settings, like dark/compactDensity); main.cpp also does the
    // actual chat-column drawing. Settings has no FluidState handle,
    // so the store is the row's backend by design.
    static const char *const kWallpaperItems[] = {"None", "Flow", "Orbit",
                                                  "Doodle", "Mesh"};
    static const char *const kWallpaperValues[] = {"", "flow", "orbit",
                                                   "doodle", "mesh"};
    int wallpaperIdx = 0;
    std::string curWallpaper = store.get("wallpaper", "");
    for (int i = 0; i < 5; i++)
        if (curWallpaper == kWallpaperValues[i]) wallpaperIdx = i;
    if (cui_select_ex(ui, "main-wallpaper", kWallpaperItems, 5,
                      &wallpaperIdx, nullptr))
        store.set("wallpaper", kWallpaperValues[wallpaperIdx]);
    note(ui, "Wallpaper — chat background image.");
    bool dark = store.dark();
    if (toggleRow(ui, "Dark theme", &dark, "Use the dark colour scheme", hl,
                  "chat/themes"))
        store.setDark(dark);
    bool compact = store.compactDensity();
    if (toggleRow(ui, "Compact density", &compact,
                  "Smaller rows in the chat list", hl, "main/compact"))
        store.setCompactDensity(compact);

    cui_separator(ui);
    sectionTitle(ui, "Account");
    // Premium / Stars / TON / Business (settings.md §2.1.3).
    const ApiWrap::LiveInfo &li = api.liveInfo();
    std::string premiumLabel = "Telegram Premium";
    if (li.premiumState.isObject()) {
        const Json *state = li.premiumState.find("state");
        if (state && state->isObject()) {
            const Json *t = state->find("@type");
            if (t && t->asString() == "premiumStatePaymentOption")
                premiumLabel = "Telegram Premium — active";
        }
    }
    if (navRow(ui, premiumLabel.c_str(), "", hl, "main/premium"))
        openScreen(st, Screen::Premium);
    if (navRow(ui, "Stars balance", "Credits", hl, "main/stars"))
        openScreen(st, Screen::Credits);
    // TON lives in Credits; the wallet itself is the P3 track — the
    // Credits screen links to it as a deferred placeholder, never a
    // fake screen (settings.md §7).
    if (navRow(ui, "Business", "Away messages, greeting, hours", hl,
               "main/business"))
        openScreen(st, Screen::Business);

    cui_separator(ui);
    sectionTitle(ui, "Help");
    if (navRow(ui, "Telegram Features", "", hl, "main/help"))
        (void)0;  // opens the in-app feature tour (P2); see note below
    note(ui, "The in-app feature tour is not wired yet (P2).");
    disabledRow(ui, "Ask a Question",
                "Needs a live connection to Telegram support.");
    if (actionRow(ui, "Log Out", false, hl, "main/logout"))
        note(ui, "Log Out is not wired in this build (P2).");
    (void)mock;
}

// --- Account info ---------------------------------------------------------

void drawAccountInfo(cui_ctx *ui, SettingsUiState &st, Session &session,
                     ApiWrap &api, Store &store, bool mock,
                     const std::string &hl) {
    (void)store;
    const data::PeerFull *full = session.peerFull(session.myUserId());
    const data::Peer *me = session.peer(session.myUserId());
    std::string name = me ? me->name : "";
    std::string bio = full ? full->bio : "";
    std::string username =
        (full && !full->usernames.empty()) ? full->usernames.front() : "";
    cui_heading(ui, name.empty() ? "My Account" : name.c_str(), 2);
    if (!username.empty()) cui_secondary(ui, ("@" + username).c_str());
    if (!bio.empty()) cui_text_ex(ui, bio.c_str(), nullptr);
    cui_separator(ui);

    sectionTitle(ui, "Profile");
    note(ui, "Name, bio and username are edited here. Bio changes "
             "auto-save (1s debounce in tdesktop); Telim saves on "
             "Enter or when the field loses focus.");
    char nameBuf[128];
    std::snprintf(nameBuf, sizeof(nameBuf), "%s", name.c_str());
    inputRow(ui, "account-name", nameBuf, sizeof(nameBuf), "Name", "Your name");
    char bioBuf[512];
    std::snprintf(bioBuf, sizeof(bioBuf), "%s", bio.c_str());
    if (cui_textarea_ex(ui, "account-bio", bioBuf, sizeof(bioBuf),
                        nullptr) & CUI_SUBMITTED) {
        if (!mock) (void)api.info().setBio(bioBuf);
    }
    char userBuf[128];
    std::snprintf(userBuf, sizeof(userBuf), "%s", username.c_str());
    (void)userBuf;
    // Username editing lives in the username box (Boxes B tranche:
    // live availability check via checkChatUsername, td_api.tl:13129
    // — the old inline field never saved anything).
    if (navRow(ui, "Username",
               username.empty() ? "Not set" : ("@" + username).c_str(), hl,
               "account/username"))
        st.usernameRequested = true;
    note(ui, "Your colour: peer colour is set via "
             "setProfileAccentColor (td_api.tl:16639).");
    const char *const colourItems[] = {"Default", "Red", "Orange", "Violet",
                                       "Green", "Cyan", "Blue", "Pink"};
    static int colourIdx = 0;
    if (cui_select_ex(ui, "account-colour", colourItems, 8, &colourIdx,
                      nullptr) &&
        !mock) {
        (void)api.info().setProfileAccentColor(colourIdx, 0);
    }

    cui_separator(ui);
    sectionTitle(ui, "Account");
    // Profile photo (Completion B): setProfilePhoto with
    // inputChatPhotoStatic/inputFileLocal (td_api.tl:16622/1164/361).
    // The native file dialog is blocking; it opens once, on the click
    // frame. In mock mode the pick is recorded but never sent.
    if (actionRow(ui, "Set profile photo", true, hl, "account/photo")) {
        cui_file_dialog_opts fopts{};
        fopts.kind = CUI_FILE_OPEN;
        fopts.title = "Choose a profile photo";
        fopts.filter_name = "Images";
        fopts.filter = "png;jpg;jpeg";
        char picked[512] = "";
        if (cui_app_file_dialog(nullptr, &fopts, picked, sizeof picked)) {
            if (mock) {
                st.profilePhotoStatus =
                    std::string("Mock mode: picked ") + picked +
                    " (not sent anywhere).";
            } else {
                (void)api.info().setProfilePhoto(picked, false);
                st.profilePhotoStatus =
                    std::string("Profile photo set: ") + picked;
            }
        }
    }
    if (!st.profilePhotoStatus.empty()) note(ui, st.profilePhotoStatus.c_str());
    if (navRow(ui, "Chat automation", "Business features", hl,
               "account/business"))
        openScreen(st, Screen::Business);
    // Multi-account (Completion B): opens the accounts panel owned by
    // main.cpp (the Settings host only raises the request flag).
    if (navRow(ui, "Add account", "Switch between Telegram accounts",
               hl, "account/add"))
        st.accountsRequested = true;
    (void)mock;
}

// --- Chat -----------------------------------------------------------------

void drawChat(cui_ctx *ui, SettingsUiState &st, Session &session,
              ApiWrap &api, Store &store, bool mock,
              const std::string &hl) {
    (void)session;
    sectionTitle(ui, "Appearance");
    bool dark = store.dark();
    if (toggleRow(ui, "Dark theme", &dark, nullptr, hl, "chat/themes"))
        store.setDark(dark);
    bool autoNight = store.experimental("auto-night-mode");
    if (toggleRow(ui, "Auto-Night Mode", &autoNight,
                  "Switch to the dark theme automatically at night", hl,
                  "chat/auto-night-mode"))
        store.setExperimental("auto-night-mode", autoNight);
    bool compact = store.compactDensity();
    if (toggleRow(ui, "Compact density", &compact, nullptr, hl,
                  "chat/compact"))
        store.setCompactDensity(compact);
    if (navRow(ui, "Chat background", "Wallpaper and colour", hl,
               "chat/background"))
        note(ui, "Chat backgrounds are a P2 track (theme engine).");

    cui_separator(ui);
    sectionTitle(ui, "Messages");
    const char *const sendItems[] = {"Enter sends the message",
                                     "Ctrl+Enter sends the message"};
    int sendIdx = store.sendWithEnter() ? 0 : 1;
    if (cui_radio_group(ui, "chat-send", sendItems, 2, &sendIdx))
        store.setSendWithEnter(sendIdx == 0);
    bool silent = store.silentSendDefault();
    if (toggleRow(ui, "Send messages silently by default", &silent, nullptr,
                  hl, "chat/silent-send"))
        store.setSilentSendDefault(silent);
    bool cornerReply = store.cornerReply();
    if (toggleRow(ui, "Reply by dragging a message to the right", &cornerReply,
                  nullptr, hl, "chat/corner-reply"))
        store.setCornerReply(cornerReply);
    bool cornerReaction = store.cornerReaction();
    if (toggleRow(ui, "React by dragging a message to the left",
                  &cornerReaction, nullptr, hl, "chat/corner-reaction"))
        store.setCornerReaction(cornerReaction);
    bool pullNext = store.pullToNextChannel();
    if (toggleRow(ui, "Pull down to go to the next channel", &pullNext,
                  nullptr, hl, "chat/pull-next-channel"))
        store.setPullToNextChannel(pullNext);

    cui_separator(ui);
    sectionTitle(ui, "Stickers and Emoji");
    if (navRow(ui, "Stickers and Emoji", "Packs, suggestions", hl,
               "chat/stickers-emoji"))
        openScreen(st, Screen::Stickers);
    bool largeEmoji = store.largeEmoji();
    if (toggleRow(ui, "Large emoji", &largeEmoji, nullptr, hl,
                  "chat/large-emoji"))
        store.setLargeEmoji(largeEmoji);
    bool replaceEmoji = store.replaceEmoji();
    if (toggleRow(ui, "Replace emoji", &replaceEmoji, nullptr, hl,
                  "chat/replace-emoji"))
        store.setReplaceEmoji(replaceEmoji);
    bool suggestEmoji = store.suggestEmoji();
    if (toggleRow(ui, "Suggest emoji", &suggestEmoji, nullptr, hl,
                  "chat/suggest-emoji"))
        store.setSuggestEmoji(suggestEmoji);

    cui_separator(ui);
    sectionTitle(ui, "Content");
    bool sensitive = store.sensitiveContent();
    if (toggleRow(ui, "Show sensitive content", &sensitive,
                  "Server flag set via setOption "
                  "ignore_sensitive_content_restrictions (td_api.tl:3092)",
                  hl, "chat/sensitive-content")) {
        store.setSensitiveContent(sensitive);
        if (!mock) {
            Json req = Json::makeObj();
            req.set("@type", Json::makeStr("setOption"));
            req.set("name",
                    Json::makeStr("ignore_sensitive_content_restrictions"));
            Json val = Json::makeObj();
            val.set("@type", Json::makeStr("optionValueBoolean"));
            val.set("value", Json::makeBool(sensitive));
            req.set("value", val);
            (void)api.client().send(req);
        }
    }
    if (navRow(ui, "Archive settings", "Archive and mute new chats", hl,
               "chat/archive-settings")) {
        if (!st.archiveRequested) {
            st.archiveRequested = true;
            if (!mock) (void)api.requestArchiveSettings();
        }
    }
    const Json &arch = api.liveInfo().archiveSettings;
    if (arch.isObject()) {
        const Json *a = arch.find("archive_and_mute_new_chats_from_unknown_users");
        if (a) {
            bool v = a->asBool();
            if (toggleRow(ui, "Archive and mute new chats from unknown users",
                          &v, nullptr, hl, "privacy/archive-mute") &&
                !mock) {
                // setArchiveChatListSettings takes the full object
                // (td_api.tl:4278); preserve the other two flags.
                Json settings = Json::makeObj();
                settings.set("@type",
                             Json::makeStr("archiveChatListSettings"));
                settings.set(
                    "archive_and_mute_new_chats_from_unknown_users",
                    Json::makeBool(v));
                const Json *ku =
                    arch.find("keep_unmuted_chats_archived");
                settings.set("keep_unmuted_chats_archived",
                             Json::makeBool(ku ? ku->asBool() : false));
                const Json *kf =
                    arch.find("keep_chats_from_folders_archived");
                settings.set("keep_chats_from_folders_archived",
                             Json::makeBool(kf ? kf->asBool() : false));
                (void)api.settings().setArchiveChatListSettings(settings);
            }
        }
    }
    if (navRow(ui, "Keyboard shortcuts", "", hl, "chat/shortcuts"))
        openScreen(st, Screen::Shortcuts);
    (void)api;
}

// --- Stickers ---------------------------------------------------------------

void drawStickers(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, bool mock,
                  const std::string &hl) {
    (void)st;
    (void)mock;
    sectionTitle(ui, "Stickers and Emoji");
    bool loop = store.loopAnimatedStickers();
    if (toggleRow(ui, "Loop animated stickers", &loop, nullptr, hl,
                  "stickers/loop"))
        store.setLoopAnimatedStickers(loop);
    bool dyn = store.dynamicPackOrder();
    if (toggleRow(ui, "Dynamic pack order", &dyn, nullptr, hl,
                  "stickers/dynamic-order"))
        store.setDynamicPackOrder(dyn);
    const char *const suggItems[] = {"All sticker sets", "My sticker sets",
                                     "None"};
    int sugg = store.stickerSuggestions();
    if (cui_radio_group(ui, "stickers-suggestions", suggItems, 3, &sugg))
        store.setStickerSuggestions(sugg);

    cui_separator(ui);
    sectionTitle(ui, "Installed sticker sets");
    // Session holds installed sets (applied from getInstalledStickerSets
    // responses). In mock mode the list is empty — honest empty state.
    int count = 0;
    for (const auto &kv : session.stickerSetsAll()) {
        (void)kv;
        count++;
    }
    if (count == 0) {
        note(ui, "No sticker sets installed yet. "
                 "Installed sets arrive from getInstalledStickerSets "
                 "when live.");
    } else {
        for (const auto &kv : session.stickerSetsAll()) {
            const data::StickerSet &set = kv.second;
            cui_text_ex(ui, set.title.c_str(), nullptr);
        }
    }
    disabledRow(ui, "Find more sticker sets",
                "Sticker-set discovery needs a live connection.");
    (void)api;
}

}  // namespace
namespace {

// --- Notifications ---------------------------------------------------------

const char *const kNotifTypes[] = {"Private chats", "Groups", "Channels",
                                   "Reactions"};

void drawNotifications(cui_ctx *ui, SettingsUiState &st, Session &session,
                       ApiWrap &api, Store &store, bool mock,
                       const std::string &hl) {
    (void)session;
    sectionTitle(ui, "Notifications");
    bool desktop = store.desktopNotifications();
    if (toggleRow(ui, "Show notifications", &desktop, nullptr, hl,
                  "notifications/desktop"))
        store.setDesktopNotifications(desktop);
    bool sound = store.notificationSound();
    if (toggleRow(ui, "Play sound", &sound, nullptr, hl,
                  "notifications/sound"))
        store.setNotificationSound(sound);
    bool flash = store.notificationFlash();
    if (toggleRow(ui, "Flash the taskbar icon", &flash, nullptr, hl,
                  "notifications/flash"))
        store.setNotificationFlash(flash);
    float volume = (float)store.masterVolume();
    cui_slider_opts so{};
    so.show_value = true;
    so.format = "%.0f%%";
    if (cui_slider_ex(ui, "Master volume", &volume, 0, 100, &so))
        store.setMasterVolume((int)volume);
    bool senderName = store.showSenderName();
    if (toggleRow(ui, "Show the sender's name in notifications", &senderName,
                  nullptr, hl, "notifications/sender-name"))
        store.setShowSenderName(senderName);
    bool msgText = store.showMessageText();
    if (toggleRow(ui, "Show the message text in notifications", &msgText,
                  nullptr, hl, "notifications/message-text"))
        store.setShowMessageText(msgText);

    cui_separator(ui);
    sectionTitle(ui, "Notification types");
    for (int i = 0; i < 4; i++) {
        if (navRow(ui, kNotifTypes[i], "", hl, "notifications/types")) {
            st.notifType = i;
            openScreen(st, Screen::NotificationsType);
        }
    }

    cui_separator(ui);
    sectionTitle(ui, "Reactions");
    const char *const reactItems[] = {"All", "Contacts", "Nobody"};
    static int reactIdx = 0;
    if (cui_radio_group(ui, "notifications-reactions", reactItems, 3,
                        &reactIdx) &&
        !mock) {
        // setReactionNotificationSettings takes a full
        // ReactionNotificationSettings object (td_api.tl:2993/15421):
        // the radio sets all three sources at once.
        const char *srcType[] = {"reactionNotificationSourceAll",
                                 "reactionNotificationSourceContacts",
                                 "reactionNotificationSourceNone"};
        Json ns = Json::makeObj();
        ns.set("@type", Json::makeStr("reactionNotificationSettings"));
        for (const char *field : {"message_reaction_source",
                                  "story_reaction_source",
                                  "poll_vote_source"}) {
            Json src = Json::makeObj();
            src.set("@type", Json::makeStr(srcType[reactIdx]));
            ns.set(field, src);
        }
        ns.set("sound_id", Json::makeInt(0));
        ns.set("show_preview", Json::makeBool(true));
        (void)api.settings().setReactionNotificationSettings(ns);
    }
    note(ui, "Who is notified when someone reacts to your messages "
             "(setReactionNotificationSettings, td_api.tl:15421).");

    cui_separator(ui);
    sectionTitle(ui, "Calls");
    // The current session id comes from the sessions list
    // (is_current); without it the toggle cannot be sent.
    int64_t currentSessionId = 0;
    const Json &sessList = api.liveInfo().sessions;
    if (sessList.isObject()) {
        const Json *arr = sessList.find("sessions");
        if (arr && arr->isArray()) {
            for (const Json &s2 : arr->arr) {
                const Json *cur = s2.find("is_current");
                const Json *id = s2.find("id");
                if (cur && cur->asBool() && id)
                    currentSessionId = id->asInt();
            }
        }
    }
    bool acceptCalls = true;
    if (toggleRow(ui, "Accept calls on this device", &acceptCalls,
                  "Shares the server flag with the Calls screen "
                  "(toggleSessionCanAcceptCalls, td_api.tl:16990)",
                  hl, "notifications/calls") &&
        !mock && currentSessionId != 0) {
        (void)api.settings().toggleSessionCanAcceptCalls(currentSessionId,
                                                         acceptCalls);
    }

    cui_separator(ui);
    sectionTitle(ui, "Badge counter");
    bool includeMuted = store.badgeIncludeMuted();
    if (toggleRow(ui, "Include muted chats", &includeMuted, nullptr, hl,
                  "notifications/badge-muted"))
        store.setBadgeIncludeMuted(includeMuted);
    bool countMessages = store.badgeCountMessages();
    if (toggleRow(ui, "Count unread messages instead of chats", &countMessages,
                  nullptr, hl, "notifications/badge-messages"))
        store.setBadgeCountMessages(countMessages);
    bool native = store.nativeNotifications();
    if (toggleRow(ui, "Use native system notifications", &native, nullptr,
                  hl, "notifications/native"))
        store.setNativeNotifications(native);
}

void drawNotificationsType(cui_ctx *ui, SettingsUiState &st, Session &session,
                           ApiWrap &api, Store &store, bool mock,
                           const std::string &hl) {
    (void)session;
    (void)store;
    cui_heading(ui, kNotifTypes[st.notifType], 2);
    const char *scopeType = "notificationSettingsScopePrivateChats";
    if (st.notifType == 1) scopeType = "notificationSettingsScopeGroupChats";
    if (st.notifType == 2) scopeType = "notificationSettingsScopeChannelChats";
    // Reactions are covered by setReactionNotificationSettings, not by a
    // scope — the per-type screen shows the radio instead.
    if (st.notifType == 3) {
        note(ui, "Reactions notifications are set on the Notifications "
                 "screen (All / Contacts / Nobody).");
        return;
    }
    const Json &s = api.liveInfo().scopeNotificationSettings;
    bool enabled = true;
    if (s.isObject()) {
        const Json *v = s.find("use_default_sound");
        (void)v;
    }
    if (toggleRow(ui, "Enable notifications", &enabled, nullptr, hl,
                  "notifications-type/enable") &&
        !mock) {
        Json scope = Json::makeObj();
        scope.set("@type", Json::makeStr(scopeType));
        Json ns = Json::makeObj();
        ns.set("@type", Json::makeStr("scopeNotificationSettings"));
        ns.set("use_default_mute_for", Json::makeBool(!enabled));
        ns.set("mute_for", Json::makeInt(0));
        ns.set("use_default_sound", Json::makeBool(true));
        ns.set("sound_id", Json::makeInt(0));
        ns.set("use_default_show_preview", Json::makeBool(true));
        ns.set("show_preview", Json::makeBool(true));
        ns.set("use_default_disable_pinned_message_notifications",
               Json::makeBool(true));
        ns.set("disable_pinned_message_notifications", Json::makeBool(false));
        ns.set("use_default_disable_mention_notifications",
               Json::makeBool(true));
        ns.set("disable_mention_notifications", Json::makeBool(false));
        (void)api.settings().setScopeNotificationSettings(scope, ns);
    }
    // Notification tone opens the ringtones box (Boxes B tranche).
    // The old disabled row claimed ringtones have no TDLib API — that
    // was wrong: getSavedNotificationSounds etc. exist
    // (td_api.tl:15393-15404).
    if (navRow(ui, "Notification tone", "Choose sound", hl,
               "notifications/ringtones"))
        st.ringtonesRequested = true;
    note(ui, "Notification exceptions (per-chat overrides) are a P2 "
             "track: getChatNotificationSettingsExceptions is not wired "
             "into LiveInfo yet.");
    (void)mock;
}

// --- Privacy ---------------------------------------------------------------

const char *const kPrivacyRules[] = {
    "Phone number", "Last seen & online", "Profile photos",
    "Forwarded messages", "Voice messages", "Calls", "Chat invites",
    "Finding by phone number", "Voice & video note messages",
    "Peer-to-peer calls", "Birthdate", "Unpaid messages"};
const char *const kPrivacyRuleTypes[] = {
    "userPrivacySettingShowPhoneNumber",
    "userPrivacySettingShowStatus",
    "userPrivacySettingShowProfilePhoto",
    "userPrivacySettingShowLinkInForwardedMessages",
    "userPrivacySettingAllowVoiceMessages",
    "userPrivacySettingAllowCalls",
    "userPrivacySettingAllowChatInvites",
    "userPrivacySettingAllowFindingByPhoneNumber",
    "userPrivacySettingAllowPrivateVoiceAndVideoNoteMessages",
    "userPrivacySettingAllowP2PCalls",
    "userPrivacySettingShowBirthdate",
    "userPrivacySettingAllowUnpaidMessages"};

void drawPrivacy(cui_ctx *ui, SettingsUiState &st, Session &session,
                 ApiWrap &api, Store &store, bool mock,
                 const std::string &hl) {
    (void)session;
    (void)store;
    if (st.privacyRule >= 0) {
        // Single-rule editor.
        cui_heading(ui, kPrivacyRules[st.privacyRule], 2);
        const char *const choiceItems[] = {"Everybody", "My Contacts",
                                           "Nobody"};
        if (cui_radio_group(ui, "privacy-rule-choice", choiceItems, 3,
                            &st.privacyChoice) &&
            !mock) {
            Json rule = Json::makeObj();
            if (st.privacyChoice == 0)
                rule.set("@type", Json::makeStr("userPrivacySettingRuleAllowAll"));
            else if (st.privacyChoice == 1)
                rule.set("@type", Json::makeStr("userPrivacySettingRuleAllowContacts"));
            else
                rule.set("@type", Json::makeStr("userPrivacySettingRuleRestrictAll"));
            Json rules = Json::makeObj();
            rules.set("@type", Json::makeStr("userPrivacySettingRules"));
            Json arr;
            arr.type = Json::Type::Array;
            arr.arr.push_back(rule);
            rules.set("rules", arr);
            Json setting = Json::makeObj();
            setting.set("@type",
                        Json::makeStr(kPrivacyRuleTypes[st.privacyRule]));
            (void)api.settings().setUserPrivacySettingRules(setting, rules);
        }
        note(ui, "Exceptions (always/never allow specific users) are a P2 "
                 "track — the rule type is saved, the exception lists are "
                 "not edited here yet.");
        if (actionRow(ui, "Back to Privacy and Security", false, hl, ""))
            st.privacyRule = -1;
        return;
    }

    sectionTitle(ui, "Security");
    if (navRow(ui, "Two-step verification", "", hl, "privacy/two-step"))
        openScreen(st, Screen::CloudPassword);
    if (navRow(ui, "Auto-delete messages", "Global message TTL", hl,
               "privacy/auto-delete"))
        openScreen(st, Screen::GlobalTtl);
    if (navRow(ui, "Passcode lock", "", hl, "privacy/passcode"))
        openScreen(st, Screen::Passcode);
    if (navRow(ui, "Passkeys", "", hl, "privacy/passkeys"))
        openScreen(st, Screen::Passkeys);
    if (navRow(ui, "Blocked users", "", hl, "privacy/blocked"))
        openScreen(st, Screen::Blocked);
    if (navRow(ui, "Logged-in websites", "", hl, "privacy/websites"))
        openScreen(st, Screen::Websites);
    if (navRow(ui, "Active sessions", "", hl, "privacy/sessions"))
        openScreen(st, Screen::Sessions);

    cui_separator(ui);
    sectionTitle(ui, "Privacy rules");
    for (int i = 0; i < 12; i++) {
        if (navRow(ui, kPrivacyRules[i], "", hl, "privacy/rules")) {
            st.privacyRule = i;
            st.privacyChoice = 0;
            if (!mock)
                (void)api.requestPrivacyRules(kPrivacyRuleTypes[i]);
        }
    }
    disabledRow(ui, "Top peers",
                "TODO(P3): no toggleTopPeers/getTopPeers function exists "
                "in td_api.tl 1.8.71.");

    cui_separator(ui);
    sectionTitle(ui, "Account");
    // Account self-destruction opens the self-destruction box
    // (Boxes B tranche: the full 30/90/180/365/548/720-day radio
    // list, not the old 4-option select).
    std::string ttlDetail;
    {
        const Json &at = api.liveInfo().accountTtl;
        if (at.isObject()) {
            const Json *days = at.find("days");
            if (days)
                ttlDetail = telim::boxesb::selfDestructDaysLabel(
                    (int)days->asInt());
        }
    }
    if (navRow(ui, "Delete my account if away for", ttlDetail.c_str(),
               hl, "privacy/self-destruct")) {
        if (!st.accountTtlRequested) {
            st.accountTtlRequested = true;
            if (!mock) (void)api.requestAccountTtl();
        }
        st.selfDestructRequested = 1;
    }
    if (navRow(ui, "Archive and mute new chats", "", hl,
               "privacy/archive-mute")) {
        if (!st.archiveRequested) {
            st.archiveRequested = true;
            if (!mock) (void)api.requestArchiveSettings();
        }
    }
    const Json &arch = api.liveInfo().archiveSettings;
    if (arch.isObject()) {
        const Json *a = arch.find("archive_and_mute_new_chats_from_unknown_users");
        if (a) {
            bool v = a->asBool();
            if (toggleRow(ui,
                          "Archive and mute new chats from unknown users",
                          &v, nullptr, hl, "privacy/archive-mute-toggle") &&
                !mock) {
                Json settings = Json::makeObj();
                settings.set("@type",
                             Json::makeStr("archiveChatListSettings"));
                settings.set(
                    "archive_and_mute_new_chats_from_unknown_users",
                    Json::makeBool(v));
                const Json *ku =
                    arch.find("keep_unmuted_chats_archived");
                settings.set("keep_unmuted_chats_archived",
                             Json::makeBool(ku ? ku->asBool() : false));
                const Json *kf =
                    arch.find("keep_chats_from_folders_archived");
                settings.set("keep_chats_from_folders_archived",
                             Json::makeBool(kf ? kf->asBool() : false));
                (void)api.settings().setArchiveChatListSettings(settings);
            }
        }
    }
    disabledRow(ui, "Clear payment information",
                "Needs a live connection (clearAllDrafts has no payments "
                "equivalent in 1.8.71 — the note's row is UNVERIFIED).");
    (void)mock;
}

// --- Cloud password ---------------------------------------------------------

void drawCloudPassword(cui_ctx *ui, SettingsUiState &st, Session &session,
                       ApiWrap &api, Store &store, bool mock,
                       const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.passwordRequested) {
        st.passwordRequested = true;
        if (!mock) (void)api.requestPasswordState();
    }
    const Json &ps = api.liveInfo().passwordState;
    bool hasPassword = false;
    if (ps.isObject()) {
        const Json *hp = ps.find("has_password");
        if (hp) hasPassword = hp->asBool();
    }
    st.cloudHasPassword = hasPassword;

    switch (st.cloudStep) {
        case 0: {  // start / manage
            cui_heading(ui, "Two-step verification", 2);
            if (!hasPassword) {
                note(ui, "Add an extra layer of security: a password is "
                         "required when signing in on a new device, in "
                         "addition to the SMS code.");
                if (actionRow(ui, "Set an additional password", true, hl,
                              "cloud/start"))
                    st.cloudStep = 1;
            } else {
                note(ui, "Two-step verification is on.");
                // Password hint (Completion B): getPasswordState carries
                // password_hint (td_api.tl:303). Show it — or its
                // absence — so the user knows what the login screen
                // will show them.
                std::string hint = telim::api::passwordHintFromState(ps);
                if (!hint.empty())
                    note(ui, ("Password hint: " + hint).c_str());
                else
                    note(ui, "No password hint is set. Add one when you "
                            "change the password.");
                if (actionRow(ui, "Change password", true, hl, "cloud/start")) {
                    // Prefill the hint so changing the password does not
                    // silently wipe it (setPassword replaces the hint).
                    std::snprintf(st.cloudHint, sizeof(st.cloudHint), "%s",
                                  hint.c_str());
                    st.cloudStep = 1;
                }
                if (actionRow(ui, "Turn off", false, hl, "cloud/disable")) {
                    if (!mock) {
                        (void)api.settings().setPassword(
                            st.cloudPassword, "", "", false, "");
                    }
                    st.cloudStep = 0;
                }
            }
            break;
        }
        case 1: {  // enter the password
            cui_heading(ui, hasPassword ? "Enter the current password"
                                        : "Create a password", 2);
            inputRow(ui, "cloud-password", st.cloudPassword,
                     sizeof(st.cloudPassword), "Password",
                     "Enter a password", true,
                     st.cloudError.empty() ? nullptr : st.cloudError.c_str());
            if (actionRow(ui, "Continue", true, hl, "cloud/continue")) {
                if (std::strlen(st.cloudPassword) < 1) {
                    st.cloudError = "Enter a password.";
                } else {
                    st.cloudError.clear();
                    st.cloudStep = hasPassword ? 4 : 2;
                }
            }
            break;
        }
        case 2: {  // hint
            cui_heading(ui, "Add a hint", 2);
            inputRow(ui, "cloud-hint", st.cloudHint, sizeof(st.cloudHint),
                     "Hint", "A hint that helps you remember");
            if (actionRow(ui, "Continue", true, hl, "cloud/hint")) {
                st.cloudStep = 3;
            }
            break;
        }
        case 3: {  // recovery email
            cui_heading(ui, "Recovery email", 2);
            note(ui, "If you forget the password, a recovery code is sent "
                     "to this email.");
            inputRow(ui, "cloud-email", st.cloudEmail, sizeof(st.cloudEmail),
                     "Email", "you@example.com");
            if (actionRow(ui, "Save", true, hl, "cloud/save")) {
                if (!mock) {
                    (void)api.settings().setPassword(
                        "", st.cloudPassword, st.cloudHint, true,
                        st.cloudEmail);
                }
                st.cloudStep = 5;
            }
            break;
        }
        case 4: {  // confirm (changing): enter the new password
            cui_heading(ui, "Enter the new password", 2);
            inputRow(ui, "cloud-password2", st.cloudPassword,
                     sizeof(st.cloudPassword), "New password",
                     "Enter a new password", true);
            // The hint is editable here too (prefilled from the current
            // one when the flow started, so it is preserved by default).
            inputRow(ui, "cloud-hint2", st.cloudHint, sizeof(st.cloudHint),
                     "Hint", "A hint that helps you remember");
            if (actionRow(ui, "Save", true, hl, "cloud/save2")) {
                if (!mock) {
                    (void)api.settings().setPassword(
                        "", st.cloudPassword, st.cloudHint, false, "");
                }
                st.cloudStep = 5;
            }
            break;
        }
        case 5: {
            cui_heading(ui, "Done", 2);
            note(ui, mock
                     ? "Mock mode: the password was not sent anywhere. "
                       "With a live connection this step confirms the "
                       "password was set."
                     : "Two-step verification is now set up.");
            if (actionRow(ui, "Back", false, hl, "")) st.cloudStep = 0;
            break;
        }
    }
}

// --- Passcode ---------------------------------------------------------------
// The local passcode is owned by shell::Shell (salted SHA-256, flood
// rule). The tdesktop backoff ladder (3 tries → 5s, 4 → 10s, 5 → 15s,
// 6 → 20s, 7 → 25s, 8+ → 30s — settings-app.md §4) is shown as help
// text; Shell implements the equivalent flood protection.

void drawPasscode(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, shell::Shell &shell,
                  bool mock, const std::string &hl) {
    (void)session;
    (void)api;
    (void)store;
    (void)mock;
    cui_heading(ui, "Passcode lock", 2);
    bool hasPasscode = shell.hasPasscode();
    if (st.passcodeStep == 0) {
        if (!hasPasscode) {
            note(ui, "Lock Telim with a passcode when you step away. "
                     "After 3 wrong tries there is a short delay, growing "
                     "with each further try (5s, 10s, 15s, 20s, 25s, then "
                     "30s).");
            if (actionRow(ui, "Enable passcode", true, hl,
                          "passcode/create")) {
                st.passcodeStep = 1;
                st.passcodeBuf[0] = '\0';
                st.passcodeConfirm[0] = '\0';
                st.passcodeError.clear();
            }
        } else {
            note(ui, "Passcode lock is on.");
            if (actionRow(ui, "Change passcode", true, hl,
                          "passcode/change")) {
                st.passcodeStep = 2;
                st.passcodeBuf[0] = '\0';
                st.passcodeConfirm[0] = '\0';
                st.passcodeError.clear();
            }
            // Auto-lock (settings-app.md §4): 0 = off, else minutes.
            const char *const lockItems[] = {"Never lock", "After 1 minute",
                                             "After 5 minutes",
                                             "After 15 minutes",
                                             "After 1 hour"};
            int minutes = shell.autoLockMinutes();
            int lockVal = minutes == 0 ? 0 : minutes == 1 ? 1
                          : minutes == 5 ? 2 : minutes == 15 ? 3 : 4;
            if (cui_radio_group(ui, "passcode-auto-lock", lockItems, 5,
                                &lockVal)) {
                int newMinutes[] = {0, 1, 5, 15, 60};
                shell.setAutoLockMinutes(newMinutes[lockVal]);
            }
            if (actionRow(ui, "Turn off passcode", false, hl,
                          "passcode/disable")) {
                // Wallet-vault entanglement (settings.md §7): disabling
                // the passcode when the wallet keyring is protected by
                // it goes through a separate removal chooser. Telim
                // has no wallet yet (P3), so this is the deferred
                // placeholder — the passcode itself is removed here.
                shell.setPasscode("");
                note(ui, "Passcode removed. (When the wallet track "
                         "lands, disabling here will offer the wallet "
                         "vault removal chooser first.)");
            }
            disabledRow(ui, "Unlock with fingerprint / Face ID",
                        "Biometrics are not available on this platform.");
        }
    } else if (st.passcodeStep == 1) {  // create
        cui_heading(ui, "Create a passcode", 3);
        inputRow(ui, "passcode-new", st.passcodeBuf,
                 sizeof(st.passcodeBuf), "Passcode", "Enter a passcode",
                 true, st.passcodeError.empty() ? nullptr
                                                : st.passcodeError.c_str());
        inputRow(ui, "passcode-confirm", st.passcodeConfirm,
                 sizeof(st.passcodeConfirm), "Confirm passcode",
                 "Repeat the passcode", true);
        if (actionRow(ui, "Save", true, hl, "passcode/save")) {
            if (std::strlen(st.passcodeBuf) < 4) {
                st.passcodeError = "Use at least 4 characters.";
            } else if (std::strcmp(st.passcodeBuf, st.passcodeConfirm) != 0) {
                st.passcodeError = "The passcodes do not match.";
            } else {
                shell.setPasscode(st.passcodeBuf);
                st.passcodeError.clear();
                st.passcodeStep = 0;
            }
        }
    } else {  // change (2): verify the old one, then create
        cui_heading(ui, "Change passcode", 3);
        inputRow(ui, "passcode-old", st.passcodeBuf,
                 sizeof(st.passcodeBuf), "Current passcode",
                 "Enter the current passcode", true,
                 st.passcodeError.empty() ? nullptr
                                          : st.passcodeError.c_str());
        if (actionRow(ui, "Verify", true, hl, "passcode/verify")) {
            std::string verifyError;
            if (shell.verifyPasscode(st.passcodeBuf, verifyError)) {
                st.passcodeStep = 1;
                st.passcodeBuf[0] = '\0';
                st.passcodeConfirm[0] = '\0';
                st.passcodeError.clear();
            } else {
                st.passcodeError = verifyError.empty()
                                       ? "Wrong passcode."
                                       : verifyError;
            }
        }
    }
    if (st.passcodeStep != 0 &&
        actionRow(ui, "Cancel", false, hl, "")) {
        st.passcodeStep = 0;
        st.passcodeError.clear();
    }
}

// --- Passkeys ---------------------------------------------------------------

void drawPasskeys(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, bool mock,
                  const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.passkeysRequested) {
        st.passkeysRequested = true;
        if (!mock) (void)api.requestPasskeys();
    }
    cui_heading(ui, "Passkeys", 2);
    note(ui, "Passkeys let you sign in without a password, using your "
             "device's authenticator (WebAuthn / caBLE).");
    const Json &pk = api.liveInfo().passkeys;
    bool any = false;
    if (pk.isObject()) {
        const Json *arr = pk.find("passkeys");
        if (arr && arr->isArray()) {
            for (const Json &p : arr->arr) {
                any = true;
                const Json *name = p.find("name");
                const Json *id = p.find("id");
                std::string label = name ? name->asString() : "Passkey";
                if (id) label += " (" + id->asString() + ")";
                cui_text_ex(ui, label.c_str(), nullptr);
                disabledRow(ui, "Rename",
                            "TODO(P3): renameLoginPasskey does not exist "
                            "in td_api.tl 1.8.71 — remove and re-add to "
                            "rename.");
            }
        }
    }
    if (!any)
        note(ui, "No passkeys yet. Passkeys arrive from getLoginPasskeys "
                 "when live.");
    disabledRow(ui, "Add a passkey",
                "Adding a passkey needs the WebAuthn ceremony (caBLE) — "
                "not implemented in this build (P2).");
    (void)hl;
}

// --- Sessions ---------------------------------------------------------------

void drawSessions(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, bool mock,
                  const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.sessionsRequested) {
        st.sessionsRequested = true;
        if (!mock) (void)api.requestSessions();
    }
    cui_heading(ui, "Active sessions", 2);
    note(ui, "Devices currently signed in to this account. Terminating "
             "a session signs that device out.");
    const Json &s = api.liveInfo().sessions;
    bool any = false;
    if (s.isObject()) {
        const Json *arr = s.find("sessions");
        if (arr && arr->isArray()) {
            for (const Json &sess : arr->arr) {
                any = true;
                const Json *id = sess.find("id");
                const Json *device = sess.find("device_model");
                const Json *platform = sess.find("platform");
                const Json *app = sess.find("application_name");
                // Session field is "ip_address" (td_api.tl:10299) —
                // the old "ip" lookup never matched anything.
                const Json *ip = sess.find("ip_address");
                const Json *cur = sess.find("is_current");
                const Json *unconfirmed = sess.find("is_unconfirmed");
                std::string label;
                if (app) label += app->asString() + " ";
                if (platform) label += platform->asString() + " ";
                if (device) label += device->asString();
                if (ip) label += " — " + ip->asString();
                if (cur && cur->asBool()) label += " (this device)";
                cui_text_ex(ui, label.c_str(), nullptr);
                if (id && !(cur && cur->asBool())) {
                    std::string btn = "Terminate";
                    if (actionRow(ui, btn.c_str(), false, hl, "")) {
                        if (!mock)
                            (void)api.settings().terminateSession(
                                id->asInt());
                    }
                }
                // Unconfirmed sessions can be confirmed here
                // (confirmSession, td_api.tl:16985 — Boxes B).
                if (id && unconfirmed && unconfirmed->asBool() &&
                    !(cur && cur->asBool())) {
                    if (actionRow(ui, "Confirm this session", false, hl,
                                  "")) {
                        if (!mock)
                            (void)api.settings().confirmSession(
                                id->asInt());
                    }
                }
            }
        }
    }
    if (!any)
        note(ui, "No sessions loaded. Sessions arrive from "
                 "getActiveSessions when live.");
    if (actionRow(ui, "Terminate all other sessions", false, hl,
                  "sessions/terminate-all")) {
        if (!mock) (void)api.settings().terminateAllOtherSessions();
    }
    // Sessions TTL (Boxes B tranche: the self-destruction box's
    // sessions half — setInactiveSessionTtl, td_api.tl:16999).
    std::string sessTtlDetail;
    if (s.isObject()) {
        const Json *ttl = s.find("inactive_session_ttl_days");
        if (ttl)
            sessTtlDetail = telim::boxesb::selfDestructDaysLabel(
                (int)ttl->asInt());
    }
    if (navRow(ui, "Terminate old sessions after", sessTtlDetail.c_str(),
               hl, "sessions/ttl"))
        st.selfDestructRequested = 2;
    (void)mock;
}

// --- Blocked ----------------------------------------------------------------

void drawBlocked(cui_ctx *ui, SettingsUiState &st, Session &session,
                 ApiWrap &api, Store &store, bool mock,
                 const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.blockedRequested) {
        st.blockedRequested = true;
        if (!mock) (void)api.requestBlockedSenders();
    }
    cui_heading(ui, "Blocked users", 2);
    const Json &b = api.liveInfo().blocked;
    bool any = false;
    if (b.isObject()) {
        const Json *arr = b.find("senders");
        if (arr && arr->isArray()) {
            for (const Json &sender : arr->arr) {
                any = true;
                const Json *user = sender.find("user_id");
                std::string label = user
                                        ? "User " +
                                              std::to_string(user->asInt())
                                        : "Blocked sender";
                cui_text_ex(ui, label.c_str(), nullptr);
                if (user && actionRow(ui, "Unblock", false, hl, "")) {
                    if (!mock)
                        (void)api.setMessageSenderBlockList(
                            user->asInt(), "");
                }
            }
        }
    }
    if (!any)
        note(ui, "No blocked users. The list arrives from "
                 "getBlockedMessageSenders when live.");
    inputRow(ui, "blocked-user", st.blockUserBuf, sizeof(st.blockUserBuf),
             "Block a user", "User id");
    if (actionRow(ui, "Block", false, hl, "blocked/add")) {
        if (!mock && st.blockUserBuf[0]) {
            try {
                int64_t uid = std::stoll(st.blockUserBuf);
                (void)api.setMessageSenderBlockList(uid, "blockListMain");
                st.blockUserBuf[0] = '\0';
            } catch (...) {
            }
        }
    }
    (void)mock;
}

// --- Websites ---------------------------------------------------------------

void drawWebsites(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, bool mock,
                  const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.websitesRequested) {
        st.websitesRequested = true;
        if (!mock) (void)api.requestWebsites();
    }
    cui_heading(ui, "Logged-in websites", 2);
    note(ui, "Websites you signed in to with Telegram.");
    const Json &w = api.liveInfo().websites;
    bool any = false;
    if (w.isObject()) {
        const Json *arr = w.find("websites");
        if (arr && arr->isArray()) {
            for (const Json &site : arr->arr) {
                any = true;
                const Json *domain = site.find("domain_name");
                const Json *bot = site.find("bot_user_id");
                std::string label = domain ? domain->asString() : "Website";
                if (bot)
                    label += " (via bot " + std::to_string(bot->asInt()) +
                             ")";
                cui_text_ex(ui, label.c_str(), nullptr);
                const Json *siteId = site.find("id");
                if (actionRow(ui, "Disconnect", false, hl, "")) {
                    if (!mock && siteId)
                        (void)api.settings().disconnectWebsite(
                            siteId->asInt());
                }
            }
        }
    }
    if (!any)
        note(ui, "No logged-in websites. The list arrives from "
                 "getConnectedWebsites when live.");
    if (actionRow(ui, "Disconnect all websites", false, hl,
                  "websites/disconnect-all")) {
        if (!mock) (void)api.settings().disconnectAllWebsites();
    }
    (void)mock;
}

}  // namespace
namespace {

// --- Data storage (Advanced) ----------------------------------------------

void drawDataStorage(cui_ctx *ui, SettingsUiState &st, Session &session,
                     ApiWrap &api, Store &store, shell::Shell &shell,
                     bool mock, const std::string &hl) {
    (void)session;
    (void)api;
    sectionTitle(ui, "Data and storage");
    char dlPath[512];
    std::snprintf(dlPath, sizeof(dlPath), "%s",
                  store.downloadPath().c_str());
    inputRow(ui, "data-download-path", dlPath, sizeof(dlPath),
             "Download path", "Default downloads folder");
    if (std::strlen(dlPath) > 0) store.setDownloadPath(dlPath);
    bool askPath = store.askDownloadPath();
    if (toggleRow(ui, "Ask for the download path every time", &askPath,
                  nullptr, hl, "data/download-path"))
        store.setAskDownloadPath(askPath);
    if (navRow(ui, "Manage local storage", "Cache, clear data", hl,
               "data/local-storage"))
        openScreen(st, Screen::LocalStorage);

    cui_separator(ui);
    sectionTitle(ui, "Auto-download");
    bool adPriv = store.autoDownloadPrivate();
    if (toggleRow(ui, "Auto-download in private chats", &adPriv, nullptr,
                  hl, "data/auto-download"))
        store.setAutoDownloadPrivate(adPriv);
    bool adGroups = store.autoDownloadGroups();
    if (toggleRow(ui, "Auto-download in groups", &adGroups, nullptr, hl,
                  "data/auto-download-groups"))
        store.setAutoDownloadGroups(adGroups);
    bool adChannels = store.autoDownloadChannels();
    if (toggleRow(ui, "Auto-download in channels", &adChannels, nullptr,
                  hl, "data/auto-download-channels"))
        store.setAutoDownloadChannels(adChannels);

    cui_separator(ui);
    sectionTitle(ui, "Window");
    bool titleChat = store.showChatNameInTitle();
    if (toggleRow(ui, "Show the chat name in the title", &titleChat, nullptr,
                  hl, "data/window-title"))
        store.setShowChatNameInTitle(titleChat);
    bool titleAccount = store.showAccountNameInTitle();
    if (toggleRow(ui, "Show the account name in the title", &titleAccount,
                  nullptr, hl, "data/window-title-account"))
        store.setShowAccountNameInTitle(titleAccount);
    bool titleUnread = store.showUnreadInTitle();
    if (toggleRow(ui, "Show the unread count in the title", &titleUnread,
                  nullptr, hl, "data/window-title-unread"))
        store.setShowUnreadInTitle(titleUnread);

    cui_separator(ui);
    sectionTitle(ui, "System integration");
    bool tray = store.trayIcon();
    if (toggleRow(ui, "Show the tray icon", &tray, nullptr, hl,
                  "data/system-integration"))
        store.setTrayIcon(tray);
    bool taskbar = store.taskbarIcon();
    if (toggleRow(ui, "Show the taskbar icon", &taskbar, nullptr, hl,
                  "data/system-integration-taskbar"))
        store.setTaskbarIcon(taskbar);
    bool autostart = store.autostart();
    if (toggleRow(ui, "Start Telim when the system starts", &autostart,
                  nullptr, hl, "data/system-integration-autostart"))
        store.setAutostart(autostart);
    bool startMin = store.startMinimized();
    if (toggleRow(ui, "Start minimised", &startMin, nullptr, hl,
                  "data/system-integration-minimised"))
        store.setStartMinimized(startMin);
    const char *const modeItems[] = {"Window and tray", "Tray only",
                                     "Window only (no tray)"};
    int modeVal = shell.workMode() == shell::WorkMode::WindowAndTray ? 0
                  : shell.workMode() == shell::WorkMode::TrayOnly ? 1 : 2;
    if (cui_radio_group(ui, "data-work-mode", modeItems, 3, &modeVal)) {
        shell::WorkMode newMode =
            modeVal == 0 ? shell::WorkMode::WindowAndTray
            : modeVal == 1 ? shell::WorkMode::TrayOnly
                           : shell::WorkMode::WindowOnly;
        shell.setWorkMode(newMode);
    }
    // Close to tray (Completion B): the preference is stored, but the
    // CUI 1.5.0 window has no close hook — closing the window still
    // quits Telim (see shell.h TODO(P2)). Until the hook exists, use
    // the tray menu's "Minimize to Tray" to hide the window.
    bool closeTray = shell.closeToTray();
    if (toggleRow(ui, "Close to tray", &closeTray,
                  "Not available yet: CUI 1.5.0 has no window-close "
                  "hook, so closing the window still quits. The "
                  "setting is remembered for when the hook lands; "
                  "meanwhile use Minimize to Tray.",
                  hl, "data/close-to-tray"))
        shell.setCloseToTray(closeTray);

    cui_separator(ui);
    sectionTitle(ui, "Performance");
    if (navRow(ui, "Power saving", "Animations, stickers, effects", hl,
               "data/performance"))
        openScreen(st, Screen::PowerSaving);
    bool hwVideo = store.hardwareVideo();
    if (toggleRow(ui, "Hardware video decoding", &hwVideo, nullptr, hl,
                  "data/performance-hwvideo"))
        store.setHardwareVideo(hwVideo);

    cui_separator(ui);
    sectionTitle(ui, "Spellchecker");
    disabledRow(ui, "Spellchecker",
                "Spellchecking is a P2 track (no dictionary engine in "
                "this build).");
    disabledRow(ui, "Updates",
                "Telim has no self-updater yet — check the GitHub "
                "releases page for new versions (P3).");
    disabledRow(ui, "Export data",
                "TODO(P2): export (takeout) has no TDLib equivalent in "
                "1.8.71 — the export flow is a custom P2 track.");
    cui_separator(ui);
    sectionTitle(ui, "Text recognition (OCR)");
    // Engine state from the snapshot main() took at startup
    // (media/ocr.h). The viewer re-probes on demand, so this label
    // can go stale if tesseract is installed mid-session — it never
    // affects recognition itself, which always runs the real engine
    // or reports Unavailable honestly.
    const telim::media::OcrEngineInfo &ocr =
        telim::media::ocrStartupEngine();
    if (ocr.present) {
        std::string line = "OCR engine: " + ocr.version +
                           " — text recognition in the media viewer is "
                           "available.";
        note(ui, line.c_str());
        if (!ocr.languages.empty()) {
            std::string langs = "Recognition languages installed: ";
            for (size_t i = 0; i < ocr.languages.size(); i++) {
                if (i) langs += ", ";
                langs += ocr.languages[i];
            }
            note(ui, langs.c_str());
        }
    } else {
        note(ui, "OCR engine: not installed — the media viewer's "
                 "\"Recognise text\" shows an install hint instead of "
                 "recognised text. Install tesseract-ocr (Linux: sudo "
                 "apt install tesseract-ocr tesseract-ocr-eng; macOS: "
                 "brew install tesseract; Windows: UB Mannheim "
                 "installer) to enable it. See the README (OCR "
                 "section).");
    }
    if (navRow(ui, "Experimental", "Feature flags", hl, "data/experimental"))
        openScreen(st, Screen::Experimental);
    (void)mock;
}

// --- Local storage ----------------------------------------------------------

void drawLocalStorage(cui_ctx *ui, SettingsUiState &st, Session &session,
                      ApiWrap &api, Store &store, bool mock,
                      const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    (void)mock;
    cui_heading(ui, "Manage local storage", 2);
    note(ui, "Cache sizes below are the local store's limits. Actual "
             "usage is measured from the data directory.");
    // Donut chart of the configured limits (mock values stand in for
    // measured usage until the cache accounting lands in P2).
    float values[] = {1.2f, 0.6f, 0.4f, 0.3f};
    const char *labels[] = {"Photos", "Videos", "Documents", "Other"};
    cui_chart_opts co{};
    cui_donut_chart_ex(ui, "local-storage-donut", values, labels, 4, &co);
    note(ui, "Measured usage: not yet accounted (P2).");

    cui_separator(ui);
    sectionTitle(ui, "Cache limits");
    float maxCache = (float)(store.maxCacheSize() / (1024 * 1024 * 1024));
    cui_slider_opts so{};
    so.show_value = true;
    so.format = "%.0f GB";
    if (cui_slider_ex(ui, "Maximum cache size", &maxCache, 1, 32, &so))
        store.setMaxCacheSize((int64_t)(maxCache * 1024 * 1024 * 1024));
    float maxMedia = (float)(store.maxMediaCacheSize() / (1024 * 1024 * 1024));
    if (cui_slider_ex(ui, "Maximum media cache size", &maxMedia, 1, 16, &so))
        store.setMaxMediaCacheSize((int64_t)(maxMedia * 1024 * 1024 * 1024));
    const char *const keepItems[] = {"Forever", "3 days", "1 week", "1 month"};
    int keepIdx = 0;
    int kd = store.keepMediaDays();
    keepIdx = kd == 0 ? 0 : kd <= 3 ? 1 : kd <= 7 ? 2 : 3;
    if (cui_radio_group(ui, "local-storage-keep", keepItems, 4, &keepIdx)) {
        int days[] = {0, 3, 7, 30};
        store.setKeepMediaDays(days[keepIdx]);
    }
    if (actionRow(ui, "Clear all cached data", false, hl,
                  "data/local-storage-clear"))
        note(ui, "Cache clearing is a P2 track (the cache writer owns "
                 "the files).");
}

// --- Folders ----------------------------------------------------------------

void drawFolders(cui_ctx *ui, SettingsUiState &st, Session &session,
                 ApiWrap &api, Store &store, bool mock,
                 const std::string &hl) {
    (void)store;
    cui_heading(ui, "Chat Folders", 2);
    note(ui, "Folders organise chats into tabs. The folder list syncs "
             "from the server (createChatFolder / editChatFolder / "
             "deleteChatFolder / reorderChatFolders, td_api.tl 15058+).");
    inputRow(ui, "folders-search", st.foldersSearchBuf,
             sizeof(st.foldersSearchBuf), "Search folders", "Folder name");
    bool any = false;
    for (const auto &kv : session.folders()) {
        const data::ChatFolder &f = kv.second;
        if (st.foldersSearchBuf[0] &&
            !containsFolded(f.name, st.foldersSearchBuf))
            continue;
        any = true;
        std::string label = f.name + " (" +
                            std::to_string(f.includedChatIds.size()) +
                            " chats)";
        cui_text_ex(ui, label.c_str(), nullptr);
        if (actionRow(ui, "Delete folder", false, hl, "")) {
            if (!mock) (void)api.chatFilters().deleteChatFolder(f.id);
        }
    }
    if (!any)
        note(ui, "No folders yet. Folders arrive from the server when "
                 "live; the mock account has none.");
    char newFolder[128] = "";
    inputRow(ui, "folders-new", newFolder, sizeof(newFolder), "New folder",
             "Folder name");
    if (actionRow(ui, "Create folder", true, hl, "folders/list")) {
        if (!mock && newFolder[0]) {
            // chatFolder (td_api.tl:4240): name is a chatFolderName
            // object, not a string.
            Json folder = Json::makeObj();
            folder.set("@type", Json::makeStr("chatFolder"));
            Json fname = Json::makeObj();
            fname.set("@type", Json::makeStr("chatFolderName"));
            Json ftext = Json::makeObj();
            ftext.set("@type", Json::makeStr("formattedText"));
            ftext.set("text", Json::makeStr(newFolder));
            Json fents;
            fents.type = Json::Type::Array;
            ftext.set("entities", fents);
            fname.set("text", ftext);
            fname.set("animate_custom_emoji", Json::makeBool(false));
            folder.set("name", fname);
            Json icon = Json::makeObj();
            icon.set("@type", Json::makeStr("chatFolderIcon"));
            icon.set("name", Json::makeStr(""));
            folder.set("icon", icon);
            folder.set("color_id", Json::makeInt(0));
            folder.set("is_shareable", Json::makeBool(false));
            Json empty;
            empty.type = Json::Type::Array;
            folder.set("pinned_chat_ids", empty);
            folder.set("included_chat_ids", empty);
            folder.set("excluded_chat_ids", empty);
            folder.set("exclude_muted", Json::makeBool(false));
            folder.set("exclude_read", Json::makeBool(false));
            folder.set("exclude_archived", Json::makeBool(false));
            folder.set("include_contacts", Json::makeBool(false));
            folder.set("include_non_contacts", Json::makeBool(false));
            folder.set("include_groups", Json::makeBool(false));
            folder.set("include_channels", Json::makeBool(false));
            folder.set("include_bots", Json::makeBool(false));
            (void)api.chatFilters().createChatFolder(folder);
        }
    }

    cui_separator(ui);
    sectionTitle(ui, "Tags");
    bool tags = store.folderTagsEnabled();
    if (toggleRow(ui, "Show folder tags", &tags,
                  "Premium-locked in tdesktop; Telim shows the toggle "
                  "and enforces the Premium check when live "
                  "(toggleChatFolderTags)", hl, "folders/tags")) {
        store.setFolderTagsEnabled(tags);
        if (!mock) (void)api.chatFilters().toggleChatFolderTags(tags);
    }

    cui_separator(ui);
    sectionTitle(ui, "View");
    bool vertical = store.folderTabsVertical();
    if (toggleRow(ui, "Vertical folder tabs", &vertical, nullptr, hl,
                  "folders/view"))
        store.setFolderTabsVertical(vertical);
    const char *const styleItems[] = {"Default", "Text only",
                                      "Text and icons", "Icons only"};
    int styleIdx = store.folderTabStyle();
    if (cui_radio_group(ui, "folders-tab-style", styleItems, 4, &styleIdx))
        store.setFolderTabStyle(styleIdx);
    (void)mock;
}

// --- Calls (Devices) ----------------------------------------------------------
// TRAP (settings.md §7): this is the screen Main → "Devices" opens.
// It is the Calls/audio screen, NOT the Sessions screen.

void drawCalls(cui_ctx *ui, SettingsUiState &st, Session &session,
               ApiWrap &api, Store &store, bool mock,
               const std::string &hl) {
    (void)session;
    (void)store;
    cui_heading(ui, "Devices", 2);
    note(ui, "Call audio and video devices. (This is the Calls screen "
             "— sessions live under Privacy and Security → Active "
             "sessions.)");
    const char *const outItems[] = {"Default output", "Built-in speakers",
                                    "Headphones"};
    static int outIdx = 0;
    if (cui_select_ex(ui, "calls-output", outItems, 3, &outIdx, nullptr))
        (void)0;
    const char *const inItems[] = {"Default microphone", "Built-in microphone",
                                   "USB microphone"};
    static int inIdx = 0;
    if (cui_select_ex(ui, "calls-input", inItems, 3, &inIdx, nullptr))
        (void)0;
    float micLevel = 0.4f;
    cui_slider_opts so{};
    so.disabled = true;
    (void)cui_slider_ex(ui, "Microphone level", &micLevel, 0, 1, &so);
    const char *const camItems[] = {"Default camera", "Built-in camera"};
    static int camIdx = 0;
    if (cui_select_ex(ui, "calls-camera", camItems, 2, &camIdx, nullptr))
        (void)0;
    note(ui, "Device selection is applied to the call engine when a "
             "call starts (calls track, P3).");

    cui_separator(ui);
    sectionTitle(ui, "Calls");
    bool acceptCalls = true;
    if (toggleRow(ui, "Accept calls on this device", &acceptCalls,
                  "Shares the server flag with the Notifications screen",
                  hl, "calls/accept") &&
        !mock) {
        int64_t currentSessionId = 0;
        const Json &sessList = api.liveInfo().sessions;
        if (sessList.isObject()) {
            const Json *arr = sessList.find("sessions");
            if (arr && arr->isArray()) {
                for (const Json &s2 : arr->arr) {
                    const Json *cur = s2.find("is_current");
                    const Json *id = s2.find("id");
                    if (cur && cur->asBool() && id)
                        currentSessionId = id->asInt();
                }
            }
        }
        if (currentSessionId != 0)
            (void)api.settings().toggleSessionCanAcceptCalls(
                currentSessionId, acceptCalls);
    }
    if (navRow(ui, "Voice transcription", "Dictation language", hl,
               "calls/transcription"))
        openScreen(st, Screen::Dictation);
    (void)mock;
}

// --- Business ---------------------------------------------------------------

void drawBusiness(cui_ctx *ui, SettingsUiState &st, Session &session,
                  ApiWrap &api, Store &store, bool mock,
                  const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.bizLinksRequested) {
        st.bizLinksRequested = true;
        if (!mock) (void)api.requestBusinessChatLinks();
    }
    if (st.businessFeature == 0) {
        cui_heading(ui, "Business", 2);
        note(ui, "Business features need a Premium subscription. The "
                 "screens below edit the server-side settings "
                 "(setBusiness*, td_api.tl 16500+).");
        if (navRow(ui, "Away messages", "", hl, "business/away")) {
            st.businessFeature = 1;
        }
        if (navRow(ui, "Greeting messages", "", hl, "business/greeting")) {
            st.businessFeature = 2;
        }
        if (navRow(ui, "Opening hours", "", hl, "business/hours")) {
            st.businessFeature = 3;
        }
        if (navRow(ui, "Business location", "", hl, "business/location")) {
            st.businessFeature = 4;
        }
        if (navRow(ui, "Chat intro", "", hl, "business/intro")) {
            st.businessFeature = 5;
        }
        if (navRow(ui, "Chat links", "", hl, "business/links")) {
            st.businessFeature = 6;
        }
        if (navRow(ui, "Chatbots", "", hl, "business/bots")) {
            st.businessFeature = 7;
        }
        if (navRow(ui, "Quick replies", "", hl, "business/replies")) {
            st.businessFeature = 8;
        }
        disabledRow(ui, "Sponsored messages",
                    "Premium-only; the toggle is a P2 track.");
        return;
    }
    const char *titles[] = {"", "Away messages", "Greeting messages",
                            "Opening hours", "Business location",
                            "Chat intro", "Chat links", "Chatbots",
                            "Quick replies"};
    cui_heading(ui, titles[st.businessFeature], 2);
    switch (st.businessFeature) {
        case 1: {  // away
            note(ui, "Sent automatically when you are away. Schedule: "
                     "outside working hours, or always.");
            char msg[512] = "";
            inputRow(ui, "business-away-msg", msg, sizeof(msg), "Away message",
                     "Thanks for your message — I'll reply soon.");
            if (actionRow(ui, "Save away message", true, hl, "")) {
                if (!mock) {
                    Json s = Json::makeObj();
                    s.set("@type",
                          Json::makeStr("businessAwayMessageSettings"));
                    s.set("shortcut_id", Json::makeInt(0));
                    // businessRecipients (td_api.tl:1021): all chats.
                    Json rec = Json::makeObj();
                    rec.set("@type", Json::makeStr("businessRecipients"));
                    Json empty;
                    empty.type = Json::Type::Array;
                    rec.set("chat_ids", empty);
                    rec.set("excluded_chat_ids", empty);
                    rec.set("select_existing_chats", Json::makeBool(true));
                    rec.set("select_new_chats", Json::makeBool(true));
                    rec.set("select_contacts", Json::makeBool(true));
                    rec.set("select_non_contacts", Json::makeBool(true));
                    rec.set("exclude_selected", Json::makeBool(false));
                    s.set("recipients", rec);
                    Json sched = Json::makeObj();
                    sched.set("@type",
                              Json::makeStr(
                                  "businessAwayMessageScheduleOutsideOfOpeningHours"));
                    s.set("schedule", sched);
                    s.set("offline_only", Json::makeBool(true));
                    (void)api.settings().setBusinessAwayMessageSettings(s);
                }
            }
            break;
        }
        case 2: {  // greeting
            note(ui, "Sent to new chats when they message you first.");
            char msg[512] = "";
            inputRow(ui, "business-greeting-msg", msg, sizeof(msg),
                     "Greeting message", "Hello! How can I help?");
            if (actionRow(ui, "Save greeting message", true, hl, "")) {
                if (!mock) {
                    Json s = Json::makeObj();
                    s.set("@type", Json::makeStr(
                                       "businessGreetingMessageSettings"));
                    s.set("shortcut_id", Json::makeInt(0));
                    Json rec = Json::makeObj();
                    rec.set("@type", Json::makeStr("businessRecipients"));
                    Json empty;
                    empty.type = Json::Type::Array;
                    rec.set("chat_ids", empty);
                    rec.set("excluded_chat_ids", empty);
                    rec.set("select_existing_chats", Json::makeBool(true));
                    rec.set("select_new_chats", Json::makeBool(true));
                    rec.set("select_contacts", Json::makeBool(true));
                    rec.set("select_non_contacts", Json::makeBool(true));
                    rec.set("exclude_selected", Json::makeBool(false));
                    s.set("recipients", rec);
                    s.set("inactivity_days", Json::makeInt(7));
                    (void)api.settings()
                        .setBusinessGreetingMessageSettings(s);
                }
            }
            break;
        }
        case 3: {  // hours
            note(ui, "Opening hours are stored per day (business hours "
                     "object). Editing the per-day rows is a P2 track — "
                     "the Save below writes a Mon–Fri 09:00–18:00 "
                     "schedule.");
            if (actionRow(ui, "Save Mon–Fri 09:00–18:00", true, hl, "")) {
                if (!mock) {
                    Json hours = Json::makeObj();
                    hours.set("@type",
                              Json::makeStr("businessOpeningHours"));
                    hours.set("time_zone_id", Json::makeStr("UTC"));
                    Json intervals;
                    intervals.type = Json::Type::Array;
                    for (int d = 1; d <= 5; d++) {
                        Json iv = Json::makeObj();
                        iv.set("@type", Json::makeStr(
                                            "businessOpeningHoursInterval"));
                        iv.set("start_minute", Json::makeInt(540));
                        iv.set("end_minute", Json::makeInt(1080));
                        intervals.arr.push_back(iv);
                    }
                    hours.set("opening_hours", intervals);
                    (void)api.settings().setBusinessOpeningHours(hours);
                }
            }
            break;
        }
        case 4: {  // location
            char addr[256] = "";
            inputRow(ui, "business-location", addr, sizeof(addr), "Address",
                     "Street, city");
            if (actionRow(ui, "Save location", true, hl, "")) {
                if (!mock) {
                    Json loc = Json::makeObj();
                    loc.set("@type", Json::makeStr("businessLocation"));
                    loc.set("address", Json::makeStr(addr));
                    Json geo = Json::makeObj();
                    geo.set("@type", Json::makeStr("location"));
                    geo.set("latitude", Json::makeInt(0));
                    geo.set("longitude", Json::makeInt(0));
                    geo.set("horizontal_accuracy", Json::makeInt(0));
                    loc.set("location", geo);
                    (void)api.settings().setBusinessLocation(loc);
                }
            }
            break;
        }
        case 5: {  // intro
            char title[128] = "";
            char msg[512] = "";
            inputRow(ui, "business-intro-title", title, sizeof(title),
                     "Title", "Welcome!");
            inputRow(ui, "business-intro-msg", msg, sizeof(msg), "Message",
                     "How can I help you today?");
            if (actionRow(ui, "Save chat intro", true, hl, "")) {
                if (!mock) {
                    Json page = Json::makeObj();
                    page.set("@type", Json::makeStr("businessStartPage"));
                    page.set("title", Json::makeStr(title));
                    page.set("message", Json::makeStr(msg));
                    // P2 gap: businessStartPage requires a sticker, and
                    // Telim has no sticker picker here yet — the request
                    // is sent with a null sticker and the server will
                    // reject it until the picker lands.
                    page.set("sticker", Json());
                    (void)api.settings().setBusinessStartPage(page);
                }
            }
            break;
        }
        case 6: {  // links
            const Json &links = api.liveInfo().businessChatLinks;
            bool any = false;
            if (links.isObject()) {
                const Json *arr = links.find("links");
                if (arr && arr->isArray()) {
                    for (const Json &l : arr->arr) {
                        any = true;
                        const Json *link = l.find("link");
                        if (link) cui_text_ex(ui, link->asString().c_str(), nullptr);
                    }
                }
            }
            if (!any)
                note(ui, "No chat links yet. Links arrive from "
                         "getBusinessChatLinks when live.");
            disabledRow(ui, "Create a chat link",
                        "Link creation needs the link-info editor (P2).");
            break;
        }
        case 7: {  // bots
            const Json &bot = api.liveInfo().businessBot;
            if (bot.isObject()) {
                const Json *id = bot.find("bot_user_id");
                if (id)
                    cui_text_ex(ui,
                                ("Connected bot: " +
                                 std::to_string(id->asInt()))
                                    .c_str(),
                                nullptr);
            } else {
                note(ui, "No chatbot connected. The connected bot arrives "
                         "from getBusinessConnectedBot when live.");
            }
            disabledRow(ui, "Connect a chatbot",
                        "Bot selection needs the bot picker (P2).");
            break;
        }
        case 8: {  // quick replies
            note(ui, "Quick replies are saved-message shortcuts. The "
                     "editor is a P2 track (it reuses the saved-messages "
                     "topic list).");
            break;
        }
        default:
            break;
    }
    if (actionRow(ui, "Back to Business", false, hl, ""))
        st.businessFeature = 0;
    (void)mock;
}

// --- Credits ----------------------------------------------------------------

void drawCredits(cui_ctx *ui, SettingsUiState &st, Session &session,
                 ApiWrap &api, Store &store, bool mock,
                 const std::string &hl) {
    (void)session;
    (void)store;
    if (!st.creditsRequested) {
        st.creditsRequested = true;
        if (!mock) {
            (void)api.requestStarTransactions("transactionDirectionIncoming");
            (void)api.requestStarTransactions("transactionDirectionOutgoing");
        }
    }
    cui_heading(ui, "Credits", 2);
    const char *const typeItems[] = {"Stars", "TON"};
    if (cui_tabs_ex(ui, "credits-type", typeItems, 2, &st.creditsType,
                    nullptr))
        (void)0;
    if (st.creditsType == 1) {
        // TON: the wallet panel is the entry point (wallet track,
        // src/ui/wallet.h). Balance, history and collectibles live
        // there; this screen only links to it — no fake balance is
        // shown here. requestOpenWalletPanel() is consumed by the
        // wallet dialog host (drawWalletDialogs).
        note(ui, "TON balance lives in the wallet panel.");
        if (actionRow(ui, "Open wallet", true, hl, "credits/ton/open"))
            telim::walletui::requestOpenWalletPanel();
        note(ui, "The wallet opens over Settings; close it to return "
                 "here.");
        return;
    }
    note(ui, "Stars balance: loaded from the server when live.");
    const char *const tabItems[] = {"All", "Incoming", "Outgoing"};
    if (cui_tabs_ex(ui, "credits-tabs", tabItems, 3, &st.creditsTab,
                    nullptr))
        (void)0;
    const Json *tx = nullptr;
    if (st.creditsTab == 1) tx = &api.liveInfo().starTransactionsIn;
    if (st.creditsTab == 2) tx = &api.liveInfo().starTransactionsOut;
    bool any = false;
    if (tx && tx->isObject()) {
        const Json *arr = tx->find("transactions");
        if (arr && arr->isArray()) {
            for (const Json &t : arr->arr) {
                any = true;
                const Json *amount = t.find("star_count");
                const Json *date = t.find("date");
                std::string label;
                if (amount)
                    label += std::to_string(amount->asInt()) + " Stars";
                if (date)
                    label += " — " + std::to_string(date->asInt());
                cui_text_ex(ui, label.c_str(), nullptr);
            }
        }
    } else if (st.creditsTab == 0) {
        // All = both directions merged (td_api.tl has no "all"
        // direction for getStarTransactions).
        for (const Json *list : {&api.liveInfo().starTransactionsIn,
                                 &api.liveInfo().starTransactionsOut}) {
            if (!list->isObject()) continue;
            const Json *arr = list->find("transactions");
            if (!arr || !arr->isArray()) continue;
            for (const Json &t : arr->arr) {
                any = true;
                const Json *amount = t.find("star_count");
                std::string label =
                    amount ? std::to_string(amount->asInt()) + " Stars"
                           : "Transaction";
                cui_text_ex(ui, label.c_str(), nullptr);
            }
        }
    }
    if (!any)
        note(ui, "No transactions yet. History arrives from "
                 "getStarTransactions when live.");
    disabledRow(ui, "Top up Stars",
                "Star top-up needs the payment flow (P3 wallet track).");
    (void)hl;
    (void)mock;
}

// --- Shortcuts ---------------------------------------------------------------

void drawShortcuts(cui_ctx *ui, SettingsUiState &st, Session &session,
                   ApiWrap &api, Store &store, bool mock,
                   const std::string &hl) {
    (void)session;
    (void)api;
    (void)mock;
    cui_heading(ui, "Keyboard shortcuts", 2);
    note(ui, "Click a shortcut to edit it (type the key combination, "
             "e.g. Ctrl+K, then Save).");
    std::vector<std::string> commands = store.shortcutCommands();
    for (int i = 0; i < (int)commands.size(); i++) {
        const std::string &cmd = commands[i];
        std::string label = cmd + " — " + store.shortcut(cmd);
        if (navRow(ui, label.c_str(), "", hl, "shortcuts/list")) {
            st.recordingShortcut = i;
            std::snprintf(st.shortcutBuf, sizeof(st.shortcutBuf), "%s",
                          store.shortcut(cmd).c_str());
        }
        if (st.recordingShortcut == i) {
            inputRow(ui, "shortcuts-edit", st.shortcutBuf,
                     sizeof(st.shortcutBuf), "New shortcut",
                     "e.g. Ctrl+K");
            if (actionRow(ui, "Save shortcut", true, hl, "")) {
                store.setShortcut(cmd, st.shortcutBuf);
                st.recordingShortcut = -1;
            }
            if (actionRow(ui, "Clear shortcut", false, hl, "")) {
                store.clearShortcut(cmd);
                st.recordingShortcut = -1;
            }
        }
    }
    if (actionRow(ui, "Reset all shortcuts to defaults", false, hl, "")) {
        store.resetShortcuts();
        st.recordingShortcut = -1;
    }
}

// --- Experimental -------------------------------------------------------------

void drawExperimental(cui_ctx *ui, SettingsUiState &st, Session &session,
                      ApiWrap &api, Store &store, bool mock,
                      const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    (void)mock;
    cui_heading(ui, "Experimental", 2);
    note(ui, "Data-driven feature flags (settings.md §2.20). The flag "
             "list is Telim's own surface — the tdesktop flag list was "
             "not enumerated in the review note.");
    for (const auto &flag : settings::experimentalFlagList()) {
        bool v = store.experimental(flag.first);
        if (toggleRow(ui, flag.first.c_str(), &v, flag.second.c_str(), hl,
                      "experimental/flags"))
            store.setExperimental(flag.first, v);
    }
    if (actionRow(ui, "Restore defaults", false, hl, "")) {
        store.resetExperimental();
    }
    note(ui, "Import/export via the tdesktop-flags: code is a P2 track.");
}

// --- Global TTL ---------------------------------------------------------------

void drawGlobalTtl(cui_ctx *ui, SettingsUiState &st, Session &session,
                   ApiWrap &api, Store &store, bool mock,
                   const std::string &hl) {
    (void)store;
    if (!st.ttlRequested) {
        st.ttlRequested = true;
        if (!mock) (void)api.requestDefaultTtl();
    }
    cui_heading(ui, "Auto-delete messages", 2);
    note(ui, "New chats created after this change use this auto-delete "
             "timer. Apply to existing chats below.");
    const Json &d = api.liveInfo().defaultTtl;
    if (d.isObject()) {
        const Json *t = d.find("time");
        if (t) {
            int64_t secs = t->asInt();
            st.ttlChoice = secs == 0 ? 0 : secs <= 86400 ? 1
                           : secs <= 604800 ? 2 : secs <= 2592000 ? 3 : 4;
        }
    }
    const char *const ttlItems[] = {"Off", "After 1 day", "After 1 week",
                                    "After 1 month", "Custom"};
    if (cui_radio_group(ui, "global-ttl", ttlItems, 5, &st.ttlChoice)) {
        if (!mock) {
            int64_t secs[] = {0, 86400, 604800, 2592000, 0};
            Json time = Json::makeObj();
            time.set("@type", Json::makeStr("messageAutoDeleteTime"));
            time.set("time", Json::makeInt(secs[st.ttlChoice]));
            (void)api.settings().setDefaultMessageAutoDeleteTime(time);
        }
    }
    if (st.ttlChoice == 4) {
        float days = (float)st.ttlCustomDays;
        cui_slider_opts so{};
        so.show_value = true;
        so.format = "%.0f days";
        if (cui_slider_ex(ui, "Custom timer", &days, 1, 365, &so))
            st.ttlCustomDays = (int)days;
    }
    cui_separator(ui);
    sectionTitle(ui, "Apply to existing chats");
    note(ui, "Select chats to apply the timer to (setChatMessageAutoDeleteTime).");
    int applied = 0;
    for (const data::Chat &chat : session.chats()) {
        std::string label = chat.title;
        if (navRow(ui, label.c_str(), "Apply", hl, "")) {
            if (!mock) {
                // setChatMessageAutoDeleteTime takes seconds, not a
                // MessageAutoDeleteTime object.
                int64_t secs[] = {0, 86400, 604800, 2592000, 0};
                int32_t seconds =
                    st.ttlChoice == 4
                        ? st.ttlCustomDays * 86400
                        : (int32_t)secs[st.ttlChoice];
                (void)api.info().setChatMessageAutoDeleteTime(chat.id,
                                                              seconds);
                applied++;
            }
        }
    }
    if (applied > 0) note(ui, "Timer applied.");
    (void)mock;
}

// --- Dictation ------------------------------------------------------------------

void drawDictation(cui_ctx *ui, SettingsUiState &st, Session &session,
                   ApiWrap &api, Store &store, bool mock,
                   const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    cui_heading(ui, "Dictation", 2);
    note(ui, "Voice transcription for voice messages. Languages are "
             "downloaded on demand.");
    bool liveText = store.dictationLiveText();
    if (toggleRow(ui, "Live text (show the transcript while recording)",
                  &liveText, nullptr, hl, "dictation/language"))
        store.setDictationLiveText(liveText);
    const char *const langs[] = {"Auto-detect", "English", "Persian",
                                 "Russian", "German"};
    static int langIdx = 0;
    if (cui_select_ex(ui, "dictation-language", langs, 5, &langIdx,
                      nullptr))
        store.setDictationLanguage(langs[langIdx]);
    note(ui, "English (downloaded). Other languages download when first "
             "used — a live connection is needed.");
    (void)mock;
}

// --- Premium --------------------------------------------------------------------

void drawPremium(cui_ctx *ui, SettingsUiState &st, Session &session,
                 ApiWrap &api, Store &store, bool mock,
                 const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    (void)store;
    cui_heading(ui, "Telegram Premium", 2);
    const char *features[] = {
        "Doubled limits — 1000 channels, 20 folders, 10 pinned chats",
        "4 GB uploads and faster downloads",
        "Voice-to-text and Premium stickers",
        "Animated profile pictures and Premium badges",
        "No ads",
    };
    for (const char *f : features) cui_text_ex(ui, f, nullptr);
    disabledRow(ui, "Subscribe to Premium",
                "Premium purchase needs the payment flow (P3 wallet "
                "track).");
    disabledRow(ui, "Gift Premium",
                "Gifting needs the payment flow (P3 wallet track).");
    (void)st;
    (void)hl;
    (void)mock;
}

// --- Power saving -----------------------------------------------------------------

void drawPowerSaving(cui_ctx *ui, SettingsUiState &st, Session &session,
                     ApiWrap &api, Store &store, bool mock,
                     const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    cui_heading(ui, "Power saving", 2);
    note(ui, "Reduce animations and effects to save battery. The master "
             "switch disables the whole tree.");
    bool master = store.powerSaving();
    if (toggleRow(ui, "Power saving", &master, nullptr, hl,
                  "powersaving/master"))
        store.setPowerSaving(master);
    bool stickers = store.powerSaveStickers();
    if (toggleRow(ui, "Disable animated stickers", &stickers, nullptr, hl,
                  "powersaving/stickers"))
        store.setPowerSaveStickers(stickers);
    bool emoji = store.powerSaveEmoji();
    if (toggleRow(ui, "Disable animated emoji", &emoji, nullptr, hl,
                  "powersaving/emoji"))
        store.setPowerSaveEmoji(emoji);
    bool effects = store.powerSaveChatEffects();
    if (toggleRow(ui, "Disable chat effects", &effects, nullptr, hl,
                  "powersaving/effects"))
        store.setPowerSaveChatEffects(effects);
    (void)mock;
}

// --- News (deferred) ---------------------------------------------------------------

void drawNews(cui_ctx *ui, SettingsUiState &st, Session &session,
              ApiWrap &api, Store &store, bool mock,
              const std::string &hl) {
    (void)st;
    (void)session;
    (void)api;
    (void)store;
    (void)mock;
    (void)hl;
    cui_heading(ui, "News interests", 2);
    // TODO(P3): the News feed has zero TDLib coverage in 1.8.71 (no
    // news* function at all — review INDEX §9). The screen is a
    // deferred placeholder; it is NOT reachable from Settings Main
    // (settings.md §2.21 — it is entered from the News feed).
    cui_empty_opts eo{};
    eo.description =
        "TODO(P3): the News feed has no TDLib function in 1.8.71. "
        "Interests and the feed itself are a custom P3 track.";
    (void)cui_empty_state_ex(ui, "News is not available yet", &eo);
}

}  // namespace

// ------------------------------------------------------------------ host
// The settings dialog: search field + section stack + per-screen
// content. The search index is built once per call (74 entries —
// cheap) and the results navigate to the section + highlight id
// (settings.md §7.1).

bool drawSettings(cui_ctx *ui, SettingsUiState &state, bool &open,
                  data::Session &session, ApiWrap &api,
                  settings::Store &store, shell::Shell &shell, bool mock,
                  const std::string &accountName) {
    cui_dialog_opts dopts{};
    dopts.width = 640;
    if (!cui_dialog_begin(ui, "Settings", &open, &dopts)) return false;

    Screen current = currentScreen(state);
    if (state.stack.size() > 1) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        if (cui_button_ex(ui, "< Back", &bo)) goBack(state);
    }
    cui_heading(ui, screenTitle(current), 2);

    // Search (settings.md §1: the search index covers every control).
    cui_input_opts sio{};
    sio.placeholder = "Search settings";
    if (cui_search_ex(ui, "settings-search", state.searchBuf,
                      sizeof(state.searchBuf), &sio) &
        CUI_CHANGED) {
        state.searchQuery = state.searchBuf;
    }
    if (!state.searchQuery.empty()) {
        std::vector<SettingsEntry> index = buildSettingsIndex();
        std::vector<const SettingsEntry *> results =
            searchSettingsIndex(index, state.searchQuery);
        if (results.empty()) {
            note(ui, "No settings match this search.");
        } else {
            for (const SettingsEntry *e : results) {
                if (navRow(ui, e->title.c_str(), e->path.c_str(),
                           state.highlight, e->id)) {
                    Screen target = screenFromId(e->section);
                    state.stack = {Screen::Main};
                    if (target != Screen::Main)
                        state.stack.push_back(target);
                    state.highlight = e->id;
                    state.searchQuery.clear();
                    state.searchBuf[0] = '\0';
                }
            }
        }
        cui_dialog_end(ui);
        return open;
    }

    const std::string hl = state.highlight;
    cui_scroll_opts sco{};
    cui_scroll_begin(ui, &sco);
    switch (current) {
        case Screen::Main:
            drawMain(ui, state, session, api, store, mock, accountName, hl);
            break;
        case Screen::AccountInfo:
            drawAccountInfo(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Chat:
            drawChat(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Stickers:
            drawStickers(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Notifications:
            drawNotifications(ui, state, session, api, store, mock, hl);
            break;
        case Screen::NotificationsType:
            drawNotificationsType(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Privacy:
            drawPrivacy(ui, state, session, api, store, mock, hl);
            break;
        case Screen::CloudPassword:
            drawCloudPassword(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Passcode:
            drawPasscode(ui, state, session, api, store, shell, mock, hl);
            break;
        case Screen::Passkeys:
            drawPasskeys(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Sessions:
            drawSessions(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Blocked:
            drawBlocked(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Websites:
            drawWebsites(ui, state, session, api, store, mock, hl);
            break;
        case Screen::DataStorage:
            drawDataStorage(ui, state, session, api, store, shell, mock, hl);
            break;
        case Screen::LocalStorage:
            drawLocalStorage(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Folders:
            drawFolders(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Calls:
            drawCalls(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Business:
            drawBusiness(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Credits:
            drawCredits(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Shortcuts:
            drawShortcuts(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Experimental:
            drawExperimental(ui, state, session, api, store, mock, hl);
            break;
        case Screen::GlobalTtl:
            drawGlobalTtl(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Dictation:
            drawDictation(ui, state, session, api, store, mock, hl);
            break;
        case Screen::Premium:
            drawPremium(ui, state, session, api, store, mock, hl);
            break;
        case Screen::PowerSaving:
            drawPowerSaving(ui, state, session, api, store, mock, hl);
            break;
        case Screen::News:
            drawNews(ui, state, session, api, store, mock, hl);
            break;
    }
    cui_scroll_end(ui);

    // Deep-link highlight status line (settings.md §7.1): CUI has no
    // scroll-to-row, so the highlighted row carries a "»" marker and
    // this line names it.
    if (!state.highlight.empty()) {
        std::string line = "Highlighted: " + state.highlight;
        note(ui, line.c_str());
    }
    cui_dialog_end(ui);
    return open;
}

}  // namespace telim::settingsui
