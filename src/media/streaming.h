// Telim — video streaming: range-priority loader + progressive player.
//
// Behaviour reference: tdesktop `media/streaming/` (review note
// `~/workspace/analysis/tdesktop-review/media.md` §4.2) and `ffmpeg/`
// (§4.2 RestrictToCustomIO). Fresh code — the design below is Telim's
// own, written against TDLib's `downloadFile` (which takes offset/limit,
// td_api.tl:15754) instead of tdesktop's MTProto loader.
//
// ------------------------------------------------------------------ design
// tdesktop streams with a custom range-priority MTProto loader
// (`LoaderMtproto`: a priority queue of byte ranges so playback jumps
// ahead of buffering). TDLib has no MTProto range-streaming loader
// equivalent — so Telim reimplements the priority-queue design against
// `downloadFile` with offsets, or against local files:
//
//   RangeFile   — the byte store. A sparse temp file plus a bitmap of
//                 downloaded ranges. Implements media::IoReader, so the
//                 FFmpeg decoders read through it. A read that hits a
//                 not-yet-downloaded region returns AVERROR(EAGAIN)
//                 (wait for more data), never EOF — the demuxer must
//                 not end the stream just because the next bytes have
//                 not arrived yet.
//   RangeLoader — the priority queue. Fixed-size chunks (256 KiB).
//                 The player assigns priorities: the playback-position
//                 chunk first, then the chunks ahead of it, then
//                 backfill. `nextFetch()` pops the highest-priority
//                 missing range; the caller fetches it (live: TDLib
//                 downloadFile with that offset/limit; local: read from
//                 the source file) and reports it via markFetched().
//   Player      — stages Uninitialized -> Initializing -> Ready ->
//                 Started (tdesktop media_streaming_player.h:95),
//                 plus Failed. Owns a RangeFile, a RangeLoader, a
//                 VideoDecoder and an AudioStreamDecoder over the same
//                 RangeFile. Seeking inside the already-buffered range
//                 keeps the buffered data; seeking outside re-opens the
//                 decoders at the new position and re-prioritises the
//                 ranges (playback position first). The waiting state
//                 (radial spinner in tdesktop) is exposed as waiting()
//                 so the viewer can draw a loading indicator.
//   Clock       — the player clock is wall-clock based on the UI thread.
//                 Audio chunks are decoded progressively and pushed to
//                 the audio engine with their pts; when audio is flowing
//                 the player re-syncs its position to the audio clock
//                 when drift exceeds 0.3 s (audio is the master clock
//                 when available).
//
// Privacy: the decoders open through custom IO only (see
// ffmpeg_util.h RestrictToCustomIO). A crafted media file can never
// make the player fetch a URL or read an arbitrary local file.
//
// What this does NOT do (honest limits):
//   * It cannot make TDLib download faster than the network, and it
//     cannot verify the live TDLib range behaviour in this sandbox
//     (egress gateway blocks direct TCP to Telegram). The live path
//     (TDLib downloadFile with offsets) is implemented and its
//     updateFile plumbing is wired, but live streaming is untestable
//     here — the local-file path proves the loader, the player and the
//     seek logic. See README "Media" for what would verify it.
//   * Quality switching needs TDLib file variants (the message's
//     `video` object). The player exposes quality descriptors and a
//     requestQuality() that returns the file id; the viewer re-opens
//     the player with the new file. The actual switch is the caller's
//     job, not the player's.

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "ffmpeg_util.h"
#include "image.h"

namespace telim::media {

// Fixed chunk size for the range loader (256 KiB). Small enough that a
// playback-position jump is served quickly, large enough that the
// request overhead stays low.
constexpr int64_t kStreamChunkSize = 256 * 1024;

// One contiguous downloaded byte range [begin, end).
struct ByteRange {
    int64_t begin = 0;
    int64_t end = 0;  // exclusive
    bool contains(int64_t pos) const { return pos >= begin && pos < end; }
    int64_t size() const { return end - begin; }
};

// ---------------------------------------------------------------- RangeFile
// A sparse file plus a bitmap of downloaded ranges. Backs the streaming
// player: the loader writes ranges as they arrive, the decoders read
// through it. Two modes:
//   * streaming: an owned temp file, initially empty, filled by the loader.
//   * local: a read-only reference to an existing complete file — every
//     range is present from the start.
//
// The file itself is NOT an IoReader: each decoder needs its own read
// position, so decoders read through a RangeFileView (below), which
// holds a private offset into the shared file.
class RangeFile {
public:
    RangeFile() = default;
    ~RangeFile();
    RangeFile(const RangeFile &) = delete;
    RangeFile &operator=(const RangeFile &) = delete;

