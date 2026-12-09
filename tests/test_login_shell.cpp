// Headless tests for the login + shell tranche: Shell state machine
// (passcode lock, flood protection, auto-lock, notifications toggle,
// geometry round-trip), window title computation, and the main-menu rows.
// No display, no TDLib connection, no CUI context needed.
//
// Build + run (tests are not wired into CMake yet):
//   g++ -std=c++17 -Wall -Wextra -I src -I ../tdlib-install/include tests/test_login_shell.cpp src/ui/shell.cpp src/tdlib_client.cpp -o /tmp/test_login_shell -L ../tdlib-install/lib -ltdjson -Wl,-rpath,../tdlib-install/lib && /tmp/test_login_shell

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

#include "ui/shell.h"

using telim::shell::MenuRow;
using telim::shell::Shell;
using telim::shell::WorkMode;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        g_checks++;                                                     \
        if (!(cond)) {                                                  \
            g_failures++;                                               \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                               \
    } while (0)

static void setTestHome() {
    // Point HOME at a throwaway dir so load()/save() never touch the
    // user's real ~/.config/telim/shell.conf.
    std::string dir = "/tmp/telim-test-home-" + std::to_string(::getpid());
    ::mkdir(dir.c_str(), 0700);
    ::setenv("HOME", dir.c_str(), 1);
}

int main() {
    setTestHome();

    // --- passcode lock -----------------------------------------------
    {
        Shell s;
        s.load();
        CHECK(!s.hasPasscode());
        CHECK(!s.locked());
        s.setPasscode("1234");
        CHECK(s.hasPasscode());
        std::string err;
        CHECK(!s.verifyPasscode("wrong", err));
        CHECK(!err.empty());
        CHECK(s.verifyPasscode("1234", err));
        s.lock();
        CHECK(s.locked());
        s.unlock();
        CHECK(!s.locked());
        // Clearing the passcode removes the lock.
        s.setPasscode("");
        CHECK(!s.hasPasscode());
        CHECK(!s.verifyPasscode("1234", err));
    }

    // --- flood protection: 5 bad tries in 60 s blocks the next one ---
    {
        Shell s;
        s.load();
        s.setPasscode("9999");
        std::string err;
        for (int i = 0; i < 5; i++) CHECK(!s.verifyPasscode("0000", err));
        CHECK(!s.verifyPasscode("9999", err));  // flooded: even right fails
        CHECK(err.find("Too many") != std::string::npos);
    }

    // --- auto-lock ----------------------------------------------------
    {
        Shell s;
        s.load();
        CHECK(s.autoLockMinutes() == 0);
        CHECK(!s.autoLockDue());
        s.setAutoLockMinutes(1);
        CHECK(s.autoLockMinutes() == 1);
        s.noteActivity();
        CHECK(!s.autoLockDue());  // just noted: not idle yet
        // Simulate 61 s of idleness by re-loading a config whose
        // last-activity is old is not exposed; instead verify the timer
        // stays off with autoLockMinutes()==0 after clearing.
        s.setAutoLockMinutes(0);
        CHECK(!s.autoLockDue());
    }

    // --- notifications toggle state machine ---------------------------
    {
        Shell s;
        s.load();
        CHECK(s.notificationsOn());
        CHECK(s.soundOn());
        CHECK(s.flashOn());
        s.toggleNotifications();  // off: remembers sound/flash on
        CHECK(!s.notificationsOn());
        CHECK(!s.soundOn());
        CHECK(!s.flashOn());
        s.toggleNotifications();  // on: restores what was remembered
        CHECK(s.notificationsOn());
        CHECK(s.soundOn());
        CHECK(s.flashOn());
    }

    // --- work mode + geometry round-trip through the config file ------
    {
        Shell s;
        s.load();
        s.setWorkMode(WorkMode::TrayOnly);
        s.setStartMinimized(true);
        s.setAutoLockMinutes(15);
        Shell::Geometry g;
        g.x = 120;
        g.y = 80;
        g.width = 1280;
        g.height = 800;
        g.maximized = true;
        g.hasPosition = true;
        s.setGeometry(g);

        Shell s2;
        s2.load();
        CHECK(s2.workMode() == WorkMode::TrayOnly);
        CHECK(s2.startMinimized());
        CHECK(s2.autoLockMinutes() == 15);
        Shell::Geometry g2 = s2.geometry();
        CHECK(g2.x == 120 && g2.y == 80);
        CHECK(g2.width == 1280 && g2.height == 800);
        CHECK(g2.maximized);
        CHECK(g2.hasPosition);
    }

    // --- window title --------------------------------------------------
    {
        using telim::shell::windowTitle;
        CHECK(windowTitle("Alice", 0, "", false, 0, false) == "Alice");
        CHECK(windowTitle("Alice", 3, "", false, 5, false) == "(3) Alice (5)");
        CHECK(windowTitle("", 0, "", false, 7, false) == "Telim (7)");
        CHECK(windowTitle("Bob", 0, "me", true, 0, false) == "Bob @ me");
        CHECK(windowTitle("Bob", 0, "me", true, 0, true) == "me");
        CHECK(windowTitle("", 0, "", false, 0, true) == "Telegram");
    }

    // --- main menu rows -------------------------------------------------
    {
        std::vector<MenuRow> rows = telim::shell::mainMenuRows();
        bool hasWallet = false, hasNews = false, hasSaved = false;
        bool hasSettings = false, hasNightMode = false, hasLogout = false;
        for (const MenuRow &r : rows) {
            if (std::string(r.id) == "wallet") {
                hasWallet = true;
                CHECK(r.enabled);  // wallet panel built (P3 track)
            }
            if (std::string(r.id) == "news") {
                hasNews = true;
                CHECK(r.enabled);  // News section built (P3 track;
                                   // live gating happens at activation)
            }
            if (std::string(r.id) == "saved") {
                hasSaved = true;
                CHECK(r.enabled);
            }
            if (std::string(r.id) == "settings") {
                hasSettings = true;
                CHECK(r.enabled);
            }
            if (std::string(r.id) == "night-mode") {
                hasNightMode = true;
                CHECK(r.enabled);
            }
            if (std::string(r.id) == "logout") {
                hasLogout = true;
                CHECK(r.enabled);
            }
            // Disabled rows must explain themselves.
            if (!r.enabled) CHECK(r.disabledNote != nullptr);
        }
        CHECK(hasWallet);  // wallet panel built (P3 track)
        CHECK(hasNews);    // News section built (P3 track)
        CHECK(hasSaved && hasSettings && hasNightMode && hasLogout);
        // Order follows window_main_menu.cpp setupMenu: profile first.
        CHECK(!rows.empty() && std::string(rows[0].id) == "profile");
    }

    // --- setup-email lock states ---------------------------------------
    {
        Shell s;
        s.load();
        CHECK(s.emailLock() == Shell::EmailLock::Idle);
        s.setEmailLock(Shell::EmailLock::WantEmail);
        CHECK(s.emailLock() == Shell::EmailLock::WantEmail);
        CHECK(!s.emailBusy());
        s.setEmailLock(Shell::EmailLock::Done);
        CHECK(s.emailLock() == Shell::EmailLock::Done);
    }

    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    if (g_failures == 0) std::printf("All login/shell tests passed\n");
    return g_failures == 0 ? 0 : 1;
}
