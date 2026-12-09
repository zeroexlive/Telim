// Telim Completion B tests: secret chats, multi-account, close-to-tray
// setting, password hint, profile photo, MPRIS service. Pure logic +
// D-Bus wire round-trips over a socketpair (fake bus) — no display, no
// network, no real Telegram account.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_completion_b.cpp
//          src/data/model.cpp src/data/profile.cpp src/data/accounts.cpp
//          src/data/secret_chat.cpp src/media/mpris.cpp src/media/audio.cpp
//          src/media/ffmpeg_util.cpp src/ui/shell.cpp src/api/managers.cpp
//          src/tdlib_client.cpp -o /tmp/test_completion_b
//          $(pkg-config --cflags --libs libavformat libavcodec libswscale
//            libswresample libavfilter libavutil libpulse-simple)
//          -ltdjson -lcui && /tmp/test_completion_b

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "api/managers.h"
#include "data/accounts.h"
#include "data/model.h"
#include "data/secret_chat.h"
#include "media/audio.h"
#include "media/mpris.h"
#include "tdlib_client.h"
#include "ui/shell.h"

static int failures = 0;
static int checks = 0;
static int sectionStartFailures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static void beginSection(const char *name) {
    sectionStartFailures = failures;
    std::printf("--- %s\n", name);
}

static void endSection(const char *name) {
    if (failures == sectionStartFailures) {
        std::printf("PASS %s\n", name);
    } else {
        std::printf("FAIL %s\n", name);
    }
}

