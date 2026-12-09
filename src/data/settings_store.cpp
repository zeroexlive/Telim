// Telim — local settings store implementation.
// Fresh code; behaviour reference only (see settings_store.h).

#include "data/settings_store.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace telim::settings {

namespace {

std::string defaultPath() {
    const char *home = std::getenv("HOME");
    std::string base = home ? home : "";
    return base + "/.config/telim/settings.conf";
}

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

}  // namespace

void Store::load() {
    values_.clear();
    if (path_.empty()) path_ = defaultPath();
    std::ifstream in(path_);
    if (!in) return;  // missing file -> defaults
    std::string line;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        values_[trim(line.substr(0, eq))] = trim(line.substr(eq + 1));
    }
}

void Store::save() const {
    if (path_.empty()) return;
    std::string dir = path_.substr(0, path_.rfind('/'));
    if (!dir.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
    }
    std::ofstream out(path_);
    if (!out) return;
    out << "# Telim local settings (KEY=VALUE). Server-synced settings\n"
           "# (privacy, sessions, TTL, folders, ...) live on the server\n"
           "# and are NOT stored here.\n";
    for (const auto &kv : values_) out << kv.first << '=' << kv.second << '\n';
}

std::string Store::get(const std::string &key,
                       const std::string &fallback) const {
    auto it = values_.find(key);
    return it == values_.end() ? fallback : it->second;
}

void Store::set(const std::string &key, const std::string &value) {
    values_[key] = value;
}

bool Store::getBool(const std::string &key, bool fallback) const {
    auto it = values_.find(key);
    if (it == values_.end()) return fallback;
    return it->second == "1" || it->second == "true" || it->second == "yes";
}

int64_t Store::getInt(const std::string &key, int64_t fallback) const {
    auto it = values_.find(key);
    if (it == values_.end()) return fallback;
    try {
        return std::stoll(it->second);
    } catch (...) {
        return fallback;
    }
}

// ---------------------------------------------------------------- shortcuts
std::vector<std::pair<std::string, std::string>> defaultShortcuts() {
    return {
        {"Search", "Ctrl+K"},
        {"Previous chat", "Alt+Up"},
        {"Next chat", "Alt+Down"},
        {"First chat", "Ctrl+1"},
        {"Saved Messages", "Ctrl+0"},
        {"Show all chats", "Ctrl+Shift+A"},
        {"Archive chat", "Ctrl+Shift+E"},
        {"Read chat", "Ctrl+Shift+R"},
        {"Send message", "Enter"},
        {"Silent send", "Ctrl+Enter"},
        {"Schedule send", "Ctrl+Shift+Enter"},
        {"Record voice", "Ctrl+Shift+V"},
        {"Lock app", "Ctrl+L"},
        {"Close window", "Ctrl+W"},
        {"Minimise window", "Ctrl+M"},
        {"Quit", "Ctrl+Q"},
        {"Reopen closed window", "Ctrl+Shift+T"},
        {"Show chat menu", "Ctrl+."},
        {"Admin log", "Ctrl+Shift+L"},
    };
}

std::string Store::shortcut(const std::string &command) const {
    auto it = values_.find("shortcut:" + command);
    if (it != values_.end()) return it->second;
    for (const auto &kv : defaultShortcuts())
        if (kv.first == command) return kv.second;
    return "";
}

void Store::setShortcut(const std::string &command, const std::string &keys) {
    values_["shortcut:" + command] = keys;
}

void Store::clearShortcut(const std::string &command) {
    values_["shortcut:" + command] = "";
}

void Store::resetShortcuts() {
    for (const auto &kv : defaultShortcuts())
        values_["shortcut:" + kv.first] = kv.second;
}

std::vector<std::string> Store::shortcutCommands() const {
    std::vector<std::string> out;
    for (const auto &kv : defaultShortcuts()) out.push_back(kv.first);
    return out;
}

// ---------------------------------------------------------------- experimental
std::vector<std::pair<std::string, std::string>> experimentalFlagList() {
    return {
        {"profile-media-tabs",
         "Show shared media as tabs in the profile pane instead of "
         "counted buttons"},
        {"adaptive-layout",
         "Use the adaptive (wide) chat layout when the window is wide"},
        {"auto-night-mode", "Switch to the dark theme automatically at night"},
        {"custom-font", "Allow a custom interface font family"},
        {"media-grid-zoom", "Remember the shared-media grid zoom step"},
        {"story-stealth", "Enable story stealth mode (hide views)"},
        {"chat-themes", "Allow per-chat themes and wallpapers"},
        {"inline-bots", "Enable inline bot results in the composer"},
    };
}

bool Store::experimental(const std::string &flag) const {
    return getBool("experimental:" + flag, false);
}

void Store::setExperimental(const std::string &flag, bool v) {
    setBool("experimental:" + flag, v);
}

void Store::resetExperimental() {
    for (const auto &kv : experimentalFlagList())
        values_["experimental:" + kv.first] = "0";
}

std::vector<std::string> Store::experimentalFlags() const {
    std::vector<std::string> out;
    for (const auto &kv : experimentalFlagList()) out.push_back(kv.first);
    return out;
}

}  // namespace telim::settings
