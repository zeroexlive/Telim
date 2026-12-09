// Telim — MPRIS system media controls (org.mpris.MediaPlayer2).
//
// Implements the MPRIS D-Bus service for the audio engine
// (src/media/audio.h): Play/Pause/PlayPause/Stop, PlaybackStatus,
// Metadata (title/artist from the current track), Volume, Position,
// LoopStatus/Shuffle, Quit/Raise. Wired to the existing AudioEngine
// state — the service never invents a track.
//
// Transport: the D-Bus wire protocol spoken directly over an AF_UNIX
// socket to the session bus. No libdbus dependency: the VM has the
// libdbus-1 runtime but NO dbus dev headers (no dbus-1.pc), and
// declaring the libdbus API by hand would mean guessing the DBusError
// struct layout. The wire code here is self-contained and fully
// testable (see tests/test_completion_b.cpp — build/parse round-trips
// over a socketpair, no daemon needed).
//
// Failure behaviour: when the session bus is unavailable (no
// DBUS_SESSION_BUS_ADDRESS, no bus socket, auth failure, name taken)
// start() returns false, available() stays false and the app carries
// on — the service logs the reason via lastError() and never crashes
// the app. pump() is called once per frame from main.cpp; it is
// non-blocking.
//
// Honest limits (documented, not faked):
//   * No playlist: CanGoNext/CanGoPrevious are false and Next/Previous
//     answer org.freedesktop.DBus.Error.NotSupported. Telim plays one
//     track at a time; there is nothing to advance to.
//   * Play resumes a paused track. A stopped track cannot be restarted
//     via MPRIS — the engine keeps no file path to replay from, and
//     the service will not pretend otherwise (Play on a stopped track
//     is a no-op).
//   * OpenUri is NotSupported: Telim plays files chosen in-app.
//   * The Voice slot pauses the Song slot; the service reports the
//     slot that is actually audible (Voice when it is playing/paused,
//     else Song).
//   * Rate maps to the engine's per-slot speed (0.5–2.5, resampling).

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "media/audio.h"

namespace telim::media {

// ---------------------------------------------------------------- pure helpers
// "Playing" / "Paused" / "Stopped" for a TrackState. StoppedAtEnd,
// StoppedAtError and StoppedAtStart all read as Stopped — MPRIS has
// no finer states.
std::string mprisPlaybackStatus(TrackState state);

// Microseconds for a duration in seconds (MPRIS uses int64 µs).
int64_t mprisLengthUs(double durationSeconds);

// Metadata for one track: object-path track id derived from the
// source message id (0 when the track has none), title/artist from
// TrackInfo, length from duration. hasTrack is false when the info
// carries nothing to report (empty title, no duration, no message).
struct MprisMetadata {
    std::string trackId;  // "/org/mpris/MediaPlayer2/track/<messageId>"
    std::string title;
    std::string artist;
    int64_t lengthUs = 0;
    bool hasTrack = false;
};

MprisMetadata mprisMetadataFor(const TrackInfo &info);

// ------------------------------------------------------- D-Bus wire helpers
// Minimal D-Bus wire-protocol helpers (little-endian only — the session
// bus on Linux is little-endian; a big-endian bus is rejected by
// parseMessage). Exposed for tests; the service uses them internally.
namespace dbus {

// One parsed message. `body` is the raw body bytes; the caller reads
// arguments from it with Reader, using `signature`.
struct ParsedMessage {
    uint8_t type = 0;  // 1 call, 2 return, 3 error, 4 signal
    uint32_t serial = 0;
    std::string path;       // header field 1 (object path)
    std::string interface;  // header field 2
    std::string member;     // header field 3
    std::string errorName;  // header field 4 (errors)
    uint32_t replySerial = 0;  // header field 5 (returns/errors)
    std::string destination;   // header field 6
    std::string sender;        // header field 7
    std::string signature;     // header field 8
    std::vector<uint8_t> body;
};

// Parse ONE message from the front of `data`. Returns false when the
// buffer holds no complete message yet (`consumed` = 0) or the bytes
// are malformed (`consumed` = 0). On success `consumed` is the message
// length (header + body, 8-aligned).
bool parseMessage(const uint8_t *data, size_t len, ParsedMessage &out,
                  size_t &consumed);

// Build a method call / return / error / signal message.
std::vector<uint8_t> buildMethodCall(
    uint32_t serial, const std::string &destination,
    const std::string &path, const std::string &interface,
    const std::string &member, const std::string &signature,
    const std::vector<uint8_t> &body);
std::vector<uint8_t> buildMethodReturn(uint32_t replySerial,
                                       const std::string &destination,
                                       const std::string &signature,
                                       const std::vector<uint8_t> &body);
std::vector<uint8_t> buildError(uint32_t replySerial,
                                const std::string &destination,
                                const std::string &errorName,
                                const std::string &message);
std::vector<uint8_t> buildSignal(const std::string &path,
                                 const std::string &interface,
                                 const std::string &member,
                                 const std::string &signature,
                                 const std::vector<uint8_t> &body);

// A variant value (the value half of an a{sv} dict entry, or a Get
// reply). `type` is the D-Bus type code: 's' string, 'b' bool,
// 'd' double, 'x' int64, 'u' uint32, 'o' object path, 'a' string
// array (signature "as"), 'm' property dict (signature "a{sv}" —
// the Metadata value). Other types are not used by this service.
struct VariantValue {
    char type = 's';
    std::string str;      // 's' and 'o'
    bool boolean = false;  // 'b'
    double dbl = 0;        // 'd'
    int64_t i64 = 0;       // 'x'
    uint32_t u32 = 0;      // 'u'
    std::vector<std::string> strArray;  // 'a' (signature "as")
    std::vector<std::pair<std::string, VariantValue>> dict;  // 'm' ("a{sv}")

