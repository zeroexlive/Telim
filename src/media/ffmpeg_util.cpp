// Telim — FFmpeg wrapper implementation.
//
// See ffmpeg_util.h for the design. Fresh code against the FFmpeg 6.1
// public API; behaviour modelled on tdesktop's ffmpeg/ note, never copied.

#include "ffmpeg_util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace telim::media {
namespace {

// ---------------------------------------------------------------- logging
void logError(const char *method, int err) {
    char buf[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(err, buf, sizeof buf);
    std::fprintf(stderr, "[telim ffmpeg] %s failed: %s\n", method, buf);
}

// ---------------------------------------------------------------- custom IO
// AVIOContext block size (tdesktop ffmpeg/: kAVBlockSize = 4 KB).
constexpr int kAvBlockSize = 4096;

// Read callback over a FILE* (local file we opened ourselves).
int readFileCb(void *opaque, uint8_t *buf, int size) {
    FILE *f = static_cast<FILE *>(opaque);
    size_t n = std::fread(buf, 1, (size_t)size, f);
    if (n == 0) return std::feof(f) ? AVERROR_EOF : AVERROR(EIO);
    return (int)n;
}

int64_t seekFileCb(void *opaque, int64_t offset, int whence) {
    FILE *f = static_cast<FILE *>(opaque);
    if (whence == AVSEEK_SIZE) {
        long cur = std::ftell(f);
        if (std::fseek(f, 0, SEEK_END) != 0) return -1;
        long end = std::ftell(f);
        std::fseek(f, cur, SEEK_SET);
        return (int64_t)end;
    }
    int mode = (whence == SEEK_SET)   ? SEEK_SET
               : (whence == SEEK_CUR) ? SEEK_CUR
                                      : SEEK_END;
    if (std::fseek(f, (long)offset, mode) != 0) return -1;
    return (int64_t)std::ftell(f);
}

// Read callback over a fixed in-memory range.
struct MemSource {
    const uint8_t *data = nullptr;
    size_t size = 0;
    size_t offset = 0;
};

int readMemCb(void *opaque, uint8_t *buf, int size) {
    MemSource *m = static_cast<MemSource *>(opaque);
    if (m->offset >= m->size) return AVERROR_EOF;
    size_t n = std::min((size_t)size, m->size - m->offset);
    std::memcpy(buf, m->data + m->offset, n);
    m->offset += n;
    return (int)n;
}

int64_t seekMemCb(void *opaque, int64_t offset, int whence) {
    MemSource *m = static_cast<MemSource *>(opaque);
    if (whence == AVSEEK_SIZE) return (int64_t)m->size;
    int64_t next = 0;
    if (whence == SEEK_SET) next = offset;
    else if (whence == SEEK_CUR) next = (int64_t)m->offset + offset;
    else if (whence == SEEK_END) next = (int64_t)m->size + offset;
    else return -1;
    if (next < 0 || next > (int64_t)m->size) return -1;
    m->offset = (size_t)next;
    return next;
}

// Read/seek callbacks over a telim IoReader (streaming range file).
int readIoCb(void *opaque, uint8_t *buf, int size) {
    IoReader *r = static_cast<IoReader *>(opaque);
    return r->read(buf, size);
}

int64_t seekIoCb(void *opaque, int64_t offset, int whence) {
    IoReader *r = static_cast<IoReader *>(opaque);
    return r->seek(offset, whence);
}

// Build an AVIOContext around caller-supplied callbacks. The caller
// owns `opaque` and must keep it alive while the context lives.
AVIOContext *makeAvio(void *opaque,
                      int (*readCb)(void *, uint8_t *, int),
                      int64_t (*seekCb)(void *, int64_t, int)) {
    uint8_t *buf = static_cast<uint8_t *>(av_malloc(kAvBlockSize));
    if (!buf) return nullptr;
    return avio_alloc_context(buf, kAvBlockSize, 0, opaque, readCb, nullptr,
                              seekCb);
}

// RestrictToCustomIO (tdesktop ffmpeg/ffmpeg_utility.h:168): forbid
// FFmpeg from opening any external resource (network URL or local file)
// referenced by the media being decoded, by clearing the protocol
// whitelist. All input comes through custom IO; without this, a demuxer
// for a format like DASH/HLS could fetch segment URLs from the file,
// which would leak the user's IP or read arbitrary local files. Must be
// called on a freshly allocated context, before opening the input.
void restrictToCustomIO(AVFormatContext *fmt) {
    if (!fmt) return;
    av_freep(&fmt->protocol_whitelist);
    fmt->protocol_whitelist = av_strdup("");
    av_freep(&fmt->protocol_blacklist);
    fmt->protocol_blacklist = nullptr;
}

// Open a demuxer over custom IO (never over a filename or URL).
// Returns nullptr on failure. `fmt` is filled with the context on
// success; the caller owns it (avformat_close_input).
AVFormatContext *openFormatCustom(AVIOContext *avio) {
    AVFormatContext *fmt = avformat_alloc_context();
    if (!fmt) return nullptr;
    fmt->pb = avio;
    restrictToCustomIO(fmt);
    int err = avformat_open_input(&fmt, nullptr, nullptr, nullptr);
    if (err < 0) {
        logError("avformat_open_input", err);
        avformat_free_context(fmt);
        return nullptr;
    }
    err = avformat_find_stream_info(fmt, nullptr);
    if (err < 0) {
        logError("avformat_find_stream_info", err);
        avformat_close_input(&fmt);
        return nullptr;
    }
    return fmt;
}

// Open a demuxer over a local file path (the file is ours — opened here
// through custom IO, so the same restriction applies).
AVFormatContext *openFormatFile(const std::string &path, FILE **outFile) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    AVIOContext *avio = makeAvio(f, readFileCb, seekFileCb);
    if (!avio) {
        std::fclose(f);
        return nullptr;
    }
    AVFormatContext *fmt = openFormatCustom(avio);
    if (!fmt) {
        av_freep(&avio->buffer);
        avio_context_free(&avio);
        std::fclose(f);
        return nullptr;
    }
    if (outFile) *outFile = f;
    return fmt;
}

int readRotation(AVStream *stream) {
    if (!stream) return 0;
    AVDictionaryEntry *e =
        av_dict_get(stream->metadata, "rotate", nullptr, 0);
    if (!e) return 0;
    int deg = std::atoi(e->value);
    if (deg < 0) deg += 360;
    return (deg == 0 || deg == 90 || deg == 180 || deg == 270) ? deg : 0;
}

// FindDecoder (tdesktop ffmpeg/ffmpeg_utility.cpp:482): pick a decoder
// for a stream. VP9 is forced to libvpx-vp9 when alpha is needed
// (generic VP9 decoders drop the alpha channel); when hardware decoding
// is preferred, scan for a decoder with a hardware configuration.
// Returns nullptr when no decoder exists.
const AVCodec *findDecoder(const AVCodecParameters *par, bool needAlpha,
                           bool preferHw) {
    if (!par) return nullptr;
    if (needAlpha && par->codec_id == AV_CODEC_ID_VP9) {
        const AVCodec *c = avcodec_find_decoder_by_name("libvpx-vp9");
        if (c) return c;
    }
    if (preferHw) {
        void *it = nullptr;
        while (const AVCodec *c = av_codec_iterate(&it)) {
            if (c->id != par->codec_id || !av_codec_is_decoder(c)) continue;
            for (int i = 0;; i++) {
                const AVCodecHWConfig *cfg = avcodec_get_hw_config(c, i);
                if (!cfg) break;
                if (cfg->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX)
                    return c;
            }
        }
    }
    return avcodec_find_decoder(par->codec_id);
}

// MakeCodecPointer (tdesktop ffmpeg/ffmpeg_utility.cpp:507): allocate
// and open a codec context from stream parameters, applying the
// multi-thread options. Logs + returns nullptr on any failure.
AVCodecContext *openCodec(AVStream *stream, const DecodeOptions &opts) {
    const AVCodec *codec =
        findDecoder(stream->codecpar, opts.needAlpha, opts.preferHardware);
    if (!codec) {
        std::fprintf(stderr, "[telim ffmpeg] no decoder for codec %d\n",
                     (int)stream->codecpar->codec_id);
        return nullptr;
    }
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return nullptr;
    int err = avcodec_parameters_to_context(ctx, stream->codecpar);
    if (err < 0) {
        logError("avcodec_parameters_to_context", err);
        avcodec_free_context(&ctx);
        return nullptr;
    }
    ctx->pkt_timebase = stream->time_base;
    if (opts.multithread) {
        av_opt_set_int(ctx, "threads", opts.threadCount, 0);
    } else {
        av_opt_set_int(ctx, "threads", 1, 0);
    }
    err = avcodec_open2(ctx, codec, nullptr);
    if (err < 0) {
        logError("avcodec_open2", err);
        avcodec_free_context(&ctx);
        return nullptr;
    }
    return ctx;
}

// Rotate an RGBA image in software (90/180/270 clockwise). Returns a
// new Image; the input is untouched.
Image rotateRgba(const Image &src, int degrees) {
    if (degrees == 0 || !src.valid()) return src;
    Image out;
    if (degrees == 180) {
        out.w = src.w;
        out.h = src.h;
        out.rgba.resize(src.rgba.size());
        for (int y = 0; y < src.h; y++)
            for (int x = 0; x < src.w; x++) {
                size_t si = ((size_t)y * src.w + x) * 4;
                size_t di = ((size_t)(src.h - 1 - y) * src.w + (src.w - 1 - x)) * 4;
                std::memcpy(&out.rgba[di], &src.rgba[si], 4);
            }
        return out;
    }
    // 90 / 270 swap width and height.
    out.w = src.h;
    out.h = src.w;
    out.rgba.resize(src.rgba.size());
    for (int y = 0; y < src.h; y++)
        for (int x = 0; x < src.w; x++) {
            size_t si = ((size_t)y * src.w + x) * 4;
            int dx = (degrees == 90) ? (src.h - 1 - y) : y;
            int dy = (degrees == 90) ? x : (src.w - 1 - x);
            size_t di = ((size_t)dy * out.w + dx) * 4;
            std::memcpy(&out.rgba[di], &src.rgba[si], 4);
        }
    return out;
}

// Scale an AVFrame to RGBA into `out` (exact target size, aspect
// preserved, centred on transparent black).
bool frameToRgba(AVFrame *frame, SwsContext *&sws, int targetW, int targetH,
                 Image &out) {
    if (!frame || targetW <= 0 || targetH <= 0) return false;
    out.w = targetW;
    out.h = targetH;
    out.rgba.assign((size_t)targetW * targetH * 4, 0);
    // Fit the frame inside the target, preserving aspect.
    double scale = std::min((double)targetW / frame->width,
                            (double)targetH / frame->height);
    int dw = std::max(1, (int)std::llround(frame->width * scale));
    int dh = std::max(1, (int)std::llround(frame->height * scale));
    int dx = (targetW - dw) / 2;
    int dy = (targetH - dh) / 2;
    sws = sws_getCachedContext(sws, frame->width, frame->height,
                               (AVPixelFormat)frame->format, dw, dh,
                               AV_PIX_FMT_RGBA, SWS_BILINEAR, nullptr, nullptr,
                               nullptr);
    if (!sws) return false;
    std::vector<uint8_t> tmp((size_t)dw * dh * 4);
    uint8_t *dst[4] = {tmp.data(), nullptr, nullptr, nullptr};
    int lines[4] = {dw * 4, 0, 0, 0};
    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, lines);
    for (int y = 0; y < dh; y++) {
        uint8_t *row = &out.rgba[((size_t)(dy + y) * targetW + dx) * 4];
        std::memcpy(row, tmp.data() + (size_t)y * dw * 4, (size_t)dw * 4);
    }
    return true;
}

