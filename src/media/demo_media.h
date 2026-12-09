// Telim — app-side demo-media generation.
//
// The mock Media chat (and the mock stories + the photo-editor demo)
// used to be backed by binary fixture files in tests/fixtures/.
// Those binaries were deleted in `adcfa63` (tests generate their
// media in-test now, see tests/media_gen.h), so a plain checkout
// lost the Media chat: the findFixturesDir() sentinel in main.cpp
// hides it when the fixture files are absent.
//
// This module restores it without putting any binary back in the
// repo: the same demo files are generated at runtime, on first
// mock-mode use, into a per-user cache dir (never into the repo
// tree). The generation approach is adapted from tests/media_gen.h
// (FFmpeg-native: PNG pattern, MJPEG, MPEG-4+AAC MP4, PCM WAV,
// libmp3lame MP3, PAL8 GIF) — the same encoders, the same test
// pattern — moved into a small runtime helper. Generated files are
// cache, not source: they are never committed, and a stale or
// partial cache is regenerated.
//
// TELIM_FIXTURES_DIR still wins: main.cpp uses a real fixtures dir
// when one exists and only falls back to ensureDemoMedia() when it
// does not. TELIM_DEMO_MEDIA_DIR overrides the cache dir (tests).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace telim::media {

// The demo files, in the same names main.cpp's mock Media chat uses.
inline const char *kDemoMediaFiles[] = {
    "photo.png", "photo2.jpg", "video.mp4", "voice.wav",
    "audio.mp3", "anim.gif", "doc.txt",
};
inline constexpr int kDemoMediaFileCount = 7;

// Cache dir for generated demo media (env override first).
std::string demoMediaDir();
// True when every demo file exists and is non-empty in `dir`.
bool demoMediaComplete(const std::string &dir);
// Generates any missing demo files into demoMediaDir() (creating it
// first). Returns true when the dir is complete afterwards; on
// failure returns false and fills *error. Never writes into the repo.
bool ensureDemoMedia(std::string &dirOut, std::string *error = nullptr);

// The deterministic test-pattern image (colour bars + gradient),
// shared with the tests' makeTestPattern. `frame` shifts the pattern
// so consecutive video/GIF frames differ.
struct DemoImage {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;  // w*h*4
};
DemoImage makeDemoPattern(int w, int h, int frame = 0);

// Fragmented MP4 (one moof+mdat fragment per keyframe) with the same
// test-pattern video + AAC audio as the demo video.mp4. The live-
// stream segment mock splits it at fragment boundaries: every
// segment starts at a box boundary, so init + live-fragment splices
// on a resync stay demuxable. A plain MP4 cannot be produced
// progressively with moov first, so a live "MPEG-4" segment stream
// must be fragmented — this is the form the mock simulates.
bool writeFragmentedMp4File(const std::string &path, int w, int h,
                            double seconds, int fps = 25);

}  // namespace telim::media
