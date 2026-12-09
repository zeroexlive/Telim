// Telim — MPRIS system media controls. See mpris.h.
//
// D-Bus wire protocol (little-endian), spoken directly over an AF_UNIX
// socket. No libdbus dependency — the VM has no dbus dev headers.
// Message layout (D-Bus spec): 16-byte fixed header ('l', type, flags,
// version, body length, serial, header-fields array length), header
// fields array of {byte code, variant} structs (8-aligned), body
// 8-aligned after the header. Alignment: BYTE 1, BOOLEAN/UINT32/STRING/
// ARRAY 4, INT64/DOUBLE/STRUCT/DICT_ENTRY 8, VARIANT/SIGNATURE 1.

#include "media/mpris.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace telim::media {

std::string mprisPlaybackStatus(TrackState state) {
    switch (state) {
        case TrackState::Playing:
        case TrackState::Starting:
        case TrackState::Resuming:
            return "Playing";
        case TrackState::Paused:
        case TrackState::PausedAtEnd:
        case TrackState::Pausing:
            return "Paused";
        default:
            return "Stopped";
    }
}

int64_t mprisLengthUs(double durationSeconds) {
    if (!(durationSeconds > 0)) return 0;
    return (int64_t)(durationSeconds * 1000000.0);
}

MprisMetadata mprisMetadataFor(const TrackInfo &info) {
    MprisMetadata m;
    m.hasTrack = !info.title.empty() || info.duration > 0 ||
                 info.messageId != 0;
    if (!m.hasTrack) return m;
    m.trackId = "/org/mpris/MediaPlayer2/track/" +
                std::to_string(info.messageId);
    m.title = info.title;
    m.artist = info.artist;
    m.lengthUs = mprisLengthUs(info.duration);
    return m;
}

namespace dbus {

namespace {

// ------------------------------------------------------------- writer
struct Writer {
    std::vector<uint8_t> buf;

    void align(size_t n) {
        size_t pad = (n - (buf.size() % n)) % n;
        buf.insert(buf.end(), pad, 0);
    }
    void u8(uint8_t v) { buf.push_back(v); }
    void u16(uint16_t v) {
        align(2);
        buf.push_back((uint8_t)(v & 0xFF));
        buf.push_back((uint8_t)((v >> 8) & 0xFF));
    }
    void u32(uint32_t v) {
        align(4);
        for (int i = 0; i < 4; i++)
            buf.push_back((uint8_t)((v >> (8 * i)) & 0xFF));
    }
    void u64(uint64_t v) {
        align(8);
        for (int i = 0; i < 8; i++)
            buf.push_back((uint8_t)((v >> (8 * i)) & 0xFF));
    }
    void i64(int64_t v) { u64((uint64_t)v); }
    void dbl(double v) {
        uint64_t bits = 0;
        std::memcpy(&bits, &v, sizeof bits);
        u64(bits);
    }
    void boolean(bool v) { u32(v ? 1 : 0); }
    void str(const std::string &s) {
        u32((uint32_t)s.size());
        buf.insert(buf.end(), s.begin(), s.end());
        buf.push_back(0);
    }
    void signature(const std::string &s) {
        u8((uint8_t)s.size());
        buf.insert(buf.end(), s.begin(), s.end());
        buf.push_back(0);
    }
    // One dict entry {string key, variant value}, 8-aligned.
    void dictEntry(const std::string &key, const VariantValue &value) {
        align(8);
        str(key);
        variant(value);
    }
    void propertiesDict(
        const std::vector<std::pair<std::string, VariantValue>> &props) {
        align(4);
        size_t lenPos = buf.size();
        u32(0);  // byte length, patched below
        for (const auto &kv : props) dictEntry(kv.first, kv.second);
        uint32_t len = (uint32_t)(buf.size() - (lenPos + 4));
        for (int i = 0; i < 4; i++)
            buf[lenPos + i] = (uint8_t)((len >> (8 * i)) & 0xFF);
    }
    void stringArray(const std::vector<std::string> &values) {
        align(4);
        size_t lenPos = buf.size();
        u32(0);
        for (const std::string &s : values) str(s);
        uint32_t len = (uint32_t)(buf.size() - (lenPos + 4));
        for (int i = 0; i < 4; i++)
            buf[lenPos + i] = (uint8_t)((len >> (8 * i)) & 0xFF);
    }
    void value(const VariantValue &v) {
        switch (v.type) {
            case 's': str(v.str); break;
            case 'o': str(v.str); break;  // object path marshals as string
            case 'b': boolean(v.boolean); break;
            case 'd': dbl(v.dbl); break;
            case 'x': i64(v.i64); break;
            case 'u': u32(v.u32); break;
            case 'a': stringArray(v.strArray); break;
            case 'm': propertiesDict(v.dict); break;
            case 'g': signature(v.str); break;  // SIGNATURE value
            default: str(v.str); break;
        }
    }
    void variant(const VariantValue &v) {
        signature(v.signature());
        value(v);
    }
};

// One header field {byte code, variant value}.
void headerField(Writer &w, uint8_t code, const VariantValue &value) {
    w.align(8);
    w.u8(code);
    w.variant(value);
}

std::vector<uint8_t> buildMessage(
    uint8_t type, uint32_t serial,
    const std::vector<std::pair<uint8_t, VariantValue>> &fields,
    const std::vector<uint8_t> &body) {
    Writer fieldsW;
    for (const auto &f : fields) headerField(fieldsW, f.first, f.second);
    Writer w;
    w.u8('l');
    w.u8(type);
    w.u8(0);  // flags
    w.u8(1);  // version
    w.u32((uint32_t)body.size());
    w.u32(serial);
    w.u32((uint32_t)fieldsW.buf.size());
    w.buf.insert(w.buf.end(), fieldsW.buf.begin(), fieldsW.buf.end());
    w.align(8);
    w.buf.insert(w.buf.end(), body.begin(), body.end());
    return w.buf;
}

uint32_t readU32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t alignUp(size_t v, size_t n) { return (v + n - 1) / n * n; }

// Total message length, or 0 when the buffer is too short to tell, or
// -1 when the header is malformed.
long messageTotalLength(const uint8_t *data, size_t len) {
    if (len < 16) return 0;
    if (data[0] != 'l' || data[3] != 1) return -1;
    if (data[1] < 1 || data[1] > 4) return -1;
    uint32_t bodyLen = readU32(data + 4);
    uint32_t fieldsLen = readU32(data + 12);
    if (fieldsLen > len && len < 16 + fieldsLen) {
        // Cannot validate yet; treat as incomplete unless the claimed
        // fields length is absurd (> 1 MiB of header).
        if (fieldsLen > (1u << 20)) return -1;
        return 0;
    }
    size_t total = alignUp(16 + fieldsLen, 8) + bodyLen;
    if (total > (1u << 26)) return -1;  // > 64 MiB: malformed
    if (len < total) return 0;
    return (long)total;
}

}  // namespace

// ------------------------------------------------------------- VariantValue
VariantValue VariantValue::string(const std::string &v) {
    VariantValue r;
    r.type = 's';
    r.str = v;
    return r;
}
VariantValue VariantValue::booleanValue(bool v) {
    VariantValue r;
    r.type = 'b';
    r.boolean = v;
    return r;
}
VariantValue VariantValue::doubleValue(double v) {
    VariantValue r;
    r.type = 'd';
    r.dbl = v;
    return r;
}
VariantValue VariantValue::int64Value(int64_t v) {
    VariantValue r;
    r.type = 'x';
    r.i64 = v;
    return r;
}
VariantValue VariantValue::uint32Value(uint32_t v) {
    VariantValue r;
    r.type = 'u';
    r.u32 = v;
    return r;
}
VariantValue VariantValue::objectPath(const std::string &v) {
    VariantValue r;
    r.type = 'o';
    r.str = v;
    return r;
}
VariantValue VariantValue::stringArray(std::vector<std::string> v) {
    VariantValue r;
    r.type = 'a';
    r.strArray = std::move(v);
    return r;
}
VariantValue VariantValue::dictValue(
    std::vector<std::pair<std::string, VariantValue>> v) {
    VariantValue r;
    r.type = 'm';
    r.dict = std::move(v);
    return r;
}
std::string VariantValue::signature() const {
    switch (type) {
        case 's': return "s";
        case 'b': return "b";
        case 'd': return "d";
        case 'x': return "x";
        case 'u': return "u";
        case 'o': return "o";
        case 'a': return "as";
        case 'm': return "a{sv}";
        case 'g': return "g";
        default: return "s";
    }
}

// ------------------------------------------------------------- Reader
void Reader::align(size_t n) {
    if (!ok_) return;
    size_t pad = (n - (pos_ % n)) % n;
    if (pos_ + pad > len_) {
        ok_ = false;
        return;
    }
    pos_ += pad;
}

bool Reader::need(size_t n) {
    if (!ok_ || pos_ + n > len_) {
        ok_ = false;
        return false;
    }
    return true;
}

bool Reader::readByte(uint8_t &out) {
    if (!need(1)) return false;
    out = data_[pos_++];
    return true;
}

bool Reader::readUint32(uint32_t &out) {
    align(4);
    if (!need(4)) return false;
    out = readU32(data_ + pos_);
    pos_ += 4;
    return true;
}

bool Reader::readInt64(int64_t &out) {
    align(8);
    if (!need(8)) return false;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)data_[pos_ + i] << (8 * i);
    pos_ += 8;
    out = (int64_t)v;
    return true;
}

