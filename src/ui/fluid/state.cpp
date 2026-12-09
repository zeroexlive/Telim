// Telim Fluid UI state persistence — see state.h.
#include "state.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace fluid {

namespace {

std::string configDir() {
    const char *home = std::getenv("HOME");
    if (!home || !*home) home = ".";
    return std::string(home) + "/.config/telim";
}

bool parseBool(const char *v) { return v && (std::strcmp(v, "1") == 0 || std::strcmp(v, "true") == 0); }

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace

std::string fluid_config_path() { return configDir() + "/fluid.conf"; }

const char *fluid_filter_name(ChatFilter f) {
    switch (f) {
        case ChatFilter::All: return "All";
        case ChatFilter::Unread: return "Unread";
        case ChatFilter::Groups: return "Groups";
        case ChatFilter::Channels: return "Channels";
        case ChatFilter::Personal: return "Personal";
        case ChatFilter::Bots: return "Bots";
        case ChatFilter::Saved: return "Saved";
        case ChatFilter::Archive: return "Archive";
    }
    return "All";
}

ChatFilter fluid_tab_filter(int tab) {
    switch (tab) {
        case 1: return ChatFilter::Unread;
        case 2: return ChatFilter::Groups;
        case 3: return ChatFilter::Channels;
        default: return ChatFilter::All;
    }
}

void FluidState::load() {
    FILE *f = std::fopen(fluid_config_path().c_str(), "r");
    if (!f) return;
    char line[256];
    while (std::fgets(line, sizeof line, f)) {
        char *eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *v = eq + 1;
        // Strip trailing newline.
        size_t n = std::strlen(v);
        while (n > 0 && (v[n - 1] == '\n' || v[n - 1] == '\r')) v[--n] = '\0';
        if (std::strcmp(line, "dark") == 0) dark = parseBool(v);
        else if (std::strcmp(line, "reduced_motion") == 0) reducedMotion = parseBool(v);
        else if (std::strcmp(line, "compact") == 0) compactDensity = parseBool(v);
        else if (std::strcmp(line, "inspector_open") == 0) inspectorOpen = parseBool(v);
        else if (std::strcmp(line, "inspector_tab") == 0) inspectorTab = std::atoi(v);
        else if (std::strcmp(line, "list_ratio") == 0) listRatio = clampf((float)std::atof(v), 0.15f, 0.60f);
        else if (std::strcmp(line, "chat_ratio") == 0) chatRatio = clampf((float)std::atof(v), 0.40f, 0.95f);
        else if (std::strcmp(line, "filter") == 0) {
            for (int i = 0; i < 8; i++) {
                ChatFilter c = static_cast<ChatFilter>(i);
                if (std::strcmp(v, fluid_filter_name(c)) == 0) filter = c;
            }
        }
        else if (std::strcmp(line, "wallpaper") == 0) {
            // Only the four Fluid pack ids persist; anything else
            // (including a stale/unknown value) means "none".
            if (std::strcmp(v, "flow") == 0 || std::strcmp(v, "orbit") == 0 ||
                std::strcmp(v, "doodle") == 0 || std::strcmp(v, "mesh") == 0)
                wallpaper = v;
            else
                wallpaper.clear();
        }
    }
    std::fclose(f);
    if (inspectorTab < 0 || inspectorTab > 3) inspectorTab = 0;
}

void FluidState::save() const {
    std::string dir = configDir();
    // mkdir only creates one level: ~/.config may not exist yet.
    const char *home = std::getenv("HOME");
    if (home && *home) {
        std::string cfg = std::string(home) + "/.config";
        mkdir(cfg.c_str(), 0700);
    }
    mkdir(dir.c_str(), 0700);  // best effort; a missing dir just loses persistence
    FILE *f = std::fopen(fluid_config_path().c_str(), "w");
    if (!f) return;
    std::fprintf(f, "dark=%d\n", dark ? 1 : 0);
    std::fprintf(f, "reduced_motion=%d\n", reducedMotion ? 1 : 0);
    std::fprintf(f, "compact=%d\n", compactDensity ? 1 : 0);
    std::fprintf(f, "inspector_open=%d\n", inspectorOpen ? 1 : 0);
    std::fprintf(f, "inspector_tab=%d\n", inspectorTab);
    std::fprintf(f, "list_ratio=%.3f\n", listRatio);
    std::fprintf(f, "chat_ratio=%.3f\n", chatRatio);
    std::fprintf(f, "filter=%s\n", fluid_filter_name(filter));
    std::fprintf(f, "wallpaper=%s\n", wallpaper.c_str());
    std::fclose(f);
}

}  // namespace fluid
