// Window icon from the embedded Fluid brand mark.
//
// The implementation lives in its own TU because X11/Xlib.h defines
// macros (Bool, Status, None, True, False, ...) that collide with
// identifiers used across Telim (Json::Type::Bool, Message::Status,
// Pane::None); no TU that includes X11 may include those headers.

#pragma once

namespace telim {

// Set the window icon (_NET_WM_ICON) from the embedded Fluid brand
// mark (128px). X11/Linux only; no-op on other platforms and when the
// brand PNG is absent or undecodable. `nativeWindow` is the platform
// window handle (X11 Window, as returned by cui_app_native_window).
void setWindowIconFromBrand(void *nativeWindow);

}  // namespace telim