bool Reader::readDouble(double &out) {
    int64_t bits = 0;
    if (!readInt64(bits)) return false;
    uint64_t u = (uint64_t)bits;
    std::memcpy(&out, &u, sizeof out);
    return true;
}

bool Reader::readBool(bool &out) {
    uint32_t v = 0;
    if (!readUint32(v)) return false;
    out = v != 0;
    return true;
}

bool Reader::readString(std::string &out) {
    uint32_t n = 0;
    if (!readUint32(n)) return false;
    if (!need(n + 1)) return false;
    out.assign((const char *)data_ + pos_, n);
    pos_ += n + 1;  // bytes + NUL
    return true;
}

bool Reader::readVariant(VariantValue &out) {
    uint8_t sigLen = 0;
    if (!readByte(sigLen)) return false;
    if (!need(sigLen + 1)) return false;
    std::string sig((const char *)data_ + pos_, sigLen);
    pos_ += sigLen + 1;
    if (sig == "s" || sig == "o") {
        std::string s;
        if (!readString(s)) return false;
        out = sig == "s" ? VariantValue::string(s)
                         : VariantValue::objectPath(s);
        return true;
    }
    if (sig == "b") {
        bool b = false;
        if (!readBool(b)) return false;
        out = VariantValue::booleanValue(b);
        return true;
    }
    if (sig == "d") {
        double d = 0;
        if (!readDouble(d)) return false;
        out = VariantValue::doubleValue(d);
        return true;
    }
    if (sig == "x") {
        int64_t v = 0;
        if (!readInt64(v)) return false;
        out = VariantValue::int64Value(v);
        return true;
    }
    if (sig == "u") {
        uint32_t v = 0;
        if (!readUint32(v)) return false;
        out = VariantValue::uint32Value(v);
        return true;
    }
    if (sig == "as") {
        align(4);
        uint32_t byteLen = 0;
        if (!readUint32(byteLen)) return false;
        size_t end = pos_ + byteLen;
        if (end > len_) {
            ok_ = false;
            return false;
        }
        std::vector<std::string> items;
        while (pos_ < end) {
            std::string s;
            if (!readString(s)) return false;
            items.push_back(s);
        }
        out = VariantValue::stringArray(std::move(items));
        return true;
    }
    if (sig == "a{sv}") {
        align(4);
        uint32_t byteLen = 0;
        if (!readUint32(byteLen)) return false;
        size_t end = pos_ + byteLen;
        if (end > len_) {
            ok_ = false;
            return false;
        }
        std::vector<std::pair<std::string, VariantValue>> props;
        while (pos_ < end) {
            align(8);
            std::string key;
            if (!readString(key)) return false;
            VariantValue value;
            if (!readVariant(value)) return false;
            props.emplace_back(key, value);
        }
        out = VariantValue::dictValue(std::move(props));
        return true;
    }
    ok_ = false;  // unsupported variant type
    return false;
}