namespace {

using telim::Json;
using telim::data::SecretChat;
using telim::data::SecretChatState;

// ---------------------------------------------------------- secret chats
void testSecretChat() {
    beginSection("secret chat model");

    Json scJson;
    CHECK(telim::jsonParse(
        R"({"@type":"secretChat","id":7,"user_id":42,)"
        R"("state":{"@type":"secretChatStateReady"},"is_outbound":true,)"
        R"("key_hash":"aabbccddeeff0011","layer":123})",
        scJson));
    auto sc = telim::data::parseSecretChat(scJson);
    CHECK(sc.has_value());
    CHECK(sc->id == 7);
    CHECK(sc->userId == 42);
    CHECK(sc->state == SecretChatState::Ready);
    CHECK(sc->outbound);
    CHECK(sc->keyHash == "aabbccddeeff0011");
    CHECK(sc->layer == 123);
    CHECK(telim::data::secretChatStateName(SecretChatState::Ready) ==
          std::string("Ready"));
    CHECK(telim::data::secretChatStateName(SecretChatState::Pending) ==
          std::string("Pending"));
    CHECK(telim::data::secretChatStateName(SecretChatState::Closed) ==
          std::string("Closed"));
    // Only Ready claims encryption.
    CHECK(telim::data::secretChatEncryptionLabel(*sc).find("encrypted") !=
          std::string::npos);
    SecretChat pending;
    pending.state = SecretChatState::Pending;
    CHECK(telim::data::secretChatEncryptionLabel(pending).find(
              "not encrypted yet") != std::string::npos);
    SecretChat closed;
    closed.state = SecretChatState::Closed;
    CHECK(telim::data::secretChatEncryptionLabel(closed).find("closed") !=
          std::string::npos);
    SecretChat unknown;
    CHECK(telim::data::secretChatEncryptionLabel(unknown).find("unknown") !=
          std::string::npos);
    CHECK(telim::data::secretChatKeyFingerprint(*sc) == "aabbccdd");
    CHECK(telim::data::secretChatKeyFingerprint(pending).empty());

    // Pending / Closed states parse too.
    Json pendJson;
    CHECK(telim::jsonParse(
        R"({"@type":"secretChat","id":8,"user_id":43,)"
        R"("state":{"@type":"secretChatStatePending"},"is_outbound":false,)"
        R"("key_hash":"","layer":0})",
        pendJson));
    auto pend = telim::data::parseSecretChat(pendJson);
    CHECK(pend.has_value());
    CHECK(pend->state == SecretChatState::Pending);
    CHECK(!pend->outbound);

    // Wrong @type / missing id -> nullopt.
    Json wrong;
    CHECK(telim::jsonParse(R"({"@type":"chat","id":9})", wrong));
    CHECK(!telim::data::parseSecretChat(wrong).has_value());
    Json noId;
    CHECK(telim::jsonParse(R"({"@type":"secretChat","user_id":1})", noId));
    CHECK(!telim::data::parseSecretChat(noId).has_value());

    // Request builders carry the verified TDLib types + fields.
    Json create = telim::data::buildCreateNewSecretChatRequest(42);
    CHECK(create.tdType() == "createNewSecretChat");
    CHECK(create.find("user_id")->asInt() == 42);
    Json get = telim::data::buildGetSecretChatRequest(7);
    CHECK(get.tdType() == "getSecretChat");
    CHECK(get.find("secret_chat_id")->asInt() == 7);
    Json close = telim::data::buildCloseSecretChatRequest(7);
    CHECK(close.tdType() == "closeSecretChat");
    CHECK(close.find("secret_chat_id")->asInt() == 7);

    endSection("secret chat model");
}

void testSecretChatSession() {
    beginSection("secret chat session integration");
    telim::data::Session session;
    Json chatJson;
    CHECK(telim::jsonParse(
        R"({"@type":"chat","id":123,"title":"Bob",)"
        R"("type":{"@type":"chatTypeSecret","secret_chat_id":7,"user_id":42}})",
        chatJson));
    session.upsertChat(chatJson);
    const telim::data::Chat *chat = session.chat(123);
    CHECK(chat != nullptr);
    CHECK(chat->kind == "Secret");
    CHECK(chat->secretChatId == 7);
    CHECK(chat->isSecret());

    Json update;
    CHECK(telim::jsonParse(
        R"({"@type":"updateSecretChat","secret_chat":{"@type":"secretChat",)"
        R"("id":7,"user_id":42,"state":{"@type":"secretChatStateReady"},)"
        R"("is_outbound":true,"key_hash":"aabbccddeeff0011","layer":123}})",
        update));
    session.applySecretChatUpdate(update);
    const SecretChat *sc = session.secretChat(7);
    CHECK(sc != nullptr);
    CHECK(sc->state == SecretChatState::Ready);
    session.closeSecretChatLocal(7);
    CHECK(session.secretChat(7)->state == SecretChatState::Closed);
    session.clear();
    CHECK(session.secretChat(7) == nullptr);
    CHECK(session.chat(123) == nullptr);
    endSection("secret chat session integration");
}

// ---------------------------------------------------------- password hint
void testPasswordHint() {
    beginSection("password hint");
    // authorizationStateWaitPassword carries the hint (td_api.tl:267).
    Json wait;
    CHECK(telim::jsonParse(
        R"({"@type":"authorizationStateWaitPassword","password_hint":)"
        R"("my dog's name","has_recovery_email_address":false,)"
        R"("has_passport_data":false})",
        wait));
    CHECK(telim::authPasswordHint(wait) == "my dog's name");
    Json waitNoHint;
    CHECK(telim::jsonParse(
        R"({"@type":"authorizationStateWaitPassword","password_hint":"",)"
        R"("has_recovery_email_address":false,)"
        R"("has_passport_data":false})",
        waitNoHint));
    CHECK(telim::authPasswordHint(waitNoHint).empty());
    Json other;
    CHECK(telim::jsonParse(R"({"@type":"authorizationStateReady"})", other));
    CHECK(telim::authPasswordHint(other).empty());
    // getPasswordState -> password_hint (td_api.tl:303).
    Json state;
    CHECK(telim::jsonParse(
        R"({"@type":"passwordState","has_password":true,)"
        R"("password_hint":"first pet","has_recovery_email_address":true,)"
        R"("has_passport_data":false})",
        state));
    CHECK(telim::api::passwordHintFromState(state) == "first pet");
    Json noState;
    CHECK(telim::jsonParse(R"({"@type":"passwordState"})", noState));
    CHECK(telim::api::passwordHintFromState(noState).empty());
    endSection("password hint");
}

// ---------------------------------------------------------- profile photo
void testProfilePhoto() {
    beginSection("profile photo request");
    Json r = telim::api::buildSetProfilePhotoRequest("/tmp/me.jpg", false);
    CHECK(r.tdType() == "setProfilePhoto");
    CHECK(r.find("is_public")->asBool() == false);
    const Json *photo = r.find("photo");
    CHECK(photo != nullptr);
    CHECK(photo->tdType() == "inputChatPhotoStatic");
    const Json *file = photo->find("photo");
    CHECK(file != nullptr);
    CHECK(file->tdType() == "inputFileLocal");
    CHECK(file->find("path")->asString() == "/tmp/me.jpg");
    // Public photo variant.
    Json pub = telim::api::buildSetProfilePhotoRequest("/tmp/me.png", true);
    CHECK(pub.find("is_public")->asBool() == true);
    endSection("profile photo request");
}

// ---------------------------------------------------------- multi-account
void testAccounts() {
    beginSection("multi-account");
    std::string base = "/tmp/telim-test-accounts-" +
                       std::to_string(::getpid());
    std::string cfg = base + "/config";
    std::string data = base + "/data";
    ::mkdir(base.c_str(), 0700);
    telim::accounts::AccountManager mgr(cfg, data);
    CHECK(mgr.accounts().empty());
    CHECK(mgr.active() == nullptr);

    const telim::accounts::Account *a1 = mgr.add("", false);
    CHECK(a1 != nullptr);
    CHECK(a1->id == "acc1");
    CHECK(mgr.activeId() == "acc1");
    CHECK(a1->dataDir == data + "/accounts/acc1");
    const telim::accounts::Account *a2 = mgr.add("Work", false);
    CHECK(a2 != nullptr);
    CHECK(a2->label == "Work");
    CHECK(a2->dataDir == data + "/accounts/acc2");
    CHECK(a2->dataDir != a1->dataDir);
    CHECK(mgr.accounts().size() == 2);
    CHECK(telim::accounts::accountLimit(false) == 3);
    CHECK(telim::accounts::accountLimit(true) == 6);
    CHECK(mgr.canAdd(false));
    CHECK(mgr.add("", false) != nullptr);  // third (free limit)
    CHECK(!mgr.canAdd(false));
    CHECK(mgr.add("", false) == nullptr);  // over the free limit
    CHECK(mgr.canAdd(true));               // premium raises the limit

    CHECK(mgr.setActive("acc2"));
    CHECK(mgr.activeId() == "acc2");
    CHECK(!mgr.setActive("nope"));
    CHECK(mgr.activeId() == "acc2");
    mgr.updateLabel("acc2", "Personal");
    CHECK(mgr.active()->label == "Personal");

    // Removing the active account is refused (switch away first).
    std::string removedDir;
    CHECK(!mgr.remove("acc2", &removedDir));
    CHECK(mgr.setActive("acc1"));
    CHECK(mgr.remove("acc2", &removedDir));
    CHECK(removedDir == data + "/accounts/acc2");
    CHECK(mgr.accounts().size() == 2);

    // Persistence round-trip.
    mgr.save();
    telim::accounts::AccountManager mgr2(cfg, data);
    mgr2.load();
    CHECK(mgr2.accounts().size() == 2);
    CHECK(mgr2.activeId() == "acc1");
    CHECK(mgr2.account("acc3") != nullptr);

    // Unknown active id in the file falls back to the first account.
    std::string badCfg = base + "/badcfg";
    ::mkdir(badCfg.c_str(), 0700);
    FILE *f = std::fopen((badCfg + "/accounts.json").c_str(), "w");
    std::fprintf(f,
                 "{\"active\":\"ghost\",\"accounts\":[{\"id\":\"acc1\","
                 "\"label\":\"\",\"data_dir\":\"%s/accounts/acc1\","
                 "\"created_at\":1}]}",
                 data.c_str());
    std::fclose(f);
    telim::accounts::AccountManager mgr3(badCfg, data);
    mgr3.load();
    CHECK(mgr3.activeId() == "acc1");

    // Legacy adoption: an existing single-account dir is registered in
    // place as the first account, nothing moved.
    std::string legacy = base + "/legacy-tdlib";
    ::mkdir(legacy.c_str(), 0700);
    telim::accounts::AccountManager mgr4(base + "/cfg4", base + "/data4");
    mgr4.adoptLegacyDir(legacy);
    CHECK(mgr4.accounts().size() == 1);
    CHECK(mgr4.active()->dataDir == legacy);
    CHECK(mgr4.activeId() == "acc1");
    mgr4.adoptLegacyDir(legacy);  // no-op once non-empty
    CHECK(mgr4.accounts().size() == 1);
    endSection("multi-account");
}

// ---------------------------------------------------------- close-to-tray
void testCloseToTray() {
    beginSection("close-to-tray setting");
    std::string dir = "/tmp/telim-test-home-" + std::to_string(::getpid());
    ::mkdir(dir.c_str(), 0700);
    ::setenv("HOME", dir.c_str(), 1);
    telim::shell::Shell s;
    s.load();
    CHECK(!s.closeToTray());  // default off
    s.setCloseToTray(true);
    CHECK(s.closeToTray());
    telim::shell::Shell s2;
    s2.load();
    CHECK(s2.closeToTray());  // persisted in shell.conf
    s2.setCloseToTray(false);
    telim::shell::Shell s3;
    s3.load();
    CHECK(!s3.closeToTray());
    endSection("close-to-tray setting");
}

// ---------------------------------------------------------- MPRIS helpers
void testMprisHelpers() {
    beginSection("mpris helpers");
    using namespace telim::media;
    CHECK(mprisPlaybackStatus(TrackState::Playing) == "Playing");
    CHECK(mprisPlaybackStatus(TrackState::Starting) == "Playing");
    CHECK(mprisPlaybackStatus(TrackState::Resuming) == "Playing");
    CHECK(mprisPlaybackStatus(TrackState::Paused) == "Paused");
    CHECK(mprisPlaybackStatus(TrackState::Pausing) == "Paused");
    CHECK(mprisPlaybackStatus(TrackState::PausedAtEnd) == "Paused");
    CHECK(mprisPlaybackStatus(TrackState::Stopped) == "Stopped");
    CHECK(mprisPlaybackStatus(TrackState::StoppedAtEnd) == "Stopped");
    CHECK(mprisPlaybackStatus(TrackState::StoppedAtError) == "Stopped");
    CHECK(mprisPlaybackStatus(TrackState::StoppedAtStart) == "Stopped");
    CHECK(mprisPlaybackStatus(TrackState::Stopping) == "Stopped");
    CHECK(mprisLengthUs(1.5) == 1500000);
    CHECK(mprisLengthUs(0) == 0);

    TrackInfo info;
    info.title = "Song";
    info.artist = "Artist";
    info.duration = 200.5;
    info.messageId = 77;
    info.chatId = 5;
    MprisMetadata md = mprisMetadataFor(info);
    CHECK(md.hasTrack);
    CHECK(md.trackId == "/org/mpris/MediaPlayer2/track/77");
    CHECK(md.title == "Song");
    CHECK(md.artist == "Artist");
    CHECK(md.lengthUs == 200500000);
    TrackInfo empty;
    CHECK(!mprisMetadataFor(empty).hasTrack);
    TrackInfo msgOnly;
    msgOnly.messageId = 9;
    CHECK(mprisMetadataFor(msgOnly).hasTrack);
    endSection("mpris helpers");
}

// ---------------------------------------------------------- D-Bus wire
void testDbusWire() {
    beginSection("dbus wire round-trips");
    using namespace telim::media::dbus;

    // Method call -> parse recovers every field.
    std::vector<uint8_t> call = buildMethodCall(
        42, "org.mpris.MediaPlayer2.telim", "/org/mpris/MediaPlayer2",
        "org.mpris.MediaPlayer2.Player", "PlayPause", "", {});
    ParsedMessage pm;
    size_t consumed = 0;
    CHECK(parseMessage(call.data(), call.size(), pm, consumed));
    CHECK(consumed == call.size());
    CHECK(pm.type == 1);
    CHECK(pm.serial == 42);
    CHECK(pm.path == "/org/mpris/MediaPlayer2");
    CHECK(pm.interface == "org.mpris.MediaPlayer2.Player");
    CHECK(pm.member == "PlayPause");
    CHECK(pm.destination == "org.mpris.MediaPlayer2.telim");
    CHECK(pm.signature.empty());

    // Incomplete buffer -> false, consumed 0.
    ParsedMessage pm2;
    size_t c2 = 0;
    CHECK(!parseMessage(call.data(), 10, pm2, c2));
    CHECK(c2 == 0);
    // Trailing garbage after a full message parses the first only.
    std::vector<uint8_t> two = call;
    two.insert(two.end(), call.begin(), call.end());
    ParsedMessage pm3;
    size_t c3 = 0;
    CHECK(parseMessage(two.data(), two.size(), pm3, c3));
    CHECK(c3 == call.size());

    // Get reply with a variant body round-trips through Reader.
    VariantValue v = VariantValue::string("Playing");
    std::vector<uint8_t> ret = buildMethodReturn(
        42, ":1.1", "v", encodeVariantBody(v));
    ParsedMessage pr;
    size_t cr = 0;
    CHECK(parseMessage(ret.data(), ret.size(), pr, cr));
    CHECK(pr.type == 2);
    CHECK(pr.replySerial == 42);
    CHECK(pr.signature == "v");
    Reader rr(pr.body.data(), pr.body.size());
    VariantValue back;
    CHECK(rr.readVariant(back));
    CHECK(rr.ok());
    CHECK(back.type == 's');
    CHECK(back.str == "Playing");

    // a{sv} dict encode -> parse back (independent mini-walker over
    // the raw body: length, 8-aligned entries, key string, variant).
    std::vector<std::pair<std::string, VariantValue>> props;
    props.emplace_back("PlaybackStatus", VariantValue::string("Playing"));
    props.emplace_back("Volume", VariantValue::doubleValue(0.5));
    props.emplace_back("CanPlay", VariantValue::booleanValue(true));
    props.emplace_back("Metadata", VariantValue::dictValue({
        {"xesam:title", VariantValue::string("Song")},
        {"mpris:length", VariantValue::int64Value(200500000)},
    }));
    std::vector<uint8_t> dictBody = encodePropertiesDict(props);
    {
        // Walk the dict manually.
        size_t pos = 0;
        auto alignTo = [&](size_t n) {
            pos = (pos + n - 1) / n * n;
        };
        auto u32 = [&]() -> uint32_t {
            alignTo(4);
            uint32_t x = 0;
            std::memcpy(&x, dictBody.data() + pos, 4);
            pos += 4;
            return x;
        };
        auto str = [&]() -> std::string {
            uint32_t n = u32();
            std::string s((const char *)dictBody.data() + pos, n);
            pos += n + 1;
            return s;
        };
        uint32_t len = u32();
        size_t end = pos + len;
        int seen = 0;
        while (pos < end) {
            alignTo(8);
            std::string key = str();
            uint8_t sigLen = dictBody[pos++];
            std::string sig((const char *)dictBody.data() + pos, sigLen);
            pos += sigLen + 1;
            if (sig == "s") {
                std::string val = str();
                if (key == "PlaybackStatus") CHECK(val == "Playing");
                seen++;
            } else if (sig == "d") {
                alignTo(8);
                double d = 0;
                std::memcpy(&d, dictBody.data() + pos, 8);
                pos += 8;
                if (key == "Volume") CHECK(std::fabs(d - 0.5) < 1e-9);
                seen++;
            } else if (sig == "b") {
                alignTo(4);
                uint32_t b = u32();
                if (key == "CanPlay") CHECK(b == 1);
                seen++;
            } else if (sig == "a{sv}") {
                // Nested dict: skip its length-prefixed bytes.
                alignTo(4);
                uint32_t nlen = u32();
                pos += nlen;
                seen++;
            } else {
                CHECK(false);  // unexpected signature in the dict
                break;
            }
        }
        CHECK(seen == 4);
    }

    // Error reply.
    std::vector<uint8_t> err = buildError(
        7, ":1.1", "org.freedesktop.DBus.Error.NotSupported",
        "No playlist");
    ParsedMessage pe;
    size_t ce = 0;
    CHECK(parseMessage(err.data(), err.size(), pe, ce));
    CHECK(pe.type == 3);
    CHECK(pe.replySerial == 7);
    CHECK(pe.errorName == "org.freedesktop.DBus.Error.NotSupported");

    // Bus address parsing.
    std::string path;
    bool abstract = false;
    CHECK(parseBusAddress("unix:path=/run/user/1000/bus,guid=abc", path,
                          abstract));
    CHECK(path == "/run/user/1000/bus");
    CHECK(!abstract);
    CHECK(parseBusAddress("unix:abstract=/tmp/dbus-xyz,guid=abc", path,
                          abstract));
    CHECK(path == "/tmp/dbus-xyz");
    CHECK(abstract);
    CHECK(!parseBusAddress("tcp:host=127.0.0.1,port=1234", path, abstract));
    CHECK(!parseBusAddress("", path, abstract));

    // AUTH EXTERNAL line format.
    std::string auth = authExternalLine();
    CHECK(!auth.empty() && auth[0] == '\0');
    CHECK(auth.rfind("AUTH EXTERNAL ", 1) == 1);
    CHECK(auth.size() >= 2 && auth.compare(auth.size() - 2, 2, "\r\n") == 0);

    endSection("dbus wire round-trips");
}

// ---------------------------------------------------------- MPRIS service
// Fake session bus on the far end of a socketpair: answers the AUTH
// handshake (OK / Hello / RequestName), then sends GetAll, PlayPause
// and Quit and records the replies.
struct FakeBus {
    int fd = -1;
    std::atomic<bool> done{false};
    std::atomic<bool> handshakeOk{false};
    std::string getAllStatus;   // PlaybackStatus seen in the GetAll reply
    std::string getAllTitle;    // xesam:title seen in the GetAll reply
    bool sawPlayPauseReply = false;
    bool sawQuitReply = false;