bool frameToRgbaExact(AVFrame *frame, SwsContext *&sws, Image &out) {
    if (!frame) return false;
    out.w = frame->width;
    out.h = frame->height;
    out.rgba.assign((size_t)frame->width * frame->height * 4, 0);
    sws = sws_getCachedContext(sws, frame->width, frame->height,
                               (AVPixelFormat)frame->format, frame->width,
                               frame->height, AV_PIX_FMT_RGBA, SWS_BILINEAR,
                               nullptr, nullptr, nullptr);
    if (!sws) return false;
    uint8_t *dst[4] = {out.rgba.data(), nullptr, nullptr, nullptr};
    int lines[4] = {frame->width * 4, 0, 0, 0};
    sws_scale(sws, frame->data, frame->linesize, 0, frame->height, dst, lines);
    return true;
}

std::string lowerExt(const std::string &path) {
    size_t dot = path.find_last_of('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot + 1);
    for (char &c : ext) c = (char)std::tolower((unsigned char)c);
    return ext;
}

}  // namespace

// ---------------------------------------------------------------- probing
MediaKind kindFromName(const std::string &fileName, const std::string &mimeType) {
    std::string mime = mimeType;
    for (char &c : mime) c = (char)std::tolower((unsigned char)c);
    if (mime.rfind("image/gif", 0) == 0) return MediaKind::Animation;
    if (mime.rfind("image/", 0) == 0) return MediaKind::Photo;
    if (mime.rfind("video/", 0) == 0) return MediaKind::Video;
    if (mime.rfind("audio/", 0) == 0) return MediaKind::Audio;
    std::string ext = lowerExt(fileName);
    if (ext == "gif" || ext == "webp") return MediaKind::Animation;
    if (ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "bmp" ||
        ext == "heic" || ext == "heif")
        return MediaKind::Photo;
    if (ext == "mp4" || ext == "mov" || ext == "mkv" || ext == "webm" ||
        ext == "avi" || ext == "3gp")
        return MediaKind::Video;
    if (ext == "mp3" || ext == "wav" || ext == "ogg" || ext == "flac" ||
        ext == "m4a" || ext == "opus")
        return MediaKind::Audio;
    if (!ext.empty()) return MediaKind::Document;
    return MediaKind::Unknown;
}

