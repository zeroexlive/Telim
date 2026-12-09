// Telim — audio engine.
//
// Behaviour reference: tdesktop `media/audio/` + `media/player/`
// (review note `~/workspace/analysis/tdesktop-review/media.md` §4.1).
// Fresh code — the engine decodes through the FFmpeg wrapper
// (ffmpeg_util.h) and outputs through PulseAudio (libpulse-simple) on
// Linux. CUI has no audio output, so the platform layer lives here.
//
// Track states mirror tdesktop media/audio/media_audio.h:74:
//   Stopped, StoppedAtEnd, StoppedAtError, StoppedAtStart, Starting,
//   Playing, Stopping, Pausing, Paused, PausedAtEnd, Resuming.
// Two independent playback slots — Song and Voice (AudioMsgId::Type):
// a voice message takes over the output and the song resumes when the
// voice finishes or stops. Seeking is supported for songs only
// (tdesktop explicitly does not support seeking round-video/voice
// messages; the player bar hides its seek slider for them).
//
// Speed 0.5-2.5x is implemented by resampling (linear interpolation),
// which shifts pitch with speed — tdesktop's exact time-stretch
// algorithm is out of scope for this tranche; the behaviour is
// documented here rather than silently different.
//
// Output availability: when no PulseAudio server is reachable (e.g. a
// headless VM), the engine runs in silent mode — the clock still
// advances in real time and state transitions still work, but no sound
// is produced. `outputAvailable()` reports this; the UI shows it
// honestly instead of pretending to play.
//
// Listen tracking (tdesktop media_player_listen_tracker.cpp: 3-second
// threshold): the engine counts listened milliseconds per track and
// exposes them via listenedMs(). There is NO TDLib function to report
// a listen in 1.8.71 (verified by grep over td_api.tl — no
// setListened*/report* listen call exists), so the server report is a
// TODO(P3/custom) — recorded here and in the README, not silently
// dropped and not faked.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace telim::media {

enum class TrackState {
    Stopped,
    StoppedAtEnd,
    StoppedAtError,
    StoppedAtStart,
    Starting,
    Playing,
    Stopping,
    Pausing,
    Paused,
    PausedAtEnd,
    Resuming,
};

enum class AudioSlot { Song, Voice };

// Repeat/order modes (tdesktop media/media_common.h).
enum class RepeatMode { None, One, All };
enum class OrderMode { Default, Reverse, Shuffle };

// A track the engine can play: a decoded file (playFile) or a live
// stream of chunks (feedChunk, from the streaming player).
struct TrackInfo {
    std::string title;     // track name shown in the player bar
    std::string artist;    // performer / chat title
    double duration = 0;   // seconds; 0 = unknown
    int64_t messageId = 0; // source message, for "jump to message"
    int64_t chatId = 0;
};

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();
    AudioEngine(const AudioEngine &) = delete;
    AudioEngine &operator=(const AudioEngine &) = delete;

    // Open the output (lazily: the first play() opens PulseAudio).
    // Always succeeds — outputAvailable() tells whether sound is real.
    bool init();
    void shutdown();
    bool outputAvailable() const { return outputAvailable_; }

    // Play a whole decoded file from `startSeconds`. Replaces whatever
    // is playing in the same slot. A Voice play pauses the Song slot;
    // when the voice ends, the song resumes at its saved position.
    bool playFile(AudioSlot slot, const std::string &path,
                  const TrackInfo &info, double startSeconds = 0);
    // Play already-decoded PCM (stereo s16 48 kHz) in a slot.
    bool playPcm(AudioSlot slot, std::vector<int16_t> pcm,
                 const TrackInfo &info, double startSeconds = 0);

    // Streamed audio from the video player: chunks arrive with pts.
    // Chunks older than the clock by > 0.25 s are dropped; on underrun
    // the engine writes silence (the clock keeps moving).
    void feedChunk(AudioSlot slot, const std::vector<int16_t> &pcm,
                   double pts);
    // The player reports its clock; the engine's stream position
    // follows the chunks it actually wrote.
    double streamPosition(AudioSlot slot) const;

    void stop(AudioSlot slot);
    void stopAll();
    void pause(AudioSlot slot);
    void resume(AudioSlot slot);
    void togglePlay(AudioSlot slot);
    void seek(AudioSlot slot, double seconds);  // songs only; voice: no-op
    void setVolume(float volume);               // 0..1, saved by caller
    float volume() const { return volume_; }
    void setSpeed(AudioSlot slot, double speed);  // 0.5..2.5
    double speed(AudioSlot slot) const;
    void setRepeat(RepeatMode mode) { repeat_ = mode; }
    RepeatMode repeat() const { return repeat_; }
    void setOrder(OrderMode mode) { order_ = mode; }
    OrderMode order() const { return order_; }

    TrackState state(AudioSlot slot) const;
    double position(AudioSlot slot) const;  // seconds played
    double duration(AudioSlot slot) const;
    const TrackInfo &track(AudioSlot slot) const;
    // True when the slot just reached the end (the player bar uses it
    // to advance the playlist). Cleared on read.
    bool takeEnded(AudioSlot slot);
    // Listened milliseconds for the current track (listen tracking).
    int64_t listenedMs(AudioSlot slot) const;

private:
    struct Slot;
    Slot &slot(AudioSlot s);
    const Slot &slot(AudioSlot s) const;
    void playbackThread();
    void writePcm(const int16_t *pcm, size_t frames);
    void applySpeedVolume(std::vector<int16_t> &pcm, double speed);

    bool initialised_ = false;
    bool outputAvailable_ = false;
    float volume_ = 1.0f;
    RepeatMode repeat_ = RepeatMode::None;
    OrderMode order_ = OrderMode::Default;
    // PulseAudio handle (pa_simple*), owned by the playback thread.
    // Stored as void* so the header stays out of audio.h.
    void *paHandle_ = nullptr;

    Slot *song_ = nullptr;
    Slot *voice_ = nullptr;
    double savedSongPosition_ = 0;
    bool songPausedByVoice_ = false;
};

// Resample stereo s16 48 kHz PCM by a ratio (output/input length).
// Linear interpolation; pitch shifts with the ratio (documented above).
std::vector<int16_t> resamplePcm(const int16_t *pcm, size_t frames,
                                 double ratio);

}  // namespace telim::media
