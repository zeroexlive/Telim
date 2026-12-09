// Telim — shared RGBA image type.
//
// One plain pixel buffer used by the media pipeline: FFmpeg decoding
// produces it, the photo editor transforms it, the viewer draws it.
// RGBA8, tightly packed rows, origin top-left. Fresh code; the layout is
// deliberately boring so every module can share it without a dependency.

#pragma once

#include <cstdint>
#include <vector>

namespace telim::media {

// A decoded still image (or one video frame) as RGBA8 pixels.
struct Image {
    int w = 0;
    int h = 0;
    std::vector<uint8_t> rgba;  // w * h * 4 bytes, row-major, top-left first

    bool valid() const { return w > 0 && h > 0 && rgba.size() == (size_t)w * h * 4; }
    void clear() { w = 0; h = 0; rgba.clear(); }
};

}  // namespace telim::media