// ------------------------------------------------------------- message build
std::vector<uint8_t> buildMethodCall(
    uint32_t serial, const std::string &destination,
    const std::string &path, const std::string &interface,
    const std::string &member, const std::string &signature,
    const std::vector<uint8_t> &body) {
    std::vector<std::pair<uint8_t, VariantValue>> fields;
    fields.emplace_back(1, VariantValue::objectPath(path));
    fields.emplace_back(2, VariantValue::string(interface));
    fields.emplace_back(3, VariantValue::string(member));
    if (!destination.empty())
        fields.emplace_back(6, VariantValue::string(destination));
    if (!signature.empty()) {
        // Header field 8 is a SIGNATURE value: the variant's contained
        // type is "g", not a string.
        VariantValue sig;
        sig.type = 'g';
        sig.str = signature;
        fields.emplace_back(8, sig);
    }
    return buildMessage(1, serial, fields, body);
}

std::vector<uint8_t> buildMethodReturn(uint32_t replySerial,
                                       const std::string &destination,
                                       const std::string &signature,
                                       const std::vector<uint8_t> &body) {
    std::vector<std::pair<uint8_t, VariantValue>> fields;
    fields.emplace_back(5, VariantValue::uint32Value(replySerial));
    if (!destination.empty())
        fields.emplace_back(6, VariantValue::string(destination));
    if (!signature.empty()) {
        VariantValue sig;
        sig.type = 'g';
        sig.str = signature;
        fields.emplace_back(8, sig);
    }
    return buildMessage(2, replySerial, fields, body);
}

std::vector<uint8_t> buildError(uint32_t replySerial,
                                const std::string &destination,
                                const std::string &errorName,
                                const std::string &message) {
    Writer bodyW;
    bodyW.str(message);
    std::vector<std::pair<uint8_t, VariantValue>> fields;
    fields.emplace_back(4, VariantValue::string(errorName));
    fields.emplace_back(5, VariantValue::uint32Value(replySerial));
    if (!destination.empty())
        fields.emplace_back(6, VariantValue::string(destination));
    VariantValue sig;
    sig.type = 'g';
    sig.str = "s";
    fields.emplace_back(8, sig);
    return buildMessage(3, replySerial, fields, bodyW.buf);
}

std::vector<uint8_t> buildSignal(const std::string &path,
                                 const std::string &interface,
                                 const std::string &member,
                                 const std::string &signature,
                                 const std::vector<uint8_t> &body) {
    std::vector<std::pair<uint8_t, VariantValue>> fields;
    fields.emplace_back(1, VariantValue::objectPath(path));
    fields.emplace_back(2, VariantValue::string(interface));
    fields.emplace_back(3, VariantValue::string(member));
    if (!signature.empty()) {
        VariantValue sig;
        sig.type = 'g';
        sig.str = signature;
        fields.emplace_back(8, sig);
    }
    return buildMessage(4, 0, fields, body);
}

std::vector<uint8_t> encodePropertiesDict(
    const std::vector<std::pair<std::string, VariantValue>> &props) {
    Writer w;
    w.propertiesDict(props);
    return w.buf;
}

// Encode a single variant as a message body (the body of a Get
// reply): the 1-byte signature length + signature + NUL, then the
// value aligned to its type relative to the body start.
std::vector<uint8_t> encodeVariantBody(const VariantValue &v) {
    Writer w;
    w.variant(v);
    return w.buf;
}

std::vector<uint8_t> encodePropertiesChangedBody(
    const std::string &interface,
    const std::vector<std::pair<std::string, VariantValue>> &changed) {
    Writer w;
    w.str(interface);
    w.propertiesDict(changed);
    w.stringArray({});  // invalidated properties: none
    return w.buf;
}

// ------------------------------------------------------------- message parse
bool parseMessage(const uint8_t *data, size_t len, ParsedMessage &out,
                  size_t &consumed) {
    consumed = 0;
    long total = messageTotalLength(data, len);
    if (total <= 0) return false;
    out = ParsedMessage{};
    out.type = data[1];
    out.serial = readU32(data + 8);
    uint32_t fieldsLen = readU32(data + 12);
    size_t pos = 16;
    size_t fieldsEnd = 16 + fieldsLen;
    while (pos < fieldsEnd) {
        pos = alignUp(pos, 8);
        if (pos + 2 > fieldsEnd) return false;
        uint8_t code = data[pos++];
        uint8_t sigLen = data[pos++];
        if (pos + sigLen + 1 > fieldsEnd) return false;
        std::string sig((const char *)data + pos, sigLen);
        pos += sigLen + 1;
        // Value, aligned per its type, relative to the message start.
        auto alignPos = [&](size_t n) {
            pos = alignUp(pos, n);
            return pos <= fieldsEnd;
        };
        if (sig == "s" || sig == "o") {
            if (!alignPos(4)) return false;
            if (pos + 4 > fieldsEnd) return false;
            uint32_t n = readU32(data + pos);
            pos += 4;
            if (pos + n + 1 > fieldsEnd) return false;
            std::string value((const char *)data + pos, n);
            pos += n + 1;
            switch (code) {
                case 2: out.interface = value; break;
                case 3: out.member = value; break;
                case 4: out.errorName = value; break;
                case 6: out.destination = value; break;
                case 7: out.sender = value; break;
                default: break;
            }
            if (code == 1) out.path = value;
        } else if (sig == "u") {
            if (!alignPos(4)) return false;
            if (pos + 4 > fieldsEnd) return false;
            uint32_t v = readU32(data + pos);
            pos += 4;
            if (code == 5) out.replySerial = v;
        } else if (sig == "g") {
            if (pos + 1 > fieldsEnd) return false;
            uint8_t n = data[pos++];
            if (pos + n + 1 > fieldsEnd) return false;
            out.signature.assign((const char *)data + pos, n);
            pos += n + 1;
        } else if (sig == "y") {
            if (pos + 1 > fieldsEnd) return false;
            pos += 1;
        } else {
            return false;  // unknown header-field type
        }
    }
    size_t bodyStart = alignUp(16 + fieldsLen, 8);
    uint32_t bodyLen = readU32(data + 4);
    if (bodyStart + bodyLen > len) return false;
    out.body.assign(data + bodyStart, data + bodyStart + bodyLen);
    consumed = (size_t)total;
    return true;
}