    std::vector<uint8_t> buf;
    bool readSome(int timeoutMs) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(fd, &rf);
        struct timeval tv {};
        tv.tv_sec = timeoutMs / 1000;
        tv.tv_usec = (timeoutMs % 1000) * 1000;
        int r = ::select(fd + 1, &rf, nullptr, nullptr, &tv);
        if (r <= 0) return false;
        uint8_t tmp[4096];
        ssize_t n = ::recv(fd, tmp, sizeof tmp, 0);
        if (n <= 0) return false;
        buf.insert(buf.end(), tmp, tmp + n);
        return true;
    }
    bool readLine(std::string &line) {
        for (;;) {
            for (size_t i = 0; i + 1 < buf.size(); i++) {
                if (buf[i] == '\r' && buf[i + 1] == '\n') {
                    line.assign((const char *)buf.data(), i);
                    buf.erase(buf.begin(), buf.begin() + (long)(i + 2));
                    return true;
                }
            }
            if (!readSome(2000)) return false;
        }
    }
    bool readMessage(telim::media::dbus::ParsedMessage &pm) {
        for (;;) {
            size_t consumed = 0;
            if (telim::media::dbus::parseMessage(buf.data(), buf.size(), pm,
                                                 consumed)) {
                buf.erase(buf.begin(), buf.begin() + (long)consumed);
                return true;
            }
            if (!readSome(2000)) return false;
        }
    }
    // Read messages until the method return for `serial` arrives.
    // PropertiesChanged signals (type 4) are skipped — the service
    // emits one on the first pump(), before any reply.
    bool readReply(uint32_t serial,
                   telim::media::dbus::ParsedMessage &pm) {
        for (;;) {
            if (!readMessage(pm)) return false;
            if (pm.type == 2 && pm.replySerial == serial) return true;
        }
    }
    bool sendAll(const std::vector<uint8_t> &bytes) {
        size_t off = 0;
        while (off < bytes.size()) {
            ssize_t n = ::send(fd, bytes.data() + off, bytes.size() - off, 0);
            if (n <= 0) return false;
            off += (size_t)n;
        }
        return true;
    }
    bool sendStr(const std::string &s) {
        return sendAll(std::vector<uint8_t>(s.begin(), s.end()));
    }

