// Telim tray — system tray icon + menu (tray.md).
//
// Linux/X11 only, implemented directly on Xlib with the freedesktop
// system-tray (XEmbed) protocol: the icon docks into the
// `_NET_SYSTEM_TRAY_S<n>` selection owner. No AppIndicator / D-Bus
// dependency exists in this environment (no libappindicator, no dbus
// headers), so this is raw X11. Windows/macOS get the no-op stub below.
//
// Behaviour (tray.cpp in tdesktop, paraphrased):
//   * Icon paints the unread counter badge; tooltip is "Telim (N)".
//   * Left click toggles show/hide; a second click inside the
//     double-click interval is ignored (debounce).
//   * Right click opens the menu: "Minimize to Tray" / "Open Telegram"
//     (label follows window state), "Disable/Enable notifications"
//     (hidden while passcode-locked), "Quit Telegram", then — when more
//     than one account is logged in — a separator and one entry per
//     account (plain click activates, Ctrl+click opens a new window;
//     names truncated to 30 chars + ellipsis).
//   * The menu is rebuilt when the lock changes or accounts change.
//   * Hiding to the tray shows no balloon on X11 (no standard API).
//
// Threading: the tray owns its own thread + X connection. The main
// (CUI) thread never calls X here; it pushes state with setUnread /
// setMenu and drains user actions with pollActions() once per frame.
// Show/hide of the main window is done by the tray thread with
// XMapWindow / XUnmapWindow on the native window handle.
//
// NOT implemented here (documented gaps):
//   * Window-close interception (close-to-tray): CUI 1.5.0 gives the app
//     no close hook — see shell.h. Closing the window quits. The tray
//     menu's "Minimize to Tray" is the working hide path; the
//     close-to-tray *setting* is stored by Shell (TODO(P2) upstream
//     hook) and shown honestly in Settings → Advanced.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace telim::tray {

struct AccountEntry {
    std::string id;  // AccountManager local id ("acc1"), not a TDLib id
    std::string name;
};

// Snapshot of the menu state, pushed from the main thread. The tray
// thread only ever reads the latest snapshot.
struct MenuState {
    bool windowVisible = true;   // "Minimize to Tray" vs "Open Telegram"
    bool locked = false;         // hides notifications + account entries
    bool notificationsOn = true;
    std::vector<AccountEntry> accounts;  // shown only when size > 1
};

enum class ActionKind {
    ToggleShowHide,
    Quit,
    ToggleNotifications,
    ActivateAccount,      // accountId set
    OpenAccountNewWindow, // accountId set (Ctrl+click)
};

struct Action {
    ActionKind kind;
    // AccountManager id for account actions ("" for non-account
    // actions). The default member initializer keeps
    // -Wmissing-field-initializers quiet at the Action{kind} sites.
    std::string accountId{};
};

class Tray {
public:
    Tray();
    ~Tray();
    Tray(const Tray &) = delete;
    Tray &operator=(const Tray &) = delete;

    // Starts the tray thread and docks the icon. `nativeWindow` is the
    // CUI main window (X11 Window cast to uintptr_t); the tray thread
    // maps/unmaps it for show/hide. Safe to call when no tray exists —
    // the thread keeps retrying the dock until a tray appears, and
    // available() stays false meanwhile. No-op on non-Linux.
    void start(uintptr_t nativeWindow);
    void stop();
    bool available() const;  // a tray selection owner exists + icon docked

    void setUnread(int unread);
    void setMenu(const MenuState &menu);

    // Drain user actions (call once per frame on the main thread).
    std::vector<Action> pollActions();

private:
    struct Impl;
    Impl *impl_ = nullptr;
};

}  // namespace telim::tray
