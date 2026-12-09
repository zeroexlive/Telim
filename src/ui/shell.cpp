// Telim shell — see shell.h.

#include "ui/shell.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include <filesystem>

namespace telim::shell {

namespace {

// --- minimal SHA-256 (FIPS 180-4), for the salted local passcode hash. ---
// Fresh implementation for Telim; no external crypto dependency.
struct Sha256 {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                     0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    uint64_t len = 0;
    unsigned char buf[64] = {0};
    size_t buflen = 0;
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const unsigned char *p) {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; i++)
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
        for (int i = 16; i < 64; i++) {
            uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; i++) {
            uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            uint32_t ch = (e & f) ^ (~e & g);
            uint32_t t1 = hh + s1 + ch + k[i] + w[i];
            uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = s0 + mj;
            hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }
    void update(const unsigned char *data, size_t n) {
        len += n;
        while (n > 0) {
            size_t take = 64 - buflen;
            if (take > n) take = n;
            std::memcpy(buf + buflen, data, take);
            buflen += take;
            data += take;
            n -= take;
            if (buflen == 64) { block(buf); buflen = 0; }
        }
    }
    std::string hexDigest() {
        uint64_t bits = len * 8;
        unsigned char pad = 0x80;
        update(&pad, 1);
        unsigned char zero = 0;
        while (buflen != 56) update(&zero, 1);
        unsigned char lb[8];
        for (int i = 0; i < 8; i++) lb[i] = (unsigned char)(bits >> (56 - 8 * i));
        // Feed the length directly (bypassing the len counter).
        for (int i = 0; i < 8; i++) {
            buf[buflen++] = lb[i];
            if (buflen == 64) { block(buf); buflen = 0; }
        }
        static const char *hex = "0123456789abcdef";
        std::string out;
        for (int i = 0; i < 8; i++)
            for (int s = 28; s >= 0; s -= 4) out += hex[(h[i] >> s) & 0xF];
        return out;
    }
};

std::string sha256Hex(const std::string &input) {
    Sha256 s;
    s.update(reinterpret_cast<const unsigned char *>(input.data()), input.size());
    return s.hexDigest();
}

std::string randomSalt() {
    unsigned char bytes[16];
    std::FILE *f = std::fopen("/dev/urandom", "rb");
    if (f) {
        if (std::fread(bytes, 1, sizeof bytes, f) != sizeof bytes)
            for (int i = 0; i < 16; i++) bytes[i] = (unsigned char)(std::rand() % 256);
        std::fclose(f);
    } else {
        for (int i = 0; i < 16; i++) bytes[i] = (unsigned char)(std::rand() % 256);
    }
    static const char *hex = "0123456789abcdef";
    std::string out;
    for (int i = 0; i < 16; i++) {
        out += hex[bytes[i] >> 4];
        out += hex[bytes[i] & 0xF];
    }
    return out;
}

int64_t nowSeconds() { return (int64_t)std::time(nullptr); }

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

}  // namespace

std::vector<MenuRow> mainMenuRows() {
    // Order follows window_main_menu.cpp setupMenu. Wallet + News are
    // P3 tracks, now built: Wallet opens the wallet panel; News opens
    // the News section (gated at activation on newsAvailable() — live
    // mode needs the custom MTProto transport, so it toasts there).
    return {
        {"profile", "My Profile", false, "Your profile arrives in P2"},
        {"new-group", "New Group", false, "Creating groups arrives in P2"},
        {"new-channel", "New Channel", false, "Creating channels arrives in P2"},
        {"new-secret", "New secret chat", true, nullptr},
        {"contacts", "Contacts", false, "Contacts arrive in P2"},
        {"calls", "Calls", false, "Calls arrive in P3"},
        {"wallet", "Wallet", true, nullptr},
        {"news", "News", true, nullptr},
        {"live-stream", "Live Streams", true, nullptr},
        {"saved", "Saved Messages", true, nullptr},
        {"accounts", "Accounts", true, nullptr},
        {"settings", "Settings", true, nullptr},
        {"night-mode", "Night Mode", true, nullptr},
        {"lock", "Lock Telim", false, "Set a passcode first (Settings)"},
        {"logout", "Log out", true, nullptr},
    };
}