    void run() {
        using namespace telim::media::dbus;
        std::string line;
        if (!readLine(line)) return;  // AUTH line
        // The line starts with a NUL byte, then "AUTH EXTERNAL <hex>".
        if (line.size() < 2 || line[0] != '\0' ||
            line.find("AUTH EXTERNAL") != 1)
            return;
        if (!sendStr("OK 1234567890abcdef\r\n")) return;
        if (!readLine(line)) return;  // BEGIN
        if (line != "BEGIN") return;
        ParsedMessage hello;
        if (!readMessage(hello)) return;
        if (hello.member != "Hello") return;
        // Reply to Hello with a unique name (string body, signature s).
        std::vector<uint8_t> body;
        auto putU32 = [&](uint32_t v) {
            body.push_back((uint8_t)(v & 0xff));
            body.push_back((uint8_t)((v >> 8) & 0xff));
            body.push_back((uint8_t)((v >> 16) & 0xff));
            body.push_back((uint8_t)((v >> 24) & 0xff));
        };
        auto putString = [&](const std::string &s) {
            putU32((uint32_t)s.size());
            body.insert(body.end(), s.begin(), s.end());
            body.push_back(0);
        };
        putString(":1.42");
        if (!sendAll(buildMethodReturn(hello.serial, "", "s", body)))
            return;
        ParsedMessage reqName;
        if (!readMessage(reqName)) return;
        if (reqName.member != "RequestName") return;
        std::vector<uint8_t> rbody;
        auto putU32b = [&](uint32_t v) {
            rbody.push_back((uint8_t)(v & 0xff));
            rbody.push_back((uint8_t)((v >> 8) & 0xff));
            rbody.push_back((uint8_t)((v >> 16) & 0xff));
            rbody.push_back((uint8_t)((v >> 24) & 0xff));
        };
        putU32b(1);  // primary owner
        if (!sendAll(buildMethodReturn(reqName.serial, "", "u", rbody)))
            return;
        handshakeOk = true;

        // --- test phase: GetAll Player, then PlayPause, then Quit.
        auto sendCall = [&](const std::string &member,
                            const std::string &interface,
                            const std::string &signature,
                            const std::vector<uint8_t> &cbody,
                            uint32_t serial) {
            return sendAll(buildMethodCall(
                serial, "", "/org/mpris/MediaPlayer2", interface, member,
                signature, cbody));
        };
        auto stringBody = [&](const std::string &s) {
            std::vector<uint8_t> b;
            uint32_t n = (uint32_t)s.size();
            b.push_back((uint8_t)(n & 0xff));
            b.push_back((uint8_t)((n >> 8) & 0xff));
            b.push_back((uint8_t)((n >> 16) & 0xff));
            b.push_back((uint8_t)((n >> 24) & 0xff));
            b.insert(b.end(), s.begin(), s.end());
            b.push_back(0);
            return b;
        };
        // GetAll org.mpris.MediaPlayer2.Player
        if (!sendCall("GetAll", "org.freedesktop.DBus.Properties", "s",
                      stringBody("org.mpris.MediaPlayer2.Player"), 100))
            return;
        ParsedMessage reply;
        if (!readReply(100, reply)) return;
        if (reply.type == 2 && reply.replySerial == 100) {
            // Walk the a{sv} body: find PlaybackStatus + Metadata title.
            const uint8_t *d = reply.body.data();
            size_t len = reply.body.size();
            size_t pos = 0;
            auto alignTo = [&](size_t n) {
                pos = (pos + n - 1) / n * n;
            };
            auto u32 = [&]() -> uint32_t {
                alignTo(4);
                uint32_t x = 0;
                std::memcpy(&x, d + pos, 4);
                pos += 4;
                return x;
            };
            auto str = [&]() -> std::string {
                uint32_t n = u32();
                std::string s((const char *)d + pos, n);
                pos += n + 1;
                return s;
            };
            uint32_t total = u32();
            size_t end = pos + total;
            while (pos < end && pos < len) {
                alignTo(8);
                std::string key = str();
                uint8_t sigLen = d[pos++];
                std::string sig((const char *)d + pos, sigLen);
                pos += sigLen + 1;
                if (sig == "s") {
                    std::string val = str();
                    if (key == "PlaybackStatus") getAllStatus = val;
                } else if (sig == "a{sv}") {
                    alignTo(4);
                    uint32_t nlen = u32();
                    size_t nend = pos + nlen;
                    while (pos < nend) {
                        alignTo(8);
                        std::string k2 = str();
                        uint8_t sl2 = d[pos++];
                        std::string sg2((const char *)d + pos, sl2);
                        pos += sl2 + 1;
                        if (sg2 == "s") {
                            std::string v2 = str();
                            if (k2 == "xesam:title") getAllTitle = v2;
                        } else if (sg2 == "x") {
                            alignTo(8);
                            pos += 8;
                        } else if (sg2 == "o") {
                            (void)str();
                        } else {
                            break;
                        }
                    }
                } else if (sig == "d") {
                    alignTo(8);
                    pos += 8;
                } else if (sig == "b" || sig == "u") {
                    alignTo(4);
                    pos += 4;
                } else if (sig == "as") {
                    alignTo(4);
                    uint32_t nlen = u32();
                    pos += nlen;
                } else {
                    break;
                }
            }
        }
        // PlayPause (no args).
        if (!sendCall("PlayPause", "org.mpris.MediaPlayer2.Player", "", {},
                      101))
            return;
        if (!readReply(101, reply)) return;
        sawPlayPauseReply = (reply.type == 2 && reply.replySerial == 101);
        // Quit (no args).
        if (!sendCall("Quit", "org.mpris.MediaPlayer2", "", {}, 102)) return;
        if (!readReply(102, reply)) return;
        sawQuitReply = (reply.type == 2 && reply.replySerial == 102);
        done = true;
    }
};

