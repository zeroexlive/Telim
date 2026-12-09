// Telim — streaming implementation. See streaming.h for the design.
//
// Fresh code. The range-priority idea is modelled on tdesktop's
// LoaderMtproto (a priority queue of byte ranges); the transport here
// is TDLib downloadFile with offsets, or a local file.

#include "streaming.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}

namespace telim::media {
namespace {

int64_t chunkBegin(int64_t offset) {
    return (offset / kStreamChunkSize) * kStreamChunkSize;
}

int64_t chunkEnd(int64_t offset, int64_t totalSize) {
    return std::min(totalSize, chunkBegin(offset) + kStreamChunkSize);
}

}  // namespace

// ---------------------------------------------------------------- RangeFile
RangeFile::~RangeFile() {
    if (file_) std::fclose(file_);
}

bool RangeFile::create(const std::string &tempPath, int64_t totalSize) {
    if (totalSize <= 0) return false;
    FILE *f = std::fopen(tempPath.c_str(), "w+b");
    if (!f) return false;
    // Sparse file: seek to the last byte and write one zero.
    if (std::fseek(f, (long)(totalSize - 1), SEEK_SET) != 0) {
        std::fclose(f);
        return false;
    }
    if (std::fputc(0, f) == EOF) {
        std::fclose(f);
        return false;
    }
    std::fflush(f);
    path_ = tempPath;
    totalSize_ = totalSize;
    file_ = f;
    writable_ = true;
    ranges_.clear();
    return true;
}

bool RangeFile::grow(int64_t newTotalSize) {
    if (!file_ || !writable_) return false;
    if (newTotalSize <= totalSize_) return false;
    // Sparse extension, mirroring create(): seek to the last byte and
    // write one zero. Bytes already downloaded are untouched.
    if (std::fseek(file_, (long)(newTotalSize - 1), SEEK_SET) != 0)
        return false;
    if (std::fputc(0, file_) == EOF) return false;
    std::fflush(file_);
    totalSize_ = newTotalSize;
    return true;
}

bool RangeFile::finish() {
    if (!file_) return false;
    int64_t end = downloadedUntil(0);
    if (end <= 0 || end > totalSize_) return false;
    totalSize_ = end;
    return true;
}

bool RangeFile::openLocal(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    long size = std::ftell(f);
    if (size < 0) {
        std::fclose(f);
        return false;
    }
    path_ = path;
    totalSize_ = (int64_t)size;
    file_ = f;
    writable_ = false;
    ranges_.clear();
    if (totalSize_ > 0) ranges_.push_back(ByteRange{0, totalSize_});
    return true;
}

void RangeFile::mergeRange(int64_t begin, int64_t end) {
    if (begin >= end) return;
    ByteRange merged{begin, end};
    std::vector<ByteRange> out;
    for (const ByteRange &r : ranges_) {
        if (r.end < merged.begin || r.begin > merged.end) {
            out.push_back(r);
        } else {
            merged.begin = std::min(merged.begin, r.begin);
            merged.end = std::max(merged.end, r.end);
        }
    }
    out.push_back(merged);
    std::sort(out.begin(), out.end(),
              [](const ByteRange &a, const ByteRange &b) {
                  return a.begin < b.begin;
              });
    ranges_ = std::move(out);
}

bool RangeFile::writeAt(int64_t offset, const uint8_t *data, size_t size) {
    if (!file_ || !writable_ || !data || size == 0) return false;
    if (offset < 0 || offset + (int64_t)size > totalSize_) return false;
    if (std::fseek(file_, (long)offset, SEEK_SET) != 0) return false;
    if (std::fwrite(data, 1, size, file_) != size) return false;
    std::fflush(file_);
    mergeRange(offset, offset + (int64_t)size);
    return true;
}

size_t RangeFile::readAt(int64_t offset, uint8_t *out, size_t size) const {
    if (!file_ || !out || size == 0) return 0;
    if (offset < 0 || offset >= totalSize_) return 0;
    // Only the downloaded part may be read; gaps read as nothing (the
    // view translates a 0-byte read at a gap into EAGAIN/EOF).
    int64_t avail = downloadedUntil(offset);
    if (avail <= 0) return 0;
    size_t n = (size_t)std::min<int64_t>((int64_t)size, avail);
    if (std::fseek(file_, (long)offset, SEEK_SET) != 0) return 0;
    return std::fread(out, 1, n, file_);
}

bool RangeFile::hasRange(int64_t offset, int64_t limit) const {
    if (limit <= 0) return true;
    return downloadedUntil(offset) >= limit;
}

int64_t RangeFile::downloadedUntil(int64_t from) const {
    if (from < 0 || from >= totalSize_) return 0;
    int64_t pos = from;
    for (const ByteRange &r : ranges_) {
        if (r.begin > pos) break;
        if (r.end > pos) pos = r.end;
    }
    return pos - from;
}

bool RangeFile::complete() const {
    return totalSize_ > 0 && downloadedUntil(0) >= totalSize_;
}

double RangeFile::progress() const {
    if (totalSize_ <= 0) return 0;
    int64_t got = 0;
    for (const ByteRange &r : ranges_) got += r.size();
    return std::min(1.0, (double)got / (double)totalSize_);
}

// ------------------------------------------------------------- RangeFileView
int RangeFileView::read(uint8_t *buf, int size) {
    if (!file_ || size <= 0) return AVERROR_EOF;
    if (pos_ >= file_->size()) return AVERROR_EOF;
    size_t n = file_->readAt(pos_, buf, (size_t)size);
    if (n > 0) {
        if (file_->complete() || (int64_t)n == size) {
            pos_ += (int64_t)n;
            return (int)n;
        }
        // Incomplete file and a short read: the bytes were already
        // copied into `buf` but the position does not advance, so the
        // next attempt re-reads them. Returning the short count would
        // let the demuxer treat a partial box/packet as complete
        // ("partial file" corruption, unrecoverable); EAGAIN makes it
        // retry once more data has landed.
        return AVERROR(EAGAIN);
    }
    // Gap: more data is expected (incomplete file) -> wait for it;
    // a complete file has no gaps, so reaching here at EOF is EOF.
    return file_->complete() ? AVERROR_EOF : AVERROR(EAGAIN);
}

int64_t RangeFileView::seek(int64_t offset, int whence) {
    if (!file_) return -1;
    if (whence == AVSEEK_SIZE) return file_->size();
    int64_t next = 0;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = pos_ + offset;
    else if (whence == SEEK_END) next = file_->size() + offset;
    else return -1;
    if (next < 0) return -1;
    pos_ = next;
    return next;
}

// -------------------------------------------------------------- RangeLoader
void RangeLoader::requestRange(int64_t offset, int64_t limit, int priority) {
    if (limit <= 0 || totalSize_ <= 0) return;
    offset = std::max<int64_t>(0, offset);
    int64_t end = std::min(totalSize_, offset + limit);
    if (end <= offset) return;
    int64_t cur = chunkBegin(offset);
    while (cur < end) {
        int64_t cEnd = chunkEnd(cur, totalSize_);
        if (!rangeCovered(cur, cEnd)) {
            bool already = false;
            for (const Pending &p : pending_)
                if (p.offset == cur) already = true;
            for (const ByteRange &r : inFlight_)
                if (r.begin == cur) already = true;
            if (!already)
                pending_.push_back(Pending{cur, cEnd - cur, priority});
        }
        cur = cEnd;
    }
}

bool RangeLoader::rangeCovered(int64_t begin, int64_t end) const {
    for (const ByteRange &r : ranges_)
        if (r.begin <= begin && r.end >= end) return true;
    return false;
}

bool RangeLoader::nextFetch(int64_t &offset, int64_t &limit, int &priority) {
    if (pending_.empty()) return false;
    size_t best = 0;
    for (size_t i = 1; i < pending_.size(); i++) {
        if (pending_[i].priority > pending_[best].priority ||
            (pending_[i].priority == pending_[best].priority &&
             pending_[i].offset < pending_[best].offset))
            best = i;
    }
    Pending p = pending_[best];
    pending_.erase(pending_.begin() + (long)best);
    inFlight_.push_back(ByteRange{p.offset, p.offset + p.limit});
    offset = p.offset;
    limit = p.limit;
    priority = p.priority;
    return true;
}

void RangeLoader::markFetched(int64_t offset, int64_t limit) {
    inFlight_.erase(
        std::remove_if(inFlight_.begin(), inFlight_.end(),
                       [&](const ByteRange &r) {
                           return r.begin == offset &&
                                  r.end == offset + limit;
                       }),
        inFlight_.end());
    mergeRange(offset, offset + limit);
}

void RangeLoader::markFailed(int64_t offset, int64_t limit) {
    inFlight_.erase(
        std::remove_if(inFlight_.begin(), inFlight_.end(),
                       [&](const ByteRange &r) {
                           return r.begin == offset &&
                                  r.end == offset + limit;
                       }),
        inFlight_.end());
    // Not re-queued here: the player's reprioritise() requests it again.
}

void RangeLoader::mergeRange(int64_t begin, int64_t end) {
    if (begin >= end) return;
    ByteRange merged{begin, end};
    std::vector<ByteRange> out;
    for (const ByteRange &r : ranges_) {
        if (r.end < merged.begin || r.begin > merged.end) {
            out.push_back(r);
        } else {
            merged.begin = std::min(merged.begin, r.begin);
            merged.end = std::max(merged.end, r.end);
        }
    }
    out.push_back(merged);
    std::sort(out.begin(), out.end(),
              [](const ByteRange &a, const ByteRange &b) {
                  return a.begin < b.begin;
              });
    ranges_ = std::move(out);
}

bool RangeLoader::pumpOne() {
    if (!fetch_) return false;
    int64_t offset = 0, limit = 0;
    int priority = 0;
    if (!nextFetch(offset, limit, priority)) return false;
    fetch_(offset, limit, priority);
    return true;
}

bool RangeLoader::complete() const {
    return totalSize_ > 0 && downloadedUntil(0) >= totalSize_;
}

double RangeLoader::progress() const {
    if (totalSize_ <= 0) return 0;
    int64_t got = 0;
    for (const ByteRange &r : ranges_) got += r.size();
    return std::min(1.0, (double)got / (double)totalSize_);
}

int64_t RangeLoader::downloadedUntil(int64_t from) const {
    if (from < 0 || from >= totalSize_) return 0;
    int64_t pos = from;
    for (const ByteRange &r : ranges_) {
        if (r.begin > pos) break;
        if (r.end > pos) pos = r.end;
    }
    return pos - from;
}

// -------------------------------------------------------------- StreamPlayer
StreamPlayer::~StreamPlayer() { close(); }

void StreamPlayer::close() {
    closeDecoders();
    stage_ = StreamStage::Uninitialized;
    error_.clear();
    playing_ = false;
    hasFrame_ = false;
    frame_.clear();
    audioQueue_.clear();
    position_ = 0;
    lastTick_ = 0;
    pendingSeek_ = -1;
    decoderOpenFailed_ = false;
    live_ = false;
}

void StreamPlayer::closeDecoders() {
    video_ = VideoDecoder();
    audio_ = AudioStreamDecoder();
    hasAudio_ = false;
}

void StreamPlayer::setFailed(const std::string &error) {
    stage_ = StreamStage::Failed;
    error_ = error;
    playing_ = false;
}

bool StreamPlayer::openLocal(const std::string &path) {
    close();
    if (!file_.openLocal(path)) {
        setFailed("cannot open file");
        return false;
    }
    loader_ = RangeLoader(file_.size());
    loader_.markFetched(0, file_.size());
    MediaInfo info = probeFile(path);
    duration_ = info.durationSeconds;
    if (duration_ <= 0) {
        // Probe could not read a duration (e.g. a still image): treat
        // a photo as a 0-duration item, not a failure.
        if (info.kind == MediaKind::Photo) duration_ = 0;
    }
    stage_ = StreamStage::Initializing;
    if (!openDecoders(0)) {
        setFailed("cannot open decoders (missing codec / stream)");
        return false;
    }
    stage_ = StreamStage::Ready;
    reprioritise();
    return true;
}

bool StreamPlayer::openStream(const std::string &tempPath, int64_t totalSize,
                              double durationSeconds) {
    close();
    if (totalSize <= 0 || durationSeconds < 0) {
        setFailed("bad stream parameters");
        return false;
    }
    if (!file_.create(tempPath, totalSize)) {
        setFailed("cannot create temp file");
        return false;
    }
    loader_ = RangeLoader(totalSize);
    duration_ = durationSeconds;
    stage_ = StreamStage::Initializing;
    reprioritise();
    return true;
}

bool StreamPlayer::openLiveStream(const std::string &tempPath,
                                  int64_t initialCapacityBytes) {
    close();
    // Live streams have no known total size: start sparse at the
    // initial capacity (8 MiB default) and grow by doubling as
    // segments arrive (appendLiveBytes). No known duration either:
    // the player plays until the caller closes it, and the decoders
    // must not adopt a container duration (a fragmented-MP4 moov
    // carries none, and a stale one would stop playback early).
    if (initialCapacityBytes <= 0)
        initialCapacityBytes = 8 * 1024 * 1024;
    if (!file_.create(tempPath, initialCapacityBytes)) {
        setFailed("cannot create live temp file");
        return false;
    }
    loader_ = RangeLoader(initialCapacityBytes);
    duration_ = 0;
    live_ = true;
    stage_ = StreamStage::Initializing;
    return true;
}

bool StreamPlayer::appendLiveBytes(int64_t offset, const uint8_t *data,
                                   size_t size) {
    if (!live_ || !data || size == 0 || offset < 0) return false;
    int64_t end = offset + (int64_t)size;
    if (end > file_.size()) {
        int64_t grown = file_.size();
        while (grown < end) grown *= 2;
        if (!file_.grow(grown)) return false;
        loader_.setTotalSize(grown);
    }
    deliverRange(offset, data, size);
    return file_.hasRange(offset, (int64_t)size);
}

void StreamPlayer::finishLiveStream() {
    if (!live_) return;
    if (file_.finish()) loader_.setTotalSize(file_.size());
}

bool StreamPlayer::openDecoders(double startSeconds) {
    closeDecoders();
    if (!video_.openReader(&videoView_, startSeconds)) {
        decoderOpenFailed_ = true;
        return false;
    }
    // Audio is optional: a silent video has no audio stream, which is
    // not a failure.
    hasAudio_ = audio_.openReader(&audioView_, startSeconds);
    decoderOpenFailed_ = false;
    if (!live_ && duration_ <= 0) duration_ = video_.durationSeconds();
    return true;
}

void StreamPlayer::setFetchHandler(RangeLoader::FetchFn fn) {
    loader_.setFetchHandler(std::move(fn));
}

void StreamPlayer::deliverRange(int64_t offset, const uint8_t *data,
                                size_t size) {
    if (!file_.writeAt(offset, data, size)) return;
    loader_.markFetched(offset, (int64_t)size);
}

void StreamPlayer::reprioritise() {
    if (file_.size() <= 0) return;
    // The header (chunk 0) is always needed first: the demuxer cannot
    // open without it.
    loader_.requestRange(0, kStreamChunkSize, 95);
    if (duration_ > 0) {
        int64_t playByte =
            (int64_t)(position_ / duration_ * (double)file_.size());
        loader_.requestRange(playByte, kStreamChunkSize, 100);
        // The chunks ahead of playback, in order.
        for (int i = 1; i <= 4; i++)
            loader_.requestRange(playByte + i * kStreamChunkSize,
                                 kStreamChunkSize, 90 - i * 5);
    }
    // Backfill the rest at low priority.
    loader_.requestRange(0, file_.size(), 10);
}

void StreamPlayer::play() {
    if (stage_ == StreamStage::Ready || stage_ == StreamStage::Started)
        playing_ = true;
    if (stage_ == StreamStage::Ready) stage_ = StreamStage::Started;
}

void StreamPlayer::pause() { playing_ = false; }

void StreamPlayer::seek(double seconds) {
    if (stage_ == StreamStage::Uninitialized ||
        stage_ == StreamStage::Failed)
        return;
    // A live stream has no known duration and no seekable timeline:
    // the panel offers no seek control, and a resync restarts the
    // player instead of seeking. Ignore seeks in live mode.
    if (live_) return;
    seconds = std::max(0.0, std::min(duration_, seconds));
    position_ = seconds;
    // Seeking inside the already-buffered range keeps the buffered
    // data; outside, the decoders re-open at the new position and the
    // ranges are re-prioritised (playback position first). The byte
    // offset of a time position is estimated from the file size.
    if (!openDecoders(seconds)) {
        // No header data yet: retry once it arrives.
        pendingSeek_ = seconds;
    } else {
        pendingSeek_ = -1;
    }
    audioQueue_.clear();
    audioBufferedUntil_ = seconds;
    hasFrame_ = false;
    reprioritise();
}

void StreamPlayer::frameStep(bool forward) {
    if (stage_ == StreamStage::Uninitialized ||
        stage_ == StreamStage::Failed)
        return;
    pause();
    if (forward) {
        // Decode one frame from the current position.
        Image img;
        double pts = 0;
        if (video_.nextFrame(img, pts)) {
            frame_ = std::move(img);
            framePts_ = pts;
            hasFrame_ = true;
            position_ = pts;
        }
        return;
    }
    // Backward: re-open two frames back and decode forward to the
    // frame before the current one (approximation — exact backward
    // frame stepping needs an index the demuxer does not expose).
    double target = std::max(0.0, position_ - 0.1);
    seek(target);
    Image img;
    double pts = 0;
    double prevPts = target;
    Image prevImg;
    while (video_.nextFrame(img, pts)) {
        if (pts >= position_ - 0.001) break;
        prevPts = pts;
        prevImg = img;
        if (pts >= target + 0.09) break;
    }
    if (prevImg.valid()) {
        frame_ = std::move(prevImg);
        framePts_ = prevPts;
        hasFrame_ = true;
        position_ = prevPts;
    }
}

void StreamPlayer::setSpeed(double speed) {
    speed_ = std::max(0.5, std::min(2.5, speed));
}

void StreamPlayer::setVolume(float volume) {
    volume_ = std::max(0.0f, std::min(1.0f, volume));
}

void StreamPlayer::setQualities(std::vector<StreamQuality> qualities) {
    qualities_ = std::move(qualities);
    qualityIndex_ = qualities_.empty() ? -1 : 0;
}

int64_t StreamPlayer::requestQuality(int index) {
    if (index < 0 || index >= (int)qualities_.size()) return 0;
    qualityIndex_ = index;
    return qualities_[index].fileId;
}

double StreamPlayer::bufferedSeconds() const {
    if (file_.complete()) return std::max(0.0, duration_ - position_);
    // Estimate: download progress mapped onto the duration (the loader
    // fetches playback-first, so progress ahead of the play position is
    // a reasonable proxy; it is an estimate, not a measurement).
    double buffered = loader_.progress() * duration_ - position_;
    return std::max(0.0, buffered);
}

double StreamPlayer::progress() const { return loader_.progress(); }

void StreamPlayer::reportAudioClock(double ptsSeconds) {
    audioClock_ = ptsSeconds;
}

std::vector<StreamPlayer::AudioChunk> StreamPlayer::takeAudioChunks() {
    std::vector<AudioChunk> out = std::move(audioQueue_);
    audioQueue_.clear();
    return out;
}

void StreamPlayer::decodeAhead() {
    if (stage_ != StreamStage::Ready && stage_ != StreamStage::Started)
        return;
    if (live_ && !file_.complete()) {
        // Keep every live demuxer at least kLiveReadMarginBytes behind
        // the downloaded frontier. FFmpeg's AVIO returns a SHORT read
        // (not EAGAIN) when a demuxer request straddles the frontier,
        // and the mov demuxer treats a short sample read as a corrupt
        // ("partial file") packet it cannot recover from; an EAGAIN
        // from the buffer refill also sticks in the AVIO context until
        // a seek. The margin must exceed the largest single demuxer
        // read (a video keyframe sample) — 128 KiB covers typical live
        // content; a larger sample would still risk a straddling read.
        // The cost is up to ~128 KiB of lag behind the live edge,
        // which is normal live latency. Once the stream ends and the
        // file is marked complete (finishLiveStream), the tail decodes
        // without the margin.
        constexpr int64_t kLiveReadMarginBytes = 128 * 1024;
        int64_t frontier = file_.downloadedUntil(0);
        int64_t vpos = video_.readPosition();
        int64_t apos = hasAudio_ ? audio_.readPosition() : -1;
        bool tooClose =
            (vpos >= 0 && frontier - vpos < kLiveReadMarginBytes) ||
            (apos >= 0 && frontier - apos < kLiveReadMarginBytes);
        if (tooClose) {
            waiting_ = playing_;
            return;
        }
    }
    // Video: decode frames while their pts is at or behind the clock;
    // keep the latest as the displayed frame.
    bool gotFrame = false;
    for (int i = 0; i < 4; i++) {
        Image img;
        double pts = 0;
        if (!video_.nextFrame(img, pts)) break;
        gotFrame = true;
        frame_ = std::move(img);
        framePts_ = pts;
        hasFrame_ = true;
        if (pts >= position_) break;
    }
    // Audio: decode chunks up to 0.5 s ahead of the clock.
    if (hasAudio_) {
        for (int i = 0; i < 8; i++) {
            std::vector<int16_t> pcm;
            double pts = 0;
            if (!audio_.nextChunk(pcm, pts)) break;
            if (pts + 0.05 < position_) continue;  // too old, drop
            audioQueue_.push_back(AudioChunk{std::move(pcm), pts});
            audioBufferedUntil_ = pts;
            if (pts > position_ + 0.5) break;
        }
    }
    waiting_ = playing_ && !gotFrame && !file_.complete() &&
               (live_ || position_ < duration_);
}

bool StreamPlayer::tick(double nowSeconds) {
    bool newFrame = false;
    if (lastTick_ <= 0) lastTick_ = nowSeconds;
    double dt = nowSeconds - lastTick_;
    lastTick_ = nowSeconds;
    if (dt < 0) dt = 0;
    if (dt > 1.0) dt = 1.0;  // clamp tab-switch gaps

    // Pump the loader (up to 4 ranges in flight).
    for (int i = 0; i < 4; i++) {
        if (loader_.inFlight() >= 4) break;
        if (!loader_.pumpOne()) break;
    }

    if (stage_ == StreamStage::Initializing) {
        // The decoders need the header before they can open. A
        // fixed-size stream waits for the first chunk (256 KiB); a
        // live stream waits for kLiveReadMarginBytes (see decodeAhead)
        // so the demuxer never opens on a frontier it can straddle —
        // a failed open is retried on the next tick as more segments
        // arrive, and a short stream opens once marked complete.
        int64_t headerBytes = file_.downloadedUntil(0);
        int64_t need = live_
                           ? 128 * 1024
                           : std::min<int64_t>(kStreamChunkSize,
                                               file_.size());
        if (headerBytes >= need || file_.complete()) {
            double start = pendingSeek_ >= 0 ? pendingSeek_ : 0;
            if (openDecoders(start)) {
                stage_ = StreamStage::Ready;
                pendingSeek_ = -1;
            } else if (file_.complete()) {
                setFailed("cannot open decoders (missing codec / stream)");
                return false;
            }
        }
        return false;
    }

    if (pendingSeek_ >= 0) {
        if (openDecoders(pendingSeek_)) pendingSeek_ = -1;
    }

    if (stage_ != StreamStage::Ready && stage_ != StreamStage::Started)
        return false;

    if (playing_) {
        position_ += dt * speed_;
        if (audioClock_ >= 0 && hasAudio_) {
            double drift = audioClock_ - position_;
            if (std::fabs(drift) > 0.3) position_ = audioClock_;
        }
        if (duration_ > 0 && position_ >= duration_) {
            position_ = duration_;
            playing_ = false;
        }
        double prevPts = framePts_;
        bool hadFrame = hasFrame_;
        decodeAhead();
        newFrame = hasFrame_ && (!hadFrame || framePts_ != prevPts);
        if (playing_ && (live_ || position_ < duration_) && !hasFrame_)
            waiting_ = true;
    } else {
        waiting_ = false;
    }
    return newFrame;
}

}  // namespace telim::media
