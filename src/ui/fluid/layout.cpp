// Telim Fluid shell layout — see layout.h.
#include "layout.h"

namespace fluid {

FluidShell fluid_shell(float viewportW, bool inspectorOpen) {
    FluidShell s;
    s.railW = fluid_rail_width(viewportW);
    s.listW = fluid_list_width(viewportW);
    s.singlePane = viewportW < 720;
    s.compactRail = viewportW >= 720 && viewportW < 900;

    if (!inspectorOpen) {
        s.inspector = InspectorMode::Hidden;
        s.inspectorW = 0;
        return s;
    }
    if (viewportW >= 1180) {
        // Dock only while >= 420px remains for the chat column.
        float chatLeft = viewportW - s.railW - s.listW - 306;
        if (chatLeft >= 420) {
            s.inspector = InspectorMode::Docked;
            s.inspectorW = 306;
        } else {
            s.inspector = InspectorMode::Overlay;
        }
    } else {
        s.inspector = InspectorMode::Overlay;
    }
    return s;
}

}  // namespace fluid
