// Telim — live-stream segment feeder (implementation). Fresh code;
// tdesktop's calls/broadcast/ is a behaviour reference only (see the
// header). Nothing here talks to TDLib directly: the caller sends
// requests and routes responses.

#include "ui/live_stream_feeder.h"

#include <algorithm>
#include <cstring>

#include "ui/live_stream.h"

namespace telim::ui::livestream {
namespace {

// ------------------------------------------------------------------- base64
int base64Value(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

}  // namespace

bool base64Decode(const std::string &in, std::vector<uint8_t> &out) {
    out.clear();
    if (in.empty() || in.size() % 4 != 0) return false;
    for (size_t i = 0; i < in.size(); i += 4) {
        const int v0 = base64Value(in[i]);
        const int v1 = base64Value(in[i + 1]);
        if (v0 < 0 || v1 < 0) return false;
        if (in[i + 2] == '=' && in[i + 3] == '=') {
            if (i + 4 != in.size() || (v1 & 0x0F) != 0) return false;
            out.push_back((uint8_t)((v0 << 2) | (v1 >> 4)));
        } else if (in[i + 3] == '=') {
            const int v2 = base64Value(in[i + 2]);
            if (i + 4 != in.size() || v2 < 0 || (v2 & 0x03) != 0)
                return false;
            out.push_back((uint8_t)((v0 << 2) | (v1 >> 4)));
            out.push_back((uint8_t)(((v1 & 0x0F) << 4) | (v2 >> 2)));
        } else {
            const int v2 = base64Value(in[i + 2]);
            const int v3 = base64Value(in[i + 3]);
            if (v2 < 0 || v3 < 0) return false;
            out.push_back((uint8_t)((v0 << 2) | (v1 >> 4)));
            out.push_back((uint8_t)(((v1 & 0x0F) << 4) | (v2 >> 2)));
            out.push_back((uint8_t)(((v2 & 0x03) << 6) | v3));
        }
    }
    return true;
}

std::string base64Encode(const uint8_t *data, size_t size) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for (size_t i = 0; i < size; i += 3) {
        const size_t rest = size - i;
        const uint32_t v0 = data[i];
        const uint32_t v1 = rest > 1 ? data[i + 1] : 0;
        const uint32_t v2 = rest > 2 ? data[i + 2] : 0;
        const uint32_t triple = (v0 << 16) | (v1 << 8) | v2;
        out += kAlphabet[(triple >> 18) & 0x3F];
        out += kAlphabet[(triple >> 12) & 0x3F];
        out += rest > 1 ? kAlphabet[(triple >> 6) & 0x3F] : '=';
        out += rest > 2 ? kAlphabet[triple & 0x3F] : '=';
    }
    return out;
}

// ------------------------------------------------------------ stream parsing
bool parseGroupCallStreams(const Json &frame,
                           std::vector<GroupCallStreamInfo> &out) {
    out.clear();
    if (frame.tdType() != "groupCallStreams") return false;
    const Json *streams = frame.find("streams");
    if (!streams || !streams->isArray()) return false;
    for (const Json &s : streams->arr) {
        if (s.tdType() != "groupCallStream") return false;
        GroupCallStreamInfo info;
        const Json *ch = s.find("channel_id");
        const Json *sc = s.find("scale");
        const Json *to = s.find("time_offset");
        if (!ch || !sc || !to) return false;
        info.channelId = (int32_t)ch->asInt();
        info.scale = (int32_t)sc->asInt();
        info.timeOffsetMs = to->asInt();
        out.push_back(info);
    }
    return true;
}

int32_t pickStreamChannel(const std::vector<GroupCallStreamInfo> &streams) {
    if (streams.empty()) return -1;
    // UNVERIFIED heuristic (see the header): lowest channel_id.
    // td_api.tl does not distinguish audio/video channels.
    int32_t best = streams[0].channelId;
    for (const auto &s : streams)
        if (s.channelId < best) best = s.channelId;
    return best;
}

bool decodeSegmentData(const Json &frame, std::vector<uint8_t> &out) {
    out.clear();
    if (frame.tdType() != "data") return false;
    const Json *data = frame.find("data");
    if (!data || !data->isString()) return false;
    if (data->asString().empty()) return true;  // empty segment: a gap
    return base64Decode(data->asString(), out);
}

int64_t firstMoofOffset(const uint8_t *bytes, size_t size) {
    if (!bytes || size < 8) return -1;
    // Walk top-level MP4 boxes: [size:u32 BE][type:4 bytes][payload].
    // size==1 means a u64 largesize follows the type; size==0 means
    // the box runs to end of file. Stop at the first `moof` box.
    size_t pos = 0;
    while (pos + 8 <= size) {
        uint32_t boxSize = ((uint32_t)bytes[pos] << 24) |
                           ((uint32_t)bytes[pos + 1] << 16) |
                           ((uint32_t)bytes[pos + 2] << 8) |
                           (uint32_t)bytes[pos + 3];
        bool isMoof = std::memcmp(bytes + pos + 4, "moof", 4) == 0;
        if (isMoof) return (int64_t)pos;
        size_t header = 8;
        uint64_t total = boxSize;
        if (boxSize == 1) {
            if (pos + 16 > size) return -1;
            total = 0;
            for (int i = 0; i < 8; i++)
                total = (total << 8) | bytes[pos + 8 + i];
            header = 16;
        } else if (boxSize == 0) {
            return -1;  // box to EOF: no moof after this one
        }
        if (total < header) return -1;  // malformed box
        pos += (size_t)total;
    }
    return -1;
}

// ------------------------------------------------------------------- feeder
SegmentFeeder::SegmentFeeder(FeederConfig cfg) : cfg_(cfg) {}

int64_t SegmentFeeder::segmentDurationMs() const {
    // tl:16270: duration is 1000/(2**scale) ms; scale is 0-1.
    int32_t scale = std::max(0, std::min(10, scale_));
    return 1000 / (1 << scale);
}

void SegmentFeeder::setState(FeederState s, const std::string &status) {
    state_ = s;
    status_ = status;
}

void SegmentFeeder::start(int32_t groupCallId) {
    stop();
    groupCallId_ = groupCallId;
    if (groupCallId <= 0) {
        setState(FeederState::Idle,
                 "No live stream selected: open a live stream from its "
                 "chat to fetch segments.");
        return;
    }
    setState(FeederState::Discovering, "Looking for live streams…");
    // Poll immediately on the next tick (not after a full interval).
    lastStreamsPollMs_ = -cfg_.pollIntervalMs;
    lastNowMs_ = 0;
}

void SegmentFeeder::stop() {
    state_ = FeederState::Idle;
    status_ = "Not started.";
    groupCallId_ = 0;
    viewerCount_ = -1;
    streams_.clear();
    channelId_ = -1;
    scale_ = 0;
    liveEdgeMs_ = 0;
    streamStartMs_ = 0;
    haveStreamStart_ = false;
    nextTimeOffsetMs_ = 0;
    nextByteOffset_ = 0;
    fetchedSegments_ = 0;
    skippedSegments_ = 0;
    resyncs_ = 0;
    pendingStreamsExtra_ = 0;
    pendingSegmentExtra_ = 0;
    lastStreamsPollMs_ = 0;
    segmentRequestedAtMs_ = 0;
    segmentInFlight_ = false;
    failures_ = 0;
    retryAtMs_ = 0;
    lastNowMs_ = 0;
    resyncRequested_ = false;
    resyncSplice_ = false;
    resyncTargetMs_ = 0;
    initBytes_.clear();
    initScanned_ = false;
    fragmented_ = false;
}

void SegmentFeeder::requestStreams(int64_t nowMs, const SendFn &send) {
    if (!send) return;
    Json req;
    if (!jsonParse(buildGetGroupCallStreamsRequest(groupCallId_), req))
        return;
    lastStreamsPollMs_ = nowMs;
    pendingStreamsExtra_ = send(req);
}

void SegmentFeeder::requestSegment(int64_t nowMs, const SendFn &send) {
    if (!send) return;
    Json req;
    if (!jsonParse(buildGetGroupCallStreamSegmentRequest(
                       groupCallId_, nextTimeOffsetMs_, scale_, channelId_,
                       StreamVideoQuality::Worst),
                   req))
        return;
    segmentRequestedAtMs_ = nowMs;
    segmentInFlight_ = true;
    pendingSegmentExtra_ = send(req);
}

void SegmentFeeder::tick(int64_t nowMs, const SendFn &send) {
    lastNowMs_ = nowMs;
    if (state_ == FeederState::Idle || state_ == FeederState::Ended ||
        state_ == FeederState::Switching)
        return;
    if (state_ == FeederState::Discovering) {
        if (pendingStreamsExtra_ == 0 &&
            nowMs - lastStreamsPollMs_ >= cfg_.pollIntervalMs)
            requestStreams(nowMs, send);
        return;
    }
    // Fetching / WaitingGap.
    if (segmentInFlight_) {
        // Outstanding segment request: a timeout is a gap. (In mock
        // mode responses are synchronous, so this only fires on the
        // real async transport.)
        if (nowMs - segmentRequestedAtMs_ >= cfg_.segmentTimeoutMs) {
            segmentInFlight_ = false;
            pendingSegmentExtra_ = 0;
            onSegmentGap();
        }
        return;
    }
    if (state_ == FeederState::WaitingGap && nowMs < retryAtMs_) return;
    // Periodic re-list while live: refreshes the live edge and
    // detects end-of-stream / stream switching.
    if (pendingStreamsExtra_ == 0 &&
        nowMs - lastStreamsPollMs_ >= cfg_.pollIntervalMs)
        requestStreams(nowMs, send);
    if (state_ == FeederState::Fetching ||
        state_ == FeederState::WaitingGap)
        requestSegment(nowMs, send);
}

bool SegmentFeeder::onResponse(const Json &frame) {
    if (state_ == FeederState::Idle || state_ == FeederState::Ended)
        return false;
    const Json *extra = frame.find("@extra");
    int64_t extraId = extra ? extra->asInt() : 0;
    if (pendingStreamsExtra_ != 0 && extraId == pendingStreamsExtra_) {
        pendingStreamsExtra_ = 0;
        onStreamsResponse(frame);
        return true;
    }
    if (pendingSegmentExtra_ != 0 && extraId == pendingSegmentExtra_) {
        pendingSegmentExtra_ = 0;
        segmentInFlight_ = false;
        onSegmentResponse(frame);
        return true;
    }
    return false;
}

void SegmentFeeder::observeUpdateGroupCall(const Json &frame) {
    if (frame.tdType() != "updateGroupCall") return;
    const Json *inner = frame.find("group_call");
    if (!inner) return;
    const Json *id = inner->find("id");
    if (!id || id->asInt() != groupCallId_) return;
    const Json *count = inner->find("participant_count");
    if (count) viewerCount_ = (int32_t)count->asInt();
    const Json *active = inner->find("is_active");
    if (active && !active->asBool(true) &&
        state_ != FeederState::Ended && state_ != FeederState::Idle) {
        setState(FeederState::Ended, "Stream ended.");
    }
}

void SegmentFeeder::onStreamsResponse(const Json &frame) {
    std::vector<GroupCallStreamInfo> streams;
    if (frame.tdType() == "error") {
        // Listing failed: stay where we are; the next poll retries.
        // (An error listing is not an end-of-stream signal.)
        if (state_ == FeederState::Discovering)
            setState(FeederState::Discovering,
                     "Could not list live streams — retrying…");
        return;
    }
    if (!parseGroupCallStreams(frame, streams)) return;  // not ours
    if (streams.empty()) {
        setState(FeederState::Ended, "Stream ended.");
        return;
    }
    int32_t picked = pickStreamChannel(streams);
    const GroupCallStreamInfo *pickedInfo = nullptr;
    for (const auto &s : streams)
        if (s.channelId == picked) pickedInfo = &s;
    if (!pickedInfo) return;
    liveEdgeMs_ = pickedInfo->timeOffsetMs;
    if (state_ == FeederState::Discovering) {
        streams_ = streams;
        channelId_ = picked;
        scale_ = pickedInfo->scale;
        // Start at the latest complete segment: the edge is when the
        // stream currently ends, so the segment ending there starts
        // one duration earlier. (For a brand-new stream this may be
        // before the stream start; the gap/retry machinery heals it.)
        nextTimeOffsetMs_ =
            std::max<int64_t>(0, liveEdgeMs_ - segmentDurationMs());
        streamStartMs_ = nextTimeOffsetMs_;
        haveStreamStart_ = true;
        nextByteOffset_ = 0;
        setState(FeederState::Fetching, "Buffering live stream…");
        return;
    }
    // While fetching: detect a channel/scale change or a restart.
    if (picked != channelId_ || pickedInfo->scale != scale_ ||
        liveEdgeMs_ < nextTimeOffsetMs_ - segmentDurationMs()) {
        streams_ = streams;
        channelId_ = picked;
        scale_ = pickedInfo->scale;
        resyncToLiveEdge(lastStreamsPollMs_);
        return;
    }
    streams_ = streams;
}

void SegmentFeeder::onSegmentResponse(const Json &frame) {
    if (state_ == FeederState::Switching) return;
    if (frame.tdType() == "error") {
        onSegmentGap();
        return;
    }
    std::vector<uint8_t> bytes;
    if (!decodeSegmentData(frame, bytes)) return;  // not ours
    if (bytes.empty()) {
        // Empty segment: the segment is not recorded yet, or it is
        // missing. Back off and retry; resync only if the live edge
        // has run away (see onSegmentGap).
        onSegmentGap();
        return;
    }
    if (!haveStreamStart_) {
        streamStartMs_ = nextTimeOffsetMs_;
        haveStreamStart_ = true;
    }
    cacheInitFromFirstSegment(bytes.data(), bytes.size());
    deliverBytes(nextByteOffset_, bytes.data(), bytes.size());
    nextByteOffset_ += (int64_t)bytes.size();
    nextTimeOffsetMs_ += segmentDurationMs();
    fetchedSegments_++;
    failures_ = 0;
    if (state_ == FeederState::WaitingGap)
        setState(FeederState::Fetching, "Buffering live stream…");
}

void SegmentFeeder::cacheInitFromFirstSegment(const uint8_t *data,
                                              size_t size) {
    if (initScanned_ || fetchedSegments_ != 0) return;
    initScanned_ = true;
    int64_t moof = firstMoofOffset(data, size);
    if (moof > 0) {
        // Fragmented MP4: the init is everything before the first moof.
        fragmented_ = true;
        initBytes_.assign(data, data + (size_t)moof);
    } else if (moof == 0) {
        // The first segment starts with a fragment: fragmented, but
        // the init arrived separately (or there is none to cache).
        fragmented_ = true;
    }
    // No moof: plain MP4 / OGG / unknown — not fragmented, so a
    // resync replays from the start instead of splicing.
}

void SegmentFeeder::deliverBytes(int64_t offset, const uint8_t *data,
                                 size_t size) {
    if (deliver_ && data && size > 0) deliver_(offset, data, size);
}

void SegmentFeeder::onSegmentGap() {
    // Backoff is computed from the latest tick's clock: responses can
    // arrive between ticks (async transport), and the request time
    // would schedule the retry in the past.
    const int64_t nowMs = lastNowMs_;
    failures_++;
    if (failures_ > cfg_.maxRetries) {
        // Too far behind the live edge to catch up segment by
        // segment: resync to the edge. Otherwise keep waiting — the
        // segment may simply not be recorded yet.
        int64_t behind = liveEdgeMs_ - nextTimeOffsetMs_;
        if (behind > cfg_.resyncBehindSegments * segmentDurationMs()) {
            skippedSegments_++;
            resyncToLiveEdge(nowMs);
            return;
        }
        failures_ = 0;  // keep waiting with a capped backoff
        retryAtMs_ = nowMs + cfg_.retryMaxMs;
        setState(FeederState::WaitingGap,
                 "Waiting for the next segment…");
        return;
    }
    int64_t backoff = cfg_.retryBaseMs * (1 << (failures_ - 1));
    retryAtMs_ = nowMs + std::min(backoff, cfg_.retryMaxMs);
    setState(FeederState::WaitingGap,
             "Waiting for the next segment…");
}

void SegmentFeeder::resyncToLiveEdge(int64_t nowMs) {
    if (resyncs_ >= cfg_.maxResyncs) {
        setState(FeederState::Ended,
                 "Stream ended: too many gaps while fetching segments.");
        return;
    }
    resyncs_++;
    segmentInFlight_ = false;
    pendingSegmentExtra_ = 0;
    failures_ = 0;
    resyncTargetMs_ =
        std::max<int64_t>(0, liveEdgeMs_ - segmentDurationMs());
    // Splice mode only for fragmented MP4 with a cached init, and
    // only when the target is past the first segment: a resync to the
    // first segment replays it as-is (its bytes already carry the
    // init), so no separate init delivery is needed there.
    resyncSplice_ = fragmented_ && !initBytes_.empty() &&
                    haveStreamStart_ && resyncTargetMs_ > streamStartMs_;
    resyncRequested_ = true;
    setState(FeederState::Switching,
             "Stream changed — resyncing to the live edge…");
    (void)nowMs;
}

void SegmentFeeder::acknowledgeResync() {
    if (!resyncRequested_) return;
    resyncRequested_ = false;
    if (resyncSplice_) {
        // The re-opened player gets the cached init first, then the
        // live-edge fragments append after it.
        deliverBytes(0, initBytes_.data(), initBytes_.size());
        nextByteOffset_ = (int64_t)initBytes_.size();
        nextTimeOffsetMs_ = resyncTargetMs_;
    } else {
        // Replay mode: re-fetch from the first segment at offset 0 —
        // not from the resync target, which would skip every segment
        // between the start and the live edge.
        nextByteOffset_ = 0;
        nextTimeOffsetMs_ = haveStreamStart_ ? streamStartMs_ : resyncTargetMs_;
    }
    retryAtMs_ = 0;
    setState(FeederState::Fetching, "Buffering live stream…");
}

// ------------------------------------------------------- mock segment source
MockSegmentSource::MockSegmentSource(std::vector<uint8_t> bytes,
                                     int64_t segmentDurationMs,
                                     int64_t startTimeMs,
                                     size_t chunkBytes)
    : bytes_(std::move(bytes)),
      segmentDurationMs_(segmentDurationMs > 0 ? segmentDurationMs : 500),
      startTimeMs_(startTimeMs) {
    // Fragmented MP4: collect moof offsets; bounds are
    // [0, moof1, moof2, ..., moofN, fileSize]. Plain files fall back
    // to equal byte chunks.
    std::vector<int64_t> moofs;
    size_t pos = 0;
    const size_t size = bytes_.size();
    while (pos + 8 <= size) {
        uint32_t boxSize = ((uint32_t)bytes_[pos] << 24) |
                           ((uint32_t)bytes_[pos + 1] << 16) |
                           ((uint32_t)bytes_[pos + 2] << 8) |
                           (uint32_t)bytes_[pos + 3];
        if (std::memcmp(bytes_.data() + pos + 4, "moof", 4) == 0)
            moofs.push_back((int64_t)pos);
        size_t header = 8;
        uint64_t total = boxSize;
        if (boxSize == 1) {
            if (pos + 16 > size) break;
            total = 0;
            for (int i = 0; i < 8; i++)
                total = (total << 8) | bytes_[pos + 8 + i];
            header = 16;
        } else if (boxSize == 0) {
            break;
        }
        if (total < header) break;
        pos += (size_t)total;
    }
    if (!moofs.empty() && moofs[0] > 0) {
        fragmented_ = true;
        bounds_.push_back(0);
        for (int64_t m : moofs) bounds_.push_back(m);
        bounds_.push_back((int64_t)size);
        segmentCount_ = (int)moofs.size();
    } else {
        // No moof boxes (plain MP4 or unknown): equal chunks.
        fragmented_ = false;
        size_t step = chunkBytes > 0 ? chunkBytes : 65536;
        for (size_t off = 0; off < size; off += step)
            bounds_.push_back((int64_t)off);
        bounds_.push_back((int64_t)size);
        segmentCount_ = (int)bounds_.size() - 1;
    }
    servedFlags_.assign((size_t)std::max(0, segmentCount_), 0);
}

int64_t MockSegmentSource::uncappedEdgeMs(int64_t nowMs) const {
    if (!began_) return startTimeMs_;
    int64_t elapsed = nowMs - mockStartMs_ + segmentDurationMs_;
    if (elapsed < 0) elapsed = 0;
    return startTimeMs_ +
           (elapsed / segmentDurationMs_) * segmentDurationMs_;
}

int64_t MockSegmentSource::liveEdgeMs(int64_t nowMs) const {
    if (!began_) return startTimeMs_;
    // One segment in at begin(): the first segment is already
    // recorded when the viewer joins, like a running live stream.
    // Grid-aligned: the edge is the end of the last complete segment.
    int64_t edge = uncappedEdgeMs(nowMs);
    int64_t end = startTimeMs_ + totalDurationMs();
    return std::min(edge, end);
}

Json MockSegmentSource::streamsResponse(int64_t nowMs) const {
    Json resp = Json::makeObj();
    resp.set("@type", Json::makeStr("groupCallStreams"));
    Json arr = Json::makeArr();
    bool ended = false;
    if (!began_) {
        ended = true;
    } else if (faults_.endAfterSegments >= 0 &&
               servedCount_ >= faults_.endAfterSegments) {
        ended = true;
    } else {
        // The stream is over once the (uncapped) live edge has run
        // four segments past the end of the recording: the feeder has
        // had time to fetch the tail even after gaps and resyncs.
        // The reported time_offset stays capped at the end.
        int64_t elapsed = nowMs - mockStartMs_ + segmentDurationMs_;
        int64_t uncapped =
            startTimeMs_ +
            (std::max<int64_t>(0, elapsed) / segmentDurationMs_) *
                segmentDurationMs_;
        if (uncapped >
            startTimeMs_ + totalDurationMs() + 4 * segmentDurationMs_)
            ended = true;
    }
    if (!ended) {
        Json s = Json::makeObj();
        s.set("@type", Json::makeStr("groupCallStream"));
        s.set("channel_id", Json::makeInt(channelId_));
        s.set("scale", Json::makeInt(scale_));
        s.set("time_offset", Json::makeInt(liveEdgeMs(nowMs)));
        arr.push(std::move(s));
    }
    resp.set("streams", std::move(arr));
    return resp;
}

int MockSegmentSource::segmentIndexForTime(int64_t timeOffsetMs) const {
    if (segmentDurationMs_ <= 0) return -1;
    if (timeOffsetMs < startTimeMs_) return -1;  // before the stream
    int64_t idx = (timeOffsetMs - startTimeMs_) / segmentDurationMs_ + 1;
    if (idx < 1 || idx > segmentCount_) return -1;
    return (int)idx;
}

std::optional<Json> MockSegmentSource::segmentResponse(
    int64_t timeOffsetMs, int64_t nowMs) const {
    int idx = segmentIndexForTime(timeOffsetMs);
    if (idx < 1) return std::nullopt;
    if (faults_.dropSegment == idx) return std::nullopt;
    // The segment is recorded once the live edge passes its end.
    // The UNCAPPED edge is used here, not the capped liveEdgeMs():
    // a delayed segment's recorded time can fall past the end of the
    // recording, and the capped edge would never reach it.
    int64_t recordedAt =
        startTimeMs_ + (int64_t)idx * segmentDurationMs_;
    if (faults_.delaySegment == idx) recordedAt += faults_.delayTicksMs;
    if (uncappedEdgeMs(nowMs) < recordedAt) return std::nullopt;
    // Byte range: segment 1 carries the init as well (fragmented);
    // later segments carry one fragment each. Plain fallback: chunk i.
    int64_t begin = 0, end = 0;
    if (fragmented_) {
        if (idx == 1) {
            begin = bounds_[0];
            end = bounds_[2];
        } else {
            begin = bounds_[(size_t)idx];
            end = bounds_[(size_t)idx + 1];
        }
    } else {
        begin = bounds_[(size_t)idx - 1];
        end = bounds_[(size_t)idx];
    }
    if (begin < 0 || end <= begin || end > (int64_t)bytes_.size())
        return std::nullopt;
    if (!servedFlags_[(size_t)idx - 1]) {
        servedFlags_[(size_t)idx - 1] = 1;
        servedCount_++;
    }
    Json resp = Json::makeObj();
    resp.set("@type", Json::makeStr("data"));
    resp.set("data", Json::makeStr(base64Encode(
                         bytes_.data() + (size_t)begin,
                         (size_t)(end - begin))));
    return resp;
}

}  // namespace telim::ui::livestream
