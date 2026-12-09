// Telim — in-test media generation (shared by test_media, test_ffmpeg).
//
// The old binary fixtures in tests/fixtures/ are deleted: every media
// file the tests need is generated here, in a temp dir, with the
// project's own FFmpeg libraries — so the repo is text-only and a
// snapshot push can carry the whole tree. Nothing here shells out to
// the ffmpeg CLI; generation uses libavformat/libavcodec/libswscale
// directly, the same libraries the app links.
//
// Encoder choices (deliberately native where possible, so generation
// needs no external codec library beyond what libavcodec already
// links):
//   PNG  — the project's own encodePng (ffmpeg_util).
//   JPEG — native MJPEG encoder, image2 muxer.
//   MP4  — native MPEG-4 Part 2 video + native AAC audio, mp4 muxer
//          (NOT libx264: the tests exercise the player/decoder, and
//          the codec is not under test).
//   WAV  — hand-written RIFF header + PCM s16 stereo 48 kHz sine.
//   MP3  — libmp3lame, the only MP3 encoder FFmpeg ships; if a build
//          lacks it, addStreamByName fails loudly and the MP3 check
//          fails — it never silently skips.
//   GIF  — native GIF encoder (PAL8, own 6x6x6-cube palette), gif muxer.
//
// Generated files live in a TempMediaDir (under the system temp dir,
// unique per process) and are removed when the test binary exits.
// Generation failure is a loud test failure, never a skip: every
// generator returns bool and the caller check()s it.

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <unistd.h>

// FFmpeg's 6.1 headers carry no extern "C" guards of their own, so
// the includes must be wrapped explicitly — exactly as
// src/media/ffmpeg_util.cpp does. Without this the C++ compiler
// mangles the FFmpeg symbols and the link fails.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include "media/ffmpeg_util.h"

namespace telim::test {

namespace {

// Log an FFmpeg error and return false.
inline bool fail(const char *what, int err) {
    char buf[128];
    av_strerror(err, buf, sizeof(buf));
    std::fprintf(stderr, "media_gen: %s failed: %s\n", what, buf);
    return false;
}

inline double sineSample(double seconds, double freqHz) {
    return std::sin(2.0 * 3.141592653589793 * freqHz * seconds);
}

// One output stream (encoder + muxer stream) in an output file.
struct OutStream {
    const AVCodec *codec = nullptr;
    AVCodecContext *enc = nullptr;
    AVStream *st = nullptr;
    // Default packet duration (stream time_base units) applied when
    // the encoder leaves it at 0. Used by the GIF stream (0.1 s).
    int64_t defaultDuration = 0;
};

// A single output file with one or more streams.
struct OutFile {
    AVFormatContext *oc = nullptr;
    std::vector<OutStream> streams;
    std::string path;

    ~OutFile() {
        for (auto &s : streams)
            if (s.enc) avcodec_free_context(&s.enc);
        if (oc) {
            if (oc->pb) avio_closep(&oc->pb);
            avformat_free_context(oc);
        }
    }

    bool open(const std::string &p, const char *formatName) {
        path = p;
        if (avformat_alloc_output_context2(&oc, nullptr, formatName,
                                           p.c_str()) < 0 ||
            !oc) {
            std::fprintf(stderr, "media_gen: cannot create output %s\n",
                         p.c_str());
            return false;
        }
        return true;
    }

    // Add a stream with a built-in encoder.
    int addStream(AVCodecID id) {
        const AVCodec *codec = avcodec_find_encoder(id);
        if (!codec) {
            std::fprintf(stderr, "media_gen: no encoder for codec %d\n",
                         (int)id);
            return -1;
        }
        return addStreamCodec(codec);
    }

    // Add a stream with a named encoder (e.g. "libmp3lame"). Fails
    // loudly when the encoder is absent from this FFmpeg build.
    int addStreamByName(const char *name) {
        const AVCodec *codec = avcodec_find_encoder_by_name(name);
        if (!codec) {
            std::fprintf(stderr,
                         "media_gen: encoder \"%s\" is not available in "
                         "this FFmpeg build\n",
                         name);
            return -1;
        }
        return addStreamCodec(codec);
    }