    static VariantValue string(const std::string &v);
    static VariantValue booleanValue(bool v);
    static VariantValue doubleValue(double v);
    static VariantValue int64Value(int64_t v);
    static VariantValue uint32Value(uint32_t v);
    static VariantValue objectPath(const std::string &v);
    static VariantValue stringArray(std::vector<std::string> v);
    static VariantValue dictValue(
        std::vector<std::pair<std::string, VariantValue>> v);
    std::string signature() const;  // "s" / "b" / "d" / "x" / "u" / "o" / "as" / "a{sv}"
};

// Encode one a{sv} dict body (used for GetAll replies and the
// PropertiesChanged signal's changed-properties arg).
std::vector<uint8_t> encodePropertiesDict(
    const std::vector<std::pair<std::string, VariantValue>> &props);
// Encode a single variant as a message body (the body of a Get
// reply): signature + value, aligned per type.
std::vector<uint8_t> encodeVariantBody(const VariantValue &value);
// Encode the PropertiesChanged signal body: (s interface, a{sv}
// changed, as invalidated).
std::vector<uint8_t> encodePropertiesChangedBody(
    const std::string &interface,
    const std::vector<std::pair<std::string, VariantValue>> &changed);

// Sequential reader over a message body. All reads respect D-Bus
// alignment; a failed read leaves `ok()` false.
class Reader {
public:
    Reader(const uint8_t *data, size_t len) : data_(data), len_(len) {}
    bool ok() const { return ok_; }
    bool readString(std::string &out);
    bool readObjectPath(std::string &out) { return readString(out); }
    bool readUint32(uint32_t &out);
    bool readInt64(int64_t &out);
    bool readDouble(double &out);
    bool readBool(bool &out);
    bool readByte(uint8_t &out);
    // Variant: signature string + value.
    bool readVariant(VariantValue &out);

private:
    void align(size_t n);
    bool need(size_t n);
    const uint8_t *data_;
    size_t len_;
    size_t pos_ = 0;
    bool ok_ = true;
};

// Parse a session-bus address ("unix:path=/run/…,guid=…" or
// "unix:abstract=/tmp/dbus-…,guid=…"). Returns false for anything
// else (tcp, nonce-tcp, …) — the service fails gracefully instead of
// guessing. `path` is the socket path (abstract sockets keep the
// leading NUL out; `abstract` says whether to re-add it).
bool parseBusAddress(const std::string &address, std::string &path,
                     bool &abstract);

// The SASL auth line for EXTERNAL auth ("\0AUTH EXTERNAL <hex uid>\r\n").
std::string authExternalLine();

}  // namespace dbus

// ---------------------------------------------------------------- service
class MprisService {
public:
    MprisService();
    ~MprisService();
    MprisService(const MprisService &) = delete;
    MprisService &operator=(const MprisService &) = delete;

    // Connect to the session bus, own the name
    // "org.mpris.MediaPlayer2.telim" and start serving. Returns false
    // (and records lastError()) when there is no bus to talk to.
    bool start(AudioEngine &engine, const std::string &identity = "Telim");
    // Test hook: run the same handshake over an already-connected
    // socket (a socketpair in the test suite). Takes ownership of fd.
    bool startWithFd(int fd, AudioEngine &engine,
                     const std::string &identity = "Telim");
    // Dispatch pending bus messages and emit PropertiesChanged when
    // the reported state changed. Non-blocking; call once per frame.
    void pump();
    void stop();

    bool available() const { return available_; }
    std::string lastError() const { return lastError_; }
    // Quit / Raise requested by a bus client (main.cpp acts on them).
    bool takeQuitRequested();
    bool takeRaiseRequested();

private:
    bool handshake();  // AUTH + Hello + RequestName over fd_
    bool sendAll(const std::vector<uint8_t> &bytes);
    // Read one complete message (blocking, deadline in ms). Used only
    // by the handshake; pump() reads non-blocking instead.
    bool readMessageBlocking(dbus::ParsedMessage &out, int timeoutMs);
    void dispatch(const dbus::ParsedMessage &msg);
    void replyOk(const dbus::ParsedMessage &call,
                 const std::string &signature,
                 const std::vector<uint8_t> &body);
    void replyError(const dbus::ParsedMessage &call,
                    const std::string &errorName, const std::string &message);
    void emitPropertiesChanged();

    // Property values for one interface, in MPRIS order.
    std::vector<std::pair<std::string, dbus::VariantValue>> rootProperties()
        const;
    std::vector<std::pair<std::string, dbus::VariantValue>> playerProperties()
        const;
    bool propertyValue(const std::string &interface,
                       const std::string &property,
                       dbus::VariantValue &out) const;
    bool setProperty(const std::string &interface,
                     const std::string &property,
                     const dbus::VariantValue &value);

    // The slot the service reports: Voice while it is playing/paused,
    // else Song.
    AudioSlot activeSlot() const;
    bool hasTrack(AudioSlot slot) const;

    AudioEngine *engine_ = nullptr;
    std::string identity_;
    int fd_ = -1;
    bool available_ = false;
    std::string lastError_;
    std::string uniqueName_;
    uint32_t nextSerial_ = 1;
    std::vector<uint8_t> inBuf_;
    bool quitRequested_ = false;
    bool raiseRequested_ = false;

    // Last emitted property values (PropertiesChanged fires on change).
    std::string lastStatus_;
    std::string lastTrackId_;
    double lastVolume_ = -1;
    std::string lastLoop_;
    bool lastShuffle_ = false;
    bool lastCanPlay_ = false;
    bool lastCanPause_ = false;
    bool lastCanSeek_ = false;
    bool haveLast_ = false;
};

}  // namespace telim::media
