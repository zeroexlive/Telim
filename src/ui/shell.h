// Telim shell — window controller state for login + shell (mainwindow /
// mainwidget / window / tray notes). This is state + policy, not drawing:
// the frame in main.cpp draws from it.
//
// Owned here:
//   * Content slot: Intro (login) vs Main (chat UI), plus the overlay
//     slots in z-order — setup-email lock, passcode lock, layer stack,
//     theme banner (mainwindow.cpp fixOrder()).
//   * Work modes (WindowAndTray / TrayOnly / WindowOnly) and first-show
//     rules (start minimised / in tray / maximised).
//   * Passcode lock: salted SHA-256 of the local passcode (stored in
//     ~/.config/telim/shell.conf), bad-try flood protection, auto-lock
//     timer, "lock now". System unlock (Touch ID / Hello) is not
//     available on this platform — the lock screen never offers it.
//   * Terms lock: server-pushed terms (updateTermsOfService) shown as a
//     modal box that cannot be closed by Escape / outside click.
//   * Setup-email lock: email + code flow via TDLib
//     send/checkEmailAddressVerificationCode; the trigger (server promo)
//     is not exposed by TDLib here, so the lock also opens from the
//     shell's own "set up a login email" entry point — see
//     `setupEmailWanted()`.
//   * Window title computation (active chat + unread + account) and
//     geometry persistence.
//   * Main-menu row list with enablement (rows without a backend are
//     disabled, never fake).
//   * Notifications toggle state machine (tray): turning desktop
//     notifications off also turns sound/flash off but remembers they
//     were on; turning them back on restores only what was remembered.
//
// NOT here (deferred, with reasons):
//   * Close-to-tray on window close: CUI 1.5.0 gives the app no close
//     hook — its X11 backend sets running=false on WM_DELETE_WINDOW
//     (cui_app_x11.c:780 in the pinned v1.5.0 headers) and cui_app.h
//     exposes no on-close callback, no close veto, and no hide/show
//     API (only minimize). Closing the window therefore still quits.
//     TODO(P2): needs a CUI close hook (upstream). What IS built: the
//     closeToTray_ setting below (persisted; the Settings → Advanced
//     row shows the honest limitation), and the tray's "Minimize to
//     Tray" entry, which hides the window with XUnmapWindow and
//     re-shows it on tray click — the closest achievable behaviour
//     with this CUI version. Never pretend the hook exists.
//   * The secret typed debug codes on Settings Main are explicitly NOT
//     reproduced (review INDEX).
//   * Connecting-bubble "Try now": TDLib has no "restart the connection"
//     action, so the bubble is display-only here.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "json.h"
#include "tdlib_client.h"

namespace telim::shell {

enum class WorkMode { WindowAndTray, TrayOnly, WindowOnly };

enum class Content { Intro, Main };

// Overlay z-order (bottom to top): SetupEmailLock, PasscodeLock, Layer,
// ThemeBanner — mainwindow.cpp fixOrder().
enum class Overlay { None, SetupEmailLock, PasscodeLock, TermsLock };

struct MenuRow {
    const char *id;       // stable id for the caller to switch on
    const char *label;
    bool enabled;         // false = shown disabled, backend missing
    const char *disabledNote;  // toast text when a disabled row is clicked
};

// The main-menu rows (window_main_menu.cpp setupMenu order), with Telim
// enablement for this tranche. Wallet + News are built (P3 tracks);
// News is gated at activation on newsAvailable() in main.cpp.
std::vector<MenuRow> mainMenuRows();

// Window title: "[unread] Chat name @ account (total)" with the parts
// hidden per settings (here: all shown unless locked).
std::string windowTitle(const std::string &activeChat, int chatUnread,
                        const std::string &accountName, bool multiAccount,
                        int totalUnread, bool locked);

class Shell {
public:
    // Config file: ~/.config/telim/shell.conf (KEY=VALUE).
    void load();
    void save();