    // Streaming mode: create an empty sparse temp file of `totalSize`
    // bytes at `tempPath` (the file is created, not the data).
    bool create(const std::string &tempPath, int64_t totalSize);
    // Grow a streaming file (live streams have no known total size:
    // the file starts at an initial capacity and doubles as segments
    // arrive). Only grows; returns false when newTotalSize is not
    // larger or the extension fails. Downloaded ranges are untouched.
    bool grow(int64_t newTotalSize);
    // Local mode: reference an existing complete file (read-only).
    bool openLocal(const std::string &path);
    // End of stream (live only): truncate the file's total size to the
    // contiguous downloaded prefix, so the file reads as complete and
    // the decoders can play the tail and reach EOF. Returns false when
    // nothing has been downloaded yet.
    bool finish();

    const std::string &path() const { return path_; }
    int64_t size() const { return totalSize_; }
    bool complete() const;
    double progress() const;  // 0..1 downloaded

    // Write bytes at an offset (streaming mode). Marks the range
    // downloaded. Returns false on IO error.
    bool writeAt(int64_t offset, const uint8_t *data, size_t size);
    // Read bytes at an offset. Returns the bytes actually read (short
    // read at a gap); 0 at end of file.
    size_t readAt(int64_t offset, uint8_t *out, size_t size) const;
    bool hasRange(int64_t offset, int64_t limit) const;
    // Contiguous downloaded bytes starting at `from` (0 when `from`
    // itself is missing).
    int64_t downloadedUntil(int64_t from) const;
    std::vector<ByteRange> downloadedRanges() const { return ranges_; }

private:
    void mergeRange(int64_t begin, int64_t end);
    std::string path_;
    int64_t totalSize_ = 0;
    FILE *file_ = nullptr;
    bool writable_ = false;
    std::vector<ByteRange> ranges_;  // sorted, non-overlapping
};

// One decoder's view into a RangeFile: a private read position over the
// shared downloaded ranges. A read that hits a gap while the file is
// incomplete returns AVERROR(EAGAIN); at end of a complete file it
// returns AVERROR_EOF. A SHORT read is never returned on an incomplete
// file: the mov demuxer treats a short read as a complete (partial)
// box/packet ("partial file" corruption) and cannot recover, so a read
// that cannot be satisfied in full waits for more data instead. Seeking
// is position-only (the file is random access); the decoders never
// write.
class RangeFileView : public IoReader {
public:
    explicit RangeFileView(RangeFile *file) : file_(file) {}
    int read(uint8_t *buf, int size) override;
    int64_t seek(int64_t offset, int whence) override;

private:
    RangeFile *file_ = nullptr;
    int64_t pos_ = 0;
};

// ---------------------------------------------------------------- RangeLoader
// The priority queue of byte ranges. Transport-agnostic: the caller
// fetches ranges (TDLib downloadFile, or a local file read) and reports
// them back. Fully testable without any network.
class RangeLoader {
public:
    using FetchFn = std::function<void(int64_t offset, int64_t limit,
                                       int priority)>;

    explicit RangeLoader(int64_t totalSize) : totalSize_(totalSize) {}

    // Ask for a byte range with a priority (higher = sooner). Ranges
    // are chunked to kStreamChunkSize and deduplicated against
    // downloaded and already-requested ranges.
    void requestRange(int64_t offset, int64_t limit, int priority);
    // The next range to fetch: highest priority, then lowest offset.
    // Returns false when nothing is missing or everything requested is
    // already in flight.
    bool nextFetch(int64_t &offset, int64_t &limit, int &priority);
    // Ranges currently in flight (requested, bytes not yet delivered).
    // The live range watcher (main.cpp) uses this to match TDLib
    // download progress to the ranges the player is waiting for.
    std::vector<ByteRange> inFlightRanges() const { return inFlight_; }
    // The caller fetched a range: mark it downloaded (and remove it
    // from the in-flight set).
    void markFetched(int64_t offset, int64_t limit);
    void markFailed(int64_t offset, int64_t limit);  // re-queue later

