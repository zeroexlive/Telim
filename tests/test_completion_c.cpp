// Telim Completion C tests: editor timelines, live-stream view, OCR,
// app-side demo media. Pure logic only, no display and no CUI calls
// at runtime (the draw functions are not exercised here; they need a
// cui_ctx). The OCR run exercises the real tesseract engine when one
// is installed and asserts the honest Unavailable path when it is
// not — the test never passes on faked recognition.
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_completion_c.cpp
//          src/ui/editor.cpp src/ui/editor_timelines.cpp
//          src/ui/live_stream.cpp src/media/ocr.cpp
//          src/media/demo_media.cpp src/media/streaming.cpp
//          src/media/audio.cpp src/media/ffmpeg_util.cpp
//          build/_deps/cui-build/libcui.a -o /tmp/test_completion_c
// (run from ~/workspace/telim/work-c; see CMakeLists.txt)
// OCR packaging: the suite also covers the absent-engine branch
// (PATH scrubbed so no tesseract can be found), the --list-langs
// handling (unknown language fails honestly), TSV edge cases and
// OcrState::statusText() for every status. Present-branch checks
// only run when a real engine exists and are skipped with a note
// otherwise — the suite never fails for a missing optional engine.

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

#include <unistd.h>

#include "media/demo_media.h"
#include "media/ffmpeg_util.h"
#include "media/ocr.h"
#include "ui/editor.h"
#include "ui/editor_timelines.h"
#include "ui/live_stream.h"
#include "media_gen.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond) do { \
    checks++; \
    if (!(cond)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

namespace {

using telim::editor::AudioTimeline;
using telim::editor::AudioTrack;
using telim::editor::VideoTimeline;
using telim::media::OcrResult;
using telim::media::OcrState;
using telim::ui::livestream::LiveStreamState;

bool nearMs(int64_t a, int64_t b, int64_t tol) {
    return a >= b - tol && a <= b + tol;
}

bool nearSec(double a, double b, double tol) {
    return std::fabs(a - b) <= tol;
}

void testDurations() {
    CHECK(telim::editor::formatDurationMs(0) == "0:00");
    CHECK(telim::editor::formatDurationMs(65000) == "1:05");
    CHECK(telim::editor::formatDurationMs(3661000) == "1:01:01");
    CHECK(telim::editor::formatDurationMs(-5) == "0:00");
    int64_t ms = 0;
    CHECK(telim::editor::parseDurationText("1:30", ms) && ms == 90000);
    CHECK(telim::editor::parseDurationText("90", ms) && ms == 90000);
    CHECK(telim::editor::parseDurationText("1:01:01", ms) && ms == 3661000);
    CHECK(telim::editor::parseDurationText("0:05", ms) && ms == 5000);
    CHECK(!telim::editor::parseDurationText("abc", ms));
    CHECK(!telim::editor::parseDurationText("1:60", ms));
    CHECK(!telim::editor::parseDurationText("", ms));
    CHECK(!telim::editor::parseDurationText("1:2:3:4", ms));
}

void testVideoTimeline() {
    VideoTimeline tl;
    tl.setDuration(3000);
    CHECK(tl.durationMs == 3000);
    CHECK(tl.trimInMs == 0 && tl.trimOutMs == 3000);
    CHECK(tl.trimmedDurationMs() == 3000);
    CHECK(!tl.isTrimmed());
    tl.setTrimIn(500);
    tl.setTrimOut(2500);
    CHECK(tl.trimmedDurationMs() == 2000);
    CHECK(tl.isTrimmed());
    CHECK(nearMs((int64_t)(tl.trimFractionIn() * 3000), 500, 1));
    CHECK(nearMs((int64_t)(tl.trimFractionOut() * 3000), 2500, 1));
    // Minimum selection is 100 ms: trim-in clamps to out-100.
    tl.setTrimIn(2450);
    CHECK(tl.trimInMs == 2400);
    CHECK(tl.trimmedDurationMs() == 100);
    // Trim-out clamps to in+100.
    tl.setTrimOut(100);
    CHECK(tl.trimOutMs == 2500);
    // Playhead clamps to the clip.
    tl.setPlayhead(9999);
    CHECK(tl.playheadMs == 3000);
    tl.setPlayhead(-10);
    CHECK(tl.playheadMs == 0);
    tl.seekBy(1500);
    CHECK(tl.playheadMs == 1500);
    // Trim handles at the playhead.
    tl.resetTrim();
    tl.setPlayhead(700);
    tl.trimInAtPlayhead();
    CHECK(tl.trimInMs == 700);
    tl.setPlayhead(2200);
    tl.trimOutAtPlayhead();
    CHECK(tl.trimOutMs == 2200);
    // Exact-duration edit (editor.md §4.5): out = in + duration.
    CHECK(tl.setExactDuration(1000));
    CHECK(tl.trimOutMs == 1700);
    CHECK(tl.trimmedDurationMs() == 1000);
    CHECK(!tl.setExactDuration(50));  // below the 100 ms minimum
    // Speed clamps to 0.5..2.5 (media_common.h:42).
    tl.setSpeed(9.0);
    CHECK(tl.speed == 2.5);
    tl.setSpeed(0.1);
    CHECK(tl.speed == 0.5);
    // Cover frame follows the playhead.
    tl.setPlayhead(1234);
    tl.setCoverAtPlayhead();
    CHECK(tl.coverMs == 1234);
    // GIF gate (editor.md §3.4): 10 MB is the limit.
    CHECK(telim::editor::gifAllowed(10 * 1024 * 1024));
    CHECK(!telim::editor::gifAllowed(10 * 1024 * 1024 + 1));
    // Mods conversion.
    telim::editor::VideoModifications m = telim::editor::toVideoMods(tl);
    CHECK(m.trimInMs == 700 && m.trimOutMs == 1700);
    CHECK(m.coverMs == 1234);
    CHECK(m.needsReencode());
    VideoTimeline plain;
    plain.setDuration(3000);
    CHECK(!telim::editor::toVideoMods(plain).needsReencode());
}

void testAudioTimeline() {
    AudioTrack t;
    t.setDuration(4000);
    t.title = "Test track";
    t.performer = "Telim";
    CHECK(t.trimmedDurationMs() == 4000);
    t.setTrimIn(1000);
    t.setTrimOut(3000);
    CHECK(t.trimmedDurationMs() == 2000);
    // Flat volume without keyframes.
    t.setVolume(0.8f);
    CHECK(std::fabs(t.volumeAt(500) - 0.8f) < 0.001f);
    // Keyframe interpolation (linear between neighbours).
    t.addKeyframe(0, 0.0f);
    t.addKeyframe(2000, 1.0f);
    CHECK(std::fabs(t.volumeAt(1000) - 0.5f) < 0.001f);
    CHECK(std::fabs(t.volumeAt(0) - 0.0f) < 0.001f);
    CHECK(std::fabs(t.volumeAt(2000) - 1.0f) < 0.001f);
    CHECK(std::fabs(t.volumeAt(3000) - 1.0f) < 0.001f);  // held past last
    // Replacing a keyframe at the same time keeps the list sorted.
    t.addKeyframe(1000, 0.25f);
    CHECK(t.keyframes.size() == 3);
    CHECK(std::fabs(t.volumeAt(1000) - 0.25f) < 0.001f);
    CHECK(t.removeKeyframe(1000));
    CHECK(!t.removeKeyframe(1000));
    // Mute wins over everything.
    t.muted = true;
    CHECK(t.volumeAt(1000) == 0.0f);
    t.muted = false;
    // Volume clamps.
    t.setVolume(2.0f);
    CHECK(t.volume == 1.0f);
    t.setVolume(-1.0f);
    CHECK(t.volume == 0.0f);

    AudioTimeline atl;
    atl.track = t;
    atl.setPlayhead(1500);
    CHECK(atl.playheadMs == 1500);
    CHECK(nearMs((int64_t)(atl.playheadFraction() * 4000), 1500, 1));
    atl.seekBy(99999);
    CHECK(atl.playheadMs == 4000);

    // Trim-shortest (editor.md §3.6): both selections end at the
    // shorter trimmed duration.
    VideoTimeline v;
    v.setDuration(3000);
    v.setTrimIn(0);
    v.setTrimOut(2000);
    AudioTimeline a;
    a.track.setDuration(4000);
    a.track.setTrimIn(500);
    a.track.setTrimOut(3500);  // trimmed 3000
    telim::editor::linkTrimShortest(v, a);
    CHECK(v.trimmedDurationMs() == 2000);
    CHECK(a.track.trimmedDurationMs() == 2000);
    CHECK(a.track.trimOutMs == 2500);
}

void testTrimExport(const std::string &dir) {
    std::string mp4 = dir + "/trim-src.mp4";
    CHECK(telim::test::writeMp4File(mp4, 320, 240, 3.0));
    telim::media::MediaInfo info = telim::media::probeFile(mp4);
    CHECK(info.kind == telim::media::MediaKind::Video);
    CHECK(nearSec(info.durationSeconds, 3.0, 0.5));
    // Trim 1.0s..2.0s: the exported file must be ~1s long.
    telim::editor::VideoModifications mods;
    mods.trimInMs = 1000;
    mods.trimOutMs = 2000;
    std::string dst = dir + "/trim-out.mp4";
    std::string err;
    CHECK(telim::editor::exportTrimmedVideo(mp4, dst, mods, &err));
    CHECK(std::filesystem::file_size(dst) > 0);
    telim::media::MediaInfo out = telim::media::probeFile(dst);
    CHECK(out.kind == telim::media::MediaKind::Video);
    CHECK(nearSec(out.durationSeconds, 1.0, 0.5));
    // Empty trim range fails loudly, it never writes a fake file.
    mods.trimInMs = 2000;
    mods.trimOutMs = 2000;
    CHECK(!telim::editor::exportTrimmedVideo(mp4, dir + "/trim-bad.mp4",
                                             mods, &err));
    CHECK(!err.empty());
    // Missing source fails loudly.
    CHECK(!telim::editor::exportTrimmedVideo(dir + "/nope.mp4",
                                             dir + "/trim-nope.mp4", mods,
                                             &err));
    // Audio trim: 3s WAV -> 1.0s..2.0s slice, still a valid WAV.
    std::string wav = dir + "/trim-src.wav";
    CHECK(telim::test::writeWavFile(wav, 3.0));
    std::string wavOut = dir + "/trim-out.wav";
    CHECK(telim::editor::exportTrimmedAudioWav(wav, wavOut, 1000, 2000,
                                               &err));
    std::vector<int16_t> pcm;
    int rate = 0, ch = 0;
    CHECK(telim::media::decodeAudioFile(wavOut, pcm, rate, ch));
    CHECK(rate == 48000 && ch == 2);
    CHECK(nearSec((double)pcm.size() / ch / rate, 1.0, 0.1));
    CHECK(!telim::editor::exportTrimmedAudioWav(wav, dir + "/trim-bad.wav",
                                                2000, 2000, &err));
}

void testLiveStream(const std::string &dir) {
    LiveStreamState st;
    CHECK(!st.open);
    // The mock file is the trimmed MP4 generated by testTrimExport.
    st.openMock("Demo live stream", "Telegram News", dir + "/trim-src.mp4",
                3.0);
    CHECK(st.open && st.isLive);
    CHECK(st.isMock());
    CHECK(st.groupCallId == 0);
    CHECK(st.transportNote.find("MOCK") != std::string::npos);
    CHECK(st.viewerLabel() == "128 viewers");
    st.setViewerCount(1500);
    CHECK(st.viewerLabel() == "1.5K viewers");
    st.setViewerCount(2500000);
    CHECK(st.viewerLabel() == "2.5M viewers");
    st.setViewerCount(1);
    CHECK(st.viewerLabel() == "1 viewer");
    st.setViewerCount(0);
    CHECK(st.viewerLabel() == "No viewers yet");
    CHECK(!st.playing);
    st.togglePlay();
    CHECK(st.playing);
    st.addChatMessage({"Alice", "Hello!", 0, false});
    st.addChatMessage({"Bob", "Paid comment", 0, true});
    CHECK(st.chat.size() == 2);
    CHECK(st.chat[1].paid);
    CHECK(st.chat[0].date != 0);  // date is stamped when missing
    // Live mode: opens with the segment transport (the feeder drives
    // it — see test_live_stream); no fake frames, no fake viewers.
    LiveStreamState live;
    live.openLive(42, "Channel live", "News Channel");
    CHECK(live.open && live.isLive);
    CHECK(!live.isMock());
    CHECK(live.groupCallId == 42);
    CHECK(live.viewerLabel() == "No viewers yet");
    CHECK(live.isSegmentTransport());
    CHECK(live.transportNote.find("getGroupCallStreamSegment") !=
          std::string::npos);
    live.close();
    CHECK(!live.open && !live.isLive);
    // TDLib request builders (td_api.tl:16262 / :16270).
    std::string streams =
        telim::ui::livestream::buildGetGroupCallStreamsRequest(42);
    CHECK(streams.find("getGroupCallStreams") != std::string::npos);
    CHECK(streams.find("\"group_call_id\":42") != std::string::npos);
    std::string seg =
        telim::ui::livestream::buildGetGroupCallStreamSegmentRequest(
            42, 5000, 1, 0,
            telim::ui::livestream::StreamVideoQuality::Full);
    CHECK(seg.find("getGroupCallStreamSegment") != std::string::npos);
    CHECK(seg.find("\"time_offset\":5000") != std::string::npos);
    CHECK(seg.find("groupCallVideoQualityFull") != std::string::npos);
    // Mock playback through the real StreamPlayer (local file).
    telim::ui::livestream::LivePlayer player;
    CHECK(player.openLocal(dir + "/trim-src.mp4"));
    CHECK(player.player != nullptr);
    CHECK(!player.player->failed());
    player.player->play();
    bool sawFrame = false;
    for (int i = 0; i < 40; i++) {
        if (player.tick(i * 0.1)) sawFrame = true;
        if (player.player->hasFrame()) {
            sawFrame = true;
            break;
        }
    }
    CHECK(sawFrame);
    CHECK(!player.player->failed());
    player.close();
    CHECK(player.player == nullptr);
    CHECK(!player.openLocal(dir + "/nope.mp4"));
}

void testOcrTsv() {
    // Canned tesseract TSV: header + two word rows + one level-4 row
    // (ignored) + one empty-text row (ignored).
    const char *tsv =
        "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\t"
        "top\twidth\theight\tconf\ttext\n"
        "5\t1\t1\t1\t1\t1\t10\t20\t50\t30\t96.5\tHello\n"
        "5\t1\t1\t1\t1\t2\t70\t20\t50\t30\t94.0\tworld\n"
        "4\t1\t1\t1\t1\t0\t10\t20\t110\t30\t-1\t\n"
        "5\t1\t1\t1\t2\t1\t10\t60\t40\t30\t88.0\tTelim\n";
    OcrResult r = telim::media::parseTesseractTsv(tsv);
    CHECK(r.words.size() == 3);
    CHECK(r.words[0].text == "Hello");
    CHECK(r.words[0].x == 10 && r.words[0].y == 20);
    CHECK(r.words[0].w == 50 && r.words[0].h == 30);
    CHECK(std::fabs(r.words[0].confidence - 96.5f) < 0.01f);
    CHECK(r.words[1].text == "world");
    CHECK(r.words[2].text == "Telim");
    CHECK(r.words[2].line != r.words[0].line);  // new line number
    CHECK(r.text() == "Hello world\nTelim");
    CHECK(!r.empty());
    OcrResult empty = telim::media::parseTesseractTsv("");
    CHECK(empty.empty());
    CHECK(empty.text().empty());
}

void testOcrStatusText() {
    OcrState idle;
    CHECK(idle.status == telim::media::OcrStatus::Idle);
    CHECK(idle.statusText() == "OCR has not run on this image.");
    CHECK(idle.lang == "eng");
    CHECK(idle.languages.empty());
    OcrState unav;
    unav.status = telim::media::OcrStatus::Unavailable;
    CHECK(unav.statusText().find("not available") != std::string::npos);
    unav.error = "no tesseract binary was found on PATH";
    CHECK(unav.statusText().find("no tesseract") != std::string::npos);
    OcrState running;
    running.status = telim::media::OcrStatus::Running;
    CHECK(running.statusText().find("Recognising") != std::string::npos);
    OcrState done;
    done.status = telim::media::OcrStatus::Done;
    CHECK(done.statusText() == "0 words recognised");
    telim::media::OcrWord w;
    w.text = "Hi";
    OcrResult one;
    one.words.push_back(w);
    done.result = one;
    CHECK(done.statusText() == "1 word recognised");
    OcrResult two = one;
    two.words.push_back(w);
    done.result = two;
    CHECK(done.statusText() == "2 words recognised");
    OcrState failed;
    failed.status = telim::media::OcrStatus::Failed;
    failed.error = "the OCR engine exited with an error";
    CHECK(failed.statusText().find("OCR failed:") != std::string::npos);
    CHECK(failed.statusText().find("exited with an error") !=
          std::string::npos);
}

void testOcrTsvEdge() {
    // CRLF endings, a short row, a non-word level, bad numbers.
    const char *tsv =
        "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\t"
        "top\twidth\theight\tconf\ttext\r\n"
        "5\t1\t1\t1\t1\t1\t0\t0\t10\t10\t99.0\tOne\r\n"
        "5\t1\t1\t1\t1\t2\t10\t0\r\n"          // short row: ignored
        "3\t1\t1\t1\t1\t0\t0\t0\t10\t10\t-1\tpara\r\n"  // level 3: ignored
        "5\t1\t1\t1\t1\t2\tx\ty\tw\th\tabc\tTwo\r\n"  // bad numbers -> 0
        "5\t1\t2\t1\t1\t1\t0\t40\t10\t10\t50.5\tThree\r\n";
    OcrResult r = telim::media::parseTesseractTsv(tsv);
    CHECK(r.words.size() == 3);
    CHECK(r.words[0].text == "One");
    CHECK(r.words[1].text == "Two");
    CHECK(r.words[1].x == 0 && r.words[1].y == 0);
    CHECK(std::fabs(r.words[1].confidence - 0.0f) < 0.01f);
    CHECK(r.words[2].text == "Three");
    CHECK(r.words[2].line != r.words[0].line);  // new block = new line
    CHECK(r.text() == "One Two\nThree");
    // Header only, garbage with no header, and an empty-text word row.
    OcrResult h = telim::media::parseTesseractTsv(
        "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\t"
        "top\twidth\theight\tconf\ttext\n");
    CHECK(h.empty());
    OcrResult g = telim::media::parseTesseractTsv("not a tsv at all\n");
    CHECK(g.empty());
    const char *tsv2 =
        "level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\t"
        "top\twidth\theight\tconf\ttext\n"
        "5\t1\t1\t1\t1\t1\t0\t0\t10\t10\t90.0\t\n"
        "5\t1\t1\t1\t1\t2\t20\t0\t10\t10\t90.0\tKept\n";
    OcrResult r2 = telim::media::parseTesseractTsv(tsv2);
    CHECK(r2.words.size() == 1);
    CHECK(r2.words[0].text == "Kept");
}

// Renders "HELLO" with Telim's own editor font onto a white image
// and writes it as PNG. Returns the path, or "" on failure.
std::string writeHelloImage(const std::string &dir,
                            const std::string &name) {
    telim::editor::Image white;
    white.w = 640;
    white.h = 240;
    white.rgba.assign((size_t)640 * 240 * 4, 255);
    telim::editor::Scene scene;
    telim::editor::SceneItem it;
    it.kind = telim::editor::ItemKind::Text;
    it.text = "HELLO";
    it.textStyle = telim::editor::TextStyle::Plain;
    it.color = telim::editor::Rgb{0, 0, 0, 255};
    it.size = 0.35f;
    it.scale = 0.5f;
    scene.add(std::move(it));
    telim::editor::Image baked = white;
    telim::editor::bakeScene(baked, white, scene, 640, 240, 0, 0);
    telim::media::Image mediaBaked;
    mediaBaked.w = baked.w;
    mediaBaked.h = baked.h;
    mediaBaked.rgba = baked.rgba;
    std::vector<uint8_t> png;
    if (!telim::media::encodePng(mediaBaked, png)) return "";
    std::string path = dir + "/" + name;
    std::ofstream f(path, std::ios::binary);
    if (!f) return "";
    f.write((const char *)png.data(), (std::streamsize)png.size());
    return f ? path : "";
}

void testOcrAbsent() {
    // Scrub PATH so no tesseract can be found, and drop any
    // TESSDATA_PREFIX the ambient environment set. Everything below
    // must stay honest: no engine, no text, no crash.
    const char *oldPath = std::getenv("PATH");
    std::string savedPath = oldPath ? oldPath : "";
    const char *oldTess = std::getenv("TESSDATA_PREFIX");
    std::string savedTess = oldTess ? oldTess : "";
    bool hadTess = oldTess != nullptr;
    std::string emptyDir = std::filesystem::temp_directory_path().string() +
                           "/telim-no-tesseract-" +
                           std::to_string((long long)getpid());
    std::filesystem::create_directories(emptyDir);
    ::setenv("PATH", emptyDir.c_str(), 1);
    ::unsetenv("TESSDATA_PREFIX");
    std::string bin, version;
    CHECK(!telim::media::ocrEngineAvailable(&bin, &version));
    CHECK(bin.empty());
    CHECK(version.empty());
    telim::media::OcrEngineInfo info = telim::media::ocrProbeEngine();
    CHECK(!info.present);
    CHECK(info.path.empty());
    CHECK(info.version.empty());
    CHECK(info.languages.empty());
    CHECK(telim::media::ocrAvailableLanguages().empty());
    // The startup snapshot is a plain value: round-trip it.
    telim::media::ocrSetStartupEngine(info);
    CHECK(!telim::media::ocrStartupEngine().present);
    // Runs fail honestly, never with fake text.
    OcrResult out;
    std::string err;
    CHECK(!telim::media::runOcrFile("/tmp/does-not-matter.png", out, err));
    CHECK(!err.empty());
    CHECK(out.empty());
    OcrState st;
    telim::media::startOcr(st, "/tmp/does-not-matter.png");
    CHECK(st.status == telim::media::OcrStatus::Unavailable);
    CHECK(st.result.empty());
    CHECK(!st.error.empty());
    CHECK(st.statusText().find("not available") != std::string::npos);
    // Restore the environment before any other test runs.
    ::setenv("PATH", savedPath.c_str(), 1);
    if (hadTess) ::setenv("TESSDATA_PREFIX", savedTess.c_str(), 1);
    std::error_code ec;
    std::filesystem::remove_all(emptyDir, ec);
}

void testOcrLanguages(const std::string &dir) {
    std::string imgPath = writeHelloImage(dir, "ocr-lang-hello.png");
    CHECK(!imgPath.empty());
    telim::media::OcrEngineInfo info = telim::media::ocrProbeEngine();
    if (!info.present) {
        CHECK(info.languages.empty());
        CHECK(telim::media::ocrAvailableLanguages().empty());
        std::printf("note: no tesseract on PATH — language checks "
                    "skipped\n");
        return;
    }
    CHECK(!info.path.empty());
    CHECK(info.version.rfind("tesseract", 0) == 0);
    std::vector<std::string> langs = telim::media::ocrAvailableLanguages();
    CHECK(!langs.empty());
    bool hasEng = false, hasOsd = false;
    for (const auto &l : langs) {
        if (l == "eng") hasEng = true;
        if (l == "osd") hasOsd = true;
    }
    CHECK(hasEng);
    CHECK(!hasOsd);  // osd is the detector, not a text language
    // Unknown language fails honestly — no fake text, empty result.
    OcrResult out;
    std::string err;
    CHECK(!telim::media::runOcrFile(imgPath, out, err, "xx_not_a_lang"));
    CHECK(!err.empty());
    CHECK(out.empty());
    OcrState st;
    telim::media::startOcr(st, imgPath, "xx_not_a_lang");
    CHECK(st.status == telim::media::OcrStatus::Failed);
    CHECK(st.result.empty());
    CHECK(!st.error.empty());
    CHECK(st.lang == "xx_not_a_lang");
    // A good run records the language and the engine version.
    OcrState ok;
    telim::media::startOcr(ok, imgPath, "eng");
    CHECK(ok.status == telim::media::OcrStatus::Done);
    CHECK(ok.lang == "eng");
    CHECK(!ok.engine.empty());
    CHECK(ok.engine.rfind("tesseract", 0) == 0);
    CHECK(!ok.languages.empty());
    // Startup snapshot round-trip with a real engine.
    telim::media::ocrSetStartupEngine(info);
    CHECK(telim::media::ocrStartupEngine().present);
    CHECK(telim::media::ocrStartupEngine().version == info.version);
    CHECK(telim::media::ocrStartupEngine().languages == info.languages);
}

void testOcrEngine(const std::string &dir) {
    std::string bin, version;
    bool available = telim::media::ocrEngineAvailable(&bin, &version);
    if (!available) {
        // Honest unavailable path: no engine, no fake text.
        OcrState st;
        telim::media::startOcr(st, dir + "/photo.png");
        CHECK(st.status == telim::media::OcrStatus::Unavailable);
        CHECK(st.result.empty());
        CHECK(!st.error.empty());
        CHECK(st.statusText().find("not available") != std::string::npos);
        std::printf("note: no tesseract on PATH — real OCR run skipped\n");
        return;
    }
    CHECK(!bin.empty());
    CHECK(version.rfind("tesseract", 0) == 0);
    // Missing file fails loudly (engine present, file absent).
    telim::media::OcrResult out;
    std::string err;
    CHECK(!telim::media::runOcrFile(dir + "/nope.png", out, err));
    CHECK(!err.empty());
    // Real recognition: text rendered by Telim's own editor font
    // (5x7 bitmap glyphs baked onto a white image) must come back.
    std::string imgPath = writeHelloImage(dir, "ocr-hello.png");
    CHECK(!imgPath.empty());
    OcrState st;
    telim::media::startOcr(st, imgPath);
    CHECK(st.status == telim::media::OcrStatus::Done);
    CHECK(!st.result.empty());
    std::string text = st.result.text();
    // Tesseract may return "HELLO" (case may vary with the font).
    std::string upper;
    for (char c : text)
        upper += (char)std::toupper((unsigned char)c);
    CHECK(upper.find("HELLO") != std::string::npos);
    CHECK(st.statusText().find("recognised") != std::string::npos);
    // A blank image recognises nothing — and reports that, honestly.
    telim::editor::Image white;
    white.w = 640;
    white.h = 240;
    white.rgba.assign((size_t)640 * 240 * 4, 255);
    telim::editor::Image blank = white;
    telim::media::Image mediaBlank;
    mediaBlank.w = blank.w;
    mediaBlank.h = blank.h;
    mediaBlank.rgba = blank.rgba;
    std::vector<uint8_t> blankPng;
    CHECK(telim::media::encodePng(mediaBlank, blankPng));
    std::string blankPath = dir + "/ocr-blank.png";
    {
        std::ofstream f(blankPath, std::ios::binary);
        f.write((const char *)blankPng.data(),
                (std::streamsize)blankPng.size());
    }
    OcrState blankSt;
    telim::media::startOcr(blankSt, blankPath);
    CHECK(blankSt.status == telim::media::OcrStatus::Done);
    CHECK(blankSt.result.empty());
}

void testDemoMedia() {
    // Point the cache at a scratch dir so the test never touches the
    // real user cache (or the repo).
    std::string dir =
        std::filesystem::temp_directory_path().string() +
        "/telim-test-demo-" + std::to_string((long long)getpid());
    ::setenv("TELIM_DEMO_MEDIA_DIR", dir.c_str(), 1);
    CHECK(telim::media::demoMediaDir() == dir);
    std::string out, err;
    CHECK(telim::media::ensureDemoMedia(out, &err));
    CHECK(out == dir);
    CHECK(telim::media::demoMediaComplete(dir));
    for (int i = 0; i < telim::media::kDemoMediaFileCount; i++) {
        std::string p = dir + "/" + telim::media::kDemoMediaFiles[i];
        CHECK(std::filesystem::is_regular_file(p));
        CHECK(std::filesystem::file_size(p) > 0);
    }
    // The generated files decode with the app's own decoders.
    telim::media::Image photo;
    CHECK(telim::media::decodeImageFile(dir + "/photo.png", photo));
    CHECK(photo.w == 640 && photo.h == 480);
    telim::media::Image photo2;
    CHECK(telim::media::decodeImageFile(dir + "/photo2.jpg", photo2));
    CHECK(photo2.w == 640 && photo2.h == 480);
    telim::media::MediaInfo video = telim::media::probeFile(dir + "/video.mp4");
    CHECK(video.kind == telim::media::MediaKind::Video);
    CHECK(video.hasVideo && video.hasAudio);
    CHECK(nearSec(video.durationSeconds, 3.0, 0.5));
    std::vector<int16_t> pcm;
    int rate = 0, ch = 0;
    CHECK(telim::media::decodeAudioFile(dir + "/voice.wav", pcm, rate, ch));
    CHECK(nearSec((double)pcm.size() / ch / rate, 2.0, 0.2));
    // decodeAudioFile appends to the output vector (see test_ffmpeg), so
    // the MP3 decode needs its own vector.
    std::vector<int16_t> mp3pcm;
    CHECK(telim::media::decodeAudioFile(dir + "/audio.mp3", mp3pcm, rate, ch));
    CHECK(nearSec((double)mp3pcm.size() / ch / rate, 3.0, 0.5));
    telim::media::Image gif;
    CHECK(telim::media::decodeImageFile(dir + "/anim.gif", gif));
    CHECK(gif.w == 160 && gif.h == 120);
    // Idempotent: a second run regenerates nothing and still passes.
    std::string out2;
    CHECK(telim::media::ensureDemoMedia(out2, &err));
    CHECK(telim::media::demoMediaComplete(dir));
    // A deleted file is regenerated.
    std::filesystem::remove(dir + "/doc.txt");
    CHECK(!telim::media::demoMediaComplete(dir));
    CHECK(telim::media::ensureDemoMedia(out2, &err));
    CHECK(telim::media::demoMediaComplete(dir));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

void testVideoEditorState() {
    telim::editor::Image img;
    img.w = 320;
    img.h = 240;
    img.rgba.assign((size_t)320 * 240 * 4, 128);
    telim::editor::EditorState st = telim::editor::makeVideoEditorState(
        img, 3.0, {0.1f, 0.5f, 0.9f}, 12345);
    CHECK(st.hasVideo);
    CHECK(st.hasAudio);
    CHECK(st.videoTimeline.durationMs == 3000);
    CHECK(st.videoTimeline.trimOutMs == 3000);
    CHECK(!st.videoTrimChanged());
    CHECK(st.videoSourceBytes == 12345);
    st.videoTimeline.setTrimIn(1000);
    CHECK(st.videoTrimChanged());
    CHECK(telim::editor::toVideoMods(st.videoTimeline).trimInMs == 1000);
    // No audio peaks: video only, no audio timeline.
    telim::editor::EditorState silent =
        telim::editor::makeVideoEditorState(img, 5.0, {}, 0);
    CHECK(silent.hasVideo);
    CHECK(!silent.hasAudio);
    CHECK(silent.videoTimeline.durationMs == 5000);
    // Plain photo editor has neither timeline.
    telim::editor::EditorState photo = telim::editor::makeEditorState(img);
    CHECK(!photo.hasVideo && !photo.hasAudio);
}

}  // namespace

int main() {
    telim::test::TempMediaDir tmp;
    CHECK(tmp.ok());
    testDurations();
    testVideoTimeline();
    testAudioTimeline();
    testTrimExport(tmp.dir);
    testLiveStream(tmp.dir);
    testOcrTsv();
    testOcrStatusText();
    testOcrTsvEdge();
    testOcrAbsent();
    testOcrLanguages(tmp.dir);
    testOcrEngine(tmp.dir);
    testDemoMedia();
    testVideoEditorState();
    std::printf("completion_c: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
