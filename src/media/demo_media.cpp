// Telim — app-side demo-media generation (implementation).
//
// Adapted from tests/media_gen.h (same encoders, same pattern —
// Telim's own test helper, not tdesktop code). FFmpeg is used through
// libavformat/libavcodec/libswscale directly; nothing shells out to
// the ffmpeg CLI.

#include "media/demo_media.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include <unistd.h>

#include "media/ffmpeg_util.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace telim::media {

namespace {

bool fileOk(const std::string &path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec) &&
           std::filesystem::file_size(path, ec) > 0;
}

double sineSample(double seconds, double freqHz) {
    return std::sin(2.0 * 3.141592653589793 * freqHz * seconds);
}

bool failLog(const char *what, int err) {
    char buf[128];
    av_strerror(err, buf, sizeof(buf));
    std::fprintf(stderr, "demo_media: %s failed: %s\n", what, buf);
    return false;
}

// One output stream (encoder + muxer stream) in an output file.
struct OutStream {
    const AVCodec *codec = nullptr;
    AVCodecContext *enc = nullptr;
    AVStream *st = nullptr;
    int64_t defaultDuration = 0;  // packet duration when encoder leaves 0
};

struct OutFile {
    AVFormatContext *oc = nullptr;
    std::vector<OutStream> streams;
    std::string path;
    // Fragmented MP4 (writeFragmentedMp4File): movflags
    // frag_keyframe+empty_moov+default_base_moof — one moof+mdat
    // fragment per video keyframe, moov with no sample table, fragment
    // offsets relative to their own moof. That is the only MP4 form a
    // live stream can take, so it is the form the segment mock uses.
    bool fragmented = false;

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
            std::fprintf(stderr, "demo_media: cannot create output %s\n",
                         p.c_str());
            return false;
        }
        return true;
    }

    int addStream(AVCodecID id) {
        const AVCodec *codec = avcodec_find_encoder(id);
        if (!codec) {
            std::fprintf(stderr, "demo_media: no encoder for codec %d\n",
                         (int)id);
            return -1;
        }
        return addStreamCodec(codec);
    }

    int addStreamByName(const char *name) {
        const AVCodec *codec = avcodec_find_encoder_by_name(name);
        if (!codec) {
            std::fprintf(stderr,
                         "demo_media: encoder \"%s\" is not available in "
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
            if (err < 0) return failLog("avcodec_open2", err);
            if (avcodec_parameters_from_context(s.st->codecpar, s.enc) < 0) {
                std::fprintf(stderr,
                             "demo_media: parameters_from_context failed\n");
                return false;
            }
            s.st->time_base = s.enc->time_base;
        }
        if (avio_open(&oc->pb, path.c_str(), AVIO_FLAG_WRITE) < 0) {
            std::fprintf(stderr, "demo_media: cannot open %s for writing\n",
                         path.c_str());
            return false;
        }
        AVDictionary *opts = nullptr;
        if (fragmented)
            av_dict_set(&opts, "movflags",
                        "frag_keyframe+empty_moov+default_base_moof", 0);
        int err = avformat_write_header(oc, &opts);
        av_dict_free(&opts);
        if (err < 0) return failLog("avformat_write_header", err);
        return true;
    }

    bool writePacket(OutStream &s, AVPacket *pkt) {
        if (pkt->duration == 0 && s.defaultDuration > 0)
            pkt->duration = s.defaultDuration;
        av_packet_rescale_ts(pkt, s.enc->time_base, s.st->time_base);
        pkt->stream_index = s.st->index;
        int err = av_interleaved_write_frame(oc, pkt);
        if (err < 0) return failLog("av_interleaved_write_frame", err);
        return true;
    }

    bool sendFrame(int i, AVFrame *frame) {
        OutStream &s = streams[(size_t)i];
        int err = avcodec_send_frame(s.enc, frame);
        if (err < 0) return failLog("avcodec_send_frame", err);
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
            return failLog("avcodec_receive_packet", err);
        return true;
    }

    bool finish() {
        for (size_t i = 0; i < streams.size(); i++)
            if (!sendFrame((int)i, nullptr)) return false;
        int err = av_write_trailer(oc);
        if (err < 0) return failLog("av_write_trailer", err);
        avio_closep(&oc->pb);
        return true;
    }
};