    void setFetchHandler(FetchFn fn) { fetch_ = std::move(fn); }
    // Grow-only total size (live streams: the file grows as segments
    // arrive; the loader's clamping/progress follow the new size).
    void setTotalSize(int64_t totalSize) {
        if (totalSize > totalSize_) totalSize_ = totalSize;
    }
    // Pump one fetch: pop nextFetch() and invoke the handler. Returns
    // false when there is nothing to fetch.
    bool pumpOne();
    int inFlight() const { return (int)inFlight_.size(); }
    bool complete() const;
    double progress() const;
    int64_t totalSize() const { return totalSize_; }

    // Contiguous downloaded bytes from `from` (delegates to the file).
    // The loader owns the authoritative downloaded set; the file mirrors
    // it for the decoders.
    std::vector<ByteRange> downloadedRanges() const { return ranges_; }
    int64_t downloadedUntil(int64_t from) const;

private:
    struct Pending {
        int64_t offset;
        int64_t limit;
        int priority;
    };
    void mergeRange(int64_t begin, int64_t end);
    bool rangeCovered(int64_t begin, int64_t end) const;
    int64_t totalSize_ = 0;
    std::vector<ByteRange> ranges_;  // downloaded, sorted
    std::vector<Pending> pending_;   // requested, not yet fetched
    std::vector<ByteRange> inFlight_;
    FetchFn fetch_;
};

// ------------------------------------------------------------------- Player
enum class StreamStage {
    Uninitialized,
    Initializing,
    Ready,
    Started,
    Failed,
};

struct StreamQuality {
    int height = 0;          // e.g. 720
    int64_t fileId = 0;      // TDLib file id of this quality's file
    std::string label;       // e.g. "720p", "Original"
};

class StreamPlayer {
public:
    StreamPlayer() = default;
    ~StreamPlayer();
    StreamPlayer(const StreamPlayer &) = delete;
    StreamPlayer &operator=(const StreamPlayer &) = delete;

    // Open a complete local file (LoaderLocal equivalent). The whole
    // file is available immediately; streaming still goes through the
    // RangeFile so the code path is identical.
    bool openLocal(const std::string &path);
    // Open a stream: `totalSize` bytes, downloaded into `tempPath`.
    // The caller must set a fetch handler (see setFetchHandler) and
    // pump the loader (tick() does it when a handler is set).
    bool openStream(const std::string &tempPath, int64_t totalSize,
                    double durationSeconds);
    // Open a LIVE stream: no known total size and no known duration.
    // The file starts sparse at `initialCapacityBytes` and grows
    // (doubling) as segments arrive via appendLiveBytes(). No fetch
    // handler is used: the caller (the segment feeder) delivers bytes
    // directly. The player never ends on duration (there is none) and
    // never seeks — a resync is a close + openLiveStream.
    bool openLiveStream(const std::string &tempPath,
                        int64_t initialCapacityBytes);
    bool isLiveStream() const { return live_; }
    // Append one segment's bytes at `offset` (growing the file first
    // when needed). Returns false when not in live mode, on a bad
    // offset, or when the bytes did not land.
    bool appendLiveBytes(int64_t offset, const uint8_t *data, size_t size);
    // End of a live stream: mark the temp file complete at the
    // downloaded frontier so the decoders can play the tail and reach
    // EOF. No-op when not in live mode.
    void finishLiveStream();
    void close();

    // The fetch handler receives (offset, limit, priority) and must
    // deliver the bytes via deliverRange() (live: TDLib downloadFile;
    // local test: read from the source file).
    void setFetchHandler(RangeLoader::FetchFn fn);
    void deliverRange(int64_t offset, const uint8_t *data, size_t size);

