// Telim — live-stream view (implementation). Fresh code; tdesktop's
// media/view/media_view_video_stream.* is a behaviour reference only
// (see live_stream.h).

#include "ui/live_stream.h"

#include <cstdio>
#include <ctime>

namespace telim::ui::livestream {

namespace {

void text(cui_ctx *ui, const std::string &s, float size = 13,
          cui_color color = CUI_COLOR_FOREGROUND) {
    cui_text_opts to{};
    to.font = CUI_FONT_BODY;
    to.size = size;
    to.color = color;
    cui_text_ex(ui, s.c_str(), &to);
}

bool btn(cui_ctx *ui, const char *label, bool selected = false,
         bool disabled = false) {
    cui_button_opts bo{};
    bo.selected = selected;
    bo.disabled = disabled;
    return cui_button_ex(ui, label, &bo);
}

}  // namespace

void LiveStreamState::openMock(const std::string &t, const std::string &chat,
                               const std::string &path, double duration) {
    title = t;
    chatTitle = chat;
    videoPath = path;
    durationSec = duration;
    groupCallId = 0;
    transport = LiveTransport::Mock;
    transportNote = "MOCK stream — local demo file, not a live broadcast.";
    isLive = true;
    playing = false;
    viewerCount = 128;
    open = true;
    hasFrame = false;
}

void LiveStreamState::openLive(int32_t callId, const std::string &t,
                               const std::string &chat) {
    title = t;
    chatTitle = chat;
    groupCallId = callId;
    videoPath.clear();
    durationSec = 0;
    segmentMock = false;
    transport = LiveTransport::Segment;
    transportNote =
        "Live stream — fetching segments via getGroupCallStreamSegment "
        "(TDLib).";
    statusLine = "Looking for live streams…";
    streamEnded = false;
    isLive = true;
    playing = false;
    viewerCount = 0;
    open = true;
    hasFrame = false;
}

void LiveStreamState::openSegmentMock(int32_t callId, const std::string &t,
                                     const std::string &chat) {
    title = t;
    chatTitle = chat;
    groupCallId = callId;
    videoPath.clear();
    durationSec = 0;
    segmentMock = true;
    transport = LiveTransport::Segment;
    transportNote =
        "MOCK segment feed — the segment fetch loop fed by a locally "
        "generated video, not a live Telegram broadcast.";
    statusLine = "Looking for live streams…";
    streamEnded = false;
    isLive = true;
    playing = false;
    viewerCount = 128;
    open = true;
    hasFrame = false;
}

void LiveStreamState::close() {
    open = false;
    playing = false;
    isLive = false;
    segmentMock = false;
    streamEnded = false;
    statusLine.clear();
    tex = 0;
    texW = 0;
    texH = 0;
    hasFrame = false;
}

void LiveStreamState::addChatMessage(LiveChatMessage m) {
    if (m.date == 0) m.date = (int64_t)std::time(nullptr);
    chat.push_back(std::move(m));
    // Keep the column bounded: the newest 200 messages.
    if (chat.size() > 200)
        chat.erase(chat.begin(), chat.begin() + (int)(chat.size() - 200));
}

std::string LiveStreamState::viewerLabel() const {
    if (viewerCount <= 0) return "No viewers yet";
    if (viewerCount < 1000) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%d viewer%s", viewerCount,
                      viewerCount == 1 ? "" : "s");
        return buf;
    }
    char buf[32];
    if (viewerCount < 1000000)
        std::snprintf(buf, sizeof buf, "%.1fK viewers",
                      viewerCount / 1000.0);
    else
        std::snprintf(buf, sizeof buf, "%.1fM viewers",
                      viewerCount / 1000000.0);
    return buf;
}

std::string buildGetGroupCallStreamsRequest(int32_t groupCallId) {
    char buf[192];
    std::snprintf(buf, sizeof buf,
                  "{\"@type\":\"getGroupCallStreams\",\"group_call_id\":%d}",
                  groupCallId);
    return buf;
}