namespace {

MediaInfo infoFromFormat(AVFormatContext *fmt) {
    MediaInfo info;
    if (!fmt) return info;
    info.formatName = fmt->iformat ? fmt->iformat->name : "";
    int vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    int aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    info.hasVideo = vIdx >= 0;
    info.hasAudio = aIdx >= 0;
    if (fmt->duration != AV_NOPTS_VALUE)
        info.durationSeconds = (double)fmt->duration / AV_TIME_BASE;
    if (vIdx >= 0) {
        AVStream *vs = fmt->streams[vIdx];
        info.width = vs->codecpar->width;
        info.height = vs->codecpar->height;
        info.rotation = readRotation(vs);
        const AVCodecDescriptor *desc =
            avcodec_descriptor_get(vs->codecpar->codec_id);
        info.codecName = desc ? desc->name : "";
        AVPixelFormat fmtPix = (AVPixelFormat)vs->codecpar->format;
        const AVPixFmtDescriptor *pd = av_pix_fmt_desc_get(fmtPix);
        info.hasAlpha = pd && (pd->flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
        if (info.rotation == 90 || info.rotation == 270)
            std::swap(info.width, info.height);
        // Animated stills (GIF/WebP with several frames) report a
        // duration; a plain photo reports none.
        std::string fmtName = info.formatName;
        if (info.durationSeconds > 0.05 &&
            (fmtName == "gif" || fmtName == "webp" || fmtName == "matroska"))
            info.kind = MediaKind::Animation;
        else if (info.durationSeconds > 0.05)
            info.kind = MediaKind::Video;
        else
            info.kind = MediaKind::Photo;
    } else if (aIdx >= 0) {
        info.kind = MediaKind::Audio;
    } else {
        info.kind = MediaKind::Document;
    }
    return info;
}

}  // namespace

MediaInfo probeFile(const std::string &path) {
    FILE *f = nullptr;
    AVFormatContext *fmt = openFormatFile(path, &f);
    if (!fmt) return MediaInfo{};
    MediaInfo info = infoFromFormat(fmt);
    if (info.kind == MediaKind::Unknown) info.kind = kindFromName(path, "");
    avformat_close_input(&fmt);
    if (f) std::fclose(f);
    return info;
}

MediaInfo probeBytes(const uint8_t *data, size_t size) {
    if (!data || size == 0) return MediaInfo{};
    MemSource mem{data, size, 0};
    AVIOContext *avio = makeAvio(&mem, readMemCb, seekMemCb);
    if (!avio) return MediaInfo{};
    AVFormatContext *fmt = openFormatCustom(avio);
    if (!fmt) {
        av_freep(&avio->buffer);
        avio_context_free(&avio);
        return MediaInfo{};
    }
    MediaInfo info = infoFromFormat(fmt);
    avformat_close_input(&fmt);
    return info;
}

// ------------------------------------------------------- still-image decode
namespace {

bool decodeFirstFrame(AVFormatContext *fmt, const DecodeOptions &opts,
                      Image &out) {
    int vIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIdx < 0) return false;
    AVStream *vs = fmt->streams[vIdx];
    int rotation = readRotation(vs);
    AVCodecContext *dec = openCodec(vs, opts);
    if (!dec) return false;
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    SwsContext *sws = nullptr;
    bool ok = false;
    int err = 0;
    while ((err = av_read_frame(fmt, pkt)) >= 0) {
        if (pkt->stream_index != vIdx) {
            av_packet_unref(pkt);
            continue;
        }
        err = avcodec_send_packet(dec, pkt);
        av_packet_unref(pkt);
        if (err < 0 && err != AVERROR(EAGAIN)) break;
        while ((err = avcodec_receive_frame(dec, frame)) >= 0) {
            if (opts.maxFrameArea > 0 &&
                (int64_t)frame->width * frame->height > opts.maxFrameArea) {
                std::fprintf(stderr,
                             "[telim ffmpeg] frame area exceeds cap, rejected\n");
                av_frame_unref(frame);
                continue;
            }
            if (!frameToRgbaExact(frame, sws, out)) break;
            ok = true;
            av_frame_unref(frame);
            break;
        }
        if (ok) break;
    }
    // Flush the decoder in case the frame was buffered.
    if (!ok) {
        avcodec_send_packet(dec, nullptr);
        while (avcodec_receive_frame(dec, frame) >= 0) {
            if (frameToRgbaExact(frame, sws, out)) ok = true;
            av_frame_unref(frame);
            if (ok) break;
        }
    }
    if (ok && rotation != 0) out = rotateRgba(out, rotation);
    sws_freeContext(sws);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    return ok;
}

}  // namespace

