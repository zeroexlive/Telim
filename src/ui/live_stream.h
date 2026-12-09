// Telim — live-stream view (the viewer side of live streams).
//
// Behaviour reference: tdesktop `media/view/media_view_video_stream.*`
// (review note ~/workspace/analysis/tdesktop-review/media.md §2.11):
// inside the media viewer when the user opens a group-call live
// stream / RTMP broadcast from a story or channel. Structure: the
// stream video, a members list, a messages/comments column, and a
// volume control; comments can be toggled on/off
// (media_view_video_stream.h:48, :64, :66). The stream is driven by
// the Calls::GroupCall model, not by the streaming player
// (media_view_video_stream.cpp:30) — in Telim the group-call state
// lives in src/ui/calls.h, and this panel is its viewer.
//
// TDLib coverage (verified against td_api.tl v1.8.71 in this tranche):
//   * getGroupCallStreams (tl:16262) — lists a call's streams.
//   * getGroupCallStreamSegment (tl:16270) — fetches one segment of a
//     stream (time_offset / scale / channel_id / video_quality).
//   * getVideoChatRtmpUrl (tl:16056) — the RTMP ingest URL.
//   * sendGroupCallMessage (tl:16138) — posting a chat message.
// The segment transport is the fetch loop in
// src/ui/live_stream_feeder.h: it polls getGroupCallStreams, picks a
// channel (lowest channel_id — UNVERIFIED heuristic, td_api.tl does
// not distinguish audio/video channels), fetches segments in time
// order via getGroupCallStreamSegment, base64-decodes the Data
// payloads, and appends them to the StreamPlayer's growing RangeFile
// (openLiveStream). Live verification is still untestable here
// (sandbox egress blocks direct TCP to Telegram); the mock segment
// source feeds the same loop with canned TDLib-shaped responses from
// a locally generated fragmented-MP4 file, so everything except the
// actual TDLib transport is exercised. No fake live data is ever
// shown: a live stream with no segments says so instead of playing a
// loop and calling it live.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "media/audio.h"
#include "media/streaming.h"

namespace telim::ui::livestream {

// How the panel is getting its video. Segment = the TDLib
// getGroupCallStreamSegment fetch loop (src/ui/live_stream_feeder.h),
// which appends segments to a growing RangeFile in the StreamPlayer.
// Mock = a local file played through StreamPlayer, labelled MOCK.
// SegmentMock = the segment loop fed by the local mock segment source
// (same loop, canned TDLib-shaped responses), labelled MOCK.
enum class LiveTransport {
    Unavailable,  // no transport: live mode without a segment fetcher
    Mock,         // local demo file, labelled as mock
    Segment,      // TDLib segment transport (fetch loop running)
};

// getGroupCallStreamSegment's video_quality (td_api.tl:16270):
// a GroupCallVideoQuality object, or null for the worst available
// quality ("pass null to get the worst available quality"). The old
// builder took a bare int here, which is not a valid TDLib value —
// that was wrong and is fixed by this enum.
enum class StreamVideoQuality {
    Worst,      // null — the documented safe default
    Thumbnail,  // groupCallVideoQualityThumbnail
    Medium,     // groupCallVideoQualityMedium
    Full,       // groupCallVideoQualityFull
};

struct LiveChatMessage {
    std::string author;
    std::string text;
    int64_t date = 0;  // unix seconds
    bool paid = false;  // paid (Stars) comment, media.md §2.8 reply area
};

struct LiveStreamState {
    bool open = false;
    std::string title;
    std::string chatTitle;  // channel / group the stream belongs to
    int32_t groupCallId = 0;  // TDLib group call id (0 = mock)
    int32_t viewerCount = 0;
    bool isLive = false;  // the call is currently broadcasting
    bool playing = false;
    bool muted = false;
    float volume = 1.0f;  // 0..1
    bool commentsOpen = true;  // comments column toggled on/off
    bool showChat = true;
    std::vector<LiveChatMessage> chat;
    LiveTransport transport = LiveTransport::Unavailable;
    std::string transportNote;  // honest one-liner about the transport
    // Feeder status, refreshed by the caller each frame (buffering /
    // waiting / resync / ended). Empty when nothing to report.
    std::string statusLine;
    // True when the segment loop is fed by the local mock source
    // (same loop, canned responses) rather than TDLib: the panel
    // shows [MOCK] and never presents it as a live Telegram stream.
    // True when the segment loop is fed by the local mock source
    // (same loop, canned responses) rather than TDLib: the panel
    // shows [MOCK] and never presents it as a live Telegram stream.
    bool segmentMock = false;
    bool streamEnded = false;  // feeder reached end-of-stream
    std::string videoPath;      // mock/local file, "" when none
    double durationSec = 0;     // mock file duration (0 = live/unknown)

