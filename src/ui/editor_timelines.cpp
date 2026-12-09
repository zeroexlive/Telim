// Telim — video/audio editor timelines (implementation).
//
// Fresh code; tdesktop's editor/ is a behaviour reference only (see
// editor_timelines.h). The exporters use libavformat/libavcodec
// directly, the same libraries the app links — no ffmpeg CLI, no
// shelling out.

#include "ui/editor_timelines.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "media/ffmpeg_util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/timestamp.h>
}

namespace telim::editor {

namespace {

int64_t clampMs(int64_t v, int64_t lo, int64_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

}  // namespace

std::string formatDurationMs(int64_t ms) {
    if (ms < 0) ms = 0;
    int64_t totalSec = ms / 1000;
    int64_t h = totalSec / 3600;
    int64_t m = (totalSec % 3600) / 60;
    int64_t s = totalSec % 60;
    char buf[32];
    if (h > 0)
        std::snprintf(buf, sizeof buf, "%lld:%02lld:%02lld",
                      (long long)h, (long long)m, (long long)s);
    else
        std::snprintf(buf, sizeof buf, "%lld:%02lld", (long long)m,
                      (long long)s);
    return buf;
}

bool parseDurationText(const std::string &text, int64_t &msOut) {
    // Trim surrounding whitespace.
    size_t b = text.find_first_not_of(" \t");
    size_t e = text.find_last_not_of(" \t");
    if (b == std::string::npos) return false;
    std::string t = text.substr(b, e - b + 1);
    // Count colons: 0 = plain seconds, 1 = mm:ss, 2 = h:mm:ss.
    int colons = 0;
    for (char c : t)
        if (c == ':') colons++;
    if (colons > 2) return false;
    try {
        if (colons == 0) {
            double sec = std::stod(t);
            if (sec < 0) return false;
            msOut = (int64_t)std::llround(sec * 1000.0);
            return true;
        }
        // Split on ':'; every part must be a non-negative number, and
        // minutes/seconds must be < 60 when a larger unit precedes them.
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
            size_t pos = t.find(':', start);
            if (pos == std::string::npos) {
                parts.push_back(t.substr(start));
                break;
            }
            parts.push_back(t.substr(start, pos - start));
            start = pos + 1;
        }
        double vals[3] = {0, 0, 0};
        for (size_t i = 0; i < parts.size(); i++) {
            if (parts[i].empty()) return false;
            vals[i] = std::stod(parts[i]);
            if (vals[i] < 0) return false;
        }
        double sec = 0;
        if (parts.size() == 2) {
            sec = vals[0] * 60.0 + vals[1];
            if (vals[1] >= 60.0) return false;
        } else {
            sec = vals[0] * 3600.0 + vals[1] * 60.0 + vals[2];
            if (vals[1] >= 60.0 || vals[2] >= 60.0) return false;
        }
        msOut = (int64_t)std::llround(sec * 1000.0);
        return true;
    } catch (...) {
        return false;
    }
}

// ---------------------------------------------------------------------------
// VideoTimeline
// ---------------------------------------------------------------------------

void VideoTimeline::setDuration(int64_t ms) {
    durationMs = std::max<int64_t>(0, ms);
    trimInMs = 0;
    trimOutMs = durationMs;
    playheadMs = 0;
    coverMs = 0;
}

void VideoTimeline::setTrimIn(int64_t ms) {
    if (durationMs <= 0) return;
    int64_t out = trimOutMs > 0 ? trimOutMs : durationMs;
    int64_t in = clampMs(ms, 0, out - kMinTrimSelectionMs);
    // If the selection would go below the minimum, push the out
    // handle instead of refusing the move.
    if (in > out - kMinTrimSelectionMs) {
        out = std::min(durationMs, in + kMinTrimSelectionMs);
        if (out - in < kMinTrimSelectionMs) in = out - kMinTrimSelectionMs;
        trimOutMs = out;
    }
    trimInMs = std::max<int64_t>(0, in);
    if (playheadMs < trimInMs) playheadMs = trimInMs;
}

void VideoTimeline::setTrimOut(int64_t ms) {
    if (durationMs <= 0) return;
    int64_t out = clampMs(ms, trimInMs + kMinTrimSelectionMs, durationMs);
    if (out - trimInMs < kMinTrimSelectionMs) {
        int64_t in = std::max<int64_t>(0, out - kMinTrimSelectionMs);
        if (out - in < kMinTrimSelectionMs) out = in + kMinTrimSelectionMs;
        trimInMs = in;
    }
    trimOutMs = out;
    if (playheadMs > trimOutMs) playheadMs = trimOutMs;
}

void VideoTimeline::setPlayhead(int64_t ms) {
    if (durationMs <= 0) {
        playheadMs = 0;
        return;
    }
    playheadMs = clampMs(ms, 0, durationMs);
}

void VideoTimeline::resetTrim() {
    trimInMs = 0;
    trimOutMs = durationMs;
    playheadMs = 0;
}

void VideoTimeline::setSpeed(double s) {
    speed = std::max(0.5, std::min(2.5, s));
}

int64_t VideoTimeline::trimmedDurationMs() const {
    int64_t out = trimOutMs > 0 ? trimOutMs : durationMs;
    return std::max<int64_t>(0, out - trimInMs);
}

double VideoTimeline::trimFractionIn() const {
    if (durationMs <= 0) return 0;
    return (double)trimInMs / (double)durationMs;
}

double VideoTimeline::trimFractionOut() const {
    if (durationMs <= 0) return 1;
    int64_t out = trimOutMs > 0 ? trimOutMs : durationMs;
    return (double)out / (double)durationMs;
}

double VideoTimeline::playheadFraction() const {
    if (durationMs <= 0) return 0;
    return (double)playheadMs / (double)durationMs;
}

bool VideoTimeline::setExactDuration(int64_t ms) {
    if (durationMs <= 0) return false;
    // A duration below the 100 ms minimum selection, or longer than the
    // remaining span after trimIn, is rejected, not silently clamped:
    // the caller typed an exact value and must be told it is invalid.
    if (ms < kMinTrimSelectionMs) return false;
    if (ms > durationMs - trimInMs) return false;
    setTrimOut(trimInMs + ms);
    return true;
}

VideoModifications toVideoMods(const VideoTimeline &tl) {
    VideoModifications m;
    m.trimInMs = tl.trimInMs;
    m.trimOutMs = tl.trimOutMs > 0 ? tl.trimOutMs : tl.durationMs;
    m.durationMs = tl.durationMs;
    m.coverMs = tl.coverMs;
    m.qualityP = tl.qualityP;
    m.gif = tl.gif;
    m.speed = tl.speed;
    return m;
}

bool gifAllowed(int64_t sourceBytes) {
    return sourceBytes <= kMaxGifSizeBytes;
}

// ---------------------------------------------------------------------------
// AudioTrack / AudioTimeline
// ---------------------------------------------------------------------------

void AudioTrack::setDuration(int64_t ms) {
    durationMs = std::max<int64_t>(0, ms);
    trimInMs = 0;
    trimOutMs = durationMs;
}

void AudioTrack::setTrimIn(int64_t ms) {
    if (durationMs <= 0) return;
    int64_t out = trimOutMs > 0 ? trimOutMs : durationMs;
    trimInMs = clampMs(ms, 0, out - kMinTrimSelectionMs);
}

void AudioTrack::setTrimOut(int64_t ms) {
    if (durationMs <= 0) return;
    trimOutMs = clampMs(ms, trimInMs + kMinTrimSelectionMs, durationMs);
}

void AudioTrack::resetTrim() {
    trimInMs = 0;
    trimOutMs = durationMs;
}

int64_t AudioTrack::trimmedDurationMs() const {
    int64_t out = trimOutMs > 0 ? trimOutMs : durationMs;
    return std::max<int64_t>(0, out - trimInMs);
}

void AudioTrack::setVolume(float v) {
    volume = std::max(0.0f, std::min(1.0f, v));
}

void AudioTrack::addKeyframe(int64_t ms, float v) {
    ms = clampMs(ms, 0, durationMs);
    v = std::max(0.0f, std::min(1.0f, v));
    for (auto &kf : keyframes) {
        if (kf.first == ms) {
            kf.second = v;
            return;
        }
    }
    keyframes.push_back({ms, v});
    std::sort(keyframes.begin(), keyframes.end(),
              [](const std::pair<int64_t, float> &a,
                 const std::pair<int64_t, float> &b) {
                  return a.first < b.first;
              });
}

bool AudioTrack::removeKeyframe(int64_t ms) {
    for (size_t i = 0; i < keyframes.size(); i++) {
        if (keyframes[i].first == ms) {
            keyframes.erase(keyframes.begin() + (int)i);
            return true;
        }
    }
    return false;
}

float AudioTrack::volumeAt(int64_t ms) const {
    if (muted) return 0.0f;
    if (keyframes.empty()) return volume;
    if (ms <= keyframes.front().first) return keyframes.front().second;
    if (ms >= keyframes.back().first) return keyframes.back().second;
    for (size_t i = 1; i < keyframes.size(); i++) {
        if (ms <= keyframes[i].first) {
            int64_t t0 = keyframes[i - 1].first;
            int64_t t1 = keyframes[i].first;
            float v0 = keyframes[i - 1].second;
            float v1 = keyframes[i].second;
            if (t1 == t0) return v1;
            double f = (double)(ms - t0) / (double)(t1 - t0);
            return (float)(v0 + (v1 - v0) * f);
        }
    }
    return keyframes.back().second;
}

void AudioTimeline::setPlayhead(int64_t ms) {
    int64_t dur = track.durationMs;
    playheadMs = dur <= 0 ? 0 : clampMs(ms, 0, dur);
}

double AudioTimeline::playheadFraction() const {
    if (track.durationMs <= 0) return 0;
    return (double)playheadMs / (double)track.durationMs;
}

bool AudioTimeline::loadPeaks(const std::string &path) {
    peaks = telim::media::waveformPeaks(path);
    return !peaks.empty();
}

void linkTrimShortest(VideoTimeline &video, AudioTimeline &audio) {
    int64_t v = video.trimmedDurationMs();
    int64_t a = audio.track.trimmedDurationMs();
    if (v <= 0 || a <= 0) return;
    int64_t shortest = std::min(v, a);
    video.setTrimOut(video.trimInMs + shortest);
    audio.track.setTrimOut(audio.track.trimInMs + shortest);
}

// ---------------------------------------------------------------------------
// Export
// ---------------------------------------------------------------------------

bool exportTrimmedVideo(const std::string &src, const std::string &dst,
                        const VideoModifications &mods, std::string *error) {
    auto failWith = [&](const std::string &msg) {
        if (error) *error = msg;
        return false;
    };
    AVFormatContext *inCtx = nullptr;
    if (avformat_open_input(&inCtx, src.c_str(), nullptr, nullptr) < 0 ||
        !inCtx)
        return failWith("cannot open source video");
    if (avformat_find_stream_info(inCtx, nullptr) < 0) {
        avformat_close_input(&inCtx);
        return failWith("cannot read source stream info");
    }
    int64_t trimInUs = mods.trimInMs * 1000;
    int64_t trimOutUs =
        mods.trimOutMs > 0 ? mods.trimOutMs * 1000 : INT64_MAX;
    if (trimOutUs <= trimInUs) {
        avformat_close_input(&inCtx);
        return failWith("empty trim range");
    }
    AVFormatContext *outCtx = nullptr;
    if (avformat_alloc_output_context2(&outCtx, nullptr, nullptr,
                                       dst.c_str()) < 0 ||
        !outCtx) {
        avformat_close_input(&inCtx);
        return failWith("cannot create output container");
    }
    std::vector<int> streamMap(inCtx->nb_streams, -1);
    for (unsigned i = 0; i < inCtx->nb_streams; i++) {
        AVStream *inSt = inCtx->streams[i];
        AVCodecParameters *par = inSt->codecpar;
        if (par->codec_type != AVMEDIA_TYPE_VIDEO &&
            par->codec_type != AVMEDIA_TYPE_AUDIO &&
            par->codec_type != AVMEDIA_TYPE_SUBTITLE)
            continue;
        AVStream *outSt = avformat_new_stream(outCtx, nullptr);
        if (!outSt) {
            avformat_free_context(outCtx);
            avformat_close_input(&inCtx);
            return failWith("cannot create output stream");
        }
        if (avcodec_parameters_copy(outSt->codecpar, par) < 0) {
            avformat_free_context(outCtx);
            avformat_close_input(&inCtx);
            return failWith("cannot copy codec parameters");
        }
        outSt->codecpar->codec_tag = 0;
        streamMap[i] = (int)outSt->index;
    }
    if (avio_open(&outCtx->pb, dst.c_str(), AVIO_FLAG_WRITE) < 0) {
        avformat_free_context(outCtx);
        avformat_close_input(&inCtx);
        return failWith("cannot open output file");
    }
    // Seek to the keyframe at or before trimIn (stream-copy cannot
    // start mid-GOP, so the first frames may precede trimIn by up to
    // one GOP — the timestamp shift below keeps A/V sync and the
    // duration exact; the caller-visible trimmed duration is what
    // matters, and packets before trimIn are dropped).
    int videoIndex = av_find_best_stream(inCtx, AVMEDIA_TYPE_VIDEO, -1, -1,
                                         nullptr, 0);
    if (videoIndex >= 0) {
        int64_t ts = av_rescale_q(trimInUs, AV_TIME_BASE_Q,
                                  inCtx->streams[videoIndex]->time_base);
        avformat_seek_file(inCtx, videoIndex, INT64_MIN, ts, ts,
                           AVSEEK_FLAG_BACKWARD);
    }
    if (avformat_write_header(outCtx, nullptr) < 0) {
        avio_closep(&outCtx->pb);
        avformat_free_context(outCtx);
        avformat_close_input(&inCtx);
        return failWith("cannot write output header");
    }
    // Per-stream start offsets (first packet pts, in stream time_base)
    // so output timestamps start at 0.
    std::vector<int64_t> startPts(inCtx->nb_streams, AV_NOPTS_VALUE);
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) {
        avio_closep(&outCtx->pb);
        avformat_free_context(outCtx);
        avformat_close_input(&inCtx);
        return failWith("out of memory");
    }
    bool ok = true;
    std::string failMsg;
    while (av_read_frame(inCtx, pkt) >= 0) {
        int inIdx = pkt->stream_index;
        if (inIdx < 0 || inIdx >= (int)streamMap.size() ||
            streamMap[(size_t)inIdx] < 0) {
            av_packet_unref(pkt);
            continue;
        }
        AVStream *inSt = inCtx->streams[inIdx];
        AVStream *outSt = outCtx->streams[streamMap[(size_t)inIdx]];
        int64_t ptsUs = pkt->pts == AV_NOPTS_VALUE
                            ? AV_NOPTS_VALUE
                            : av_rescale_q(pkt->pts, inSt->time_base,
                                           AV_TIME_BASE_Q);
        if (ptsUs != AV_NOPTS_VALUE && ptsUs >= trimOutUs) {
            av_packet_unref(pkt);
            break;  // past the trim end on this stream; streams are
                    // interleaved, so the end is reached for all.
        }
        if (ptsUs != AV_NOPTS_VALUE && ptsUs < trimInUs) {
            av_packet_unref(pkt);
            continue;  // before the trim start (pre-roll keyframe GOP)
        }
        if (startPts[(size_t)inIdx] == AV_NOPTS_VALUE && pkt->pts != AV_NOPTS_VALUE)
            startPts[(size_t)inIdx] = pkt->pts;
        if (pkt->pts != AV_NOPTS_VALUE && startPts[(size_t)inIdx] != AV_NOPTS_VALUE)
            pkt->pts -= startPts[(size_t)inIdx];
        if (pkt->dts != AV_NOPTS_VALUE && startPts[(size_t)inIdx] != AV_NOPTS_VALUE)
            pkt->dts -= startPts[(size_t)inIdx];
        pkt->pts = pkt->pts == AV_NOPTS_VALUE
                       ? AV_NOPTS_VALUE
                       : av_rescale_q(pkt->pts, inSt->time_base,
                                      outSt->time_base);
        pkt->dts = pkt->dts == AV_NOPTS_VALUE
                       ? AV_NOPTS_VALUE
                       : av_rescale_q(pkt->dts, inSt->time_base,
                                      outSt->time_base);
        pkt->duration =
            av_rescale_q(pkt->duration, inSt->time_base, outSt->time_base);
        pkt->pos = -1;
        pkt->stream_index = streamMap[(size_t)inIdx];
        if (av_interleaved_write_frame(outCtx, pkt) < 0) {
            ok = false;
            failMsg = "failed writing output packet";
            av_packet_unref(pkt);
            break;
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    if (ok && av_write_trailer(outCtx) < 0) {
        ok = false;
        failMsg = "failed writing output trailer";
    }
    avio_closep(&outCtx->pb);
    avformat_free_context(outCtx);
    avformat_close_input(&inCtx);
    if (!ok) return failWith(failMsg);
    return true;
}

bool exportTrimmedAudioWav(const std::string &src, const std::string &dst,
                           int64_t trimInMs, int64_t trimOutMs,
                           std::string *error) {
    auto failWith = [&](const std::string &msg) {
        if (error) *error = msg;
        return false;
    };
    std::vector<int16_t> pcm;
    int sampleRate = 0, channels = 0;
    if (!telim::media::decodeAudioFile(src, pcm, sampleRate, channels))
        return failWith("cannot decode source audio");
    if (sampleRate <= 0 || channels <= 0)
        return failWith("bad decoded audio parameters");
    int64_t totalFrames = (int64_t)pcm.size() / channels;
    int64_t first = trimInMs * sampleRate / 1000;
    int64_t last = trimOutMs > 0 ? trimOutMs * sampleRate / 1000 : totalFrames;
    first = clampMs(first, 0, totalFrames);
    last = clampMs(last, first, totalFrames);
    if (last <= first) return failWith("empty trim range");
    int64_t frames = last - first;
    std::ofstream out(dst, std::ios::binary);
    if (!out) return failWith("cannot open output file");
    uint32_t dataSize = (uint32_t)(frames * channels * 2);
    auto put32 = [&](uint32_t v) {
        out.put((char)(v & 0xff));
        out.put((char)((v >> 8) & 0xff));
        out.put((char)((v >> 16) & 0xff));
        out.put((char)((v >> 24) & 0xff));
    };
    auto put16 = [&](uint16_t v) {
        out.put((char)(v & 0xff));
        out.put((char)((v >> 8) & 0xff));
    };
    out.write("RIFF", 4);
    put32(36 + dataSize);
    out.write("WAVE", 4);
    out.write("fmt ", 4);
    put32(16);
    put16(1);  // PCM
    put16((uint16_t)channels);
    put32((uint32_t)sampleRate);
    put32((uint32_t)(sampleRate * channels * 2));
    put16((uint16_t)(channels * 2));
    put16(16);
    out.write("data", 4);
    put32(dataSize);
    out.write((const char *)(pcm.data() + (size_t)first * (size_t)channels),
              (std::streamsize)dataSize);
    if (!out) return failWith("failed writing output file");
    return true;
}

// ---------------------------------------------------------------------------
// CUI rendering
// ---------------------------------------------------------------------------

namespace {

bool textBtn(cui_ctx *ui, const char *label, bool selected, bool disabled) {
    cui_button_opts bo{};
    bo.selected = selected;
    bo.disabled = disabled;
    return cui_button_ex(ui, label, &bo);
}

void label(cui_ctx *ui, const std::string &s) {
    cui_text_opts to{};
    to.font = CUI_FONT_BODY;
    to.size = 13;
    to.color = CUI_COLOR_TEXT_SECONDARY;
    cui_text_ex(ui, s.c_str(), &to);
}

}  // namespace

bool drawVideoTimeline(cui_ctx *ui, VideoTimeline &tl,
                       int64_t sourceBytes) {
    if (tl.durationMs <= 0) return false;
    bool changed = false;
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    label(ui, "Video");
    // Playhead slider (seconds, float — CUI sliders are float).
    {
        float pos = (float)tl.playheadMs / 1000.0f;
        float dur = (float)tl.durationMs / 1000.0f;
        cui_slider_opts so{};
        so.show_value = false;
        if (cui_slider_ex(ui, "Playhead", &pos, 0.0f, dur, &so)) {
            tl.setPlayhead((int64_t)std::llround((double)pos * 1000.0));
            changed = true;
        }
    }
    if (textBtn(ui, "Trim in", false, false)) {
        tl.trimInAtPlayhead();
        changed = true;
    }
    if (textBtn(ui, "Trim out", false, false)) {
        tl.trimOutAtPlayhead();
        changed = true;
    }
    if (textBtn(ui, "Reset trim", false, !tl.isTrimmed())) {
        tl.resetTrim();
        changed = true;
    }
    {
        char buf[96];
        std::snprintf(buf, sizeof buf, "%s – %s / %s",
                      formatDurationMs(tl.trimInMs).c_str(),
                      formatDurationMs(tl.trimOutMs > 0 ? tl.trimOutMs
                                                        : tl.durationMs)
                          .c_str(),
                      formatDurationMs(tl.durationMs).c_str());
        label(ui, buf);
    }
    if (textBtn(ui, "Cover", false, false)) {
        tl.setCoverAtPlayhead();
        changed = true;
    }
    // GIF toggle with the 10 MB gate (editor.md §3.4).
    bool gifOk = gifAllowed(sourceBytes);
    if (textBtn(ui, tl.gif ? "GIF: on" : "GIF", tl.gif, !gifOk)) {
        tl.gif = !tl.gif;
        changed = true;
    }
    if (!gifOk) label(ui, "GIF too large — max 10 MB");
    cui_box_end(ui);
    return changed;
}

bool drawAudioTimeline(cui_ctx *ui, AudioTimeline &tl,
                       bool &removeRequested) {
    removeRequested = false;
    if (tl.track.durationMs <= 0) return false;
    bool changed = false;
    cui_box col{};
    col.dir = CUI_COLUMN;
    col.gap = 4;
    col.width = CUI_FILL;
    cui_column_begin(ui, &col);
    {
        char buf[160];
        std::snprintf(buf, sizeof buf, "%s%s%s",
                      tl.track.title.empty() ? "Audio track"
                                             : tl.track.title.c_str(),
                      tl.track.performer.empty()
                          ? ""
                          : (" — " + tl.track.performer).c_str(),
                      tl.track.muted ? " (muted)" : "");
        label(ui, buf);
    }
    // Waveform strip (peaks from FFmpeg; empty peaks = flat strip).
    if (!tl.peaks.empty()) {
        float progress = (float)tl.playheadFraction();
        cui_waveform_opts wo{};
        cui_waveform_ex(ui, "telim-editor-audio-waveform", tl.peaks.data(),
                        (int)tl.peaks.size(), &progress, &wo);
        tl.setPlayhead((int64_t)std::llround(
            (double)progress * (double)tl.track.durationMs));
    }
    cui_box row{};
    row.dir = CUI_ROW;
    row.gap = 8;
    row.width = CUI_FILL;
    row.align = CUI_ALIGN_CENTER;
    cui_row_begin(ui, &row);
    {
        float pos = (float)tl.playheadMs / 1000.0f;
        float dur = (float)tl.track.durationMs / 1000.0f;
        cui_slider_opts so{};
        so.show_value = false;
        if (cui_slider_ex(ui, "Audio playhead", &pos, 0.0f, dur, &so)) {
            tl.setPlayhead((int64_t)std::llround((double)pos * 1000.0));
            changed = true;
        }
    }
    if (textBtn(ui, "Trim in", false, false)) {
        tl.track.setTrimIn(tl.playheadMs);
        changed = true;
    }
    if (textBtn(ui, "Trim out", false, false)) {
        tl.track.setTrimOut(tl.playheadMs);
        changed = true;
    }
    // Volume slider (0–100%, editor.md §3.6) + mute toggle.
    {
        float vol = tl.track.volume;
        cui_slider_opts so{};
        so.show_value = true;
        so.format = "%.0f%%";
        float pct = vol * 100.0f;
        if (cui_slider_ex(ui, "Volume", &pct, 0.0f, 100.0f, &so)) {
            tl.track.setVolume(pct / 100.0f);
            changed = true;
        }
    }
    if (textBtn(ui, tl.track.muted ? "Unmute" : "Mute", tl.track.muted,
                false)) {
        tl.track.muted = !tl.track.muted;
        changed = true;
    }
    if (textBtn(ui, "Add vol. keyframe", false, false)) {
        tl.track.addKeyframe(tl.playheadMs, tl.track.volume);
        changed = true;
    }
    if (textBtn(ui, "Remove", false, false)) removeRequested = true;
    cui_box_end(ui);
    cui_box_end(ui);
    return changed;
}

}  // namespace telim::editor
