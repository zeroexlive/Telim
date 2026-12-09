// Telim — audio engine implementation.
//
// Fresh code. Decodes through the FFmpeg wrapper, outputs through
// PulseAudio (libpulse-simple). See audio.h for the design and the
// honest limits (speed shifts pitch; no TDLib listen-report call).

#include "audio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

#include "ffmpeg_util.h"

#ifdef __has_include
#if __has_include(<pulse/simple.h>)
#define TELIM_HAVE_PULSE 1
#include <pulse/error.h>
#include <pulse/simple.h>
#endif
#endif

namespace telim::media {
namespace {

constexpr int kSampleRate = 48000;
constexpr int kChannels = 2;
// One write quantum: 4096 frames ≈ 85 ms at 48 kHz.
constexpr size_t kWriteFrames = 4096;

double clampSpeed(double s) { return std::max(0.5, std::min(2.5, s)); }

}  // namespace

std::vector<int16_t> resamplePcm(const int16_t *pcm, size_t frames,
                                 double ratio) {
    std::vector<int16_t> out;
    if (!pcm || frames == 0 || ratio <= 0) return out;
    if (ratio == 1.0) {
        out.assign(pcm, pcm + frames * 2);
        return out;
    }
    size_t outFrames = (size_t)((double)frames * ratio);
    out.resize(outFrames * 2);
    for (size_t i = 0; i < outFrames; i++) {
        double src = (double)i / ratio;
        size_t i0 = (size_t)src;
        if (i0 + 1 >= frames) i0 = frames >= 2 ? frames - 2 : 0;
        double frac = src - (double)i0;
        for (int c = 0; c < 2; c++) {
            double a = pcm[i0 * 2 + c];
            double b = pcm[(i0 + 1) * 2 + c];
            double v = a + (b - a) * frac;
            out[i * 2 + c] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
        }
    }
    return out;
}

struct AudioEngine::Slot {
    TrackState state = TrackState::Stopped;
    TrackInfo info;
    std::vector<int16_t> pcm;  // whole decoded track (file playback)
    size_t playPosFrames = 0;
    double speed = 1.0;
    bool streaming = false;
    std::deque<std::pair<std::vector<int16_t>, double>> chunks;  // (pcm, pts)
    double streamPts = 0;      // pts of the last written chunk end
    double streamStartPts = 0;
    int64_t listenedMs = 0;
    bool ended = false;
    double lastWriteSeconds = 0;
};

AudioEngine::AudioEngine() {
    song_ = new Slot();
    voice_ = new Slot();
}

AudioEngine::~AudioEngine() {
    shutdown();
    delete song_;
    delete voice_;
}

namespace {

std::mutex g_mutex;
std::condition_variable g_cv;
std::thread g_thread;
bool g_stopThread = false;

}  // namespace

bool AudioEngine::init() {
    if (initialised_) return true;
    initialised_ = true;
    return true;
}

void AudioEngine::shutdown() {
    if (!g_thread.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_stopThread = true;
    }
    g_cv.notify_all();
    g_thread.join();
}

AudioEngine::Slot &AudioEngine::slot(AudioSlot s) {
    return s == AudioSlot::Song ? *song_ : *voice_;
}

const AudioEngine::Slot &AudioEngine::slot(AudioSlot s) const {
    return s == AudioSlot::Song ? *song_ : *voice_;
}

void AudioEngine::applySpeedVolume(std::vector<int16_t> &pcm, double speed) {
    if (speed != 1.0)
        pcm = resamplePcm(pcm.data(), pcm.size() / 2, 1.0 / speed);
}

void AudioEngine::writePcm(const int16_t *pcm, size_t frames) {
#ifdef TELIM_HAVE_PULSE
    // The PulseAudio handle lives on the playback thread (set by
    // playbackThread); this helper is only called from there.
    pa_simple *pa = static_cast<pa_simple *>(paHandle_);
    if (pa) {
        float v = 0;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            v = volume_;
        }
        std::vector<int16_t> scaled(pcm, pcm + frames * 2);
        if (v != 1.0f) {
            for (int16_t &s : scaled) {
                float f = (float)s * v;
                s = (int16_t)std::max(-32768.0f, std::min(32767.0f, f));
            }
        }
        int err = 0;
        if (pa_simple_write(pa, scaled.data(),
                            scaled.size() * sizeof(int16_t), &err) < 0) {
            char buf[256] = {};
            pa_strerror(err);
            std::fprintf(stderr, "[telim audio] pa_simple_write: %s\n", buf);
            outputAvailable_ = false;
        }
        return;
    }
#endif
    // Silent mode (no output): pace the clock in real time.
    (void)pcm;
    std::this_thread::sleep_for(
        std::chrono::duration<double>((double)frames / kSampleRate));
}