std::string windowTitle(const std::string &activeChat, int chatUnread,
                        const std::string &accountName, bool multiAccount,
                        int totalUnread, bool locked) {
    if (locked) return accountName.empty() ? "Telegram" : accountName;
    std::string title;
    if (chatUnread > 0) title += "(" + std::to_string(chatUnread) + ") ";
    title += activeChat.empty() ? "Telim" : activeChat;
    if (multiAccount && !accountName.empty()) title += " @ " + accountName;
    if (totalUnread > 0) title += " (" + std::to_string(totalUnread) + ")";
    return title;
}

std::string Shell::configPath() const {
    const char *home = std::getenv("HOME");
    if (!home) return "/tmp/telim-shell.conf";
    return std::string(home) + "/.config/telim/shell.conf";
}

void Shell::load() {
    std::FILE *f = std::fopen(configPath().c_str(), "r");
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        std::string s = trim(line);
        if (s.empty() || s[0] == '#') continue;
        size_t eq = s.find('=');
        if (eq == std::string::npos) continue;
        std::string key = trim(s.substr(0, eq));
        std::string value = trim(s.substr(eq + 1));
        if (key == "work_mode") {
            if (value == "tray-only") workMode_ = WorkMode::TrayOnly;
            else if (value == "window-only") workMode_ = WorkMode::WindowOnly;
            else workMode_ = WorkMode::WindowAndTray;
        } else if (key == "start_minimized") {
            startMinimized_ = value == "1";
        } else if (key == "close_to_tray") {
            closeToTray_ = value == "1";
        } else if (key == "auto_lock_minutes") {
            autoLockMinutes_ = std::atoi(value.c_str());
        } else if (key == "notifications") {
            notificationsOn_ = value != "0";
        } else if (key == "sound") {
            soundOn_ = value != "0";
        } else if (key == "flash") {
            flashOn_ = value != "0";
        } else if (key == "passcode_salt") {
            passcodeSalt_ = value;
        } else if (key == "passcode_hash") {
            passcodeHash_ = value;
        } else if (key == "geom") {
            int x = 0, y = 0, w = 0, h = 0, mx = 0;
            if (std::sscanf(value.c_str(), "%d,%d,%d,%d,%d", &x, &y, &w, &h, &mx) == 5) {
                geometry_ = Geometry{x, y, w, h, mx != 0, true};
            }
        }
    }
    std::fclose(f);
}

void Shell::save() {
    std::string path = configPath();
    std::string dir = path.substr(0, path.find_last_of('/'));
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::FILE *f = std::fopen(path.c_str(), "w");
    if (!f) return;
    std::fprintf(f,
                 "# Telim shell settings. passcode_hash is a salted SHA-256\n"
                 "# of the local passcode — never the passcode itself.\n"
                 "work_mode=%s\n"
                 "start_minimized=%d\n"
                 "close_to_tray=%d\n"
                 "auto_lock_minutes=%d\n"
                 "notifications=%d\n"
                 "sound=%d\n"
                 "flash=%d\n"
                 "passcode_salt=%s\n"
                 "passcode_hash=%s\n"
                 "geom=%d,%d,%d,%d,%d\n",
                 workMode_ == WorkMode::TrayOnly
                     ? "tray-only"
                     : workMode_ == WorkMode::WindowOnly ? "window-only" : "window-and-tray",
                 startMinimized_ ? 1 : 0, closeToTray_ ? 1 : 0,
                 autoLockMinutes_,
                 notificationsOn_ ? 1 : 0, soundOn_ ? 1 : 0, flashOn_ ? 1 : 0,
                 passcodeSalt_.c_str(), passcodeHash_.c_str(), geometry_.x,
                 geometry_.y, geometry_.width, geometry_.height,
                 geometry_.maximized ? 1 : 0);
    std::fclose(f);
}