    int addStreamCodec(const AVCodec *codec) {
        AVStream *st = avformat_new_stream(oc, nullptr);
        if (!st) return -1;
        AVCodecContext *enc = avcodec_alloc_context3(codec);
        if (!enc) return -1;
        OutStream s;
        s.codec = codec;
        s.enc = enc;
        s.st = st;
        streams.push_back(s);
        return (int)streams.size() - 1;
    }

    OutStream &stream(int i) { return streams[(size_t)i]; }

    bool begin() {
        for (auto &s : streams) {
            int err = avcodec_open2(s.enc, s.codec, nullptr);
            if (err < 0) return fail("avcodec_open2", err);
            if (avcodec_parameters_from_context(s.st->codecpar, s.enc) <
                0) {
                std::fprintf(stderr,
                             "media_gen: parameters_from_context failed\n");
                return false;
            }
            s.st->time_base = s.enc->time_base;
        }
        if (avio_open(&oc->pb, path.c_str(), AVIO_FLAG_WRITE) < 0) {
            std::fprintf(stderr, "media_gen: cannot open %s for writing\n",
                         path.c_str());
            return false;
        }
        int err = avformat_write_header(oc, nullptr);
        if (err < 0) return fail("avformat_write_header", err);
        return true;
    }

    bool writePacket(OutStream &s, AVPacket *pkt) {
        if (pkt->duration == 0 && s.defaultDuration > 0)
            pkt->duration = s.defaultDuration;
        av_packet_rescale_ts(pkt, s.enc->time_base, s.st->time_base);
        pkt->stream_index = s.st->index;
        int err = av_interleaved_write_frame(oc, pkt);
        if (err < 0) return fail("av_interleaved_write_frame", err);
        return true;
    }

    // Send one frame (nullptr flushes); drains all packets it yields.
    bool sendFrame(int i, AVFrame *frame) {
        OutStream &s = streams[(size_t)i];
        int err = avcodec_send_frame(s.enc, frame);
        if (err < 0) return fail("avcodec_send_frame", err);
        AVPacket *pkt = av_packet_alloc();
        if (!pkt) return false;
        while ((err = avcodec_receive_packet(s.enc, pkt)) == 0) {
            if (!writePacket(s, pkt)) {
                av_packet_free(&pkt);
                return false;
            }
            av_packet_unref(pkt);
        }
        av_packet_free(&pkt);
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF)
            return fail("avcodec_receive_packet", err);
        return true;
    }

    bool finish() {
        for (size_t i = 0; i < streams.size(); i++)
            if (!sendFrame((int)i, nullptr)) return false;
        int err = av_write_trailer(oc);
        if (err < 0) return fail("av_write_trailer", err);
        avio_closep(&oc->pb);
        return true;
    }
};

inline AVFrame *allocFrame(AVPixelFormat fmt, int w, int h) {
    AVFrame *f = av_frame_alloc();
    if (!f) return nullptr;
    f->format = fmt;
    f->width = w;
    f->height = h;
    if (av_frame_get_buffer(f, 0) < 0) {
        av_frame_free(&f);
        return nullptr;
    }
    return f;
}

inline AVFrame *allocAudioFrame(AVSampleFormat fmt, int channels, int rate,
                                int nbSamples) {
    AVFrame *f = av_frame_alloc();
    if (!f) return nullptr;
    f->format = fmt;
    av_channel_layout_default(&f->ch_layout, channels);
    f->sample_rate = rate;
    f->nb_samples = nbSamples;
    if (av_frame_get_buffer(f, 0) < 0) {
        av_frame_free(&f);
        return nullptr;
    }
    return f;
}

// An AVFrame wrapper around an Image's RGBA buffer (read-only input
// for sws_scale; no copy).
inline AVFrame *wrapRgba(const telim::media::Image &img) {
    AVFrame *f = av_frame_alloc();
    if (!f) return nullptr;
    f->format = AV_PIX_FMT_RGBA;
    f->width = img.w;
    f->height = img.h;
    f->data[0] = const_cast<uint8_t *>(img.rgba.data());
    f->linesize[0] = img.w * 4;
    return f;
}

inline bool convertRgba(const telim::media::Image &img, AVFrame *dst,
                        AVPixelFormat dstFmt) {
    AVFrame *src = wrapRgba(img);
    if (!src) return false;
    SwsContext *sws = sws_getContext(img.w, img.h, AV_PIX_FMT_RGBA, img.w,
                                     img.h, dstFmt, SWS_BILINEAR, nullptr,
                                     nullptr, nullptr);
    if (!sws) {
        av_frame_free(&src);
        return false;
    }
    sws_scale(sws, src->data, src->linesize, 0, img.h, dst->data,
              dst->linesize);
    sws_freeContext(sws);
    av_frame_free(&src);
    return true;
}

}  // namespace

