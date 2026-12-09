// Telim — live-stream segment feeder.
//
// The fetch loop that turns TDLib group-call stream segments into bytes
// for the streaming player (src/media/streaming.h). Behaviour reference:
// tdesktop `calls/broadcast/` (review note
// ~/workspace/analysis/tdesktop-review/calls.md §2.10/§4.5): a broadcast
// is a group-call stream watched live or after the fact — the session
// resolves the stream, the fetcher downloads segments, the unified
// player plays them with stall detection and position tracking
// (calls_broadcast_controller.cpp:135-143, :662-709). Fresh code;
// tdesktop is a behaviour reference only.
//
// TDLib surface (verified against td_api.tl v1.8.71):
//   * getGroupCallStreams (tl:16262) -> GroupCallStreams: a list of
//     GroupCallStream{channel_id:int32, scale:int32, time_offset:int53}.
//     time_offset is "the point in time when the stream currently
//     ends" (the live edge), unix ms. Scale sets the segment duration:
//     1000/(2**scale) ms (scale 0 = 1000 ms, scale 1 = 500 ms).
//   * getGroupCallStreamSegment (tl:16270) -> Data: one segment starting
//     at time_offset, "in a modified OGG format for audio or MPEG-4
//     format for video". Data is raw bytes; the JSON interface carries
//     them base64-encoded in the `data` field of the `data` object.
//   * updateGroupCall (tl:12134) carries participant_count (viewer
//     count) and is_active (false = the call/stream ended).
//
// UNVERIFIED (td_api.tl does not say, and the live service cannot be
// reached from this sandbox):
//   * Which channel_id is video and which is audio. The scheme calls
//     them "audio/video channel" with no distinguishing field, so the
//     pick here is a documented heuristic (lowest channel_id), not a
//     fact. A live run may need to prefer a different channel.
//   * Whether segment bytes are byte-concatenable in time order. The
//     feeder appends them to a growing RangeFile in time order, which
//     is the only reading consistent with the existing streaming
//     pipeline — but the format of a live segment (standalone file?
//     fMP4 fragment? plain-MP4 slice?) is not stated in td_api.tl.
//     The mock uses fragmented MP4, the only MP4 form a live stream
//     can take: a plain MP4 cannot be produced progressively with
//     moov first, so a live "MPEG-4" segment stream must be
//     fragmented (moof/mdat), where concatenation and resync splices
//     are valid. If live segments turn out to be standalone files,
//     this feeder's append model is wrong and needs a per-segment
//     player instead.
//   * Whether the first segment carries the container init (ftyp+moov).
//     The feeder caches the bytes up to the first `moof` box of the
//     first segment as the init, and re-delivers them on a resync.
//   * video_quality: tl says "pass null to get the worst available
//     quality"; the feeder does exactly that (see live_stream.h
//     StreamVideoQuality::Worst).
//
// What the feeder does NOT do: it never talks to TDLib itself. The
// caller supplies a send function (which returns the @extra id) and
// routes matching response frames back via onResponse(). That keeps
// this module testable without a TDLib client, a network, or a
// display — the mock source below shapes canned responses identical
// to the real ones, so everything except the actual TDLib transport
// is exercised.

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "json.h"

