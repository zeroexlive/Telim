// Telim — media tests (streaming state machine, audio engine,
// file-type detection). No display needed; the audio engine runs in
// silent mode when no PulseAudio server is reachable.
//
// The media under test (video.mp4, voice.wav) is generated in-test by
// tests/media_gen.h into a temp dir — there are no fixture files to
// read. Generation failure is a loud test failure, never a skip; the
// RangeFile/player checks always run.
//
// Compile (from ~/workspace/telim/Telim):
//   g++ -std=c++17 -Wall -Wextra -I src tests/test_media.cpp
//     src/media/streaming.cpp src/media/audio.cpp
//     src/media/ffmpeg_util.cpp -o /tmp/test_media
//     $(pkg-config --cflags --libs libavformat libavcodec libswscale
//       libswresample libavfilter libpulse-simple) && /tmp/test_media

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

// FFmpeg's 6.1 headers carry no extern "C" guards of their own, so
// the include must be wrapped explicitly — exactly as
// src/media/ffmpeg_util.cpp does (and as media_gen.h does for its
// FFmpeg includes). Without this, av_strerror is declared with C++
// linkage and the link fails.
extern "C" {
#include <libavutil/error.h>
}

#include "media/audio.h"
#include "media/ffmpeg_util.h"
#include "media/streaming.h"
#include "media_gen.h"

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

double nowSeconds() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

void testRangeLoader() {
    using namespace telim::media;
    // Priority: higher first, then lowest offset.
    RangeLoader l(1024 * 1024);
    l.requestRange(512 * 1024, 256 * 1024, 1);   // low priority, mid file
    l.requestRange(0, 256 * 1024, 16);           // high priority, header
    l.requestRange(256 * 1024, 256 * 1024, 8);   // mid priority
    int64_t off = -1, lim = -1;
    int prio = -1;
    check(l.nextFetch(off, lim, prio) && off == 0 && prio == 16,
          "loader: header (priority 16) fetched first");
    check(l.nextFetch(off, lim, prio) && off == 256 * 1024 && prio == 8,
          "loader: mid range (priority 8) second");
    check(l.nextFetch(off, lim, prio) && off == 512 * 1024 && prio == 1,
          "loader: low range (priority 1) last");
    check(!l.nextFetch(off, lim, prio),
          "loader: nothing left to fetch while all in flight");
    check(l.inFlight() == 3, "loader: 3 ranges in flight");
    // Dedup: re-requesting a downloaded range is a no-op.
    l.markFetched(0, 256 * 1024);
    l.requestRange(0, 256 * 1024, 16);
    check(l.inFlight() == 2, "loader: downloaded range not re-requested");
    // markFailed drops the range from in-flight WITHOUT re-queueing
    // (the player's reprioritise() requests it again); a fresh
    // requestRange re-queues it.
    l.markFailed(256 * 1024, 256 * 1024);
    check(!l.nextFetch(off, lim, prio),
          "loader: failed range is not re-queued by markFailed alone");
    l.requestRange(256 * 1024, 256 * 1024, 8);
    check(l.nextFetch(off, lim, prio) && off == 256 * 1024,
          "loader: failed range re-queued by a fresh request");
    check(l.progress() == 0.25, "loader: progress 0.25 after one chunk");
    l.markFetched(256 * 1024, 256 * 1024);
    l.markFetched(512 * 1024, 256 * 1024);
    l.markFetched(768 * 1024, 256 * 1024);
    check(l.complete(), "loader: complete after all chunks");
    check(l.progress() == 1.0, "loader: progress 1.0 when complete");
}