// A deterministic RGBA test pattern: colour bars blended with a
// gradient. `frame` shifts the pattern so consecutive video/GIF frames
// differ (flat frames compress to almost nothing and hide decoder
// bugs).
inline telim::media::Image makeTestPattern(int w, int h, int frame = 0) {
    telim::media::Image img;
    img.w = w;
    img.h = h;
    img.rgba.resize((size_t)w * h * 4);
    static const uint8_t bars[8][3] = {
        {255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
        {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0},
    };
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
            int bar = (x * 8) / w;
            uint8_t r = (uint8_t)((bars[bar][0] + x * 255 / w + frame * 7) &
                                  0xff);
            uint8_t g = (uint8_t)((bars[bar][1] + y * 255 / h + frame * 3) &
                                  0xff);
            uint8_t b =
                (uint8_t)((bars[bar][2] + (x + y) * 255 / (w + h)) & 0xff);
            img.rgba[o] = r;
            img.rgba[o + 1] = g;
            img.rgba[o + 2] = b;
            img.rgba[o + 3] = 255;
        }
    }
    return img;
}

// PNG still, via the project's own encodePng.
inline bool writePngFile(const telim::media::Image &img,
                         const std::string &path) {
    std::vector<uint8_t> bytes;
    if (!telim::media::encodePng(img, bytes)) return false;
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    return (bool)out;
}

// JPEG still (native MJPEG encoder, image2 muxer).
inline bool writeJpegFile(const telim::media::Image &img,
                          const std::string &path) {
    OutFile out;
    if (!out.open(path, "image2")) return false;
    int s = out.addStream(AV_CODEC_ID_MJPEG);
    if (s < 0) return false;
    AVCodecContext *enc = out.stream(s).enc;
    enc->width = img.w;
    enc->height = img.h;
    enc->pix_fmt = AV_PIX_FMT_YUVJ420P;
    enc->time_base = AVRational{1, 25};
    enc->qmin = 2;
    enc->qmax = 8;
    if (!out.begin()) return false;
    AVFrame *frame = allocFrame(AV_PIX_FMT_YUVJ420P, img.w, img.h);
    if (!frame) return false;
    if (!convertRgba(img, frame, AV_PIX_FMT_YUVJ420P)) {
        av_frame_free(&frame);
        return false;
    }
    frame->pts = 0;
    bool ok = out.sendFrame(s, frame);
    av_frame_free(&frame);
    if (!ok) return false;
    return out.finish();
}

// WAV: hand-written RIFF header + PCM s16 stereo 48 kHz sine tone.
inline bool writeWavFile(const std::string &path, double seconds,
                         double freqHz = 440.0) {
    const int rate = 48000, channels = 2;
    int frames = (int)(rate * seconds);
    std::vector<int16_t> pcm((size_t)frames * (size_t)channels);
    for (int i = 0; i < frames; i++) {
        int16_t v =
            (int16_t)(12000 * sineSample((double)i / rate, freqHz));
        pcm[(size_t)i * 2] = v;
        pcm[(size_t)i * 2 + 1] = v;
    }
    uint32_t dataSize = (uint32_t)pcm.size() * 2;
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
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
    put32((uint32_t)rate);
    put32((uint32_t)(rate * channels * 2));
    put16((uint16_t)(channels * 2));
    put16(16);
    out.write("data", 4);
    put32(dataSize);
    out.write((const char *)pcm.data(), (std::streamsize)dataSize);
    return (bool)out;
}