// ------------------------------------------------------------- bus address
bool parseBusAddress(const std::string &address, std::string &path,
                     bool &abstract) {
    path.clear();
    abstract = false;
    if (address.rfind("unix:", 0) != 0) return false;
    std::string rest = address.substr(5);
    size_t start = 0;
    while (start <= rest.size()) {
        size_t comma = rest.find(',', start);
        std::string kv = rest.substr(
            start, comma == std::string::npos ? std::string::npos
                                              : comma - start);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) {
            std::string key = kv.substr(0, eq);
            std::string value = kv.substr(eq + 1);
            if (key == "path") {
                path = value;
                abstract = false;
            } else if (key == "abstract") {
                path = value;
                abstract = true;
            }
        }
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return !path.empty();
}

std::string authExternalLine() {
    uid_t uid = ::getuid();
    std::string uidStr = std::to_string((unsigned long long)uid);
    static const char *hex = "0123456789abcdef";
    std::string hexUid;
    for (char c : uidStr) {
        hexUid += hex[(c >> 4) & 0xF];
        hexUid += hex[c & 0xF];
    }
    std::string line;
    line.push_back('\0');
    line += "AUTH EXTERNAL ";
    line += hexUid;
    line += "\r\n";
    return line;
}

}  // namespace dbus

// ------------------------------------------------------------- service
namespace {

const char *kServiceName = "org.mpris.MediaPlayer2.telim";
const char *kObjectPath = "/org/mpris/MediaPlayer2";
const char *kRootInterface = "org.mpris.MediaPlayer2";
const char *kPlayerInterface = "org.mpris.MediaPlayer2.Player";
const char *kPropertiesInterface = "org.freedesktop.DBus.Properties";
const char *kBusInterface = "org.freedesktop.DBus";
const char *kBusPath = "/org/freedesktop/DBus";

const char *kErrUnknownMethod = "org.freedesktop.DBus.Error.UnknownMethod";
const char *kErrUnknownInterface =
    "org.freedesktop.DBus.Error.UnknownInterface";
const char *kErrUnknownObject = "org.freedesktop.DBus.Error.UnknownObject";
const char *kErrUnknownProperty =
    "org.freedesktop.DBus.Error.UnknownProperty";
const char *kErrPropertyReadOnly =
    "org.freedesktop.DBus.Error.PropertyReadOnly";
const char *kErrNotSupported = "org.freedesktop.DBus.Error.NotSupported";
const char *kErrInvalidArgs = "org.freedesktop.DBus.Error.InvalidArgs";

bool waitReadable(int fd, int timeoutMs) {
    struct pollfd pfd {};
    pfd.fd = fd;
    pfd.events = POLLIN;
    int r = ::poll(&pfd, 1, timeoutMs);
    return r > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
}

std::string readMachineId() {
    std::FILE *f = std::fopen("/etc/machine-id", "r");
    if (!f) return "";
    char buf[128] = "";
    if (!std::fgets(buf, sizeof buf, f)) {
        std::fclose(f);
        return "";
    }
    std::fclose(f);
    std::string id = buf;
    while (!id.empty() && (id.back() == '\n' || id.back() == '\r'))
        id.pop_back();
    return id;
}

// Session-bus address: $DBUS_SESSION_BUS_ADDRESS, else the
// ~/.dbus/session-bus/<machine-id>-<display> file (the layout the
// dbus daemon writes on session start).
std::string sessionBusAddress() {
    if (const char *env = std::getenv("DBUS_SESSION_BUS_ADDRESS")) {
        if (*env) return env;
    }
    const char *display = std::getenv("DISPLAY");
    std::string machine = readMachineId();
    if (!display || machine.empty()) return "";
    std::string disp = display;
    if (!disp.empty() && disp[0] == ':') disp = disp.substr(1);
    size_t dot = disp.find('.');
    if (dot != std::string::npos) disp = disp.substr(0, dot);
    const char *home = std::getenv("HOME");
    if (!home) return "";
    std::string path = std::string(home) + "/.dbus/session-bus/" +
                       machine + "-" + disp;
    std::FILE *f = std::fopen(path.c_str(), "r");
    if (!f) return "";
    char line[512] = "";
    std::string address;
    while (std::fgets(line, sizeof line, f)) {
        std::string s = line;
        if (s.rfind("DBUS_SESSION_BUS_ADDRESS=", 0) == 0) {
            address = s.substr(25);
            while (!address.empty() &&
                   (address.back() == '\n' || address.back() == '\r'))
                address.pop_back();
            break;
        }
    }
    std::fclose(f);
    return address;
}

int connectBusSocket(std::string *error) {
    std::string address = sessionBusAddress();
    if (address.empty()) {
        *error = "no session bus address (DBUS_SESSION_BUS_ADDRESS unset "
                 "and no ~/.dbus session file)";
        return -1;
    }
    std::string path;
    bool abstract = false;
    if (!dbus::parseBusAddress(address, path, abstract)) {
        *error = "unsupported session bus address: " + address;
        return -1;
    }
    int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        *error = "socket() failed";
        return -1;
    }
    struct sockaddr_un addr {};
    addr.sun_family = AF_UNIX;
    socklen_t addrLen;
    if (abstract) {
        if (path.size() + 1 >= sizeof addr.sun_path) {
            *error = "abstract bus socket path too long";
            ::close(fd);
            return -1;
        }
        addr.sun_path[0] = '\0';
        std::memcpy(addr.sun_path + 1, path.data(), path.size());
        addrLen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) + 1 +
                              path.size());
    } else {
        if (path.size() >= sizeof addr.sun_path) {
            *error = "bus socket path too long";
            ::close(fd);
            return -1;
        }
        std::memcpy(addr.sun_path, path.data(), path.size());
        addrLen = (socklen_t)(offsetof(struct sockaddr_un, sun_path) +
                              path.size());
    }
    if (::connect(fd, (struct sockaddr *)&addr, addrLen) != 0) {
        *error = "cannot connect to the session bus at " + address;
        ::close(fd);
        return -1;
    }
    return fd;
}

}  // namespace