void testRangeFile(const std::string &dir) {
    using namespace telim::media;
    // Local mode: the whole file is present from the start.
    RangeFile f;
    std::string video = dir + "/video.mp4";
    check(f.openLocal(video), "range file: openLocal(video.mp4)");
    check(f.complete(), "range file: local file complete");
    check(f.progress() == 1.0, "range file: local progress 1.0");
    check(f.downloadedUntil(0) == f.size(),
          "range file: downloadedUntil(0) == size");
    std::vector<uint8_t> buf(16);
    check(f.readAt(0, buf.data(), buf.size()) == 16,
          "range file: readAt returns the bytes");
    check(f.hasRange(0, 16), "range file: hasRange(0, 16)");

    // Stream mode: sparse temp file, gap reads return EAGAIN.
    std::string tmp =
        std::filesystem::temp_directory_path().string() + "/telim-test-rf.bin";
    RangeFile s;
    check(s.create(tmp, 1024), "range file: create sparse temp file");
    check(!s.complete(), "range file: stream file incomplete");
    check(s.downloadedUntil(0) == 0, "range file: nothing downloaded yet");
    RangeFileView view(&s);
    uint8_t b[8] = {};
    int r = view.read(b, 8);
    check(r == AVERROR(EAGAIN), "range file view: gap read returns EAGAIN");
    // Write the first 512 bytes, then the view can read them.
    std::vector<uint8_t> data(512, 0xAB);
    check(s.writeAt(0, data.data(), data.size()),
          "range file: writeAt first half");
    check(s.downloadedUntil(0) == 512,
          "range file: downloadedUntil(0) == 512 after write");
    check(view.seek(0, SEEK_SET) == 0, "range file view: seek to 0");
    r = view.read(b, 8);
    check(r == 8 && b[0] == 0xAB,
          "range file view: reads written bytes");
    check(view.seek(512, SEEK_SET) == 512, "range file view: seek to gap");
    r = view.read(b, 8);
    check(r == AVERROR(EAGAIN), "range file view: gap after written range");
    std::filesystem::remove(tmp);
}

void testPlayerLocal(const std::string &dir) {
    using namespace telim::media;
    StreamPlayer p;
    check(p.openLocal(dir + "/video.mp4"),
          "player: openLocal(video.mp4)");
    check(p.stage() == StreamStage::Ready ||
              p.stage() == StreamStage::Initializing,
          "player: stage Ready/Initializing after openLocal");
    check(p.durationSeconds() > 2.5 && p.durationSeconds() < 3.5,
          "player: duration ~3 s");
    p.setSpeed(3.0);
    check(p.speed() == 2.5, "player: speed clamps to 2.5");
    p.setSpeed(0.1);
    check(p.speed() == 0.5, "player: speed clamps to 0.5");
    p.setSpeed(1.0);
    p.play();
    check(p.playing(), "player: playing after play()");
    // Tick the clock forward in 50 ms steps; a frame must appear and
    // the position must advance (the loop only stops once both are
    // true — the first tick decodes a frame with dt == 0, so breaking
    // on the frame alone would see position 0).
    double t = nowSeconds();
    bool gotFrame = false;
    for (int i = 0; i < 60; i++) {
        t += 0.05;
        if (p.tick(t)) gotFrame = true;
        if (gotFrame && p.hasFrame() && p.positionSeconds() > 0) break;
    }
    check(gotFrame, "player: a video frame decodes while playing");
    check(p.hasFrame(), "player: hasFrame after tick");
    check(p.currentFrame().valid(), "player: current frame is a valid image");
    check(p.positionSeconds() > 0, "player: position advances while playing");
    p.pause();
    check(!p.playing(), "player: paused after pause()");
    double posBefore = p.positionSeconds();
    t += 0.5;
    p.tick(t);
    check(std::fabs(p.positionSeconds() - posBefore) < 0.01,
          "player: position frozen while paused");
    p.seek(1.5);
    t += 0.05;
    p.tick(t);
    check(std::fabs(p.positionSeconds() - 1.5) < 0.2,
          "player: seek lands near 1.5 s");
    p.setVolume(0.5f);
    check(p.volume() == 0.5f, "player: volume stored");
    p.close();
    check(p.stage() == StreamStage::Uninitialized,
          "player: Uninitialized after close()");
}