void AudioEngine::playbackThread() {
#ifdef TELIM_HAVE_PULSE
    pa_sample_spec ss{};
    ss.format = PA_SAMPLE_S16LE;
    ss.rate = kSampleRate;
    ss.channels = kChannels;
    int err = 0;
    pa_simple *pa = pa_simple_new(nullptr, "Telim", PA_STREAM_PLAYBACK,
                                  nullptr, "Telim playback", &ss, nullptr,
                                  nullptr, &err);
    if (!pa) {
        char buf[256] = {};
        pa_strerror(err);
        std::fprintf(stderr,
                     "[telim audio] no PulseAudio server (%s) — silent mode\n",
                     buf);
        outputAvailable_ = false;
    } else {
        outputAvailable_ = true;
    }
    paHandle_ = pa;
#else
    outputAvailable_ = false;
    pa_simple *pa = nullptr;
#endif
    for (;;) {
        Slot *active = nullptr;
        {
            std::unique_lock<std::mutex> lock(g_mutex);
            if (g_stopThread) break;
            // Voice preempts song.
            if (voice_->state == TrackState::Playing ||
                voice_->state == TrackState::Resuming)
                active = voice_;
            else if (song_->state == TrackState::Playing ||
                     song_->state == TrackState::Resuming)
                active = song_;
            if (!active) {
                g_cv.wait_for(lock, std::chrono::milliseconds(20));
                continue;
            }
        }
        // Pull the next quantum (under the lock, then write unlocked).
        std::vector<int16_t> chunk;
        size_t frames = 0;
        bool atEnd = false;
        bool isStream = false;
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            if (active->state != TrackState::Playing &&
                active->state != TrackState::Resuming)
                continue;
            if (active->streaming) {
                isStream = true;
                if (active->chunks.empty()) {
                    // Underrun: write silence to keep the clock moving.
                    chunk.assign(kWriteFrames * 2, 0);
                    frames = kWriteFrames;
                } else {
                    auto front = std::move(active->chunks.front());
                    active->chunks.pop_front();
                    // Drop chunks older than the clock by > 0.25 s.
                    if (!active->chunks.empty() &&
                        front.second + 0.05 < active->streamPts - 0.25) {
                        continue;
                    }
                    chunk = std::move(front.first);
                    frames = chunk.size() / 2;
                    active->streamPts =
                        front.second + (double)frames / kSampleRate;
                }
            } else {
                size_t total = active->pcm.size() / 2;
                if (active->playPosFrames >= total) {
                    atEnd = true;
                } else {
                    frames = std::min(kWriteFrames,
                                      total - active->playPosFrames);
                    chunk.assign(
                        active->pcm.begin() +
                            (long)(active->playPosFrames * 2),
                        active->pcm.begin() +
                            (long)((active->playPosFrames + frames) * 2));
                }
            }
        }
        if (atEnd) {
            std::lock_guard<std::mutex> lock(g_mutex);
            active->state = TrackState::StoppedAtEnd;
            active->ended = true;
            if (active == voice_ && songPausedByVoice_) {
                songPausedByVoice_ = false;
                song_->state = TrackState::Playing;
                song_->playPosFrames =
                    (size_t)(savedSongPosition_ * kSampleRate);
                g_cv.notify_all();
            }
            continue;
        }
        if (frames == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        // Speed is baked into file playback at play time; streamed
        // chunks are resampled per chunk here.
        if (isStream && active->speed != 1.0) {
            chunk = resamplePcm(chunk.data(), frames, 1.0 / active->speed);
            frames = chunk.size() / 2;
        }
        writePcm(chunk.data(), frames);
        {
            std::lock_guard<std::mutex> lock(g_mutex);
            // The slot may have been paused or stopped while this
            // chunk was being written: do not advance the position
            // then, so the position stays frozen while paused (the
            // chunk replays on resume).
            if (active->state == TrackState::Playing ||
                active->state == TrackState::Resuming) {
                if (!active->streaming) active->playPosFrames += frames;
                active->listenedMs +=
                    (int64_t)((double)frames / kSampleRate * 1000.0);
            }
        }
    }
#ifdef TELIM_HAVE_PULSE
    if (pa) {
        pa_simple_drain(pa, nullptr);
        pa_simple_free(pa);
        paHandle_ = nullptr;
    }
#endif
}

bool AudioEngine::playFile(AudioSlot s, const std::string &path,
                           const TrackInfo &info, double startSeconds) {
    std::vector<int16_t> pcm;
    int rate = 0, channels = 0;
    if (!decodeAudioFile(path, pcm, rate, channels)) return false;
    return playPcm(s, std::move(pcm), info, startSeconds);
}

