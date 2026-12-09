// Telim — FFmpeg wrapper (media engine foundation).
//
// Behaviour reference: tdesktop `ffmpeg/` (review note
// `~/workspace/analysis/tdesktop-review/ffmpeg.md`). Fresh code — the
// wrapper is written against the FFmpeg 6.1 public API, not copied from
// tdesktop. This is the ONLY place in Telim that talks to FFmpeg
// directly: the streaming player, the audio engine, the frame generator
// and the editor all go through here.
//
// Design (mirrors the review note's §4, deliberately):
//   * Custom-IO demuxing only. Inputs come from a local file we opened
//     ourselves or from bytes in memory — never from a filename/URL
//     handed to FFmpeg, and never from a URL referenced inside the
//     media. `RestrictToCustomIO` is a privacy property, not plumbing:
//     a crafted media file must not make the app fetch a URL (IP leak)
//     or read an arbitrary local file. It is applied on every format
//     context before the input is opened.
//   * VP9 is forced to `libvpx-vp9` when alpha is needed (the generic
//     VP9 decoder would silently lose sticker transparency).
//   * Frame generation (animated stickers/GIFs) is software-decoded and
//     resolution-capped (1920x1080x4, as in tdesktop) — it bounds the
//     cost of the many small concurrent animations in a chat list.
//   * `FrameGenerator::count()` / `rate()` return 0, exactly as in
//     tdesktop: the generator does not know how many frames an
//     animation has or its frame rate. Callers drive it by rendering
//     frames until the stream ends and use each frame's own duration.
//     Do NOT "fix" these to return real values.
//
// Failure behaviour: every fallible call returns false / an empty
// result and logs the FFmpeg error string with the calling method
// name. Nothing here throws, shows a dialog, or crashes on bad input.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.h"

namespace telim::media {

// --- decoding options (tdesktop ffmpeg/ §3: two thread options) --------
struct DecodeOptions {
    bool multithread = true;  // "Multi-thread video decoding", default on
    int threadCount = 0;      // "Video decoding thread count", 0 = auto
    bool preferHardware = false;  // UNVERIFIED default on Linux; callers pass it explicitly
    bool needAlpha = false;   // force libvpx-vp9 for VP9 (alpha support)
    // Maximum decoded frame area for the frame generator
    // (1920x1080x4 in tdesktop). 0 = no cap.
    int64_t maxFrameArea = 1920LL * 1080 * 4;
};

// --- media probing --------------------------------------------------------
// Kinds of media Telim can tell apart without decoding the whole file.
// Used by the history view, the viewer and the send flow.
enum class MediaKind { Unknown, Photo, Video, Audio, Animation, Document };

struct MediaInfo {
    MediaKind kind = MediaKind::Unknown;
    int width = 0;
    int height = 0;
    int rotation = 0;         // degrees from stream metadata, 0/90/180/270
    double durationSeconds = 0;
    bool hasAudio = false;
    bool hasVideo = false;
    bool hasAlpha = false;
    std::string formatName;   // demuxer name, e.g. "mp4", "png_pipe"
    std::string codecName;    // video codec name, e.g. "h264", "vp9"
};

// Probe a local file (extension + demuxer, no full decode).
// Returns kind Unknown when the file cannot be opened or probed.
MediaInfo probeFile(const std::string &path);
// Probe from bytes already in memory.
MediaInfo probeBytes(const uint8_t *data, size_t size);

// Guess the kind from a filename / MIME type alone (no IO). Used for
// message rendering when only metadata is available.
MediaKind kindFromName(const std::string &fileName, const std::string &mimeType);

// --- still-image decode / encode ------------------------------------------
// Decode the first frame of a local image/video file to RGBA.
// Rotation from metadata is applied (90/270 swap width/height).
bool decodeImageFile(const std::string &path, Image &out,
                     const DecodeOptions &opts = {});
// Same, from bytes in memory.
bool decodeImageBytes(const uint8_t *data, size_t size, Image &out,
                      const DecodeOptions &opts = {});
// Encode RGBA pixels to PNG bytes (used to save an edited photo).
bool encodePng(const Image &img, std::vector<uint8_t> &out);

// --- frame generator (animated stickers / GIFs / WebM) ---------------------
// Interface contract (tdesktop ffmpeg/ §4.6): bytes-or-path in, scaled
// premultiplied frames out, count()/rate() unreported (0), rotation
// applied, area capped. Frames are decoded on demand; pacing comes from
// each frame's own duration (frameDurationSeconds()).
class FrameGenerator {
public:
    FrameGenerator() = default;
    ~FrameGenerator();
    FrameGenerator(const FrameGenerator &) = delete;
    FrameGenerator &operator=(const FrameGenerator &) = delete;

    bool openFile(const std::string &path, const DecodeOptions &opts = {});
    bool openBytes(const uint8_t *data, size_t size,
                   const DecodeOptions &opts = {});
    bool valid() const { return valid_; }

    // Number of frames / frame rate: deliberately 0 (see header comment).
    int count() const { return 0; }
    double rate() const { return 0.0; }

    // Decode the next frame, scaled into `out` (centred, aspect
    // preserved). Returns false at end of stream or on error.
    // `frameDurationSeconds` is set to this frame's display duration.
    bool renderNext(Image &out, int targetW, int targetH,
                    double &frameDurationSeconds);
    // Re-render the current frame (same scale target as renderNext).
    bool renderCurrent(Image &out, int targetW, int targetH);
    // Seek back to the beginning so the animation can loop.
    void jumpToStart();