namespace telim::ui::livestream {

// One entry of a getGroupCallStreams response.
struct GroupCallStreamInfo {
    int32_t channelId = 0;
    int32_t scale = 0;
    int64_t timeOffsetMs = 0;  // live edge: when the stream currently ends
};

// Parse a getGroupCallStreams response frame into `out`. Returns false
// when the frame is not a groupCallStreams object (or is malformed);
// a well-formed response with zero streams parses true with an empty
// list (that is how "the stream ended" is reported).
bool parseGroupCallStreams(const Json &frame,
                           std::vector<GroupCallStreamInfo> &out);

// Channel pick. UNVERIFIED heuristic: the lowest channel_id. td_api.tl
// gives no way to tell audio from video channels, so this is a guess
// documented as such — never present it as a verified fact. Returns -1
// when the list is empty.
int32_t pickStreamChannel(const std::vector<GroupCallStreamInfo> &streams);

// Strict standard padded base64 (the encoding TDLib's JSON interface
// uses for `bytes`). decode returns false on any malformed input.
bool base64Decode(const std::string &in, std::vector<uint8_t> &out);
std::string base64Encode(const uint8_t *data, size_t size);

// Decode the `data` field of a getGroupCallStreamSegment response
// (a `data` object whose `data` field is base64). Returns false when
// the frame is not a data object or the payload is not valid base64.
// An empty payload decodes true with an empty vector — an empty
// segment is a gap, not a protocol error (the feeder treats it as one).
bool decodeSegmentData(const Json &frame, std::vector<uint8_t> &out);

// Byte offset of the first `moof` box in `bytes`, or -1 when no moof
// box starts within the buffer. Used to split a fragmented-MP4 init
// segment (ftyp+moov) from its first media fragment: a live MP4
// stream can only be fragmented MP4 (a plain MP4 cannot be produced
// progressively with moov first), so the init is everything before
// the first moof. Returns -1 for plain MP4 (no moof) and for OGG.
int64_t firstMoofOffset(const uint8_t *bytes, size_t size);

// ------------------------------------------------------------------ feeder
// Tunables for the fetch loop. Defaults are for live use; tests use
// short values so gaps and resyncs complete quickly.
struct FeederConfig {
    int64_t pollIntervalMs = 2000;   // re-list streams while live
    int64_t segmentTimeoutMs = 8000; // an outstanding request is a gap
    int maxRetries = 3;              // retries of the same segment
    int64_t retryBaseMs = 250;       // first backoff; doubles each retry
    int64_t retryMaxMs = 2000;       // backoff cap
    // How far behind the live edge the fetcher may fall before it
    // resyncs to the edge instead of catching up segment by segment
    // (in segment durations).
    int64_t resyncBehindSegments = 2;
    int maxResyncs = 5;  // give up (Ended) after this many resyncs
};

enum class FeederState {
    Idle,         // not started (or stopped)
    Discovering,  // polling getGroupCallStreams for the stream list
    Fetching,     // fetching segments in time order
    WaitingGap,   // a segment failed/empty: backing off, then retry/skip
    Ended,        // streams list empty / call ended: terminal
    Switching,    // stream changed: player restart requested, awaiting ack
};

class SegmentFeeder {
public:
    // Sends a request; returns the @extra id the caller must echo in
    // the response frame. The feeder never sends without this.
    using SendFn = std::function<int64_t(const Json &request)>;
    // Delivers decoded segment bytes at a byte offset in the growing
    // stream (the caller's RangeFile). Called in time order.
    using DeliverFn = std::function<void(int64_t byteOffset,
                                         const uint8_t *data, size_t size)>;

    explicit SegmentFeeder(FeederConfig cfg = {});

    void setDeliverFn(DeliverFn fn) { deliver_ = std::move(fn); }

    // Start fetching the stream for a group call. Moves to Discovering
    // and polls getGroupCallStreams on the next tick. A non-positive
    // group call id stays Idle with an honest status (no call to poll).
    void start(int32_t groupCallId);
    void stop();  // Idle; forgets pending requests (their late
                  // responses are ignored by @extra matching)

    // Advance timers; sends requests through `send` when due. `nowMs`
    // is wall-clock milliseconds (monotonic within a run is enough).
    void tick(int64_t nowMs, const SendFn &send);

    // Route a TDLib response frame. Returns true when the frame was
    // consumed (its @extra matched a pending streams/segment request).
    // Error frames for a pending request count as a gap (retry/skip).
    bool onResponse(const Json &frame);
    // Observe an updateGroupCall frame (viewer count, ended). Never
    // consumes the frame — the calls state machine still owns it.
    void observeUpdateGroupCall(const Json &frame);

    FeederState state() const { return state_; }
    std::string statusText() const { return status_; }
    bool streamEnded() const { return state_ == FeederState::Ended; }
    int32_t groupCallId() const { return groupCallId_; }
    int32_t viewerCount() const { return viewerCount_; }
    int32_t channelId() const { return channelId_; }
    int32_t scale() const { return scale_; }
    int64_t nextTimeOffsetMs() const { return nextTimeOffsetMs_; }
    int64_t nextByteOffset() const { return nextByteOffset_; }
    int64_t fetchedSegments() const { return fetchedSegments_; }
    int64_t skippedSegments() const { return skippedSegments_; }
    int64_t resyncs() const { return resyncs_; }