void testPlayerStream(const std::string &dir) {
    using namespace telim::media;
    std::string src = dir + "/video.mp4";
    std::vector<uint8_t> bytes = readFile(src);
    check(!bytes.empty(), "player stream: generated bytes read");
    if (bytes.empty()) return;
    std::string tmp = std::filesystem::temp_directory_path().string() +
                      "/telim-test-stream.bin";
    StreamPlayer p;
    check(p.openStream(tmp, (int64_t)bytes.size(), 3.0),
          "player stream: openStream");
    // Fetch handler: read the range straight from the source file
    // (the local stand-in for TDLib downloadFile) and deliver it.
    p.setFetchHandler([&](int64_t offset, int64_t limit, int32_t) {
        size_t n = (size_t)std::min<int64_t>(
            limit, (int64_t)bytes.size() - offset);
        p.deliverRange(offset, bytes.data() + offset, n);
    });
    double t = nowSeconds();
    bool ready = false;
    for (int i = 0; i < 40; i++) {
        t += 0.05;
        p.tick(t);
        if (p.stage() == StreamStage::Ready) {
            ready = true;
            break;
        }
    }
    check(ready, "player stream: reaches Ready once the header lands");
    p.play();
    bool gotFrame = false;
    for (int i = 0; i < 60; i++) {
        t += 0.05;
        if (p.tick(t)) gotFrame = true;
        if (gotFrame) break;
    }
    check(gotFrame, "player stream: a frame decodes from the stream");
    check(p.progress() > 0.5, "player stream: progress grows as ranges land");
    p.close();
    std::filesystem::remove(tmp);
}

std::vector<int16_t> sinePcm(double seconds, double freq = 440.0) {
    int n = (int)(48000 * seconds);
    std::vector<int16_t> pcm((size_t)n * 2);
    for (int i = 0; i < n; i++) {
        int16_t v = (int16_t)(12000 * std::sin(2 * 3.141592653589793 * freq * i / 48000.0));
        pcm[(size_t)i * 2] = v;
        pcm[(size_t)i * 2 + 1] = v;
    }
    return pcm;
}

