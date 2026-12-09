// Telim — video/audio editor timelines.
//
// Behaviour reference: tdesktop `editor/` (review note
// ~/workspace/analysis/tdesktop-review/editor.md §2.11, §3.6, §4.5).
// Fresh code — no tdesktop code is used here.
//
//   * Video timeline (`VideoTimeline`, editor.md §2.11): a filmstrip
//     with a draggable trim region (left/right handles), a playhead,
//     and a duration label that can be clicked to type an exact
//     duration. Telim's CUI has no draggable trim-handle widget, so
//     the handles are set-at-playhead buttons plus a playhead slider;
//     the trim math is identical: minimum selection 100 ms, minimum
//     visible span 2,000 ms (editor_trim_timeline.cpp:29).
//   * Audio timeline (`AudioTimeline`, editor.md §2.11): the same
//     trim interaction painted as a waveform with track title/
//     performer text, plus the audio menu's volume slider (0–100%,
//     editor_audio_menu.cpp:21) and Remove (editor.md §3.6). Volume
//     keyframes are Telim's extension of the single volume slider:
//     a flat volume is one keyframe; the export uses the keyframed
//     volume at each instant.
//   * Trim-shortest (editor.md §3.6): when both a video clip and an
//     audio track exist, trimming one can trim the other to the
//     shorter duration (`linkTrimShortest`).
//   * Export: trim actually affects the exported result —
//     `exportTrimmedVideo` re-muxes (stream copy, no re-encode) the
//     [trimIn, trimOut) range, and `exportTrimmedAudioWav` slices
//     the decoded PCM. The 10 MB GIF gate (editor.md §3.4,
//     kMaxGifSize) is enforced by `gifAllowed`.
//
// The models are pure logic (no CUI, no display); the draw functions
// at the bottom are the CUI rendering, called from drawPhotoEditor.

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include <cui/cui.h>

namespace telim::editor {

// Trim rules (editor.md §2.11 / §4.5).
inline constexpr int64_t kMinTrimSelectionMs = 100;
inline constexpr int64_t kMinVisibleSpanMs = 2000;
// GIF gate (editor.md §3.4): sources larger than this cannot be sent
// as GIF; the GIF toggle is disabled with a tooltip.
inline constexpr int64_t kMaxGifSizeBytes = 10 * 1024 * 1024;

// "m:ss" (or "h:mm:ss" past an hour). Negative input clamps to 0.
std::string formatDurationMs(int64_t ms);
// Parses "mm:ss", "h:mm:ss" or plain seconds ("90" / "90.5").
// Returns false on garbage; out is milliseconds.
bool parseDurationText(const std::string &text, int64_t &msOut);

// ---------------------------------------------------------------------------
// Video timeline
// ---------------------------------------------------------------------------

struct VideoTimeline {
    int64_t durationMs = 0;   // full source duration
    int64_t trimInMs = 0;     // selection start (inclusive)
    int64_t trimOutMs = 0;    // selection end (exclusive); 0 = unset
    int64_t playheadMs = 0;   // current playback position
    int64_t coverMs = 0;      // cover-frame timestamp (editor.md §4.5)
    double speed = 1.0;       // playback speed 0.5..2.5
    bool gif = false;         // send as GIF (muted looping animation)
    int qualityP = 0;         // target shorter side: 0 = Original
                              // (360/480/720/1080, editor.md §3.4)

    void setDuration(int64_t ms);  // resets trim to the whole clip
    // Trim setters clamp to the rules: in ∈ [0, out-100], out ∈
    // [in+100, duration]; setting in past out-in-100 pushes out.
    void setTrimIn(int64_t ms);
    void setTrimOut(int64_t ms);
    void setPlayhead(int64_t ms);
    void seekBy(int64_t deltaMs) { setPlayhead(playheadMs + deltaMs); }
    // Trim handles at the playhead (the CUI equivalent of dragging a
    // handle to the playhead position).
    void trimInAtPlayhead() { setTrimIn(playheadMs); }
    void trimOutAtPlayhead() { setTrimOut(playheadMs); }
    void resetTrim();
    void setCoverAtPlayhead() { coverMs = playheadMs; }
    void setSpeed(double s);  // clamped 0.5..2.5