MprisService::MprisService() = default;

MprisService::~MprisService() { stop(); }

void MprisService::stop() {
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    available_ = false;
    inBuf_.clear();
    haveLast_ = false;
}

bool MprisService::start(AudioEngine &engine, const std::string &identity) {
    std::string error;
    int fd = connectBusSocket(&error);
    if (fd < 0) {
        lastError_ = error;
        return false;
    }
    return startWithFd(fd, engine, identity);
}

bool MprisService::startWithFd(int fd, AudioEngine &engine,
                               const std::string &identity) {
    stop();
    engine_ = &engine;
    identity_ = identity;
    fd_ = fd;
    // Non-blocking for pump(); the handshake below uses poll() waits.
    int flags = ::fcntl(fd_, F_GETFL, 0);
    ::fcntl(fd_, F_SETFL, flags | O_NONBLOCK);
    if (!handshake()) {
        stop();
        return false;
    }
    available_ = true;
    lastError_.clear();
    return true;
}

bool MprisService::sendAll(const std::vector<uint8_t> &bytes) {
    size_t sent = 0;
    while (sent < bytes.size()) {
        ssize_t n = ::send(fd_, bytes.data() + sent, bytes.size() - sent,
                           MSG_NOSIGNAL);
        if (n > 0) {
            sent += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!waitReadable(fd_, 1000)) {
                lastError_ = "timed out writing to the session bus";
                return false;
            }
            continue;
        }
        lastError_ = "failed writing to the session bus";
        return false;
    }
    return true;
}

bool MprisService::readMessageBlocking(dbus::ParsedMessage &out,
                                       int timeoutMs) {
    int64_t deadline = 0;
    {
        struct timespec ts {};
        ::clock_gettime(CLOCK_MONOTONIC, &ts);
        deadline = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 +
                   timeoutMs;
    }
    for (;;) {
        size_t consumed = 0;
        dbus::ParsedMessage msg;
        if (dbus::parseMessage(inBuf_.data(), inBuf_.size(), msg,
                               consumed)) {
            inBuf_.erase(inBuf_.begin(),
                         inBuf_.begin() + (long)consumed);
            out = std::move(msg);
            return true;
        }
        struct timespec ts {};
        ::clock_gettime(CLOCK_MONOTONIC, &ts);
        int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        int left = (int)(deadline - now);
        if (left <= 0) {
            lastError_ = "timed out waiting for the session bus";
            return false;
        }
        if (!waitReadable(fd_, left)) {
            lastError_ = "timed out waiting for the session bus";
            return false;
        }
        uint8_t tmp[65536];
        ssize_t n = ::recv(fd_, tmp, sizeof tmp, 0);
        if (n > 0) {
            inBuf_.insert(inBuf_.end(), tmp, tmp + n);
        } else if (n == 0) {
            lastError_ = "session bus closed the connection";
            return false;
        } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
            lastError_ = "failed reading from the session bus";
            return false;
        }
    }
}

bool MprisService::handshake() {
    // SASL EXTERNAL auth (text phase).
    std::string auth = dbus::authExternalLine();
    if (!sendAll(std::vector<uint8_t>(auth.begin(), auth.end())))
        return false;
    std::string line;
    {
        // Read one \r\n-terminated line, sharing inBuf_ with the
        // binary phase (the bus may already have sent binary bytes).
        int64_t deadline = 0;
        struct timespec ts {};
        ::clock_gettime(CLOCK_MONOTONIC, &ts);
        deadline = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000 + 2000;
        bool gotLine = false;
        for (;;) {
            for (size_t i = 0; i + 1 < inBuf_.size(); i++) {
                if (inBuf_[i] == '\r' && inBuf_[i + 1] == '\n') {
                    line.assign((const char *)inBuf_.data(), i);
                    inBuf_.erase(inBuf_.begin(),
                                 inBuf_.begin() + (long)(i + 2));
                    gotLine = true;
                    break;
                }
            }
            if (gotLine) break;
            ::clock_gettime(CLOCK_MONOTONIC, &ts);
            int64_t now = (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
            int left = (int)(deadline - now);
            if (left <= 0) {
                lastError_ = "timed out waiting for bus auth reply";
                return false;
            }
            if (!waitReadable(fd_, left)) {
                lastError_ = "timed out waiting for bus auth reply";
                return false;
            }
            uint8_t tmp[4096];
            ssize_t n = ::recv(fd_, tmp, sizeof tmp, 0);
            if (n > 0) {
                inBuf_.insert(inBuf_.end(), tmp, tmp + n);
            } else if (n == 0) {
                lastError_ = "session bus closed during auth";
                return false;
            } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                lastError_ = "failed reading bus auth reply";
                return false;
            }
        }
    }
    if (line.rfind("OK", 0) != 0) {
        lastError_ = "session bus rejected auth: " + line;
        return false;
    }
    const std::string begin = "BEGIN\r\n";
    if (!sendAll(std::vector<uint8_t>(begin.begin(), begin.end())))
        return false;

    // Hello.
    uint32_t helloSerial = nextSerial_++;
    if (!sendAll(dbus::buildMethodCall(helloSerial, kBusInterface, kBusPath,
                                       kBusInterface, "Hello", "", {})))
        return false;
    dbus::ParsedMessage reply;
    if (!readMessageBlocking(reply, 2000)) return false;
    if (reply.type != 2 || reply.replySerial != helloSerial) {
        lastError_ = "unexpected reply to Hello";
        return false;
    }
    {
        dbus::Reader r(reply.body.data(), reply.body.size());
        std::string name;
        if (!r.readString(name) || !r.ok()) {
            lastError_ = "malformed Hello reply";
            return false;
        }
        uniqueName_ = name;
    }

    // RequestName (DO_NOT_QUEUE = 4: fail fast when another Telim
    // instance already owns the name).
    uint32_t nameSerial = nextSerial_++;
    {
        // Body: (s name, u flags).
        struct Writer {
            std::vector<uint8_t> buf;
            void align(size_t n) {
                size_t pad = (n - (buf.size() % n)) % n;
                buf.insert(buf.end(), pad, 0);
            }
            void u32(uint32_t v) {
                align(4);
                for (int i = 0; i < 4; i++)
                    buf.push_back((uint8_t)((v >> (8 * i)) & 0xFF));
            }
            void str(const std::string &s) {
                u32((uint32_t)s.size());
                buf.insert(buf.end(), s.begin(), s.end());
                buf.push_back(0);
            }
        } bodyW;
        bodyW.str(kServiceName);
        bodyW.u32(4);
        if (!sendAll(dbus::buildMethodCall(nameSerial, kBusInterface,
                                           kBusPath, kBusInterface,
                                           "RequestName", "su", bodyW.buf)))
            return false;
    }
    if (!readMessageBlocking(reply, 2000)) return false;
    if (reply.type != 2 || reply.replySerial != nameSerial) {
        lastError_ = "unexpected reply to RequestName";
        return false;
    }
    {
        dbus::Reader r(reply.body.data(), reply.body.size());
        uint32_t result = 0;
        if (!r.readUint32(result) || !r.ok()) {
            lastError_ = "malformed RequestName reply";
            return false;
        }
        if (result != 1) {  // 1 = primary owner
            lastError_ = std::string("could not own ") + kServiceName +
                         " (another Telim instance may be running)";
            return false;
        }
    }
    return true;
}