// MP3: libmp3lame, 44.1 kHz mono sine tone. Fails loudly when the
// build has no libmp3lame (see addStreamByName).
inline bool writeMp3File(const std::string &path, double seconds,
                         double freqHz = 440.0) {
    const int rate = 44100;
    OutFile out;
    if (!out.open(path, nullptr)) return false;  // mp3 guessed from ext
    int s = out.addStreamByName("libmp3lame");
    if (s < 0) return false;
    AVCodecContext *enc = out.stream(s).enc;
    enc->sample_fmt = AV_SAMPLE_FMT_S16;
    enc->sample_rate = rate;
    av_channel_layout_default(&enc->ch_layout, 1);
    enc->bit_rate = 128000;
    enc->time_base = AVRational{1, rate};
    if (!out.begin()) return false;
    int total = (int)(rate * seconds);
    int done = 0;
    while (done < total) {
        int n = total - done < 1152 ? total - done : 1152;
        AVFrame *frame = allocAudioFrame(AV_SAMPLE_FMT_S16, 1, rate, 1152);
        if (!frame) return false;
        int16_t *dst = (int16_t *)frame->data[0];
        for (int i = 0; i < 1152; i++)
            dst[i] = i < n ? (int16_t)(12000 *
                                       sineSample((double)(done + i) / rate,
                                                  freqHz))
                           : 0;
        frame->pts = done;
        bool ok = out.sendFrame(s, frame);
        av_frame_free(&frame);
        if (!ok) return false;
        done += n;
    }
    return out.finish();
}

// GIF: native GIF encoder (PAL8), gif muxer. `frames` frames at `fps`
// frames per second; each frame is the test pattern shifted by its
// index. Palette is a 6x6x6 colour cube (216 entries) + a grey ramp.
inline bool writeGifFile(const std::string &path, int w, int h, int frames,
                         double fps) {
    OutFile out;
    if (!out.open(path, nullptr)) return false;  // gif guessed from ext
    int s = out.addStream(AV_CODEC_ID_GIF);
    if (s < 0) return false;
    AVCodecContext *enc = out.stream(s).enc;
    enc->width = w;
    enc->height = h;
    enc->pix_fmt = AV_PIX_FMT_PAL8;
    enc->time_base = AVRational{1, 100};
    // Frame duration in 1/100 s units, applied to packets the encoder
    // leaves duration-less.
    out.stream(s).defaultDuration = (int64_t)(100.0 / fps + 0.5);
    if (!out.begin()) return false;
    uint32_t palette[256];
    int idx = 0;
    for (int r = 0; r < 6; r++)
        for (int g = 0; g < 6; g++)
            for (int b = 0; b < 6; b++)
                palette[idx++] = 0xFF000000u | (uint32_t)((r * 51) << 16) |
                                 (uint32_t)((g * 51) << 8) |
                                 (uint32_t)(b * 51);
    for (int i = idx; i < 256; i++) {
        int v = (i - idx) * 255 / (256 - idx);
        palette[i] =
            0xFF000000u | (uint32_t)(v << 16) | (uint32_t)(v << 8) | (uint32_t)v;
    }
    for (int i = 0; i < frames; i++) {
        telim::media::Image pat = makeTestPattern(w, h, i);
        AVFrame *frame = allocFrame(AV_PIX_FMT_PAL8, w, h);
        if (!frame) return false;
        std::memcpy(frame->data[1], palette, sizeof(palette));
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t o = ((size_t)y * (size_t)w + (size_t)x) * 4;
                int r6 = (pat.rgba[o] * 5 + 127) / 255;
                int g6 = (pat.rgba[o + 1] * 5 + 127) / 255;
                int b6 = (pat.rgba[o + 2] * 5 + 127) / 255;
                frame->data[0][(size_t)y * (size_t)frame->linesize[0] +
                                (size_t)x] =
                    (uint8_t)(r6 * 36 + g6 * 6 + b6);
            }
        }
        frame->pts = (int64_t)((double)i * 100.0 / fps + 0.5);
        frame->duration = (int64_t)(100.0 / fps + 0.5);
        bool ok = out.sendFrame(s, frame);
        av_frame_free(&frame);
        if (!ok) return false;
    }
    return out.finish();
}