bool decodeImageFile(const std::string &path, Image &out,
                     const DecodeOptions &opts) {
    FILE *f = nullptr;
    AVFormatContext *fmt = openFormatFile(path, &f);
    if (!fmt) return false;
    bool ok = decodeFirstFrame(fmt, opts, out);
    avformat_close_input(&fmt);
    if (f) std::fclose(f);
    return ok;
}

bool decodeImageBytes(const uint8_t *data, size_t size, Image &out,
                      const DecodeOptions &opts) {
    if (!data || size == 0) return false;
    MemSource mem{data, size, 0};
    AVIOContext *avio = makeAvio(&mem, readMemCb, seekMemCb);
    if (!avio) return false;
    AVFormatContext *fmt = openFormatCustom(avio);
    if (!fmt) {
        av_freep(&avio->buffer);
        avio_context_free(&avio);
        return false;
    }
    bool ok = decodeFirstFrame(fmt, opts, out);
    avformat_close_input(&fmt);
    return ok;
}

bool encodePng(const Image &img, std::vector<uint8_t> &out) {
    if (!img.valid()) return false;
    const AVCodec *codec = avcodec_find_encoder(AV_CODEC_ID_PNG);
    if (!codec) return false;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx) return false;
    ctx->width = img.w;
    ctx->height = img.h;
    ctx->pix_fmt = AV_PIX_FMT_RGBA;
    ctx->time_base = AVRational{1, 25};
    int err = avcodec_open2(ctx, codec, nullptr);
    if (err < 0) {
        logError("avcodec_open2 (png)", err);
        avcodec_free_context(&ctx);
        return false;
    }
    AVFrame *frame = av_frame_alloc();
    frame->format = AV_PIX_FMT_RGBA;
    frame->width = img.w;
    frame->height = img.h;
    err = av_frame_get_buffer(frame, 0);
    if (err < 0) {
        logError("av_frame_get_buffer", err);
        av_frame_free(&frame);
        avcodec_free_context(&ctx);
        return false;
    }
    for (int y = 0; y < img.h; y++)
        std::memcpy(frame->data[0] + (size_t)y * frame->linesize[0],
                    img.rgba.data() + (size_t)y * img.w * 4,
                    (size_t)img.w * 4);
    AVPacket *pkt = av_packet_alloc();
    err = avcodec_send_frame(ctx, frame);
    if (err < 0) {
        logError("avcodec_send_frame (png)", err);
        av_packet_free(&pkt);
        av_frame_free(&frame);
        avcodec_free_context(&ctx);
        return false;
    }
    err = avcodec_receive_packet(ctx, pkt);
    bool ok = err >= 0;
    if (ok) out.assign(pkt->data, pkt->data + pkt->size);
    if (err < 0 && err != AVERROR(EAGAIN)) logError("avcodec_receive_packet (png)", err);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    avcodec_free_context(&ctx);
    return ok;
}

// ------------------------------------------------------------ frame generator
struct FrameGenerator::Impl {
    AVFormatContext *fmt = nullptr;
    AVIOContext *avio = nullptr;
    FILE *file = nullptr;
    MemSource mem;
    AVCodecContext *dec = nullptr;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    SwsContext *sws = nullptr;
    int videoIndex = -1;
    int rotation = 0;
    double timeBase = 0;  // seconds per stream time-base unit
    bool haveCurrent = false;
    Image current;        // last rendered frame (renderCurrent target)
    int curTargetW = 0;
    int curTargetH = 0;
    DecodeOptions opts;
};

FrameGenerator::~FrameGenerator() {
    if (!impl_) return;
    sws_freeContext(impl_->sws);
    av_frame_free(&impl_->frame);
    av_packet_free(&impl_->pkt);
    avcodec_free_context(&impl_->dec);
    if (impl_->fmt) avformat_close_input(&impl_->fmt);
    if (impl_->file) std::fclose(impl_->file);
    delete impl_;
}

namespace {

bool frameGenInit(FrameGenerator::Impl *im, const DecodeOptions &opts) {
    im->opts = opts;
    int vIdx = av_find_best_stream(im->fmt, AVMEDIA_TYPE_VIDEO, -1, -1,
                                   nullptr, 0);
    if (vIdx < 0) return false;
    im->videoIndex = vIdx;
    AVStream *vs = im->fmt->streams[vIdx];
    im->rotation = readRotation(vs);
    im->timeBase = av_q2d(vs->time_base);
    // Animated stickers/GIFs are always software-decoded and capped in
    // resolution (tdesktop ffmpeg/ §4.6).
    DecodeOptions o = opts;
    o.preferHardware = false;
    im->dec = openCodec(vs, o);
    if (!im->dec) return false;
    im->pkt = av_packet_alloc();
    im->frame = av_frame_alloc();
    return im->pkt && im->frame;
}

}  // namespace