std::vector<int16_t> sinePcm(double seconds, double freq = 440.0) {
    int n = (int)(48000 * seconds);
    std::vector<int16_t> pcm((size_t)n * 2);
    for (int i = 0; i < n; i++) {
        int16_t v = (int16_t)(12000 * std::sin(2 * 3.141592653589793 *
                                               freq * i / 48000.0));
        pcm[(size_t)i * 2] = v;
        pcm[(size_t)i * 2 + 1] = v;
    }
    return pcm;
}

void testMprisService() {
    beginSection("mpris service over socketpair");
    using namespace telim::media;

    // No bus in this environment: start() must fail gracefully.
    {
        AudioEngine eng;
        CHECK(eng.init());
        MprisService svc;
        ::unsetenv("DBUS_SESSION_BUS_ADDRESS");
        CHECK(!svc.start(eng));
        CHECK(!svc.available());
        CHECK(!svc.lastError().empty());
        CHECK(!svc.takeQuitRequested());
    }

    // Fake bus on a socketpair.
    AudioEngine eng;
    CHECK(eng.init());
    TrackInfo info;
    info.title = "Test Song";
    info.artist = "Test Artist";
    info.duration = 5.0;
    info.messageId = 77;
    info.chatId = 5;
    CHECK(eng.playPcm(AudioSlot::Song, sinePcm(5.0), info, 0));
    CHECK(eng.state(AudioSlot::Song) == TrackState::Playing);

    int sv[2];
    CHECK(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
    FakeBus bus;
    bus.fd = sv[1];
    std::thread busThread([&bus]() { bus.run(); });

    MprisService svc;
    CHECK(svc.startWithFd(sv[0], eng));
    CHECK(svc.available());

    // Pump until the fake bus finishes (or 10 s — the test must not
    // hang if the service misbehaves).
    auto deadline = std::chrono::steady_clock::now() +
                    std::chrono::seconds(10);
    while (!bus.done &&
           std::chrono::steady_clock::now() < deadline) {
        svc.pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    CHECK(bus.handshakeOk);
    CHECK(bus.done);
    CHECK(bus.getAllStatus == "Playing");
    CHECK(bus.getAllTitle == "Test Song");
    CHECK(bus.sawPlayPauseReply);
    CHECK(bus.sawQuitReply);
    CHECK(eng.state(AudioSlot::Song) == TrackState::Paused);
    CHECK(svc.takeQuitRequested());
    CHECK(!svc.takeQuitRequested());  // one-shot
    svc.stop();
    CHECK(!svc.available());
    busThread.join();
    ::close(sv[1]);
    eng.stopAll();
    endSection("mpris service over socketpair");
}

}  // namespace

int main() {
    testSecretChat();
    testSecretChatSession();
    testPasswordHint();
    testProfilePhoto();
    testAccounts();
    testCloseToTray();
    testMprisHelpers();
    testDbusWire();
    testMprisService();
    std::printf("completion_b: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