    // A resync was requested: the player must be closed and re-opened
    // (fresh RangeFile) before any more bytes are delivered. The
    // caller handles it, then calls acknowledgeResync() — the feeder
    // stays in Switching (and delivers nothing) until then. The
    // re-opened player receives the cached init bytes first (splice
    // mode), then the live-edge segments.
    bool resyncRequested() const { return resyncRequested_; }
    void acknowledgeResync();

private:
    void setState(FeederState s, const std::string &status);
    void requestStreams(int64_t nowMs, const SendFn &send);
    void requestSegment(int64_t nowMs, const SendFn &send);
    void onStreamsResponse(const Json &frame);
    void onSegmentResponse(const Json &frame);
    void onSegmentGap();  // failed/empty/timeout segment
    void resyncToLiveEdge(int64_t nowMs);
    void deliverBytes(int64_t offset, const uint8_t *data, size_t size);
    void cacheInitFromFirstSegment(const uint8_t *data, size_t size);
    int64_t segmentDurationMs() const;

    FeederConfig cfg_;
    FeederState state_ = FeederState::Idle;
    std::string status_ = "Not started.";
    int32_t groupCallId_ = 0;
    int32_t viewerCount_ = -1;  // -1 = unknown (no updateGroupCall yet)

    // Stream selection (from the latest getGroupCallStreams).
    std::vector<GroupCallStreamInfo> streams_;
    int32_t channelId_ = -1;
    int32_t scale_ = 0;
    int64_t liveEdgeMs_ = 0;       // latest stream time_offset
    int64_t streamStartMs_ = 0;    // time_offset of the first segment
    bool haveStreamStart_ = false;

    // Fetch cursor.
    int64_t nextTimeOffsetMs_ = 0;  // start of the next segment wanted
    int64_t nextByteOffset_ = 0;    // where its bytes go in the RangeFile
    int64_t fetchedSegments_ = 0;
    int64_t skippedSegments_ = 0;
    int64_t resyncs_ = 0;

    // In-flight requests (@extra matching).
    int64_t pendingStreamsExtra_ = 0;
    int64_t pendingSegmentExtra_ = 0;
    int64_t lastStreamsPollMs_ = 0;
    int64_t segmentRequestedAtMs_ = 0;
    bool segmentInFlight_ = false;

    // Gap handling.
    int failures_ = 0;  // consecutive failures of the current segment
    int64_t retryAtMs_ = 0;
    int64_t lastNowMs_ = 0;  // clock of the most recent tick()

    // Resync handshake.
    bool resyncRequested_ = false;
    bool resyncSplice_ = false;  // re-deliver cached init on ack
    int64_t resyncTargetMs_ = 0;

    // Init bytes (ftyp+moov) cached from the first segment, for
    // resync splices. Empty when the stream is not fragmented MP4
    // (then a resync replays from the start instead).
    std::vector<uint8_t> initBytes_;
    bool initScanned_ = false;
    // True when the stream is fragmented MP4 (a moof was seen in the
    // first segment): a resync can splice init + live-edge fragments.
    // False (plain MP4 / OGG / unknown): a resync replays from the
    // first segment.
    bool fragmented_ = false;