AVFrame *allocFrame(AVPixelFormat fmt, int w, int h) {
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

AVFrame *allocAudioFrame(AVSampleFormat fmt, int channels, int rate,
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

AVFrame *wrapRgba(const DemoImage &img) {
    AVFrame *f = av_frame_alloc();
    if (!f) return nullptr;
    f->format = AV_PIX_FMT_RGBA;
    f->width = img.w;
    f->height = img.h;
    f->data[0] = const_cast<uint8_t *>(img.rgba.data());
    f->linesize[0] = img.w * 4;
    return f;
}

bool convertRgba(const DemoImage &img, AVFrame *dst, AVPixelFormat dstFmt) {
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

bool writePngFile(const DemoImage &img, const std::string &path) {
    telim::media::Image im;
    im.w = img.w;
    im.h = img.h;
    im.rgba = img.rgba;
    std::vector<uint8_t> bytes;
    if (!telim::media::encodePng(im, bytes)) return false;
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write((const char *)bytes.data(), (std::streamsize)bytes.size());
    return (bool)out;
}

bool writeJpegFile(const DemoImage &img, const std::string &path) {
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

bool writeWavFile(const std::string &path, double seconds,
                  double freqHz = 440.0) {
    const int rate = 48000, channels = 2;
    int frames = (int)(rate * seconds);
    std::vector<int16_t> pcm((size_t)frames * (size_t)channels);
    for (int i = 0; i < frames; i++) {
        int16_t v = (int16_t)(12000 * sineSample((double)i / rate, freqHz));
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
    put16(1);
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

bool writeMp3File(const std::string &path, double seconds,
                  double freqHz = 440.0) {
    const int rate = 44100;
    OutFile out;
    if (!out.open(path, nullptr)) return false;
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
            dst[i] = i < n ? (int16_t)(12000 * sineSample(
                                  (double)(done + i) / rate, freqHz))
                           : 0;
        frame->pts = done;
        bool ok = out.sendFrame(s, frame);
        av_frame_free(&frame);
        if (!ok) return false;
        done += n;
    }
    return out.finish();
}

bool writeGifFile(const std::string &path, int w, int h, int frames,
                  double fps) {
    OutFile out;
    if (!out.open(path, nullptr)) return false;
    int s = out.addStream(AV_CODEC_ID_GIF);
    if (s < 0) return false;
    AVCodecContext *enc = out.stream(s).enc;
    enc->width = w;
    enc->height = h;
    enc->pix_fmt = AV_PIX_FMT_PAL8;
    enc->time_base = AVRational{1, 100};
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
        DemoImage pat = makeDemoPattern(w, h, i);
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

bool writeMp4File(const std::string &path, int w, int h, double seconds,
                  int fps = 25, bool fragmented = false) {
    const int audioRate = 48000;
    OutFile out;
    out.fragmented = fragmented;
    if (!out.open(path, nullptr)) return false;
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
        DemoImage pat = makeDemoPattern(w, h, i);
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
                dst[i] = i < n ? (float)(0.375 * sineSample(
                                    (double)(done + i) / audioRate, 440.0))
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

bool writeTextFile(const std::string &path, const std::string &content) {
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out << content;
    return (bool)out;
}

}  // namespace

// Fragmented MP4 for the live-stream segment mock: same test-pattern
// video + AAC audio as writeMp4File, but one moof+mdat fragment per
// keyframe (see OutFile::fragmented). The mock segment source splits
// it at fragment boundaries, so every segment starts at a box
// boundary and init + live-fragment splices stay demuxable.
bool writeFragmentedMp4File(const std::string &path, int w, int h,
                            double seconds, int fps) {
    return writeMp4File(path, w, h, seconds, fps, true);
}

DemoImage makeDemoPattern(int w, int h, int frame) {
    DemoImage img;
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
            img.rgba[o] = (uint8_t)((bars[bar][0] + x * 255 / w + frame * 7) &
                                    0xff);
            img.rgba[o + 1] =
                (uint8_t)((bars[bar][1] + y * 255 / h + frame * 3) & 0xff);
            img.rgba[o + 2] =
                (uint8_t)((bars[bar][2] + (x + y) * 255 / (w + h)) & 0xff);
            img.rgba[o + 3] = 255;
        }
    }
    return img;
}

std::string demoMediaDir() {
    if (const char *e = std::getenv("TELIM_DEMO_MEDIA_DIR")) {
        if (*e) return e;
    }
    std::string base;
    if (const char *x = std::getenv("XDG_CACHE_HOME")) base = x;
    if (base.empty()) {
        if (const char *home = std::getenv("HOME"))
            base = std::string(home) + "/.cache";
    }
    if (base.empty())
        base = std::filesystem::temp_directory_path().string();
    return base + "/telim/demo-media";
}

bool demoMediaComplete(const std::string &dir) {
    for (int i = 0; i < kDemoMediaFileCount; i++)
        if (!fileOk(dir + "/" + kDemoMediaFiles[i])) return false;
    return true;
}

bool ensureDemoMedia(std::string &dirOut, std::string *error) {
    std::string dir = demoMediaDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        if (error) *error = "cannot create demo media dir: " + dir;
        return false;
    }
    dirOut = dir;
    auto need = [&](const char *name) {
        return !fileOk(dir + "/" + name);
    };
    bool ok = true;
    std::string firstError;
    if (need("photo.png") &&
        !writePngFile(makeDemoPattern(640, 480), dir + "/photo.png")) {
        ok = false;
        firstError = "photo.png";
    }
    if (need("photo2.jpg") &&
        !writeJpegFile(makeDemoPattern(640, 480), dir + "/photo2.jpg")) {
        ok = false;
        firstError = "photo2.jpg";
    }
    if (need("video.mp4") &&
        !writeMp4File(dir + "/video.mp4", 320, 240, 3.0)) {
        ok = false;
        firstError = "video.mp4";
    }
    if (need("voice.wav") && !writeWavFile(dir + "/voice.wav", 2.0)) {
        ok = false;
        firstError = "voice.wav";
    }
    if (need("audio.mp3") && !writeMp3File(dir + "/audio.mp3", 3.0)) {
        ok = false;
        firstError = "audio.mp3";
    }
    if (need("anim.gif") &&
        !writeGifFile(dir + "/anim.gif", 160, 120, 10, 10.0)) {
        ok = false;
        firstError = "anim.gif";
    }
    if (need("doc.txt") &&
        !writeTextFile(dir + "/doc.txt",
                       "Telim demo document.\n")) {
        ok = false;
        firstError = "doc.txt";
    }
    if (!demoMediaComplete(dir)) {
        if (error)
            *error = "demo media incomplete after generation (first "
                     "failure: " +
                     firstError + ")";
        return false;
    }
    return ok;
}

}  // namespace telim::media