    WorkMode workMode() const { return workMode_; }
    void setWorkMode(WorkMode m) { workMode_ = m; save(); }
    bool startMinimized() const { return startMinimized_; }
    void setStartMinimized(bool v) { startMinimized_ = v; save(); }
    // "Close to tray" preference (see the NOT-here note above: the
    // CUI close hook does not exist in v1.5.0, so this is the stored
    // intent + the tray-minimize path, not a working close
    // interception — the Settings row says so).
    bool closeToTray() const { return closeToTray_; }
    void setCloseToTray(bool v) { closeToTray_ = v; save(); }
    int autoLockMinutes() const { return autoLockMinutes_; }  // 0 = off
    void setAutoLockMinutes(int m) { autoLockMinutes_ = m; save(); }

    // Geometry persistence (normal placement; maximised separately).
    struct Geometry {
        int x = 0, y = 0, width = 0, height = 0;
        bool maximized = false;
        bool hasPosition = false;
    };
    Geometry geometry() const { return geometry_; }
    void setGeometry(const Geometry &g) { geometry_ = g; save(); }

    Content content() const { return content_; }
    void setContent(Content c) { content_ = c; }

    // --- passcode lock -------------------------------------------------
    bool hasPasscode() const { return !passcodeHash_.empty(); }
    // Sets (or replaces) the local passcode. Empty clears it.
    void setPasscode(const std::string &passcode);
    // Verifies an attempt. Returns false on empty / flood / wrong.
    // Wrong attempts increment the bad-try counter (flood after 5 tries
    // within 60 s); a right attempt resets it.
    bool verifyPasscode(const std::string &attempt, std::string &error);
    bool locked() const { return locked_; }
    void lock();
    void unlock() { locked_ = false; }
    // Seconds until the next activity counts as idle for auto-lock.
    void noteActivity();
    bool autoLockDue() const;

    // --- terms lock ----------------------------------------------------
    bool termsPending() const { return !pendingTerms_.id.empty(); }
    TermsInfo pendingTerms() const { return pendingTerms_; }
    void setPendingTerms(const TermsInfo &t) { pendingTerms_ = t; }
    void clearPendingTerms() { pendingTerms_ = TermsInfo{}; }

    // --- setup-email lock ----------------------------------------------
    // States of the lock flow. The lock is shown when the server promo
    // asks for it (TDLib does not surface the promo here, so the shell
    // also offers it from the account area); once Done it never reappears
    // for this session.
    enum class EmailLock { Idle, WantEmail, WantCode, Done };
    EmailLock emailLock() const { return emailLock_; }
    void setEmailLock(EmailLock s) { emailLock_ = s; }
    // Drives the email flow's TDLib responses. Call with the raw updates
    // each frame; returns an error string to show, if any.
    // `sendCode`/`checkCode` are the @extra ids of the requests in flight.
    std::string pumpEmailFlow(const std::vector<Json> &updates);
    void startEmailCodeRequest(TdClient &td, const std::string &email);
    void submitEmailCode(TdClient &td, const std::string &code);
    std::string emailPattern() const { return emailPattern_; }
    int emailCodeLength() const { return emailCodeLength_; }
    bool emailBusy() const { return emailSendExtra_ != 0 || emailCheckExtra_ != 0; }

    // --- notifications toggle (tray state machine) ---------------------
    bool notificationsOn() const { return notificationsOn_; }
    // Flips desktop notifications; turning off remembers sound/flash,
    // turning on restores only what was remembered on.
    void toggleNotifications();
    bool soundOn() const { return soundOn_; }
    bool flashOn() const { return flashOn_; }

private:
    std::string configPath() const;

    WorkMode workMode_ = WorkMode::WindowAndTray;
    bool startMinimized_ = false;
    bool closeToTray_ = false;
    int autoLockMinutes_ = 0;
    Geometry geometry_{};
    Content content_ = Content::Intro;

    std::string passcodeSalt_;
    std::string passcodeHash_;
    bool locked_ = false;
    int badTries_ = 0;
    int64_t lastBadTry_ = 0;  // unix seconds
    int64_t lastActivity_ = 0;

    TermsInfo pendingTerms_{};
    EmailLock emailLock_ = EmailLock::Idle;
    std::string emailPattern_;
    int emailCodeLength_ = 0;
    int64_t emailSendExtra_ = 0;
    int64_t emailCheckExtra_ = 0;
    std::string emailError_;

    bool notificationsOn_ = true;
    bool soundOn_ = true;
    bool flashOn_ = true;
    bool rememberedSound_ = false;
    bool rememberedFlash_ = false;
};

}  // namespace telim::shell