    int64_t trimmedDurationMs() const;
    bool isTrimmed() const {
        return trimInMs > 0 || (trimOutMs > 0 && trimOutMs < durationMs);
    }
    double trimFractionIn() const;   // 0..1 of the full duration
    double trimFractionOut() const;
    double playheadFraction() const;
    // Exact-duration edit (editor_trim_timeline.cpp:360 editDuration):
    // sets trimOut = trimIn + ms, clamped to the selection rules.
    bool setExactDuration(int64_t ms);
};

// The video editor's result (editor.md §4.5, VideoModifications):
// trim from/till, cover timestamp, quality, gif flag, playback speed.
// needsReencode() is true only when the result actually differs from the
// source (a cut, a speed change, GIF, or a quality downscale).
struct VideoModifications {
    int64_t trimInMs = 0;
    int64_t trimOutMs = 0;  // 0 = end of source
    int64_t durationMs = 0; // source duration (0 = unknown)
    int64_t coverMs = 0;
    int qualityP = 0;  // 0 = Original
    bool gif = false;
    double speed = 1.0;
    bool needsReencode() const {
        bool cut = trimInMs > 0 ||
                   (trimOutMs > 0 && durationMs > 0 && trimOutMs < durationMs);
        return cut || gif || qualityP != 0 || speed != 1.0;
    }
};

VideoModifications toVideoMods(const VideoTimeline &tl);
// True when the source file may be sent as GIF (editor.md §3.4).
bool gifAllowed(int64_t sourceBytes);

// ---------------------------------------------------------------------------
// Audio timeline
// ---------------------------------------------------------------------------

struct AudioTrack {
    std::string title;
    std::string performer;
    int64_t durationMs = 0;
    int64_t trimInMs = 0;
    int64_t trimOutMs = 0;  // 0 = unset (whole track)
    float volume = 1.0f;    // 0..1 (the audio menu's 0–100% slider)
    bool muted = false;     // mute toggle (editor.md §3.6 audio menu)
    // Volume keyframes: (timeMs, volume 0..1), sorted by time.
    // A track with no keyframes plays at `volume` throughout.
    std::vector<std::pair<int64_t, float>> keyframes;

    void setDuration(int64_t ms);
    void setTrimIn(int64_t ms);
    void setTrimOut(int64_t ms);
    void resetTrim();
    int64_t trimmedDurationMs() const;
    bool isTrimmed() const {
        return trimInMs > 0 || (trimOutMs > 0 && trimOutMs < durationMs);
    }
    void setVolume(float v);  // clamped 0..1
    // Inserts (or replaces) a keyframe; keeps the list sorted.
    void addKeyframe(int64_t ms, float v);
    bool removeKeyframe(int64_t ms);
    void clearKeyframes() { keyframes.clear(); }
    // Volume at a time: muted wins (0), else linear interpolation
    // between neighbouring keyframes, else the flat volume.
    float volumeAt(int64_t ms) const;
};

struct AudioTimeline {
    AudioTrack track;
    // Waveform peaks 0..1 (ffmpeg waveformPeaks, 50 spans/second),
    // used by the waveform strip. Empty when no audio is loaded.
    std::vector<float> peaks;
    int64_t playheadMs = 0;

    void setPlayhead(int64_t ms);
    void seekBy(int64_t deltaMs) { setPlayhead(playheadMs + deltaMs); }
    double playheadFraction() const;
    // Loads the waveform peaks for a local audio/video file.
    // Returns false when the file cannot be decoded (peaks stay empty).
    bool loadPeaks(const std::string &path);
};

// Trim-shortest (editor.md §3.6): links the two durations so both
// selections end at the shorter of the two trimmed durations.
void linkTrimShortest(VideoTimeline &video, AudioTimeline &audio);

// ---------------------------------------------------------------------------
// Export — trim must actually affect the exported result.
// ---------------------------------------------------------------------------

// Stream-copy re-mux of [trimIn, trimOut) into `dst` (same container
// as the source when FFmpeg can guess it from the extension).
// No re-encode: packets are copied with rescaled timestamps, starting
// at the keyframe at or before trimIn. Returns false with *error set
// on failure; `dst` is left absent/partial on failure.
bool exportTrimmedVideo(const std::string &src, const std::string &dst,
                        const VideoModifications &mods,
                        std::string *error = nullptr);
// Slices the decoded PCM of `src` to [trimIn, trimOut) and writes a
// 48 kHz stereo s16 WAV. Returns false with *error set on failure.
bool exportTrimmedAudioWav(const std::string &src, const std::string &dst,
                           int64_t trimInMs, int64_t trimOutMs,
                           std::string *error = nullptr);

// ---------------------------------------------------------------------------
// CUI rendering (called from drawPhotoEditor; needs a cui_ctx).
// ---------------------------------------------------------------------------

// Video timeline strip: playhead slider, trim-in/out-at-playhead
// buttons, duration label ("in – out / total"), cover + GIF + quality
// controls. Returns true when the timeline changed this frame.
bool drawVideoTimeline(cui_ctx *ui, VideoTimeline &tl,
                       int64_t sourceBytes);
// Audio timeline strip: waveform (cui_waveform_ex), playhead slider,
// volume slider + mute toggle, trim buttons, Remove button.
// Returns true when the timeline changed this frame; sets
// `removeRequested` when the user asked to remove the track.
bool drawAudioTimeline(cui_ctx *ui, AudioTimeline &tl,
                       bool &removeRequested);

}  // namespace telim::editor