void MprisService::pump() {
    if (fd_ < 0 || !engine_) return;
    // Drain whatever the bus sent (non-blocking).
    for (;;) {
        uint8_t tmp[65536];
        ssize_t n = ::recv(fd_, tmp, sizeof tmp, 0);
        if (n > 0) {
            inBuf_.insert(inBuf_.end(), tmp, tmp + n);
            continue;
        }
        if (n == 0) {  // bus closed the connection
            lastError_ = "session bus closed the connection";
            stop();
            return;
        }
        break;  // EAGAIN or error: nothing more to read now
    }
    // Parse + dispatch complete messages.
    for (;;) {
        size_t consumed = 0;
        dbus::ParsedMessage msg;
        if (!dbus::parseMessage(inBuf_.data(), inBuf_.size(), msg,
                                consumed))
            break;
        inBuf_.erase(inBuf_.begin(), inBuf_.begin() + (long)consumed);
        dispatch(msg);
    }
    emitPropertiesChanged();
}

void MprisService::replyOk(const dbus::ParsedMessage &call,
                           const std::string &signature,
                           const std::vector<uint8_t> &body) {
    std::vector<uint8_t> msg = dbus::buildMethodReturn(
        call.serial, call.sender, signature, body);
    if (!sendAll(msg)) stop();
}

void MprisService::replyError(const dbus::ParsedMessage &call,
                              const std::string &errorName,
                              const std::string &message) {
    std::vector<uint8_t> msg =
        dbus::buildError(call.serial, call.sender, errorName, message);
    if (!sendAll(msg)) stop();
}

AudioSlot MprisService::activeSlot() const {
    if (!engine_) return AudioSlot::Song;
    TrackState voice = engine_->state(AudioSlot::Voice);
    if (voice == TrackState::Playing || voice == TrackState::Paused ||
        voice == TrackState::Pausing || voice == TrackState::Resuming)
        return AudioSlot::Voice;
    return AudioSlot::Song;
}

bool MprisService::hasTrack(AudioSlot slot) const {
    if (!engine_) return false;
    const TrackInfo &t = engine_->track(slot);
    return !t.title.empty() || t.duration > 0 || t.messageId != 0;
}

std::vector<std::pair<std::string, dbus::VariantValue>>
MprisService::rootProperties() const {
    return {
        {"Identity", dbus::VariantValue::string(identity_)},
        {"DesktopEntry", dbus::VariantValue::string("telim")},
        {"SupportedUriSchemes",
         dbus::VariantValue::stringArray({"file"})},
        {"SupportedMimeTypes", dbus::VariantValue::stringArray({})},
        {"HasTrackList", dbus::VariantValue::booleanValue(false)},
        {"CanQuit", dbus::VariantValue::booleanValue(true)},
        {"CanRaise", dbus::VariantValue::booleanValue(true)},
        {"CanSetFullscreen", dbus::VariantValue::booleanValue(false)},
    };
}

std::vector<std::pair<std::string, dbus::VariantValue>>
MprisService::playerProperties() const {
    AudioSlot slot = activeSlot();
    TrackState st = engine_ ? engine_->state(slot) : TrackState::Stopped;
    MprisMetadata md =
        engine_ ? mprisMetadataFor(engine_->track(slot)) : MprisMetadata{};
    std::vector<std::pair<std::string, dbus::VariantValue>> meta;
    if (md.hasTrack) {
        meta.emplace_back("mpris:trackid",
                          dbus::VariantValue::objectPath(md.trackId));
        meta.emplace_back("xesam:title",
                          dbus::VariantValue::string(md.title));
        meta.emplace_back("xesam:artist",
                          dbus::VariantValue::string(md.artist));
        meta.emplace_back("mpris:length",
                          dbus::VariantValue::int64Value(md.lengthUs));
    }
    RepeatMode repeat = engine_ ? engine_->repeat() : RepeatMode::None;
    std::string loop = repeat == RepeatMode::One    ? "Track"
                       : repeat == RepeatMode::All ? "Playlist"
                                                   : "None";
    bool canPlay = hasTrack(slot);
    bool canPause = canPlay && (st == TrackState::Playing ||
                                st == TrackState::Paused);
    return {
        {"PlaybackStatus",
         dbus::VariantValue::string(mprisPlaybackStatus(st))},
        {"LoopStatus", dbus::VariantValue::string(loop)},
        {"Rate", dbus::VariantValue::doubleValue(
                     engine_ ? engine_->speed(slot) : 1.0)},
        {"Shuffle", dbus::VariantValue::booleanValue(
                        engine_ && engine_->order() == OrderMode::Shuffle)},
        {"Metadata", dbus::VariantValue::dictValue(meta)},
        {"Volume", dbus::VariantValue::doubleValue(
                       engine_ ? (double)engine_->volume() : 1.0)},
        {"Position", dbus::VariantValue::int64Value(mprisLengthUs(
                         engine_ ? engine_->position(slot) : 0))},
        {"MinimumRate", dbus::VariantValue::doubleValue(0.5)},
        {"MaximumRate", dbus::VariantValue::doubleValue(2.5)},
        {"CanGoNext", dbus::VariantValue::booleanValue(false)},
        {"CanGoPrevious", dbus::VariantValue::booleanValue(false)},
        {"CanPlay", dbus::VariantValue::booleanValue(canPlay)},
        {"CanPause", dbus::VariantValue::booleanValue(canPause)},
        {"CanSeek", dbus::VariantValue::booleanValue(
                        canPlay && slot == AudioSlot::Song)},
        {"CanControl", dbus::VariantValue::booleanValue(true)},
    };
}

