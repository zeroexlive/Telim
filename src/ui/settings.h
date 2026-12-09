// Telim — settings/ screens (profiles + settings tranche).
//
// Behaviour reference: tdesktop `settings/` as documented in
// ~/workspace/analysis/tdesktop-review/settings.md (behaviour
// reference only — tdesktop is GPLv3, no code copied). The note's §2
// is the spec per screen; §5 is the TDLib mapping. Two traps from
// the note are wired exactly as documented (settings.md §7):
//   * "Devices" on Main opens the Calls screen (CallsId()), NOT the
//     Sessions screen — sessions live under Privacy & Security →
//     Active sessions.
//   * Local passcode is entangled with the wallet vault: disabling
//     the passcode when the wallet keyring is protected by it goes
//     through a separate removal chooser. Telim has no wallet yet
//     (P3 track), so the passcode screen shows the chooser as a
//     deferred placeholder linking to the wallet track — never a
//     fake screen.
// The secret typed debug codes on Settings Main are explicitly NOT
// reproduced (review INDEX §9).
//
// Settings is a search-indexed, deep-linkable system (settings.md
// §7.1): every control registers a search id + keywords, and
// tg://settings/… links highlight a specific control. The index,
// search and deep-link parsing are pure functions (testable without
// a display); the screens below are the CUI rendering of the same
// entries.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "data/settings_store.h"
#include "ui/shell.h"

namespace telim::settingsui {

// ---------------------------------------------------------------- index
// One search-registered control (settings.md §1: every builder control
// can carry a search id, keywords and a shown producer; the same build
// lambda feeds the search index).
struct SettingsEntry {
    std::string id;        // e.g. "chat/send-enter"
    std::string title;     // row title
    std::string keywords;  // extra search words
    std::string section;   // screen id, e.g. "chat"
    std::string path;      // breadcrumb, e.g. "Chat Settings › Messages"
};

// The full index: every control on every screen, including search-only
// entries for controls that live inside hand-built widgets (auto-night
// mode, font, adaptive layout — settings.md §7.1).
std::vector<SettingsEntry> buildSettingsIndex();
// Ranked search: title matches first, then keyword matches; substring,
// ASCII case-folded (same folding as the dialogs list filter).
std::vector<const SettingsEntry *> searchSettingsIndex(
    const std::vector<SettingsEntry> &index, const std::string &query);

// Deep link: tg://settings/<id> (or the bare "settings/<id>" form).
// Returns the section screen id + the control id to highlight.
struct DeepLink {
    bool valid = false;
    std::string section;    // screen id
    std::string highlight;  // control id within the section
};
DeepLink parseSettingsDeepLink(const std::string &url);

// ---------------------------------------------------------------- screens
// Screen ids match SettingsEntry::section. "advanced" is the
// Data-and-storage screen (settings.md §2.10); "calls" is the
// Devices/Calls screen (the Main → Devices trap).
enum class Screen {
    Main,
    AccountInfo,
    Chat,
    Stickers,
    Notifications,
    NotificationsType,
    Privacy,
    CloudPassword,
    Passcode,
    Passkeys,
    Sessions,
    Blocked,
    Websites,
    DataStorage,   // Advanced
    LocalStorage,
    Folders,
    Calls,         // Devices
    Business,
    Credits,
    Shortcuts,
    Experimental,
    GlobalTtl,
    Dictation,
    Premium,
    PowerSaving,
    News,  // TODO(P3): no TDLib coverage; deferred placeholder only
};

const char *screenId(Screen s);
const char *screenTitle(Screen s);
Screen screenFromId(const std::string &id);  // Main on unknown

// ---------------------------------------------------------------- state
struct SettingsUiState {
    std::vector<Screen> stack{Screen::Main};  // navigation stack
    std::string searchQuery;
    char searchBuf[256] = "";
    std::string highlight;  // control id to mark in the current screen
    // Per-screen transient state.
    int notifType = 0;      // 0 private, 1 groups, 2 channels, 3 reactions
    int cloudStep = 0;      // 0 start, 1 input, 2 hint, 3 email, 4 confirm, 5 manage
    bool cloudHasPassword = false;  // from LiveInfo.passwordState
    char cloudPassword[128] = "";
    char cloudHint[128] = "";
    char cloudEmail[256] = "";
    char cloudCode[16] = "";
    std::string cloudError;
    int passcodeStep = 0;   // 0 manage, 1 create, 2 check, 3 change
    char passcodeBuf[32] = "";
    char passcodeConfirm[32] = "";
    std::string passcodeError;
    int ttlChoice = 0;      // 0 off, 1 day, 2 week, 3 month, 4 custom
    int ttlCustomDays = 7;
    int accountTtlMonths = 3;
    int businessFeature = 0;  // 0 hub, 1 away, 2 greeting, 3 hours, 4 location,
                              // 5 intro, 6 links, 7 bots, 8 replies
    int creditsTab = 0;       // 0 all, 1 incoming, 2 outgoing
    int creditsType = 0;      // 0 Stars, 1 TON
    std::string foldersQuery;
    char foldersSearchBuf[128] = "";
    int recordingShortcut = -1;  // index into Store::shortcutCommands()
    char shortcutBuf[64] = "";
    int privacyRule = -1;     // selected privacy rule (0..11), -1 = list
    int privacyChoice = 0;    // 0 everybody, 1 contacts, 2 nobody
    char blockUserBuf[64] = "";
    char dictationQuery[64] = "";
    bool powerSavingOpen = false;
    // Accounts panel request (Completion B): set by the Account screen's
    // "Add account" row; main.cpp reads it after drawSettings and opens
    // the accounts panel. One-shot — main.cpp clears it.
    bool accountsRequested = false;
    // Profile-photo picker result (Completion B): status line shown on
    // the Account screen after a pick ("Photo set" / error).
    std::string profilePhotoStatus;
    // One-shot request flags (so the screens request live data once).
    bool sessionsRequested = false;
    bool blockedRequested = false;
    bool websitesRequested = false;
    bool passwordRequested = false;
    bool premiumRequested = false;
    bool passkeysRequested = false;
    bool bizLinksRequested = false;
    bool creditsRequested = false;
    bool archiveRequested = false;
    bool ttlRequested = false;
    bool accountTtlRequested = false;
    // Boxes B tranche: one-shot open requests raised by the screens
    // below; main.cpp reads them after drawSettings and opens the
    // box (same pattern as accountsRequested). selfDestructKind:
    // 0 = none, 1 = account TTL, 2 = sessions TTL.
    bool ringtonesRequested = false;
    int selfDestructRequested = 0;
    bool usernameRequested = false;
};

Screen currentScreen(const SettingsUiState &state);
void openScreen(SettingsUiState &state, Screen screen,
                const std::string &highlight = "");
void goBack(SettingsUiState &state);
// Open a deep link (tg://settings/…): navigates to the section and
// marks the control to highlight.
bool openDeepLink(SettingsUiState &state, const std::string &url);

// ---------------------------------------------------------------- drawing
// Draw the settings dialog host (search field + section stack +
// per-screen content) into the caller's frame. `open` is the dialog's
// open flag (owned by the caller, e.g. FluidState::settingsOpen).
// `mock` = the app runs on mock data: server calls are replaced by
// seeded LiveInfo values and honest "needs a live connection" notes.
// Returns false when the dialog was closed this frame.
bool drawSettings(cui_ctx *ui, SettingsUiState &state, bool &open,
                  data::Session &session, ApiWrap &api,
                  settings::Store &store, shell::Shell &shell, bool mock,
                  const std::string &accountName);

}  // namespace telim::settingsui