    DeliverFn deliver_;
};

// ------------------------------------------------------- mock segment source
// Splits a local file into time-ordered segment-like chunks and shapes
// canned TDLib responses (base64 `data` payloads, GroupCallStreams
// lists) so the feeder + player can be exercised without Telegram.
//
// Segment model (fragmented MP4, from writeFragmentedMp4File in
// media/demo_media.h): the file's natural fragment boundaries (one
// moof + mdat per segment) are the segment boundaries, so every
// segment starts at a box boundary and any init + live-fragment splice
// stays demuxable. Media segment i (1-based) starts at
// startTimeMs + (i-1)*segmentDurationMs. Segment 1's response carries
// the init as well (bytes [0, end of fragment 1)); later segments
// carry one fragment each. A plain MP4 (no moof boxes) falls back to
// equal byte chunks of chunkBytes; the feeder then treats it as
// non-fragmented and resyncs by replaying from the start.
//
// The source models a live stream: its live edge advances with the
// caller's clock (one segment per segmentDurationMs of mock time),
// and segments are only served once "recorded" (their end time has
// passed). begin() starts the edge one segment in, like joining a
// running live stream whose first segment is already complete.
// Fault injection (drop / delay / early end) exercises the feeder's
// gap, retry, resync and end-of-stream paths.
struct MockSegmentFaults {
    int dropSegment = -1;    // segment index never served (-1 = none)
    int delaySegment = -1;   // segment index served late (-1 = none)
    int delayTicksMs = 0;    // how late the delayed segment is
    int endAfterSegments = -1;  // streams go empty after this many
                                // distinct segments served (-1 = whole file)
};

class MockSegmentSource {
public:
    // `bytes` is the whole fragmented-MP4 file. segmentDurationMs is
    // the synthetic duration of one segment; startTimeMs is the
    // synthetic stream start (unix ms, e.g. a fixed epoch for tests).
    // chunkBytes is the fallback chunk size for non-fragmented files.
    MockSegmentSource(std::vector<uint8_t> bytes, int64_t segmentDurationMs,
                      int64_t startTimeMs, size_t chunkBytes = 65536);
    bool fragmented() const { return fragmented_; }
    // Number of media segments (fragments, or fallback chunks).
    int segmentCount() const { return segmentCount_; }
    int64_t segmentDurationMs() const { return segmentDurationMs_; }
    int64_t startTimeMs() const { return startTimeMs_; }
    int64_t totalDurationMs() const {
        return segmentDurationMs_ * (int64_t)segmentCount_;
    }
    void setFaults(MockSegmentFaults f) { faults_ = f; }
    void setChannelId(int32_t id) { channelId_ = id; }
    void setScale(int32_t s) { scale_ = s; }
    // The mock clock starts when begin() is called: the live edge is
    // startTimeMs + elapsed mock time, capped at the stream end, and
    // starts one segment in (first segment already recorded).
    void begin(int64_t nowMs) { mockStartMs_ = nowMs; began_ = true; }
    // The live edge: the end of the last complete segment
    // (grid-aligned — the feeder requests segments at edge - duration,
    // which is then always a segment start). UNVERIFIED for the live
    // service: if the real edge is the continuous recording position
    // instead, requests land mid-segment.
    int64_t liveEdgeMs(int64_t nowMs) const;
    // Grid-aligned live edge WITHOUT the cap at the end of the
    // recording (used for the recorded check: a delayed segment's
    // recorded time can fall past the end).
    int64_t uncappedEdgeMs(int64_t nowMs) const;
    // Canned getGroupCallStreams response at `nowMs`. Empty streams
    // once the stream has ended (the live edge ran four segments past
    // the end, giving the feeder time to fetch the tail even after
    // gaps and resyncs) or once endAfterSegments distinct segments
    // were served, or before begin().
    Json streamsResponse(int64_t nowMs) const;
    // Canned getGroupCallStreamSegment response for the segment
    // starting at timeOffsetMs, or nullopt when the segment is not
    // servable yet (not recorded, dropped, delayed, or past the end).
    std::optional<Json> segmentResponse(int64_t timeOffsetMs,
                                        int64_t nowMs) const;
    int segmentIndexForTime(int64_t timeOffsetMs) const;

private:
    std::vector<uint8_t> bytes_;
    std::vector<int64_t> bounds_;  // fragment boundaries (see header note)
    bool fragmented_ = false;
    int segmentCount_ = 0;
    int64_t segmentDurationMs_ = 500;
    int64_t startTimeMs_ = 0;
    int64_t mockStartMs_ = 0;
    bool began_ = false;
    int32_t channelId_ = 0;
    int32_t scale_ = 1;
    MockSegmentFaults faults_;
    mutable std::vector<char> servedFlags_;
    mutable int servedCount_ = 0;
};

}  // namespace telim::ui::livestream