bool AudioEngine::playPcm(AudioSlot s, std::vector<int16_t> pcm,
                          const TrackInfo &info, double startSeconds) {
    if (!initialised_) init();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        Slot &sl = slot(s);
        if (s == AudioSlot::Voice &&
            song_->state == TrackState::Playing) {
            savedSongPosition_ = (double)song_->playPosFrames / kSampleRate;
            song_->state = TrackState::Paused;
            songPausedByVoice_ = true;
        }
        applySpeedVolume(pcm, sl.speed);
        sl.pcm = std::move(pcm);
        sl.streaming = false;
        sl.chunks.clear();
        sl.info = info;
        sl.info.duration = (double)sl.pcm.size() / 2 / kSampleRate;
        sl.playPosFrames =
            (size_t)std::max(0.0, std::min(sl.info.duration, startSeconds)) *
            kSampleRate;
        sl.listenedMs = 0;
        sl.ended = false;
        sl.state = TrackState::Playing;
        if (!g_thread.joinable()) {
            g_stopThread = false;
            g_thread = std::thread([this] { playbackThread(); });
        }
    }
    g_cv.notify_all();
    return true;
}

void AudioEngine::feedChunk(AudioSlot s, const std::vector<int16_t> &pcm,
                            double pts) {
    if (!initialised_) init();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        Slot &sl = slot(s);
        if (sl.state != TrackState::Playing &&
            sl.state != TrackState::Resuming) {
            // First chunk starts the stream.
            sl.streaming = true;
            sl.state = TrackState::Playing;
            sl.streamPts = pts;
            sl.streamStartPts = pts;
            if (!g_thread.joinable()) {
                g_stopThread = false;
                g_thread = std::thread([this] { playbackThread(); });
            }
        }
        if (sl.streaming) {
            if (pts + 0.05 < sl.streamPts - 0.25) return;  // too old
            sl.chunks.push_back({pcm, pts});
        }
    }
    g_cv.notify_all();
}

double AudioEngine::streamPosition(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return slot(s).streamPts;
}

void AudioEngine::stop(AudioSlot s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    sl.state = TrackState::Stopped;
    sl.pcm.clear();
    sl.chunks.clear();
    sl.playPosFrames = 0;
    sl.streamPts = 0;
    if (s == AudioSlot::Voice && songPausedByVoice_) {
        songPausedByVoice_ = false;
        song_->state = TrackState::Playing;
        song_->playPosFrames = (size_t)(savedSongPosition_ * kSampleRate);
    }
    g_cv.notify_all();
}

void AudioEngine::stopAll() {
    stop(AudioSlot::Song);
    stop(AudioSlot::Voice);
}

void AudioEngine::pause(AudioSlot s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    if (sl.state == TrackState::Playing) sl.state = TrackState::Paused;
    g_cv.notify_all();
}

void AudioEngine::resume(AudioSlot s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    if (sl.state == TrackState::Paused) sl.state = TrackState::Playing;
    g_cv.notify_all();
}

void AudioEngine::togglePlay(AudioSlot s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    if (sl.state == TrackState::Playing) sl.state = TrackState::Paused;
    else if (sl.state == TrackState::Paused) sl.state = TrackState::Playing;
    g_cv.notify_all();
}

void AudioEngine::seek(AudioSlot s, double seconds) {
    // Songs only (tdesktop: voice/round seeking is not supported).
    if (s != AudioSlot::Song) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    if (sl.streaming) return;
    double dur = (double)sl.pcm.size() / 2 / kSampleRate;
    seconds = std::max(0.0, std::min(dur, seconds));
    sl.playPosFrames = (size_t)(seconds * kSampleRate);
    g_cv.notify_all();
}

void AudioEngine::setVolume(float volume) {
    volume_ = std::max(0.0f, std::min(1.0f, volume));
}

void AudioEngine::setSpeed(AudioSlot s, double speed) {
    std::lock_guard<std::mutex> lock(g_mutex);
    slot(s).speed = clampSpeed(speed);
}

double AudioEngine::speed(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return slot(s).speed;
}

TrackState AudioEngine::state(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return slot(s).state;
}

double AudioEngine::position(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    const Slot &sl = slot(s);
    if (sl.streaming) return sl.streamPts;
    return (double)sl.playPosFrames / kSampleRate;
}

double AudioEngine::duration(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    const Slot &sl = slot(s);
    if (sl.streaming) return sl.info.duration;
    return (double)sl.pcm.size() / 2 / kSampleRate;
}

const TrackInfo &AudioEngine::track(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return slot(s).info;
}

bool AudioEngine::takeEnded(AudioSlot s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    Slot &sl = slot(s);
    bool e = sl.ended;
    sl.ended = false;
    return e;
}

int64_t AudioEngine::listenedMs(AudioSlot s) const {
    std::lock_guard<std::mutex> lock(g_mutex);
    return slot(s).listenedMs;
}

}  // namespace telim::media
