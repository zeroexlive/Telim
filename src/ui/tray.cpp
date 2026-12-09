// Telim tray — see tray.h. Linux/X11 implementation; other platforms
// get the no-op stub at the bottom.

#include "ui/tray.h"

#if defined(__linux__)

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <queue>
#include <thread>

namespace telim::tray {

namespace {

// System-tray protocol (freedesktop systemtray-spec, XEmbed).
constexpr long kSystemTrayRequestDock = 0;
constexpr long kXEmbedEmbeddedNotify = 0;
constexpr long kXEmbedWindowActivate = 1;
constexpr long kXEmbedWindowDeactivate = 2;
constexpr int kIconSize = 24;
constexpr int kDoubleClickMs = 400;  // tdesktop uses the OS interval; X11 has none, so 400 ms

std::string truncateName(const std::string &name) {
    if (name.size() <= 30) return name;
    return name.substr(0, 30) + "…";
}

int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

}  // namespace

struct Tray::Impl {
    std::thread thread;
    std::atomic<bool> stop{false};
    std::atomic<bool> docked{false};
    std::atomic<int> unread{0};
    std::atomic<uintptr_t> nativeWindow{0};

    std::mutex mu;
    MenuState menu;
    std::queue<Action> actions;
    bool menuDirty = true;

    Display *dpy = nullptr;
    Window iconWin = 0;
    Window menuWin = 0;
    Window trayOwner = 0;
    Atom traySelection = 0;
    Atom trayOpcode = 0;
    Atom xembedInfo = 0;
    Atom xembedMsg = 0;
    GC gc = nullptr;
    XFontStruct *font = nullptr;
    bool menuOpen = false;
    int menuHover = -1;
    std::vector<std::string> menuLabels;  // parallel to menu actions
    std::vector<Action> menuActs;

    void pushAction(Action a) {
        std::lock_guard<std::mutex> lk(mu);
        actions.push(a);
    }

    // --- icon ---------------------------------------------------------
    void paintIcon() {
        if (!dpy || !iconWin || !gc) return;
        int n = unread.load();
        // Telegram-blue rounded square with a white "T".
        XSetForeground(dpy, gc, 0x2481CC);
        XFillRectangle(dpy, iconWin, gc, 0, 0, kIconSize, kIconSize);
        if (font) {
            XSetForeground(dpy, gc, 0xFFFFFF);
            XSetFont(dpy, gc, font->fid);
            const char *t = "T";
            int w = XTextWidth(font, t, 1);
            XDrawString(dpy, iconWin, gc, (kIconSize - w) / 2, 17, t, 1);
        }
        if (n > 0) {
            std::string s = n > 99 ? "99+" : std::to_string(n);
            int tw = font ? XTextWidth(font, s.c_str(), (int)s.size()) : 8;
            int bw = tw + 6;
            int bx = kIconSize - bw;
            XSetForeground(dpy, gc, 0xFF3B30);
            XFillArc(dpy, iconWin, gc, bx, 0, bw, 12, 0, 360 * 64);
            XSetForeground(dpy, gc, 0xFFFFFF);
            if (font) XDrawString(dpy, iconWin, gc, bx + 3, 10, s.c_str(), (int)s.size());
        }
        // Tooltip: the tray host shows the icon window's name.
        std::string tip = "Telim";
        if (n > 0) tip += " (" + std::to_string(n) + ")";
        XStoreName(dpy, iconWin, tip.c_str());
        XFlush(dpy);
    }

    // --- menu -----------------------------------------------------------
    // Builds the menu entries from the latest snapshot (tray thread only).
    void rebuildMenu() {
        MenuState snap;
        {
            std::lock_guard<std::mutex> lk(mu);
            snap = menu;
            menuDirty = false;
        }
        menuLabels.clear();
        menuActs.clear();
        auto add = [&](const std::string &label, Action a) {
            menuLabels.push_back(label);
            menuActs.push_back(a);
        };
        add(snap.windowVisible ? "Minimize to Tray" : "Open Telegram",
            Action{ActionKind::ToggleShowHide});
        if (!snap.locked) {
            add(snap.notificationsOn ? "Disable notifications" : "Enable notifications",
                Action{ActionKind::ToggleNotifications});
        }
        add("Quit Telegram", Action{ActionKind::Quit});
        if (!snap.locked && snap.accounts.size() > 1) {
            menuLabels.push_back("");  // separator
            menuActs.push_back(Action{ActionKind::Quit});  // placeholder, never fired
            for (const AccountEntry &acc : snap.accounts)
                add(truncateName(acc.name), Action{ActionKind::ActivateAccount, acc.id});
        }
        menuHover = -1;
    }

