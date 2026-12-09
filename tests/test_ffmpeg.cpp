// Telim — FFmpeg wrapper tests (decode only, linked library).
// No display needed. Fixtures: tests/fixtures (photo.png,
// photo2.jpg, video.mp4, voice.wav, audio.mp3, anim.gif).
//
// Compile (from ~/workspace/telim/Telim):
//   g++ -std=c++17 -Wall -Wextra -I src tests/test_ffmpeg.cpp 
//     src/media/ffmpeg_util.cpp -o /tmp/test_ffmpeg 
//     $(pkg-config --cflags --libs libavformat libavcodec libswscale 
//       libswresample libavfilter) && /tmp/test_ffmpeg
//
// The RestrictToCustomIO privacy property (ffmpeg_util.cpp: the
// format context's protocol whitelist is cleared so FFmpeg can only
// read through the caller's IO) is verified indirectly here: decoding
// from bytes already in memory works with no file on disk, and a
// network URL is not openable (probeFile returns Unknown for
// http://...). The demuxers never open a filename or URL themselves
// — VideoDecoder/AudioStreamDecoder only take an IoReader.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "media/ffmpeg_util.h"

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char *what) {
    g_checks++;
    if (!ok) {
        g_failures++;
        std::fprintf(stderr, "FAIL: %s\n", what);
    }
}

std::string findFixtures() {
    if (const char *e = std::getenv("TELIM_FIXTURES_DIR")) {
        if (std::filesystem::is_directory(e)) return e;
    }
    for (const char *cand : {"../tests/fixtures", "tests/fixtures",
                             "/home/hatch/workspace/telim/Telim/tests/fixtures"}) {
        if (std::filesystem::is_directory(cand)) return cand;
    }
    return "";
}

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

}  // namespace