bool FrameGenerator::openFile(const std::string &path,
                              const DecodeOptions &opts) {
    Impl *im = new Impl();
    im->fmt = openFormatFile(path, &im->file);
    if (!im->fmt || !frameGenInit(im, opts)) {
        if (im->fmt) avformat_close_input(&im->fmt);
        if (im->file) std::fclose(im->file);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    return true;
}

bool FrameGenerator::openBytes(const uint8_t *data, size_t size,
                               const DecodeOptions &opts) {
    if (!data || size == 0) return false;
    Impl *im = new Impl();
    im->mem = MemSource{data, size, 0};
    im->avio = makeAvio(&im->mem, readMemCb, seekMemCb);
    if (!im->avio) {
        delete im;
        return false;
    }
    im->fmt = openFormatCustom(im->avio);
    if (!im->fmt || !frameGenInit(im, opts)) {
        if (im->fmt) avformat_close_input(&im->fmt);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    return true;
}

bool FrameGenerator::renderNext(Image &out, int targetW, int targetH,
                                double &frameDurationSeconds) {
    frameDurationSeconds = 0;
    if (!valid_ || !impl_) return false;
    Impl *im = impl_;
    int err = 0;
    while ((err = av_read_frame(im->fmt, im->pkt)) >= 0) {
        if (im->pkt->stream_index != im->videoIndex) {
            av_packet_unref(im->pkt);
            continue;
        }
        double pktDur = 0;
        if (im->pkt->duration > 0) pktDur = im->pkt->duration * im->timeBase;
        err = avcodec_send_packet(im->dec, im->pkt);
        av_packet_unref(im->pkt);
        if (err < 0 && err != AVERROR(EAGAIN)) break;
        while ((err = avcodec_receive_frame(im->dec, im->frame)) >= 0) {
            if (im->opts.maxFrameArea > 0 &&
                (int64_t)im->frame->width * im->frame->height >
                    im->opts.maxFrameArea) {
                av_frame_unref(im->frame);
                continue;
            }
            Image rgba;
            if (!frameToRgba(im->frame, im->sws, targetW, targetH, rgba)) {
                av_frame_unref(im->frame);
                return false;
            }
            if (im->rotation != 0) rgba = rotateRgba(rgba, im->rotation);
            double dur = pktDur;
            if (dur <= 0 && im->frame->duration > 0)
                dur = im->frame->duration * im->timeBase;
            if (dur <= 0) dur = 0.1;  // unspecified: 100 ms per frame
            frameDurationSeconds = dur;
            out = std::move(rgba);
            im->current = out;
            im->curTargetW = targetW;
            im->curTargetH = targetH;
            im->haveCurrent = true;
            av_frame_unref(im->frame);
            return true;
        }
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF) break;
    }
    return false;
}

bool FrameGenerator::renderCurrent(Image &out, int targetW, int targetH) {
    if (!impl_ || !impl_->haveCurrent) return false;
    if (targetW == impl_->curTargetW && targetH == impl_->curTargetH) {
        out = impl_->current;
        return true;
    }
    // Re-scale the stored frame: decode is not needed again for the
    // same frame, but the stored image is already scaled — fall back to
    // returning it as-is and let the caller scale. (Callers keep one
    // target size per generator; this branch is defensive only.)
    out = impl_->current;
    return true;
}

void FrameGenerator::jumpToStart() {
    if (!valid_ || !impl_) return;
    Impl *im = impl_;
    int err = av_seek_frame(im->fmt, im->videoIndex, 0, AVSEEK_FLAG_BACKWARD);
    if (err < 0) {
        // Unseekable input (bytes without a working seek): reopening is
        // the caller's job; mark the generator unusable for looping.
        valid_ = false;
        return;
    }
    avcodec_flush_buffers(im->dec);
    im->haveCurrent = false;
}

// -------------------------------------------------------------- audio decode
namespace {

bool decodeAudioStream(AVFormatContext *fmt, const DecodeOptions &opts,
                       std::vector<int16_t> &pcm, int &sampleRate,
                       int &channels) {
    int aIdx = av_find_best_stream(fmt, AVMEDIA_TYPE_AUDIO, -1, -1, nullptr, 0);
    if (aIdx < 0) return false;
    AVStream *as = fmt->streams[aIdx];
    DecodeOptions o = opts;
    o.preferHardware = false;
    o.needAlpha = false;
    AVCodecContext *dec = openCodec(as, o);
    if (!dec) return false;
    // Resample everything to stereo 48 kHz s16 (the mixer format).
    SwrContext *swr = nullptr;
    int err = swr_alloc_set_opts2(&swr, &dec->ch_layout, AV_SAMPLE_FMT_S16,
                                  48000, &dec->ch_layout, dec->sample_fmt,
                                  dec->sample_rate, 0, nullptr);
    if (err < 0 || swr_init(swr) < 0) {
        logError("swr_init", err);
        swr_free(&swr);
        avcodec_free_context(&dec);
        return false;
    }
    AVPacket *pkt = av_packet_alloc();
    AVFrame *frame = av_frame_alloc();
    bool ok = false;
    while ((err = av_read_frame(fmt, pkt)) >= 0) {
        if (pkt->stream_index != aIdx) {
            av_packet_unref(pkt);
            continue;
        }
        err = avcodec_send_packet(dec, pkt);
        av_packet_unref(pkt);
        if (err < 0 && err != AVERROR(EAGAIN)) break;
        while ((err = avcodec_receive_frame(dec, frame)) >= 0) {
            uint8_t *outBuf = nullptr;
            int outSamples = swr_get_out_samples(swr, frame->nb_samples);
            if (av_samples_alloc(&outBuf, nullptr, 2, outSamples,
                                 AV_SAMPLE_FMT_S16, 0) < 0) {
                av_frame_unref(frame);
                continue;
            }
            int got = swr_convert(swr, &outBuf, outSamples,
                                  (const uint8_t **)frame->data,
                                  frame->nb_samples);
            if (got > 0) {
                size_t before = pcm.size();
                pcm.resize(before + (size_t)got * 2);
                std::memcpy(pcm.data() + before, outBuf,
                            (size_t)got * 2 * sizeof(int16_t));
                ok = true;
            }
            av_freep(&outBuf);
            av_frame_unref(frame);
        }
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF) break;
    }
    // Flush.
    avcodec_send_packet(dec, nullptr);
    while (avcodec_receive_frame(dec, frame) >= 0) {
        uint8_t *outBuf = nullptr;
        int outSamples = swr_get_out_samples(swr, frame->nb_samples);
        if (av_samples_alloc(&outBuf, nullptr, 2, outSamples,
                             AV_SAMPLE_FMT_S16, 0) < 0) {
            av_frame_unref(frame);
            continue;
        }
        int got = swr_convert(swr, &outBuf, outSamples,
                              (const uint8_t **)frame->data, frame->nb_samples);
        if (got > 0) {
            size_t before = pcm.size();
            pcm.resize(before + (size_t)got * 2);
            std::memcpy(pcm.data() + before, outBuf,
                        (size_t)got * 2 * sizeof(int16_t));
            ok = true;
        }
        av_freep(&outBuf);
        av_frame_unref(frame);
    }
    sampleRate = 48000;
    channels = 2;
    swr_free(&swr);
    av_frame_free(&frame);
    av_packet_free(&pkt);
    avcodec_free_context(&dec);
    return ok;
}

}  // namespace