std::string buildGetGroupCallStreamSegmentRequest(int32_t groupCallId,
                                                  int64_t timeOffsetMs,
                                                  int32_t scale,
                                                  int32_t channelId,
                                                  StreamVideoQuality quality) {
    // td_api.tl:16270: video_quality is a GroupCallVideoQuality
    // object, or null for the worst available quality. (An earlier
    // version of this builder emitted a bare int here, which is not
    // a valid TDLib value.)
    const char *qualityJson = "null";
    switch (quality) {
        case StreamVideoQuality::Thumbnail:
            qualityJson = "{\"@type\":\"groupCallVideoQualityThumbnail\"}";
            break;
        case StreamVideoQuality::Medium:
            qualityJson = "{\"@type\":\"groupCallVideoQualityMedium\"}";
            break;
        case StreamVideoQuality::Full:
            qualityJson = "{\"@type\":\"groupCallVideoQualityFull\"}";
            break;
        case StreamVideoQuality::Worst:
            qualityJson = "null";
            break;
    }
    char buf[384];
    std::snprintf(buf, sizeof buf,
                  "{\"@type\":\"getGroupCallStreamSegment\","
                  "\"group_call_id\":%d,\"time_offset\":%lld,\"scale\":%d,"
                  "\"channel_id\":%d,\"video_quality\":%s}",
                  groupCallId, (long long)timeOffsetMs, scale, channelId,
                  qualityJson);
    return buf;
}

bool LivePlayer::openLocal(const std::string &path) {
    close();
    player = std::make_unique<media::StreamPlayer>();
    if (!player->openLocal(path)) {
        player.reset();
        return false;
    }
    lastTick = 0;
    return true;
}

bool LivePlayer::openLiveStream(const std::string &tempPath) {
    close();
    player = std::make_unique<media::StreamPlayer>();
    if (!player->openLiveStream(tempPath, 8 * 1024 * 1024)) {
        player.reset();
        return false;
    }
    lastTick = 0;
    return true;
}

void LivePlayer::appendLiveBytes(int64_t offset, const uint8_t *data,
                                 size_t size) {
    if (player) player->appendLiveBytes(offset, data, size);
}

void LivePlayer::close() {
    if (player) player->close();
    player.reset();
    lastTick = 0;
}

bool LivePlayer::tick(double nowSeconds) {
    if (!player) return false;
    return player->tick(nowSeconds);
}