    // The decoded frame texture (owned by the panel, destroyed on
    // close / stream change). Drawn by drawLiveStreamPanel.
    cui_texture tex = 0;
    int texW = 0, texH = 0;
    bool hasFrame = false;

    void openMock(const std::string &title, const std::string &chatTitle,
                  const std::string &videoPath, double durationSec);
    // Live mode: groupCallId from getGroupCall / updateGroupCall.
    // Opens with the segment transport: the caller starts the
    // SegmentFeeder for this call id, which discovers the streams and
    // feeds segments into the player. No video is faked while the
    // feeder has not delivered anything yet.
    void openLive(int32_t groupCallId, const std::string &title,
                  const std::string &chatTitle);
    // Segment-fed mock mode: the same fetch loop, driven by the local
    // mock segment source (canned TDLib-shaped responses). Labelled
    // MOCK, never a live Telegram stream.
    void openSegmentMock(int32_t groupCallId, const std::string &title,
                         const std::string &chatTitle);
    void close();
    void togglePlay() { playing = !playing; }
    void setViewerCount(int32_t n) { viewerCount = n < 0 ? 0 : n; }
    void addChatMessage(LiveChatMessage m);
    // "1.2K viewers" / "48 viewers" / "No viewers yet".
    std::string viewerLabel() const;
    bool isMock() const {
        return transport == LiveTransport::Mock || segmentMock;
    }
    bool isSegmentTransport() const {
        return transport == LiveTransport::Segment;
    }
};

// TDLib request JSON (as text, ready for TdClient::send) for the
// live-stream surface. These are builders only — no request is sent
// from this module.
std::string buildGetGroupCallStreamsRequest(int32_t groupCallId);
std::string buildGetGroupCallStreamSegmentRequest(int32_t groupCallId,
                                                  int64_t timeOffsetMs,
                                                  int32_t scale,
                                                  int32_t channelId,
                                                  StreamVideoQuality quality);

// Owns the StreamPlayer used for mock/local playback, and for
// segment-fed live playback (openLiveStream: a growing RangeFile fed
// by the segment feeder). Kept outside the state so the panel stays
// copyable and testable without CUI.
struct LivePlayer {
    std::unique_ptr<media::StreamPlayer> player;
    double lastTick = 0;
    bool openLocal(const std::string &path);
    // Live/segment mode: growing RangeFile at `tempPath` (see
    // StreamPlayer::openLiveStream). Returns false when the temp
    // file cannot be created.
    bool openLiveStream(const std::string &tempPath);
    // Append one segment's bytes (feeder delivery). No-op when no
    // live player is open.
    void appendLiveBytes(int64_t offset, const uint8_t *data, size_t size);
    void close();
    // Advances the player; returns true when a new frame is ready.
    bool tick(double nowSeconds);
};

// Draws the live-stream panel (dialog). `player` is the mock/local
// playback engine; `audio` may be null (video-only). Returns true
// when the panel was closed this frame.
bool drawLiveStreamPanel(cui_ctx *ui, LiveStreamState &st,
                         LivePlayer &player,
                         media::AudioEngine *audio);

}  // namespace telim::ui::livestream