    void openMenu(int rootX, int rootY) {
        rebuildMenu();
        if (!dpy) return;
        int itemH = 28;
        int w = 260;
        int h = (int)menuLabels.size() * itemH + 8;
        int screen = DefaultScreen(dpy);
        int sw = DisplayWidth(dpy, screen);
        int sh = DisplayHeight(dpy, screen);
        int x = rootX, y = rootY;
        if (x + w > sw) x = sw - w;
        if (y + h > sh) y = sh - h;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        if (menuWin) XDestroyWindow(dpy, menuWin);
        XSetWindowAttributes attrs{};
        attrs.override_redirect = True;
        attrs.background_pixel = WhitePixel(dpy, screen);
        attrs.border_pixel = 0x888888;
        attrs.event_mask = ExposureMask | ButtonPressMask | ButtonReleaseMask |
                           PointerMotionMask | LeaveWindowMask | KeyPressMask;
        menuWin = XCreateWindow(dpy, RootWindow(dpy, screen), x, y, (unsigned)w,
                                (unsigned)h, 1, CopyFromParent, InputOutput,
                                CopyFromParent, CWOverrideRedirect | CWBackPixel |
                                                    CWBorderPixel | CWEventMask,
                                &attrs);
        XMapRaised(dpy, menuWin);
        XGrabPointer(dpy, menuWin, False,
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask,
                     GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
        XGrabKeyboard(dpy, menuWin, False, GrabModeAsync, GrabModeAsync, CurrentTime);
        menuOpen = true;
        menuHover = -1;
        XFlush(dpy);
    }

    void paintMenu() {
        if (!dpy || !menuWin || !gc) return;
        int itemH = 28;
        int w = 260;
        XSetForeground(dpy, gc, 0xFFFFFF);
        XFillRectangle(dpy, menuWin, gc, 0, 0, w, (int)menuLabels.size() * itemH + 8);
        for (size_t i = 0; i < menuLabels.size(); i++) {
            int y = 4 + (int)i * itemH;
            if (menuLabels[i].empty()) {
                XSetForeground(dpy, gc, 0xCCCCCC);
                XFillRectangle(dpy, menuWin, gc, 8, y + itemH / 2, w - 16, 1);
                continue;
            }
            if ((int)i == menuHover) {
                XSetForeground(dpy, gc, 0xE8F0FE);
                XFillRectangle(dpy, menuWin, gc, 0, y, w, itemH);
            }
            XSetForeground(dpy, gc, 0x222222);
            if (font) {
                XSetFont(dpy, gc, font->fid);
                XDrawString(dpy, menuWin, gc, 12, y + 19, menuLabels[i].c_str(),
                            (int)menuLabels[i].size());
            }
        }
        XFlush(dpy);
    }

    void closeMenu() {
        if (!dpy) return;
        if (menuWin) {
            XUngrabPointer(dpy, CurrentTime);
            XUngrabKeyboard(dpy, CurrentTime);
            XDestroyWindow(dpy, menuWin);
            menuWin = 0;
        }
        menuOpen = false;
        XFlush(dpy);
    }

    void activateMenuItem(int index, bool ctrl) {
        if (index < 0 || index >= (int)menuActs.size()) return;
        if (menuLabels[index].empty()) return;  // separator
        Action a = menuActs[index];
        if (ctrl && a.kind == ActionKind::ActivateAccount)
            a.kind = ActionKind::OpenAccountNewWindow;
        pushAction(a);
    }

    // --- docking --------------------------------------------------------
    bool tryDock() {
        if (!dpy || docked.load()) return docked.load();
        int screen = DefaultScreen(dpy);
        char selName[64];
        std::snprintf(selName, sizeof selName, "_NET_SYSTEM_TRAY_S%d", screen);
        traySelection = XInternAtom(dpy, selName, False);
        trayOpcode = XInternAtom(dpy, "_NET_SYSTEM_TRAY_OPCODE", False);
        xembedInfo = XInternAtom(dpy, "_XEMBED_INFO", False);
        xembedMsg = XInternAtom(dpy, "_XEMBED", False);
        Window owner = XGetSelectionOwner(dpy, traySelection);
        if (!owner) return false;
        trayOwner = owner;
        // _XEMBED_INFO: [version 0, flags: mapped].
        long info[2] = {0, 1};
        XChangeProperty(dpy, iconWin, xembedInfo, xembedInfo, 32, PropModeReplace,
                        reinterpret_cast<unsigned char *>(info), 2);
        XEvent ev{};
        ev.xclient.type = ClientMessage;
        ev.xclient.window = owner;
        ev.xclient.message_type = trayOpcode;
        ev.xclient.format = 32;
        ev.xclient.data.l[0] = CurrentTime;
        ev.xclient.data.l[1] = kSystemTrayRequestDock;
        ev.xclient.data.l[2] = (long)iconWin;
        ev.xclient.data.l[3] = 0;
        ev.xclient.data.l[4] = 0;
        XSendEvent(dpy, owner, False, NoEventMask, &ev);
        XFlush(dpy);
        docked.store(true);
        return true;
    }

    void run() {
        dpy = XOpenDisplay(nullptr);
        if (!dpy) return;
        int screen = DefaultScreen(dpy);
        Window root = RootWindow(dpy, screen);
        XSetWindowAttributes attrs{};
        attrs.event_mask = ExposureMask | ButtonPressMask | StructureNotifyMask |
                           PropertyChangeMask;
        attrs.background_pixel = 0x2481CC;
        iconWin = XCreateWindow(dpy, root, 0, 0, kIconSize, kIconSize, 0,
                                CopyFromParent, InputOutput, CopyFromParent,
                                CWEventMask | CWBackPixel, &attrs);
        gc = XCreateGC(dpy, iconWin, 0, nullptr);
        font = XLoadQueryFont(dpy, "-*-helvetica-bold-r-*-*-12-*-*-*-*-*-*-*");
        if (!font) font = XLoadQueryFont(dpy, "fixed");
        paintIcon();

        int64_t lastClickMs = 0;
        int64_t lastDockTryMs = 0;
        int64_t lastOwnerCheckMs = 0;
        int64_t lastUnreadPainted = -1;
        while (!stop.load()) {
            int64_t now = nowMs();
            if (!docked.load() && now - lastDockTryMs > 5000) {
                lastDockTryMs = now;
                tryDock();
            }
            if (docked.load() && now - lastOwnerCheckMs > 30000) {
                lastOwnerCheckMs = now;
                Window owner = XGetSelectionOwner(dpy, traySelection);
                if (owner != trayOwner) docked.store(false);  // re-dock
            }
            int painted = unread.load();
            if (painted != lastUnreadPainted) {
                lastUnreadPainted = painted;
                paintIcon();
            }
            {
                std::lock_guard<std::mutex> lk(mu);
                if (menuDirty && menuOpen) rebuildMenu();
            }
            // Wait for X events with a short timeout so flags stay fresh.
            fd_set set;
            FD_ZERO(&set);
            int fd = ConnectionNumber(dpy);
            FD_SET(fd, &set);
            timeval tv{0, 100000};
            int ready = select(fd + 1, &set, nullptr, nullptr, &tv);
            if (ready < 0) break;
            while (XPending(dpy)) {
                XEvent ev{};
                XNextEvent(dpy, &ev);
                if (ev.xany.window == iconWin) {
                    if (ev.type == Expose) {
                        paintIcon();
                    } else if (ev.type == ButtonPress) {
                        if (ev.xbutton.button == Button1) {
                            int64_t t = nowMs();
                            if (t - lastClickMs < kDoubleClickMs) continue;
                            lastClickMs = t;
                            // Show/hide happens here, on the tray thread
                            // (it owns all X calls): unmap hides the main
                            // window to the tray, map+raise brings it back.
                            // The main thread is told via the action so its
                            // own visibility bookkeeping stays in sync.
                            Window mainWin = (Window)nativeWindow.load();
                            bool visible = false;
                            {
                                std::lock_guard<std::mutex> lk(mu);
                                visible = menu.windowVisible;
                            }
                            if (mainWin) {
                                if (visible) {
                                    XUnmapWindow(dpy, mainWin);
                                } else {
                                    XMapWindow(dpy, mainWin);
                                    XRaiseWindow(dpy, mainWin);
                                    XSetInputFocus(dpy, mainWin, RevertToParent,
                                                  CurrentTime);
                                }
                                XFlush(dpy);
                            }
                            pushAction(Action{ActionKind::ToggleShowHide});
                        } else if (ev.xbutton.button == Button3) {
                            openMenu(ev.xbutton.x_root, ev.xbutton.y_root);
                        }
                    } else if (ev.type == ClientMessage &&
                               (Atom)ev.xclient.message_type == xembedMsg) {
                        // XEMBED messages from the tray host; embedded
                        // notify / activate need no action here.
                        if (ev.xclient.data.l[1] == kXEmbedWindowActivate ||
                            ev.xclient.data.l[1] == kXEmbedWindowDeactivate) {
                            // no-op
                        }
                    }
                } else if (menuOpen && ev.xany.window == menuWin) {
                    if (ev.type == Expose) {
                        paintMenu();
                    } else if (ev.type == MotionNotify) {
                        int idx = (ev.xmotion.y - 4) / 28;
                        if (idx != menuHover && idx >= 0 &&
                            idx < (int)menuLabels.size() && !menuLabels[idx].empty()) {
                            menuHover = idx;
                            paintMenu();
                        }
                    } else if (ev.type == ButtonRelease && ev.xbutton.button == Button1) {
                        int idx = (ev.xbutton.y - 4) / 28;
                        bool ctrl = (ev.xbutton.state & ControlMask) != 0;
                        closeMenu();
                        activateMenuItem(idx, ctrl);
                    } else if (ev.type == ButtonPress && ev.xbutton.button == Button3) {
                        closeMenu();
                    } else if (ev.type == KeyPress) {
                        KeySym sym = XLookupKeysym(&ev.xkey, 0);
                        if (sym == XK_Escape) {
                            closeMenu();
                        } else if (sym == XK_Down || sym == XK_Up) {
                            int dir = sym == XK_Down ? 1 : -1;
                            int next = menuHover + dir;
                            for (int guard = 0; guard < (int)menuLabels.size() + 1; guard++) {
                                if (next < 0) next = (int)menuLabels.size() - 1;
                                if (next >= (int)menuLabels.size()) next = 0;
                                if (!menuLabels[next].empty()) break;
                                next += dir;
                            }
                            menuHover = next;
                            paintMenu();
                        } else if (sym == XK_Return || sym == XK_KP_Enter) {
                            int idx = menuHover;
                            closeMenu();
                            activateMenuItem(idx, false);
                        }
                    } else if (ev.type == LeaveNotify) {
                        menuHover = -1;
                        paintMenu();
                    }
                }
            }
        }
        if (menuWin) XDestroyWindow(dpy, menuWin);
        if (font) XFreeFont(dpy, font);
        if (gc) XFreeGC(dpy, gc);
        if (iconWin) XDestroyWindow(dpy, iconWin);
        XCloseDisplay(dpy);
        dpy = nullptr;
    }
};

Tray::Tray() : impl_(new Impl()) {}
Tray::~Tray() {
    stop();
    delete impl_;
}

void Tray::start(uintptr_t nativeWindow) {
    impl_->nativeWindow.store(nativeWindow);
    if (impl_->thread.joinable()) return;
    impl_->stop.store(false);
    impl_->thread = std::thread([this] { impl_->run(); });
}

void Tray::stop() {
    if (!impl_->thread.joinable()) return;
    impl_->stop.store(true);
    impl_->thread.join();
}

bool Tray::available() const { return impl_->docked.load(); }

void Tray::setUnread(int unread) { impl_->unread.store(unread); }

void Tray::setMenu(const MenuState &menu) {
    std::lock_guard<std::mutex> lk(impl_->mu);
    impl_->menu = menu;
    impl_->menuDirty = true;
}

std::vector<Action> Tray::pollActions() {
    std::vector<Action> out;
    std::lock_guard<std::mutex> lk(impl_->mu);
    while (!impl_->actions.empty()) {
        out.push_back(impl_->actions.front());
        impl_->actions.pop();
    }
    return out;
}

}  // namespace telim::tray

#else  // not __linux__

namespace telim::tray {

struct Tray::Impl {};

Tray::Tray() : impl_(new Impl()) {}
Tray::~Tray() { delete impl_; }
void Tray::start(uintptr_t) {}
void Tray::stop() {}
bool Tray::available() const { return false; }
void Tray::setUnread(int) {}
void Tray::setMenu(const MenuState &) {}
std::vector<Action> Tray::pollActions() { return {}; }

}  // namespace telim::tray

#endif  // __linux__