void Shell::setPasscode(const std::string &passcode) {
    if (passcode.empty()) {
        passcodeSalt_.clear();
        passcodeHash_.clear();
        locked_ = false;
    } else {
        passcodeSalt_ = randomSalt();
        passcodeHash_ = sha256Hex(passcodeSalt_ + ":" + passcode);
    }
    badTries_ = 0;
    save();
}

bool Shell::verifyPasscode(const std::string &attempt, std::string &error) {
    error.clear();
    if (!hasPasscode()) {
        error = "No passcode is set.";
        return false;
    }
    if (attempt.empty()) {
        error = "Enter your passcode.";
        return false;
    }
    int64_t now = nowSeconds();
    // Flood: 5 bad tries within 60 s locks out verification for 60 s.
    if (badTries_ >= 5 && now - lastBadTry_ < 60) {
        error = "Too many attempts. Try again in a minute.";
        return false;
    }
    if (now - lastBadTry_ >= 60) badTries_ = 0;
    if (sha256Hex(passcodeSalt_ + ":" + attempt) == passcodeHash_) {
        badTries_ = 0;
        return true;
    }
    badTries_++;
    lastBadTry_ = now;
    error = "Wrong passcode.";
    return false;
}

void Shell::lock() {
    if (hasPasscode()) locked_ = true;
}

void Shell::noteActivity() { lastActivity_ = nowSeconds(); }

bool Shell::autoLockDue() const {
    if (autoLockMinutes_ <= 0 || !hasPasscode() || locked_) return false;
    if (lastActivity_ == 0) return false;
    return nowSeconds() - lastActivity_ >= (int64_t)autoLockMinutes_ * 60;
}

void Shell::startEmailCodeRequest(TdClient &td, const std::string &email) {
    emailError_.clear();
    emailSendExtra_ = td.sendLoginEmailCode(email);
}

void Shell::submitEmailCode(TdClient &td, const std::string &code) {
    emailError_.clear();
    emailCheckExtra_ = td.checkLoginEmailCode(code);
}

std::string Shell::pumpEmailFlow(const std::vector<Json> &updates) {
    for (const Json &u : updates) {
        const Json *extra = u.find("@extra");
        if (!extra) continue;
        int64_t id = extra->asInt();
        std::string type = u.tdType();
        if (id == emailSendExtra_ && emailSendExtra_ != 0) {
            emailSendExtra_ = 0;
            if (type == "error") {
                if (const Json *m = u.find("message")) emailError_ = m->asString();
                return emailError_;
            }
            // EmailAddressAuthenticationCodeInfo: length + pattern.
            if (const Json *len = u.find("length")) emailCodeLength_ = (int)len->asInt();
            if (const Json *pat = u.find("email_address_pattern"))
                emailPattern_ = pat->asString();
            emailLock_ = EmailLock::WantCode;
        } else if (id == emailCheckExtra_ && emailCheckExtra_ != 0) {
            emailCheckExtra_ = 0;
            if (type == "error") {
                if (const Json *m = u.find("message")) emailError_ = m->asString();
                return emailError_;
            }
            emailLock_ = EmailLock::Done;
        }
    }
    std::string err = emailError_;
    emailError_.clear();
    return err;
}

void Shell::toggleNotifications() {
    if (notificationsOn_) {
        rememberedSound_ = soundOn_;
        rememberedFlash_ = flashOn_;
        notificationsOn_ = false;
        soundOn_ = false;
        flashOn_ = false;
    } else {
        notificationsOn_ = true;
        soundOn_ = rememberedSound_;
        flashOn_ = rememberedFlash_;
    }
    save();
}

}  // namespace telim::shell