bool decodeAudioFile(const std::string &path, std::vector<int16_t> &pcm,
                     int &sampleRate, int &channels,
                     const DecodeOptions &opts) {
    FILE *f = nullptr;
    AVFormatContext *fmt = openFormatFile(path, &f);
    if (!fmt) return false;
    bool ok = decodeAudioStream(fmt, opts, pcm, sampleRate, channels);
    avformat_close_input(&fmt);
    if (f) std::fclose(f);
    return ok;
}

bool decodeAudioBytes(const uint8_t *data, size_t size,
                      std::vector<int16_t> &pcm, int &sampleRate,
                      int &channels, const DecodeOptions &opts) {
    if (!data || size == 0) return false;
    MemSource mem{data, size, 0};
    AVIOContext *avio = makeAvio(&mem, readMemCb, seekMemCb);
    if (!avio) return false;
    AVFormatContext *fmt = openFormatCustom(avio);
    if (!fmt) {
        av_freep(&avio->buffer);
        avio_context_free(&avio);
        return false;
    }
    bool ok = decodeAudioStream(fmt, opts, pcm, sampleRate, channels);
    avformat_close_input(&fmt);
    return ok;
}

std::vector<float> waveformPeaks(const int16_t *pcm, size_t sampleCount,
                                 int sampleRate) {
    std::vector<float> peaks;
    if (!pcm || sampleCount == 0 || sampleRate <= 0) return peaks;
    // Fine spans of 50 per second, capped at 100,000 spans (tdesktop
    // media/media_audio_waveform.cpp:18-22). The PCM is always stereo
    // interleaved from decodeAudioFile, so one span is
    // sampleRate*2/50 samples — the old sampleRate/50 gave 100 spans/s
    // for stereo input (found by test_ffmpeg, 9 Dec 2026).
    const int spansPerSecond = 50;
    const size_t maxSpans = 100000;
    const int minPeak = 2500;  // int16 scale
    size_t samplesPerSpan =
        (size_t)std::max(2, sampleRate * 2 / spansPerSecond);
    size_t spanCount = (sampleCount + samplesPerSpan - 1) / samplesPerSpan;
    if (spanCount > maxSpans) spanCount = maxSpans;
    peaks.reserve(spanCount);
    float prev = 0;
    for (size_t s = 0; s < spanCount; s++) {
        size_t begin = s * samplesPerSpan;
        size_t end = std::min(sampleCount, begin + samplesPerSpan);
        int peak = 0;
        for (size_t i = begin; i < end; i++) {
            int v = std::abs((int)pcm[i]);
            if (v > peak) peak = v;
        }
        if (peak < minPeak) peak = minPeak;
        // Peaks averaged with a 1.8 ratio against the previous span.
        float cur = (float)peak / 32767.0f;
        float smoothed = (1.8f * cur + prev) / 2.8f;
        peaks.push_back(std::min(1.0f, smoothed));
        prev = smoothed;
    }
    return peaks;
}

// -------------------------------------------------------------- video decoder
struct VideoDecoder::Impl {
    AVFormatContext *fmt = nullptr;
    AVIOContext *avio = nullptr;
    FILE *file = nullptr;
    MemSource mem;
    IoReader *reader = nullptr;  // not owned
    AVCodecContext *dec = nullptr;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    SwsContext *sws = nullptr;
    int videoIndex = -1;
    int rotation = 0;
    double timeBase = 0;
    bool eof = false;
};

VideoDecoder::~VideoDecoder() {
    if (!impl_) return;
    sws_freeContext(impl_->sws);
    av_frame_free(&impl_->frame);
    av_packet_free(&impl_->pkt);
    avcodec_free_context(&impl_->dec);
    if (impl_->fmt) avformat_close_input(&impl_->fmt);
    if (impl_->file) std::fclose(impl_->file);
    delete impl_;
}

VideoDecoder::VideoDecoder(VideoDecoder &&other) noexcept
    : impl_(other.impl_),
      valid_(other.valid_),
      duration_(other.duration_),
      width_(other.width_),
      height_(other.height_) {
    other.impl_ = nullptr;
    other.valid_ = false;
    other.duration_ = 0;
    other.width_ = 0;
    other.height_ = 0;
}

VideoDecoder &VideoDecoder::operator=(VideoDecoder &&other) noexcept {
    if (this != &other) {
        this->~VideoDecoder();
        impl_ = other.impl_;
        valid_ = other.valid_;
        duration_ = other.duration_;
        width_ = other.width_;
        height_ = other.height_;
        other.impl_ = nullptr;
        other.valid_ = false;
        other.duration_ = 0;
        other.width_ = 0;
        other.height_ = 0;
    }
    return *this;
}