void testAudioEngine() {
    using namespace telim::media;
    // resamplePcm: ratio 1.0 is the identity; 0.5 halves the length.
    std::vector<int16_t> pcm = sinePcm(0.1);
    std::vector<int16_t> same = resamplePcm(pcm.data(), pcm.size() / 2, 1.0);
    check(same == pcm, "audio: resample ratio 1.0 is the identity");
    std::vector<int16_t> half = resamplePcm(pcm.data(), pcm.size() / 2, 0.5);
    check(half.size() == pcm.size() / 2, "audio: resample ratio 0.5 halves");
    check(resamplePcm(nullptr, 0, 1.0).empty(),
          "audio: resample of empty input is empty");

    AudioEngine eng;
    check(eng.init(), "audio: init");
    // A short song plays to the end (silent mode when no PulseAudio
    // server is reachable — the clock still advances in real time).
    TrackInfo info;
    info.title = "Test";
    info.duration = 0.2;
    check(eng.playPcm(AudioSlot::Song, sinePcm(0.2), info, 0),
          "audio: playPcm starts");
    check(eng.state(AudioSlot::Song) == TrackState::Playing,
          "audio: state Playing after playPcm");
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
    check(eng.takeEnded(AudioSlot::Song),
          "audio: short track reports ended");
    check(eng.state(AudioSlot::Song) == TrackState::StoppedAtEnd,
          "audio: state StoppedAtEnd at the end");
    check(eng.listenedMs(AudioSlot::Song) >= 150,
          "audio: listened ms counted");

    // Pause/resume and seek (songs only).
    check(eng.playPcm(AudioSlot::Song, sinePcm(1.0), info, 0),
          "audio: second playPcm starts");
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    eng.pause(AudioSlot::Song);
    check(eng.state(AudioSlot::Song) == TrackState::Paused,
          "audio: Paused after pause()");
    double posPaused = eng.position(AudioSlot::Song);
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    check(std::fabs(eng.position(AudioSlot::Song) - posPaused) < 0.02,
          "audio: position frozen while paused");
    eng.seek(AudioSlot::Song, 0.5);
    check(std::fabs(eng.position(AudioSlot::Song) - 0.5) < 0.05,
          "audio: seek lands near 0.5 s");
    eng.resume(AudioSlot::Song);
    check(eng.state(AudioSlot::Song) == TrackState::Playing,
          "audio: Playing after resume()");
    eng.setSpeed(AudioSlot::Song, 3.0);
    check(eng.speed(AudioSlot::Song) == 2.5, "audio: speed clamps to 2.5");
    eng.setVolume(0.5f);
    check(eng.volume() == 0.5f, "audio: volume stored");

    // Voice preempts the song; the song resumes when the voice ends.
    check(eng.playPcm(AudioSlot::Song, sinePcm(1.0), info, 0),
          "audio: song restarts for preemption test");
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    TrackInfo vinfo;
    vinfo.title = "Voice";
    check(eng.playPcm(AudioSlot::Voice, sinePcm(0.2), vinfo, 0),
          "audio: voice playPcm starts");
    check(eng.state(AudioSlot::Song) == TrackState::Paused,
          "audio: song pauses while the voice plays");
    check(eng.state(AudioSlot::Voice) == TrackState::Playing,
          "audio: voice Playing");
    // Voice seeking is a no-op (tdesktop does not support it either).
    eng.seek(AudioSlot::Voice, 0.1);
    check(eng.position(AudioSlot::Voice) < 0.05,
          "audio: voice seek is a no-op");
    std::this_thread::sleep_for(std::chrono::milliseconds(450));
    check(eng.state(AudioSlot::Voice) == TrackState::StoppedAtEnd,
          "audio: voice ends");
    check(eng.state(AudioSlot::Song) == TrackState::Playing,
          "audio: song resumes after the voice ends");
    eng.stopAll();
    check(eng.state(AudioSlot::Song) == TrackState::Stopped,
          "audio: stopAll stops the song");
    eng.shutdown();
}

void testKindFromName() {
    using namespace telim::media;
    check(kindFromName("photo.jpg", "") == MediaKind::Photo,
          "kind: .jpg is Image");
    check(kindFromName("clip.mp4", "") == MediaKind::Video,
          "kind: .mp4 is Video");
    check(kindFromName("song.mp3", "") == MediaKind::Audio,
          "kind: .mp3 is Audio");
    check(kindFromName("anim.gif", "") == MediaKind::Animation,
          "kind: .gif is Animation");
    check(kindFromName("note.ogg", "audio/ogg") == MediaKind::Audio,
          "kind: .ogg is Audio");
    check(kindFromName("doc.pdf", "") == MediaKind::Document,
          "kind: .pdf is Document");
    check(kindFromName("file.xyz", "") == MediaKind::Document,
          "kind: an unknown extension is a Document");
    check(kindFromName("", "") == MediaKind::Unknown,
          "kind: empty name is Unknown");
}

}  // namespace

int main() {
    using namespace telim::test;
    testRangeLoader();
    testKindFromName();
    testAudioEngine();
    // Generate the media under test into a temp dir (removed on
    // exit). Any generation failure fails the run loudly here; the
    // RangeFile/player checks below always run.
    TempMediaDir tmp;
    check(tmp.ok(), "gen: temp dir created");
    if (!tmp.ok()) {
        std::printf("test_media: %d checks, %d failures\n", g_checks,
                    g_failures);
        return 1;
    }
    check(writeMp4File(tmp.path("video.mp4"), 320, 240, 3.0),
          "gen: video.mp4 generated");
    check(writeWavFile(tmp.path("voice.wav"), 2.0),
          "gen: voice.wav generated");
    testRangeFile(tmp.dir);
    testPlayerLocal(tmp.dir);
    testPlayerStream(tmp.dir);
    std::printf("test_media: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
