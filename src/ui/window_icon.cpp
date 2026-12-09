// Window icon from the embedded Fluid brand mark (Fluid pack v2).
//
// Own TU on purpose: X11/Xlib.h defines macros (Bool, Status, None,
// True, False, ...) that collide with identifiers used across Telim
// (Json::Type::Bool, Message::Status, Pane::None). This file includes
// only headers verified free of those identifiers, so the macros stay
// contained here.

#include "ui/window_icon.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "media/ffmpeg_util.h"
#include "ui/fluid_assets.h"

#ifdef __linux__
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#endif

namespace telim {

void setWindowIconFromBrand(void *nativeWindow) {
#ifdef __linux__
    if (!nativeWindow) return;
    size_t len = 0;
    const uint8_t *png = fluid_assets::brand_png(128, &len);
    if (!png) return;
    media::Image img;
    if (!media::decodeImageBytes(png, len, img) || !img.valid()) return;
    Display *dpy = XOpenDisplay(nullptr);
    if (!dpy) return;
    // _NET_WM_ICON data is CARDINAL width/height followed by ARGB
    // pixels. FFmpeg decodes to non-premultiplied RGBA; convert per
    // pixel.
    std::vector<unsigned long> data;
    data.reserve(2 + (size_t)img.w * img.h);
    data.push_back((unsigned long)img.w);
    data.push_back((unsigned long)img.h);
    for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
        unsigned long a = img.rgba[i + 3], r = img.rgba[i];
        unsigned long g = img.rgba[i + 1], b = img.rgba[i + 2];
        data.push_back((a << 24) | (r << 16) | (g << 8) | b);
    }
    Atom netWmIcon = XInternAtom(dpy, "_NET_WM_ICON", False);
    XChangeProperty(dpy, (Window)nativeWindow, netWmIcon, XA_CARDINAL, 32,
                    PropModeReplace, (unsigned char *)data.data(),
                    (int)data.size());
    XFlush(dpy);
    XCloseDisplay(dpy);
#else
    (void)nativeWindow;
#endif
}

}  // namespace telim