// MP4: native MPEG-4 Part 2 video (test pattern, `fps` frames/s) +
// native AAC audio (48 kHz stereo sine), mp4 muxer. `seconds` sets
// both tracks' length.
inline bool writeMp4File(const std::string &path, int w, int h,
                         double seconds, int fps = 25) {
    const int audioRate = 48000;
    OutFile out;
    if (!out.open(path, nullptr)) return false;  // mp4 guessed from ext
    int v = out.addStream(AV_CODEC_ID_MPEG4);
    if (v < 0) return false;
    AVCodecContext *venc = out.stream(v).enc;
    venc->width = w;
    venc->height = h;
    venc->pix_fmt = AV_PIX_FMT_YUV420P;
    venc->time_base = AVRational{1, fps};
    venc->gop_size = 12;
    venc->max_b_frames = 0;
    venc->bit_rate = 400000;
    int a = out.addStream(AV_CODEC_ID_AAC);
    if (a < 0) return false;
    AVCodecContext *aenc = out.stream(a).enc;
    aenc->sample_fmt = AV_SAMPLE_FMT_FLTP;
    aenc->sample_rate = audioRate;
    av_channel_layout_default(&aenc->ch_layout, 2);
    aenc->bit_rate = 128000;
    aenc->time_base = AVRational{1, audioRate};
    if (!out.begin()) return false;
    int nFrames = (int)(seconds * fps + 0.5);
    for (int i = 0; i < nFrames; i++) {
        telim::media::Image pat = makeTestPattern(w, h, i);
        AVFrame *frame = allocFrame(AV_PIX_FMT_YUV420P, w, h);
        if (!frame) return false;
        if (!convertRgba(pat, frame, AV_PIX_FMT_YUV420P)) {
            av_frame_free(&frame);
            return false;
        }
        frame->pts = i;
        bool ok = out.sendFrame(v, frame);
        av_frame_free(&frame);
        if (!ok) return false;
    }
    int total = (int)(audioRate * seconds);
    int done = 0;
    while (done < total) {
        int n = total - done < 1024 ? total - done : 1024;
        AVFrame *frame = allocAudioFrame(AV_SAMPLE_FMT_FLTP, 2, audioRate,
                                         1024);
        if (!frame) return false;
        for (int ch = 0; ch < 2; ch++) {
            float *dst = (float *)frame->data[ch];
            for (int i = 0; i < 1024; i++)
                dst[i] =
                    i < n
                        ? (float)(0.375 *
                                  sineSample((double)(done + i) / audioRate,
                                             440.0))
                        : 0.0f;
        }
        frame->pts = done;
        bool ok = out.sendFrame(a, frame);
        av_frame_free(&frame);
        if (!ok) return false;
        done += n;
    }
    return out.finish();
}

// Plain text file (replaces the old tests/fixtures/doc.txt in the
// "a text file does not decode as an image" check).
inline bool writeTextFile(const std::string &path,
                          const std::string &content) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << content;
    return (bool)out;
}

// A temp dir for generated media, unique per process, removed on
// destruction. Nothing is ever written into the repo tree.
struct TempMediaDir {
    std::string dir;
    TempMediaDir() {
        std::string base =
            std::filesystem::temp_directory_path().string();
        dir = base + "/telim-test-gen-" +
              std::to_string((long long)getpid());
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) dir.clear();
    }
    ~TempMediaDir() {
        if (!dir.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    }
    bool ok() const { return !dir.empty(); }
    std::string path(const char *name) const { return dir + "/" + name; }
};

}  // namespace telim::test