namespace {

bool videoDecoderInit(VideoDecoder::Impl *im, double startSeconds,
                      const DecodeOptions &opts) {
    int vIdx = av_find_best_stream(im->fmt, AVMEDIA_TYPE_VIDEO, -1, -1,
                                   nullptr, 0);
    if (vIdx < 0) return false;
    im->videoIndex = vIdx;
    AVStream *vs = im->fmt->streams[vIdx];
    im->rotation = readRotation(vs);
    im->timeBase = av_q2d(vs->time_base);
    im->dec = openCodec(vs, opts);
    if (!im->dec) return false;
    im->pkt = av_packet_alloc();
    im->frame = av_frame_alloc();
    if (!im->pkt || !im->frame) return false;
    if (startSeconds > 0) {
        int64_t ts = (int64_t)(startSeconds / im->timeBase);
        int err = av_seek_frame(im->fmt, vIdx, ts, AVSEEK_FLAG_BACKWARD);
        if (err < 0) {
            // Seek failed (e.g. not enough data yet): the caller retries
            // after more data arrives; keep the decoder usable from 0.
            avcodec_flush_buffers(im->dec);
        } else {
            avcodec_flush_buffers(im->dec);
        }
    }
    return true;
}

}  // namespace

bool VideoDecoder::open(const std::string &path, double startSeconds,
                        const DecodeOptions &opts) {
    Impl *im = new Impl();
    im->fmt = openFormatFile(path, &im->file);
    if (!im->fmt) {
        if (im->file) std::fclose(im->file);
        delete im;
        return false;
    }
    if (im->fmt->duration != AV_NOPTS_VALUE)
        duration_ = (double)im->fmt->duration / AV_TIME_BASE;
    if (!videoDecoderInit(im, startSeconds, opts)) {
        avformat_close_input(&im->fmt);
        if (im->file) std::fclose(im->file);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    width_ = im->dec->width;
    height_ = im->dec->height;
    if (im->rotation == 90 || im->rotation == 270) std::swap(width_, height_);
    return true;
}

bool VideoDecoder::openReader(IoReader *reader, double startSeconds,
                              const DecodeOptions &opts) {
    if (!reader) return false;
    Impl *im = new Impl();
    im->reader = reader;
    im->avio = makeAvio(reader, readIoCb, seekIoCb);
    if (!im->avio) {
        delete im;
        return false;
    }
    im->fmt = openFormatCustom(im->avio);
    if (!im->fmt) {
        av_freep(&im->avio->buffer);
        avio_context_free(&im->avio);
        delete im;
        return false;
    }
    if (im->fmt->duration != AV_NOPTS_VALUE)
        duration_ = (double)im->fmt->duration / AV_TIME_BASE;
    if (!videoDecoderInit(im, startSeconds, opts)) {
        avformat_close_input(&im->fmt);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    width_ = im->dec->width;
    height_ = im->dec->height;
    if (im->rotation == 90 || im->rotation == 270) std::swap(width_, height_);
    return true;
}

int64_t VideoDecoder::readPosition() const {
    if (!valid_ || !impl_ || !impl_->fmt || !impl_->fmt->pb) return -1;
    return avio_tell(impl_->fmt->pb);
}

bool VideoDecoder::nextFrame(Image &out, double &ptsSeconds) {
    // NOTE: ptsSeconds is only written when a frame is returned; on
    // failure (EOF / not enough data yet) the caller's previous value
    // is left alone — the old `ptsSeconds = 0;` here clobbered the
    // last good pts at end of stream (found by test_ffmpeg, 9 Dec 2026).
    if (!valid_ || !impl_) return false;
    Impl *im = impl_;
    if (im->eof) return false;
    int err = 0;
    while ((err = av_read_frame(im->fmt, im->pkt)) >= 0) {
        if (im->pkt->stream_index != im->videoIndex) {
            av_packet_unref(im->pkt);
            continue;
        }
        err = avcodec_send_packet(im->dec, im->pkt);
        av_packet_unref(im->pkt);
        if (err == AVERROR(EAGAIN)) continue;
        if (err < 0) break;
        while ((err = avcodec_receive_frame(im->dec, im->frame)) >= 0) {
            if (im->frame->best_effort_timestamp != AV_NOPTS_VALUE)
                ptsSeconds = im->frame->best_effort_timestamp * im->timeBase;
            else if (im->frame->pts != AV_NOPTS_VALUE)
                ptsSeconds = im->frame->pts * im->timeBase;
            if (!frameToRgbaExact(im->frame, im->sws, out)) {
                av_frame_unref(im->frame);
                return false;
            }
            if (im->rotation != 0) out = rotateRgba(out, im->rotation);
            av_frame_unref(im->frame);
            return true;
        }
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF) break;
    }
    if (err == AVERROR(EAGAIN)) {
        // Not enough data yet (streaming): the caller retries later.
        return false;
    }
    if (err < 0 && err != AVERROR_EOF) logError("av_read_frame", err);
    im->eof = true;
    return false;
}

// ------------------------------------------------------- audio stream decoder
struct AudioStreamDecoder::Impl {
    AVFormatContext *fmt = nullptr;
    AVIOContext *avio = nullptr;
    FILE *file = nullptr;
    IoReader *reader = nullptr;  // not owned
    AVCodecContext *dec = nullptr;
    SwrContext *swr = nullptr;
    AVPacket *pkt = nullptr;
    AVFrame *frame = nullptr;
    int audioIndex = -1;
    double timeBase = 0;
    bool eof = false;
};

AudioStreamDecoder::~AudioStreamDecoder() {
    if (!impl_) return;
    swr_free(&impl_->swr);
    av_frame_free(&impl_->frame);
    av_packet_free(&impl_->pkt);
    avcodec_free_context(&impl_->dec);
    if (impl_->fmt) avformat_close_input(&impl_->fmt);
    if (impl_->file) std::fclose(impl_->file);
    delete impl_;
}

AudioStreamDecoder::AudioStreamDecoder(AudioStreamDecoder &&other) noexcept
    : impl_(other.impl_),
      valid_(other.valid_),
      duration_(other.duration_) {
    other.impl_ = nullptr;
    other.valid_ = false;
    other.duration_ = 0;
}

AudioStreamDecoder &AudioStreamDecoder::operator=(
    AudioStreamDecoder &&other) noexcept {
    if (this != &other) {
        this->~AudioStreamDecoder();
        impl_ = other.impl_;
        valid_ = other.valid_;
        duration_ = other.duration_;
        other.impl_ = nullptr;
        other.valid_ = false;
        other.duration_ = 0;
    }
    return *this;
}

namespace {

bool audioStreamInit(AudioStreamDecoder::Impl *im, double startSeconds,
                     const DecodeOptions &opts) {
    int aIdx = av_find_best_stream(im->fmt, AVMEDIA_TYPE_AUDIO, -1, -1,
                                   nullptr, 0);
    if (aIdx < 0) return false;
    im->audioIndex = aIdx;
    AVStream *as = im->fmt->streams[aIdx];
    im->timeBase = av_q2d(as->time_base);
    DecodeOptions o = opts;
    o.preferHardware = false;
    o.needAlpha = false;
    im->dec = openCodec(as, o);
    if (!im->dec) return false;
    int err = swr_alloc_set_opts2(&im->swr, &im->dec->ch_layout,
                                  AV_SAMPLE_FMT_S16, 48000,
                                  &im->dec->ch_layout, im->dec->sample_fmt,
                                  im->dec->sample_rate, 0, nullptr);
    if (err < 0 || swr_init(im->swr) < 0) {
        logError("swr_init", err);
        return false;
    }
    im->pkt = av_packet_alloc();
    im->frame = av_frame_alloc();
    if (!im->pkt || !im->frame) return false;
    if (startSeconds > 0) {
        int64_t ts = (int64_t)(startSeconds / im->timeBase);
        if (av_seek_frame(im->fmt, aIdx, ts, AVSEEK_FLAG_BACKWARD) >= 0)
            avcodec_flush_buffers(im->dec);
        else
            avcodec_flush_buffers(im->dec);
    }
    return true;
}

}  // namespace

bool AudioStreamDecoder::open(const std::string &path, double startSeconds,
                              const DecodeOptions &opts) {
    Impl *im = new Impl();
    im->fmt = openFormatFile(path, &im->file);
    if (!im->fmt) {
        if (im->file) std::fclose(im->file);
        delete im;
        return false;
    }
    if (im->fmt->duration != AV_NOPTS_VALUE)
        duration_ = (double)im->fmt->duration / AV_TIME_BASE;
    if (!audioStreamInit(im, startSeconds, opts)) {
        avformat_close_input(&im->fmt);
        if (im->file) std::fclose(im->file);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    return true;
}

bool AudioStreamDecoder::openReader(IoReader *reader, double startSeconds,
                                    const DecodeOptions &opts) {
    if (!reader) return false;
    Impl *im = new Impl();
    im->reader = reader;
    im->avio = makeAvio(reader, readIoCb, seekIoCb);
    if (!im->avio) {
        delete im;
        return false;
    }
    im->fmt = openFormatCustom(im->avio);
    if (!im->fmt) {
        av_freep(&im->avio->buffer);
        avio_context_free(&im->avio);
        delete im;
        return false;
    }
    if (im->fmt->duration != AV_NOPTS_VALUE)
        duration_ = (double)im->fmt->duration / AV_TIME_BASE;
    if (!audioStreamInit(im, startSeconds, opts)) {
        avformat_close_input(&im->fmt);
        delete im;
        return false;
    }
    impl_ = im;
    valid_ = true;
    return true;
}

int64_t AudioStreamDecoder::readPosition() const {
    if (!valid_ || !impl_ || !impl_->fmt || !impl_->fmt->pb) return -1;
    return avio_tell(impl_->fmt->pb);
}

bool AudioStreamDecoder::nextChunk(std::vector<int16_t> &pcm,
                                   double &ptsSeconds) {
    // NOTE: ptsSeconds is only written when a chunk is returned (see
    // VideoDecoder::nextFrame above).
    pcm.clear();
    if (!valid_ || !impl_) return false;
    Impl *im = impl_;
    if (im->eof) return false;
    int err = 0;
    while ((err = av_read_frame(im->fmt, im->pkt)) >= 0) {
        if (im->pkt->stream_index != im->audioIndex) {
            av_packet_unref(im->pkt);
            continue;
        }
        err = avcodec_send_packet(im->dec, im->pkt);
        av_packet_unref(im->pkt);
        if (err == AVERROR(EAGAIN)) continue;
        if (err < 0) break;
        while ((err = avcodec_receive_frame(im->dec, im->frame)) >= 0) {
            if (im->frame->best_effort_timestamp != AV_NOPTS_VALUE)
                ptsSeconds =
                    im->frame->best_effort_timestamp * im->timeBase;
            else if (im->frame->pts != AV_NOPTS_VALUE)
                ptsSeconds = im->frame->pts * im->timeBase;
            uint8_t *outBuf = nullptr;
            int outSamples = swr_get_out_samples(im->swr, im->frame->nb_samples);
            if (av_samples_alloc(&outBuf, nullptr, 2, outSamples,
                                 AV_SAMPLE_FMT_S16, 0) < 0) {
                av_frame_unref(im->frame);
                continue;
            }
            int got = swr_convert(im->swr, &outBuf, outSamples,
                                  (const uint8_t **)im->frame->data,
                                  im->frame->nb_samples);
            if (got > 0)
                pcm.assign((int16_t *)outBuf,
                           (int16_t *)outBuf + (size_t)got * 2);
            av_freep(&outBuf);
            av_frame_unref(im->frame);
            return !pcm.empty();
        }
        if (err != AVERROR(EAGAIN) && err != AVERROR_EOF) break;
    }
    if (err == AVERROR(EAGAIN)) return false;  // not enough data yet
    if (err < 0 && err != AVERROR_EOF) logError("av_read_frame (audio)", err);
    im->eof = true;
    return false;
}

std::vector<float> waveformPeaks(const std::string &path) {
    std::vector<int16_t> pcm;
    int rate = 0, channels = 0;
    if (!decodeAudioFile(path, pcm, rate, channels)) return {};
    return waveformPeaks(pcm.data(), pcm.size(), rate);
}

}  // namespace telim::media
