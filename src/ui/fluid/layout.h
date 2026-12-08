// Telim Fluid shell layout — responsive rules from DESIGN_SYSTEM.md.
//
// Pure computation (no CUI dependency): given the viewport size and
// whether the inspector is open, it returns the column geometry. The
// screens in main.cpp turn this into boxes/splits.
//
// Breakpoints (tokens.json): full 1180, compact 900, single 720.
//   >= 1180: rail 76, list 320, inspector 306 docked — but only while at
//            least 420px remains for the chat column; otherwise the
//            inspector becomes an overlay (or stays hidden when closed).
//   900-1179: rail 76, list ~290, inspector overlays when open.
//   720-899:  compact rail 64, list 260, inspector overlays when open.
//   < 720:    single workspace, no rail; the list and the chat are shown
//            one at a time (the caller switches with a Back button).

#pragma once

namespace fluid {

enum class InspectorMode { Docked, Overlay, Hidden };

struct FluidShell {
    float railW = 0;       // 0 when the rail is hidden (< 720)
    float listW = 0;       // 0 in single-pane chat view
    float inspectorW = 0;  // 0 unless docked
    InspectorMode inspector = InspectorMode::Hidden;
    bool singlePane = false;  // < 720: list and chat shown one at a time
    bool compactRail = false; // 720-899: narrower rail
};

FluidShell fluid_shell(float viewportW, bool inspectorOpen);

// Token widths, for callers that size splits from pixels.
inline float fluid_rail_width(float viewportW) {
    if (viewportW < 720) return 0;
    if (viewportW < 900) return 64;
    return 76;
}
inline float fluid_list_width(float viewportW) {
    if (viewportW < 720) return viewportW;  // single pane: list fills
    if (viewportW < 900) return 260;
    if (viewportW < 1180) return 290;
    return 320;
}

}  // namespace fluid
