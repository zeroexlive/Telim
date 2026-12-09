// Tiny headless test for the pure Fluid modules (layout + state).
// Compile: g++ -std=c++17 -I src tests/test_fluid.cpp src/ui/fluid/layout.cpp
//          src/ui/fluid/state.cpp -o /tmp/test_fluid && /tmp/test_fluid
// No CUI dependency: layout/state are pure logic + stdio.
#include <cstdio>
#include <cstdlib>

#include "ui/fluid/layout.h"
#include "ui/fluid/state.h"

static int failures = 0;
#define CHECK(cond) do { \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

int main() {
    using namespace fluid;
    // 1440x900, inspector open: full 4 columns, docked inspector.
    FluidShell s = fluid_shell(1440, true);
    CHECK(s.railW == 76 && s.listW == 320 && s.inspectorW == 306);
    CHECK(s.inspector == InspectorMode::Docked && !s.singlePane && !s.compactRail);
    // Inspector closed: hidden.
    s = fluid_shell(1440, false);
    CHECK(s.inspector == InspectorMode::Hidden && s.inspectorW == 0);
    // 1180 exactly: chat left = 1180-76-320-306 = 478 >= 420 -> docked.
    s = fluid_shell(1180, true);
    CHECK(s.inspector == InspectorMode::Docked);
    // 1100: chat left = 1100-76-290-306 = 428 >= 420 -> still docked? No:
    // 900-1179 uses list 290, so 1100-76-290-306 = 428 >= 420, but the
    // rule says 900-1179 always overlays. Verify overlay.
    s = fluid_shell(1100, true);
    CHECK(s.inspector == InspectorMode::Overlay && s.listW == 290);
    // 1024: overlay, list 290.
    s = fluid_shell(1024, true);
    CHECK(s.inspector == InspectorMode::Overlay && s.listW == 290 && s.railW == 76);
    // 800: compact rail 64, list 260, overlay.
    s = fluid_shell(800, true);
    CHECK(s.railW == 64 && s.listW == 260 && s.compactRail &&
          s.inspector == InspectorMode::Overlay && !s.singlePane);
    // 719: single pane, no rail.
    s = fluid_shell(719, true);
    CHECK(s.singlePane && s.railW == 0 && s.inspector == InspectorMode::Overlay);
    // 640: single pane.
    s = fluid_shell(640, false);
    CHECK(s.singlePane && s.inspector == InspectorMode::Hidden);
    // Token width helpers.
    CHECK(fluid_list_width(1440) == 320 && fluid_list_width(1000) == 290 &&
          fluid_list_width(800) == 260 && fluid_rail_width(800) == 64 &&
          fluid_rail_width(1440) == 76 && fluid_rail_width(600) == 0);
    // Tab filters.
    CHECK(fluid_tab_filter(0) == ChatFilter::All &&
          fluid_tab_filter(1) == ChatFilter::Unread &&
          fluid_tab_filter(2) == ChatFilter::Groups &&
          fluid_tab_filter(3) == ChatFilter::Channels);
    // State round-trip through a temp HOME.
    const char *oldHome = std::getenv("HOME");
    std::string tmpHome = "/tmp/test_fluid_home";
    std::string cmd = "rm -rf " + tmpHome + " && mkdir -p " + tmpHome;
    int sysRc = std::system(cmd.c_str());
    (void)sysRc;  // setup only; a failure surfaces as a CHECK below
    setenv("HOME", tmpHome.c_str(), 1);
    FluidState st;
    st.dark = true;
    st.compactDensity = true;
    st.reducedMotion = true;
    st.inspectorOpen = false;
    st.inspectorTab = 2;
    st.listRatio = 0.42f;
    st.chatRatio = 0.81f;
    st.filter = ChatFilter::Bots;
    st.save();
    FluidState st2;
    st2.load();
    CHECK(st2.dark && st2.compactDensity && st2.reducedMotion);
    CHECK(!st2.inspectorOpen && st2.inspectorTab == 2);
    CHECK(st2.listRatio > 0.41f && st2.listRatio < 0.43f);
    CHECK(st2.chatRatio > 0.80f && st2.chatRatio < 0.82f);
    CHECK(st2.filter == ChatFilter::Bots);
    // Defaults when the file is missing.
    sysRc = std::system(("rm -rf " + tmpHome).c_str());
    (void)sysRc;
    FluidState st3;
    st3.load();
    CHECK(!st3.dark && !st3.compactDensity && st3.inspectorOpen &&
          st3.filter == ChatFilter::All);
    if (oldHome) setenv("HOME", oldHome, 1);

    if (failures == 0) std::printf("fluid layout/state tests: all checks passed\n");
    else std::printf("fluid layout/state tests: %d FAILURES\n", failures);
    return failures == 0 ? 0 : 1;
}