    StreamStage stage() const { return stage_; }
    bool failed() const { return stage_ == StreamStage::Failed; }
    std::string error() const { return error_; }
    double durationSeconds() const { return duration_; }
    double positionSeconds() const { return position_; }
    bool playing() const { return playing_; }
    double speed() const { return speed_; }
    float volume() const { return volume_; }

    // True while playing but the next frame/audio data is not buffered
    // yet — the viewer draws the waiting spinner over the frame. For
    // a live stream the duration is unknown, so "not buffered yet"
    // means "no frame decoded on this tick while playing".
    bool waiting() const { return waiting_; }
    // Buffered seconds ahead of the play position.
    double bufferedSeconds() const;
    double progress() const;  // 0..1 downloaded

    void play();
    void pause();
    void togglePlay() { playing_ ? pause() : play(); }
    // Seek (seconds). Inside the buffered range the buffered data is
    // kept; outside, the decoders re-open at the new position and the
    // ranges are re-prioritised (playback position first).
    void seek(double seconds);
    // Frame-step seek: one frame forward (or backward, approximated by
    // re-opening two frames back and decoding forward to the frame
    // before the current one).
    void frameStep(bool forward);
    void setSpeed(double speed);  // 0.5..2.5, per media_common.h:42
    void setVolume(float volume); // 0..1, applied by the audio engine

    // Qualities (from the message's video object). requestQuality()
    // returns the file id of the chosen quality, or 0 when there is no
    // alternate quality; the viewer re-opens the player with it.
    void setQualities(std::vector<StreamQuality> qualities);
    const std::vector<StreamQuality> &qualities() const { return qualities_; }
    int qualityIndex() const { return qualityIndex_; }
    int64_t requestQuality(int index);

    // Called once per UI frame with the wall-clock time (seconds).
    // Advances the clock, pumps the loader, decodes the next video
    // frame when due and the next audio chunks into the audio queue.
    // Returns true when a new video frame is available.
    bool tick(double nowSeconds);

    // The latest decoded video frame (valid after a tick() that
    // returned true, and until the next frame). Empty when no frame
    // has been decoded yet.
    const Image &currentFrame() const { return frame_; }
    double currentFramePts() const { return framePts_; }
    bool hasFrame() const { return hasFrame_; }

    // Audio chunks decoded since the last call (stereo s16 48 kHz,
    // with pts). The caller feeds them to the audio engine. Cleared
    // on read.
    struct AudioChunk {
        std::vector<int16_t> pcm;
        double pts = 0;
    };
    std::vector<AudioChunk> takeAudioChunks();

    // Ranges currently in flight (see RangeLoader::inFlightRanges).
    std::vector<ByteRange> inFlightRanges() const {
        return loader_.inFlightRanges();
    }
    // The audio engine reports its clock; the player re-syncs its
    // position to it when drift exceeds 0.3 s.
    void reportAudioClock(double ptsSeconds);

private:
    void setFailed(const std::string &error);
    bool openDecoders(double startSeconds);
    void closeDecoders();
    void reprioritise();  // playback position first, then ahead, then backfill
    void decodeAhead();   // decode video frame + audio chunks due now

    StreamStage stage_ = StreamStage::Uninitialized;
    std::string error_;
    RangeFile file_;
    RangeFileView videoView_{&file_};
    RangeFileView audioView_{&file_};
    RangeLoader loader_{0};
    VideoDecoder video_;
    AudioStreamDecoder audio_;
    bool hasAudio_ = false;

    double duration_ = 0;
    double position_ = 0;
    double lastTick_ = 0;
    bool playing_ = false;
    double speed_ = 1.0;
    float volume_ = 1.0f;
    bool waiting_ = false;

    Image frame_;
    double framePts_ = 0;
    bool hasFrame_ = false;
    double nextFramePts_ = 0;  // pts of the frame currently displayed
    std::vector<AudioChunk> audioQueue_;
    double audioBufferedUntil_ = 0;

    std::vector<StreamQuality> qualities_;
    int qualityIndex_ = -1;
    double audioClock_ = -1;
    double pendingSeek_ = -1;  // seek target waiting for header data
    bool decoderOpenFailed_ = false;
    bool live_ = false;  // openLiveStream mode: unknown size/duration
};

}  // namespace telim::media