    struct Impl;  // public: named by TU-local helpers (see .cpp)
private:
    Impl *impl_ = nullptr;
    bool valid_ = false;
};

// --- audio decode ---------------------------------------------------------
// Decode an entire audio file to interleaved s16 PCM (stereo, 48 kHz).
// Returns false when the file cannot be opened or has no audio stream.
bool decodeAudioFile(const std::string &path, std::vector<int16_t> &pcm,
                     int &sampleRate, int &channels,
                     const DecodeOptions &opts = {});
bool decodeAudioBytes(const uint8_t *data, size_t size,
                      std::vector<int16_t> &pcm, int &sampleRate,
                      int &channels, const DecodeOptions &opts = {});

// --- custom IO (RestrictToCustomIO) ---------------------------------------
// Inputs come through a caller-supplied reader — the decoders never
// open a filename or URL themselves. The local-file case is just a
// reader over a FILE*; the streaming case is a reader over the range
// file the loader is filling. A read that hits a not-yet-downloaded
// region returns AVERROR(EAGAIN) (not EOF) so the demuxer waits for
// more data instead of ending the stream.
struct IoReader {
    virtual ~IoReader() = default;
    // Read up to `size` bytes; returns bytes read, 0 at end of data,
    // or AVERROR(EAGAIN) when the data is not available yet.
    virtual int read(uint8_t *buf, int size) = 0;
    // Seek like fseek: whence SEEK_SET/SEEK_CUR/SEEK_END/AVSEEK_SIZE
    // (returns the file size for AVSEEK_SIZE). Returns the new offset
    // or -1 on failure.
    virtual int64_t seek(int64_t offset, int whence) = 0;
};

// Progressive audio decoder: like VideoDecoder but for the audio track.
// The streaming player uses it to feed the audio engine from a partially
// downloaded file. Each nextChunk() returns one decoded audio frame as
// interleaved s16 PCM (stereo, 48 kHz) with its presentation time.
class AudioStreamDecoder {
public:
    AudioStreamDecoder() = default;
    ~AudioStreamDecoder();
    AudioStreamDecoder(const AudioStreamDecoder &) = delete;
    AudioStreamDecoder &operator=(const AudioStreamDecoder &) = delete;
    AudioStreamDecoder(AudioStreamDecoder &&other) noexcept;
    AudioStreamDecoder &operator=(AudioStreamDecoder &&other) noexcept;

    bool open(const std::string &path, double startSeconds = 0,
              const DecodeOptions &opts = {});
    bool openReader(IoReader *reader, double startSeconds = 0,
                    const DecodeOptions &opts = {});
    bool valid() const { return valid_; }
    double durationSeconds() const { return duration_; }

    // Logical read position of the demuxer (bytes from the start of
    // the source), or -1 when not open. The streaming player uses it
    // to keep a live demuxer behind the download frontier.
    int64_t readPosition() const;

    // Decode the next audio frame. Returns false at end of stream, on
    // error, or when the data is not available yet (streaming: retry
    // later). `ptsSeconds` is the chunk's presentation time.
    bool nextChunk(std::vector<int16_t> &pcm, double &ptsSeconds);

    struct Impl;  // public: named by TU-local helpers (see .cpp)
private:
    Impl *impl_ = nullptr;
    bool valid_ = false;
    double duration_ = 0;
};

// Waveform peaks for the voice-message display (tdesktop
// media/media_audio_waveform.cpp): fine spans of 50 per second, capped
// at 100,000 spans, minimum peak 2500 (int16 scale), peaks averaged with
// a 1.8 ratio against the previous span. Output peaks are 0..1.
std::vector<float> waveformPeaks(const int16_t *pcm, size_t sampleCount,
                                 int sampleRate);

// Peaks for a whole audio file (decode, then the span computation
// above). Empty when the file cannot be decoded.
std::vector<float> waveformPeaks(const std::string &path);

// --- video frame decoding (streaming player) ------------------------------
// A minimal sequential video decoder: open once, pull frames in order.
// The streaming player drives it; seeking is done by closing and
// re-opening at a new position (see streaming.h).
class VideoDecoder {
public:
    VideoDecoder() = default;
    ~VideoDecoder();
    VideoDecoder(const VideoDecoder &) = delete;
    VideoDecoder &operator=(const VideoDecoder &) = delete;
    VideoDecoder(VideoDecoder &&other) noexcept;
    VideoDecoder &operator=(VideoDecoder &&other) noexcept;

    // Open a local file. `startSeconds` seeks before the first frame.
    bool open(const std::string &path, double startSeconds = 0,
              const DecodeOptions &opts = {});
    // Open from a caller-supplied reader. The reader must outlive the
    // decoder (the decoder does not own it).
    bool openReader(IoReader *reader, double startSeconds = 0,
                    const DecodeOptions &opts = {});
    bool valid() const { return valid_; }
    double durationSeconds() const { return duration_; }
    int width() const { return width_; }
    int height() const { return height_; }

    // Logical read position of the demuxer (bytes from the start of
    // the source), or -1 when not open. The streaming player uses it
    // to keep a live demuxer behind the download frontier.
    int64_t readPosition() const;

    // Decode the next frame to RGBA. Returns false at end of stream or
    // on error. `ptsSeconds` is the frame's presentation time.
    bool nextFrame(Image &out, double &ptsSeconds);

    struct Impl;  // public: named by TU-local helpers (see .cpp)
private:
    Impl *impl_ = nullptr;
    bool valid_ = false;
    double duration_ = 0;
    int width_ = 0;
    int height_ = 0;
};

}  // namespace telim::media
