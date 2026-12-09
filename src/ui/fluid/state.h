// Telim Fluid UI state — the persistent UI state the design system
// requires the application (not the paint callbacks) to own: theme,
// density, list filter, inspector visibility/tab, split ratios and the
// single-pane view. Saved to ~/.config/telim/fluid.conf (key=value, one
// per line); a missing or malformed file just yields the defaults.
// Theme/density/filter state is UI state only — it never carries
// credentials or chat content.

#pragma once

#include <string>

namespace fluid {

enum class ChatFilter {
    All,       // every chat (tab bar: All)
    Unread,    // tab bar: Unread
    Groups,    // tab bar: Groups
    Channels,  // tab bar: Channels
    Personal,  // rail: 1:1 chats
    Bots,      // rail: bots
    Saved,     // rail: Saved Messages
    Archive,   // rail: archived chats (P1 has no archive flag; shows empty state)
};

const char *fluid_filter_name(ChatFilter f);

// The four list tabs (All / Unread / Groups / Channels), in order.
inline constexpr int kFluidTabCount = 4;
ChatFilter fluid_tab_filter(int tab);

struct FluidState {
    bool dark = false;
    bool reducedMotion = false;
    bool compactDensity = false;  // compact rows (56px) vs comfortable (68px)
    // Chat-background wallpaper id: "" = none (default — the current
    // look is unchanged), else "flow" | "orbit" | "doodle" | "mesh"
    // (Fluid pack v2 ids). The chat column itself is painted by the
    // caller (main.cpp); this field is only the persisted choice.
    std::string wallpaper;
    ChatFilter filter = ChatFilter::All;
    bool inspectorOpen = true;
    int inspectorTab = 0;  // 0 Media, 1 Files, 2 Links, 3 Voice
    bool settingsOpen = false;
    // Split ratios (fractions of the available width; dragged by the user).
    float listRatio = 0.30f;  // list share of (viewport - rail)
    float chatRatio = 0.70f;  // chat share of (rest after the list)
    bool singleShowChat = false;  // <720px: show the chat instead of the list

    void load();        // from ~/.config/telim/fluid.conf (defaults on failure)
    void save() const;  // to ~/.config/telim/fluid.conf
};

std::string fluid_config_path();

}  // namespace fluid