bool MprisService::propertyValue(const std::string &interface,
                                 const std::string &property,
                                 dbus::VariantValue &out) const {
    const auto &props = interface == kRootInterface
                            ? rootProperties()
                            : interface == kPlayerInterface
                                  ? playerProperties()
                                  : std::vector<std::pair<
                                        std::string, dbus::VariantValue>>{};
    if (props.empty() && interface != kRootInterface &&
        interface != kPlayerInterface)
        return false;  // unknown interface (caller maps to the error)
    for (const auto &kv : props) {
        if (kv.first == property) {
            out = kv.second;
            return true;
        }
    }
    return false;  // unknown property
}

bool MprisService::setProperty(const std::string &interface,
                               const std::string &property,
                               const dbus::VariantValue &value) {
    if (!engine_ || interface != kPlayerInterface) return false;
    if (property == "Volume" && value.type == 'd') {
        double v = std::max(0.0, std::min(1.0, value.dbl));
        engine_->setVolume((float)v);
        return true;
    }
    if (property == "LoopStatus" && value.type == 's') {
        if (value.str == "None") engine_->setRepeat(RepeatMode::None);
        else if (value.str == "Track") engine_->setRepeat(RepeatMode::One);
        else if (value.str == "Playlist")
            engine_->setRepeat(RepeatMode::All);
        else return false;
        return true;
    }
    if (property == "Shuffle" && value.type == 'b') {
        engine_->setOrder(value.boolean ? OrderMode::Shuffle
                                        : OrderMode::Default);
        return true;
    }
    if (property == "Rate" && value.type == 'd') {
        double v = std::max(0.5, std::min(2.5, value.dbl));
        engine_->setSpeed(activeSlot(), v);
        return true;
    }
    return false;  // read-only or unknown property
}

void MprisService::dispatch(const dbus::ParsedMessage &msg) {
    if (msg.type != 1) return;  // only method calls are dispatched
    if (msg.path != kObjectPath) {
        replyError(msg, kErrUnknownObject,
                   "no such object: " + msg.path);
        return;
    }
    if (msg.interface == kPropertiesInterface) {
        dbus::Reader r(msg.body.data(), msg.body.size());
        if (msg.member == "Get") {
            std::string iface, prop;
            if (!r.readString(iface) || !r.readString(prop) || !r.ok()) {
                replyError(msg, kErrInvalidArgs, "bad Get arguments");
                return;
            }
            if (iface != kRootInterface && iface != kPlayerInterface) {
                replyError(msg, kErrUnknownInterface,
                           "no such interface: " + iface);
                return;
            }
            dbus::VariantValue value;
            if (!propertyValue(iface, prop, value)) {
                replyError(msg, kErrUnknownProperty,
                           "no such property: " + prop);
                return;
            }
            replyOk(msg, "v", dbus::encodeVariantBody(value));
            return;
        }
        if (msg.member == "GetAll") {
            std::string iface;
            if (!r.readString(iface) || !r.ok()) {
                replyError(msg, kErrInvalidArgs, "bad GetAll arguments");
                return;
            }
            if (iface == kRootInterface) {
                replyOk(msg, "a{sv}",
                        dbus::encodePropertiesDict(rootProperties()));
                return;
            }
            if (iface == kPlayerInterface) {
                replyOk(msg, "a{sv}",
                        dbus::encodePropertiesDict(playerProperties()));
                return;
            }
            replyError(msg, kErrUnknownInterface,
                       "no such interface: " + iface);
            return;
        }
        if (msg.member == "Set") {
            std::string iface, prop;
            dbus::VariantValue value;
            if (!r.readString(iface) || !r.readString(prop) ||
                !r.readVariant(value) || !r.ok()) {
                replyError(msg, kErrInvalidArgs, "bad Set arguments");
                return;
            }
            if (iface != kRootInterface && iface != kPlayerInterface) {
                replyError(msg, kErrUnknownInterface,
                           "no such interface: " + iface);
                return;
            }
            if (!setProperty(iface, prop, value)) {
                // Distinguish read-only/unknown from a bad value.
                dbus::VariantValue ignored;
                if (propertyValue(iface, prop, ignored))
                    replyError(msg, kErrPropertyReadOnly,
                               "property is read-only: " + prop);
                else
                    replyError(msg, kErrUnknownProperty,
                               "no such property: " + prop);
                return;
            }
            replyOk(msg, "", {});
            return;
        }
        replyError(msg, kErrUnknownMethod,
                   "no such method: " + msg.member);
        return;
    }
    if (msg.interface == kRootInterface) {
        if (msg.member == "Quit") {
            quitRequested_ = true;
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "Raise") {
            raiseRequested_ = true;
            replyOk(msg, "", {});
            return;
        }
        replyError(msg, kErrUnknownMethod,
                   "no such method: " + msg.member);
        return;
    }
    if (msg.interface == kPlayerInterface) {
        AudioSlot slot = activeSlot();
        if (msg.member == "Play") {
            if (engine_ && engine_->state(slot) == TrackState::Paused)
                engine_->resume(slot);
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "Pause") {
            if (engine_ &&
                (engine_->state(slot) == TrackState::Playing ||
                 engine_->state(slot) == TrackState::Paused))
                engine_->pause(slot);
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "PlayPause") {
            if (engine_) engine_->togglePlay(slot);
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "Stop") {
            if (engine_) engine_->stopAll();
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "Next" || msg.member == "Previous") {
            replyError(msg, kErrNotSupported,
                       "Telim has no playlist to advance through");
            return;
        }
        if (msg.member == "Seek") {
            dbus::Reader r(msg.body.data(), msg.body.size());
            int64_t offsetUs = 0;
            if (!r.readInt64(offsetUs) || !r.ok()) {
                replyError(msg, kErrInvalidArgs, "bad Seek arguments");
                return;
            }
            if (engine_ && hasTrack(slot) && slot == AudioSlot::Song) {
                double pos = engine_->position(slot) +
                             (double)offsetUs / 1000000.0;
                engine_->seek(slot, std::max(0.0, pos));
            }
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "SetPosition") {
            dbus::Reader r(msg.body.data(), msg.body.size());
            std::string trackId;
            int64_t posUs = 0;
            if (!r.readObjectPath(trackId) || !r.readInt64(posUs) ||
                !r.ok()) {
                replyError(msg, kErrInvalidArgs,
                           "bad SetPosition arguments");
                return;
            }
            if (engine_ && hasTrack(slot) && slot == AudioSlot::Song) {
                MprisMetadata md =
                    mprisMetadataFor(engine_->track(slot));
                if (md.trackId == trackId)
                    engine_->seek(slot, std::max(
                                            0.0, (double)posUs / 1000000.0));
            }
            replyOk(msg, "", {});
            return;
        }
        if (msg.member == "OpenUri") {
            replyError(msg, kErrNotSupported,
                       "Telim does not open URIs from MPRIS");
            return;
        }
        replyError(msg, kErrUnknownMethod,
                   "no such method: " + msg.member);
        return;
    }
    replyError(msg, kErrUnknownInterface,
               "no such interface: " + msg.interface);
}