bool drawLiveStreamPanel(cui_ctx *ui, LiveStreamState &st,
                         LivePlayer &player, media::AudioEngine *audio) {
    if (!st.open) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    std::string title = st.isLive ? "LIVE — " + st.title : st.title;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) {
        if (!open) st.close();
        return !open;
    }
    // Header: LIVE badge, viewer count, chat title.
    {
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 8;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        if (st.isLive) text(ui, "LIVE", 13, CUI_COLOR_ACCENT);
        text(ui, st.viewerLabel(), 13, CUI_COLOR_TEXT_SECONDARY);
        if (!st.chatTitle.empty())
            text(ui, st.chatTitle, 13, CUI_COLOR_TEXT_SECONDARY);
        if (st.isMock()) text(ui, "[MOCK]", 13, CUI_COLOR_TEXT_SECONDARY);
        cui_box_end(ui);
    }
    text(ui, st.transportNote, 12, CUI_COLOR_TEXT_SECONDARY);
    if (!st.statusLine.empty())
        text(ui, st.statusLine, 12, CUI_COLOR_TEXT_SECONDARY);

    // Video surface. Mock mode opens its local file lazily here;
    // segment mode plays through the player the caller opened with
    // openLiveStream (the feeder appends segments to it). Either way
    // the frames come from the real StreamPlayer, never a static
    // mock image.
    bool showVideo = st.transport == LiveTransport::Mock ||
                     st.transport == LiveTransport::Segment;
    if (showVideo) {
        if (st.transport == LiveTransport::Mock && !st.videoPath.empty() &&
            !player.player) {
            if (player.openLocal(st.videoPath)) {
                player.player->play();
                st.playing = true;
            } else {
                text(ui, "Could not open the mock stream file.", 13,
                     CUI_COLOR_TEXT_SECONDARY);
            }
        }
        if (player.player) {
            // Wall-clock seconds with sub-second resolution come from
            // the player's own tick cadence: accumulate CUI's delta
            // time instead of time() (second granularity).
            static double acc = 0;
            acc += (double)cui_delta_time(ui);
            if (player.tick(acc)) {
                const media::Image &frame = player.player->currentFrame();
                if (frame.w > 0 && frame.h > 0) {
                    if (st.tex != 0) cui_image_destroy(ui, st.tex);
                    st.tex = cui_image_create(ui, frame.w, frame.h,
                                              frame.rgba.data());
                    st.texW = frame.w;
                    st.texH = frame.h;
                    st.hasFrame = true;
                }
            }
            auto chunks = player.player->takeAudioChunks();
            if (audio)
                for (const auto &c : chunks)
                    audio->feedChunk(media::AudioSlot::Song, c.pcm, c.pts);
            if (st.hasFrame && st.tex != 0) {
                cui_image_opts io{};
                io.width = CUI_FILL;
                io.height = CUI_PX(240);
                cui_image_ex(ui, st.tex, &io);
            } else {
                text(ui, "Buffering…", 13, CUI_COLOR_TEXT_SECONDARY);
            }
            // The waiting spinner is the player's own state (a gap in
            // the segment feed). Once the stream has ended it is not
            // "waiting" any more — the status line says so.
            if (player.player->waiting() && !st.streamEnded)
                text(ui, "Waiting for data…", 12,
                     CUI_COLOR_TEXT_SECONDARY);
        } else if (st.transport == LiveTransport::Segment) {
            // Live with no player yet (feeder starting, or the live
            // temp file could not be created): no video is faked.
            text(ui, "No live video available yet.", 13,
                 CUI_COLOR_TEXT_SECONDARY);
        }
    } else {
        // Live with no transport: no video surface is faked.
        text(ui, "No live video available yet.", 13,
             CUI_COLOR_TEXT_SECONDARY);
    }

    // Playback controls: play/pause, mute, volume, comments toggle.
    {
        cui_box row{};
        row.dir = CUI_ROW;
        row.gap = 8;
        row.width = CUI_FILL;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        bool canPlay = player.player != nullptr;
        if (btn(ui, st.playing ? "Pause" : "Play", false, !canPlay)) {
            if (player.player) {
                player.player->togglePlay();
                st.playing = player.player->playing();
            }
        }
        if (btn(ui, st.muted ? "Unmute" : "Mute", st.muted, !canPlay)) {
            st.muted = !st.muted;
            if (player.player)
                player.player->setVolume(st.muted ? 0.0f : st.volume);
        }
        {
            float vol = st.volume * 100.0f;
            cui_slider_opts so{};
            so.show_value = true;
            so.format = "%.0f%%";
            if (cui_slider_ex(ui, "Volume", &vol, 0.0f, 100.0f, &so)) {
                st.volume = vol / 100.0f;
                if (player.player && !st.muted)
                    player.player->setVolume(st.volume);
            }
        }
        if (btn(ui, st.showChat ? "Hide chat" : "Show chat",
                !st.showChat, false)) {
            st.showChat = !st.showChat;
            st.commentsOpen = st.showChat;
        }
        cui_box_end(ui);
    }

    // Messages/comments column (media.md §2.11: comments toggleable).
    if (st.showChat) {
        text(ui, "Chat", 13, CUI_COLOR_TEXT_SECONDARY);
        if (st.chat.empty()) {
            text(ui, "No comments yet.", 12, CUI_COLOR_TEXT_SECONDARY);
        } else {
            for (const auto &m : st.chat) {
                std::string line = m.author + ": " + m.text;
                if (m.paid) line += " (paid)";
                text(ui, line, 13);
            }
        }
    }
    cui_dialog_end(ui);
    if (!open) {
        if (st.tex != 0) cui_image_destroy(ui, st.tex);
        st.close();
        player.close();
        return true;
    }
    return false;
}

}  // namespace telim::ui::livestream