int main() {
    using namespace telim::media;
    std::string fixtures = findFixtures();
    if (fixtures.empty()) {
        std::printf("test_ffmpeg: no fixtures dir — nothing to test\n");
        return 1;
    }

    // Probe: kinds, dimensions, duration.
    MediaInfo photo = probeFile(fixtures + "/photo.png");
    check(photo.kind == MediaKind::Photo, "probe: photo.png is Image");
    check(photo.width == 640 && photo.height == 480,
          "probe: photo.png is 640x480");
    MediaInfo video = probeFile(fixtures + "/video.mp4");
    check(video.kind == MediaKind::Video, "probe: video.mp4 is Video");
    check(video.width == 320 && video.height == 240,
          "probe: video.mp4 is 320x240");
    check(video.hasAudio && video.hasVideo,
          "probe: video.mp4 has audio and video");
    check(video.durationSeconds > 2.5 && video.durationSeconds < 3.5,
          "probe: video.mp4 duration ~3 s");
    MediaInfo voice = probeFile(fixtures + "/voice.wav");
    check(voice.kind == MediaKind::Audio, "probe: voice.wav is Audio");
    check(voice.hasAudio && !voice.hasVideo,
          "probe: voice.wav audio only");
    MediaInfo missing = probeFile(fixtures + "/no-such-file.png");
    check(missing.kind == MediaKind::Unknown,
          "probe: missing file is Unknown");
    // RestrictToCustomIO: no network protocol is openable.
    MediaInfo url = probeFile("http://127.0.0.1:9/nope.mp4");
    check(url.kind == MediaKind::Unknown,
          "probe: http URL is not openable (custom IO only)");

    // Still-image decode (PNG + JPEG) and the bytes path (custom IO).
    Image img;
    check(decodeImageFile(fixtures + "/photo.png", img) && img.valid(),
          "decode: photo.png decodes");
    check(img.w == 640 && img.h == 480, "decode: photo.png size");
    check(img.rgba.size() == (size_t)640 * 480 * 4,
          "decode: photo.png RGBA size");
    Image jpg;
    check(decodeImageFile(fixtures + "/photo2.jpg", jpg) && jpg.valid(),
          "decode: photo2.jpg decodes");
    std::vector<uint8_t> pngBytes = readFile(fixtures + "/photo.png");
    check(!pngBytes.empty(), "decode: fixture PNG bytes read");
    Image fromBytes;
    check(decodeImageBytes(pngBytes.data(), pngBytes.size(), fromBytes) &&
              fromBytes.valid(),
          "decode: PNG bytes decode without a file on disk (custom IO)");
    check(fromBytes.w == img.w && fromBytes.h == img.h,
          "decode: bytes decode matches file decode");
    Image bad;
    check(!decodeImageFile(fixtures + "/doc.txt", bad),
          "decode: a text file does not decode as an image");

    // PNG round-trip: encode the decoded photo, decode it back.
    std::vector<uint8_t> encoded;
    check(encodePng(img, encoded) && !encoded.empty(),
          "encode: photo encodes to PNG bytes");
    check(encoded.size() > 8 && encoded[0] == 0x89 && encoded[1] == 'P' &&
              encoded[2] == 'N' && encoded[3] == 'G',
          "encode: PNG signature");
    Image roundTrip;
    check(decodeImageBytes(encoded.data(), encoded.size(), roundTrip) &&
              roundTrip.valid() && roundTrip.w == img.w &&
              roundTrip.h == img.h,
          "encode: PNG round-trip decodes to the same size");

    // Audio decode: WAV -> stereo s16 48 kHz.
    std::vector<int16_t> pcm;
    int rate = 0, channels = 0;
    check(decodeAudioFile(fixtures + "/voice.wav", pcm, rate, channels),
          "audio: voice.wav decodes");
    check(rate == 48000 && channels == 2,
          "audio: decoded to 48 kHz stereo");
    check(pcm.size() > 48000 * 2 * 1.5,
          "audio: ~2 s of PCM decoded");
    std::vector<int16_t> mp3;
    check(decodeAudioFile(fixtures + "/audio.mp3", mp3, rate, channels) &&
              !mp3.empty(),
          "audio: audio.mp3 decodes");
    // Waveform peaks: 50 spans/s, values in 0..1, non-trivial for a tone.
    std::vector<float> peaks = waveformPeaks(fixtures + "/voice.wav");
    check(peaks.size() >= 90 && peaks.size() <= 110,
          "waveform: ~100 peaks for 2 s (50/s)");
    bool inRange = true, nonZero = false;
    for (float p : peaks) {
        if (p < 0 || p > 1) inRange = false;
        if (p > 0.05f) nonZero = true;
    }
    check(inRange, "waveform: peaks in 0..1");
    check(nonZero, "waveform: tone produces non-zero peaks");

    // Frame generator: the GIF decodes frames (count()/rate() are 0
    // by contract — see ffmpeg_util.h).
    FrameGenerator gen;
    check(gen.openFile(fixtures + "/anim.gif"), "frames: GIF opens");
    check(gen.count() == 0 && gen.rate() == 0.0,
          "frames: count()/rate() are 0 by contract");
    Image frame;
    double dur = 0;
    check(gen.renderNext(frame, 160, 120, dur) && frame.valid(),
          "frames: first GIF frame renders");
    check(dur > 0, "frames: frame duration reported");
    gen.jumpToStart();
    check(gen.renderNext(frame, 160, 120, dur) && frame.valid(),
          "frames: jumpToStart re-renders the first frame");

    // Video decoder: sequential frames from the fixture video.
    VideoDecoder dec;
    check(dec.open(fixtures + "/video.mp4"), "video decoder: opens");
    check(dec.width() == 320 && dec.height() == 240,
          "video decoder: 320x240");
    Image vframe;
    double pts = 0;
    int frames = 0;
    while (dec.nextFrame(vframe, pts) && frames < 100) frames++;
    check(frames >= 50, "video decoder: decodes most of 69 frames");
    check(pts > 2.0, "video decoder: pts reaches past 2 s");

    std::printf("test_ffmpeg: %d checks, %d failures\n", g_checks,
                g_failures);
    return g_failures == 0 ? 0 : 1;
}