void MprisService::emitPropertiesChanged() {
    if (!engine_ || fd_ < 0) return;
    AudioSlot slot = activeSlot();
    TrackState st = engine_->state(slot);
    MprisMetadata md = mprisMetadataFor(engine_->track(slot));
    std::string status = mprisPlaybackStatus(st);
    double volume = (double)engine_->volume();
    RepeatMode repeat = engine_->repeat();
    std::string loop = repeat == RepeatMode::One    ? "Track"
                       : repeat == RepeatMode::All ? "Playlist"
                                                   : "None";
    bool shuffle = engine_->order() == OrderMode::Shuffle;
    bool canPlay = hasTrack(slot);
    bool canPause = canPlay && (st == TrackState::Playing ||
                                st == TrackState::Paused);
    bool canSeek = canPlay && slot == AudioSlot::Song;

    if (haveLast_ && status == lastStatus_ && md.trackId == lastTrackId_ &&
        volume == lastVolume_ && loop == lastLoop_ &&
        shuffle == lastShuffle_ && canPlay == lastCanPlay_ &&
        canPause == lastCanPause_ && canSeek == lastCanSeek_)
        return;

    std::vector<std::pair<std::string, dbus::VariantValue>> changed;
    if (!haveLast_ || status != lastStatus_)
        changed.emplace_back(
            "PlaybackStatus", dbus::VariantValue::string(status));
    if (!haveLast_ || md.trackId != lastTrackId_) {
        std::vector<std::pair<std::string, dbus::VariantValue>> meta;
        if (md.hasTrack) {
            meta.emplace_back(
                "mpris:trackid",
                dbus::VariantValue::objectPath(md.trackId));
            meta.emplace_back("xesam:title",
                              dbus::VariantValue::string(md.title));
            meta.emplace_back("xesam:artist",
                              dbus::VariantValue::string(md.artist));
            meta.emplace_back(
                "mpris:length",
                dbus::VariantValue::int64Value(md.lengthUs));
        }
        changed.emplace_back("Metadata",
                             dbus::VariantValue::dictValue(meta));
    }
    if (!haveLast_ || volume != lastVolume_)
        changed.emplace_back("Volume",
                             dbus::VariantValue::doubleValue(volume));
    if (!haveLast_ || loop != lastLoop_)
        changed.emplace_back("LoopStatus",
                             dbus::VariantValue::string(loop));
    if (!haveLast_ || shuffle != lastShuffle_)
        changed.emplace_back("Shuffle",
                             dbus::VariantValue::booleanValue(shuffle));
    if (!haveLast_ || canPlay != lastCanPlay_)
        changed.emplace_back("CanPlay",
                             dbus::VariantValue::booleanValue(canPlay));
    if (!haveLast_ || canPause != lastCanPause_)
        changed.emplace_back("CanPause",
                             dbus::VariantValue::booleanValue(canPause));
    if (!haveLast_ || canSeek != lastCanSeek_)
        changed.emplace_back("CanSeek",
                             dbus::VariantValue::booleanValue(canSeek));

    lastStatus_ = status;
    lastTrackId_ = md.trackId;
    lastVolume_ = volume;
    lastLoop_ = loop;
    lastShuffle_ = shuffle;
    lastCanPlay_ = canPlay;
    lastCanPause_ = canPause;
    lastCanSeek_ = canSeek;
    haveLast_ = true;

    if (changed.empty()) return;
    std::vector<uint8_t> body =
        dbus::encodePropertiesChangedBody(kPlayerInterface, changed);
    std::vector<uint8_t> msg = dbus::buildSignal(
        kObjectPath, kPropertiesInterface, "PropertiesChanged",
        "sa{sv}as", body);
    if (!sendAll(msg)) stop();
}

bool MprisService::takeQuitRequested() {
    bool v = quitRequested_;
    quitRequested_ = false;
    return v;
}

bool MprisService::takeRaiseRequested() {
    bool v = raiseRequested_;
    raiseRequested_ = false;
    return v;
}

}  // namespace telim::media
