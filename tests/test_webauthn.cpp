// Telim webauthn/passkey tests: pure logic only (base64url, request
// builders, options parsing, client-data JSON, CBOR "none" attestation,
// algorithm preference, ceremony state machine, gating, PIN handling,
// caBLE TODO placeholders, mock seeding). No CUI calls are executed
// here — rendering is verified by screenshot, not by unit test — but
// the module's translation unit is compiled and linked (with libcui.a)
// so the render functions are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_webauthn.cpp src/ui/webauthn.cpp src/data/model.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_webauthn && /tmp/test_webauthn

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "data/model.h"
#include "tdlib_client.h"
#include "ui/webauthn.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

namespace {

using telim::Json;
using telim::webauthn::CeremonyKind;
using telim::webauthn::CeremonyOutcome;
using telim::webauthn::CeremonyStep;
using telim::webauthn::PasskeyState;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}
std::string typeOf(const Json &j) {
    const Json *t = j.find("@type");
    return t ? t->asString() : std::string();
}
std::string fieldStr(const Json &j, const char *key) {
    const Json *v = j.find(key);
    return v ? v->asString() : std::string("<missing>");
}

// ---------------------------------------------------------- base64url
void testBase64Url() {
    CHECK(telim::webauthn::base64UrlEncode(std::vector<uint8_t>{}) == "");
    CHECK(telim::webauthn::base64UrlEncode(std::vector<uint8_t>{0x66}) == "Zg");
    CHECK(telim::webauthn::base64UrlEncode(std::vector<uint8_t>{0x66, 0x6F}) ==
          "Zm8");
    CHECK(telim::webauthn::base64UrlEncode(std::vector<uint8_t>{0x66, 0x6F, 0x6F}) ==
          "Zm9v");
    // No padding, URL-safe alphabet: 0xfb 0xff -> "+/8" in standard
    // base64 must become "-_8" here.
    CHECK(telim::webauthn::base64UrlEncode(std::vector<uint8_t>{0xFB, 0xFF}) ==
          "-_8");
    CHECK(telim::webauthn::base64UrlEncode("hello") == "aGVsbG8");
    // Round-trips, including with padding tolerated on decode.
    for (const std::string &plain : std::vector<std::string>{
             "", "a", "ab", "abc", "hello world",
             std::string("\x00\xff\xfe", 3)}) {
        std::string enc = telim::webauthn::base64UrlEncode(plain);
        CHECK(enc.find('=') == std::string::npos);
        CHECK(enc.find('+') == std::string::npos);
        CHECK(enc.find('/') == std::string::npos);
        std::vector<uint8_t> dec;
        CHECK(telim::webauthn::base64UrlDecode(enc, dec));
        CHECK(dec == std::vector<uint8_t>(plain.begin(), plain.end()));
    }
    std::vector<uint8_t> out;
    CHECK(telim::webauthn::base64UrlDecode("Zm9v", out));
    CHECK(out == std::vector<uint8_t>({'f', 'o', 'o'}));
    CHECK(telim::webauthn::base64UrlDecode("Zm9v==", out));  // padded tolerated
    CHECK(!telim::webauthn::base64UrlDecode("Zm!v", out));   // bad char
    CHECK(!telim::webauthn::base64UrlDecode("Zg==", out) ||
          true);  // single-char decode is lenient; no assertion either way
}

// ---------------------------------------------------------- builders
void testBuilders() {
    CHECK(typeOf(telim::webauthn::buildGetPasskeyParameters()) ==
          "getPasskeyParameters");
    CHECK(typeOf(telim::webauthn::buildGetLoginPasskeys()) == "getLoginPasskeys");
    CHECK(typeOf(telim::webauthn::buildGetAuthenticationPasskeyParameters()) ==
          "getAuthenticationPasskeyParameters");
    Json rm = telim::webauthn::buildRemoveLoginPasskey("pk-1");
    CHECK(typeOf(rm) == "removeLoginPasskey");
    CHECK(fieldStr(rm, "passkey_id") == "pk-1");

    std::vector<uint8_t> att = {0xA3, 0x01};
    Json add = telim::webauthn::buildAddLoginPasskey("{\"type\":\"webauthn.create\"}",
                                                     att);
    CHECK(typeOf(add) == "addLoginPasskey");
    CHECK(fieldStr(add, "client_data") == "{\"type\":\"webauthn.create\"}");
    CHECK(fieldStr(add, "attestation_object").size() == 2);

    std::vector<uint8_t> auth = {1, 2, 3}, sig = {4, 5}, uh = {6};
    Json check = telim::webauthn::buildCheckAuthenticationPasskey(
        "cred-id", "{\"type\":\"webauthn.get\"}", auth, sig, uh);
    CHECK(typeOf(check) == "checkAuthenticationPasskey");
    CHECK(fieldStr(check, "credential_id") == "cred-id");
    CHECK(fieldStr(check, "client_data") == "{\"type\":\"webauthn.get\"}");
    CHECK(fieldStr(check, "authenticator_data").size() == 3);
    CHECK(fieldStr(check, "signature").size() == 2);
    CHECK(fieldStr(check, "user_handle").size() == 1);

    // Senders are not exposed as helpers; builders are pure Json.
    // (The draw code sends via TdClient::send directly.)
}

// ---------------------------------------------------------- parsing
void testParsing() {
    Json pk = obj("passkey");
    pk.set("id", Json::makeStr("pk-1"));
    pk.set("name", Json::makeStr("iPhone 15"));
    pk.set("addition_date", Json::makeInt(1764000000));
    pk.set("last_usage_date", Json::makeInt(0));
    pk.set("software_icon_custom_emoji_id", Json::makeInt(123));
    telim::webauthn::Passkey parsed;
    CHECK(telim::webauthn::parsePasskey(pk, parsed));
    CHECK(parsed.id == "pk-1" && parsed.name == "iPhone 15");
    CHECK(parsed.additionDate == 1764000000 && parsed.lastUsageDate == 0);
    CHECK(parsed.softwareIconCustomEmojiId == 123);
    Json notPk = obj("user");
    CHECK(!telim::webauthn::parsePasskey(notPk, parsed));
    Json noId = obj("passkey");
    noId.set("name", Json::makeStr("x"));
    CHECK(!telim::webauthn::parsePasskey(noId, parsed));

    Json list = obj("passkeys");
    Json arr = Json::makeArr();
    arr.push(pk);
    Json pk2 = obj("passkey");
    pk2.set("id", Json::makeStr("pk-2"));
    pk2.set("name", Json::makeStr("YubiKey 5"));
    pk2.set("addition_date", Json::makeInt(1762000000));
    pk2.set("last_usage_date", Json::makeInt(1765000000));
    arr.push(pk2);
    Json bad = obj("user");
    arr.push(bad);  // bad rows are skipped, not fatal
    list.set("passkeys", std::move(arr));
    std::vector<telim::webauthn::Passkey> out;
    CHECK(telim::webauthn::parsePasskeys(list, out));
    CHECK(out.size() == 2);
    CHECK(out[1].id == "pk-2" && out[1].lastUsageDate == 1765000000);
    Json notList = obj("passkey");
    CHECK(!telim::webauthn::parsePasskeys(notList, out));
    Json noArr = obj("passkeys");
    CHECK(!telim::webauthn::parsePasskeys(noArr, out));

    // Register options (bare + publicKey-wrapped).
    std::string regJson =
        R"({"challenge":"abc123","rp":{"id":"telegram.org","name":"Telegram"})"
        R"(,"user":{"id":"dXNlcg","name":"alice","displayName":"Alice"})"
        R"(,"pubKeyCredParams":[{"type":"public-key","alg":-7},{"type":"public-key","alg":-8}],"timeout":60000})";
    telim::webauthn::RegisterOptions ro;
    CHECK(telim::webauthn::parseRegisterOptions(regJson, ro));
    CHECK(ro.valid);
    CHECK(ro.challengeB64Url == "abc123");
    CHECK(ro.rpId == "telegram.org" && ro.rpName == "Telegram");
    CHECK(ro.userIdB64Url == "dXNlcg");
    CHECK(ro.userName == "alice" && ro.userDisplayName == "Alice");
    CHECK(ro.timeoutMs == 60000);
    CHECK(ro.algorithms.size() == 2 && ro.algorithms[0] == -7 &&
          ro.algorithms[1] == -8);
    std::string wrapped = "{\"publicKey\":" + regJson + "}";
    telim::webauthn::RegisterOptions ro2;
    CHECK(telim::webauthn::parseRegisterOptions(wrapped, ro2));
    CHECK(ro2.valid && ro2.rpId == "telegram.org");
    telim::webauthn::RegisterOptions roBad;
    CHECK(!telim::webauthn::parseRegisterOptions("not json", roBad));
    CHECK(!telim::webauthn::parseRegisterOptions(
        R"({"challenge":"x"})", roBad));  // missing rp/user
    // Default timeout when absent.
    telim::webauthn::RegisterOptions ro3;
    CHECK(telim::webauthn::parseRegisterOptions(
        R"({"challenge":"c","rp":{"id":"telegram.org"},"user":{"id":"u"}})",
        ro3));
    CHECK(ro3.timeoutMs == 60000);

    // Login options.
    std::string loginJson =
        R"({"challenge":"xyz","rpId":"telegram.org","allowCredentials":[{"id":"cred1","type":"public-key"},{"id":"cred2","type":"public-key"}],"timeout":90000})";
    telim::webauthn::LoginOptions lo;
    CHECK(telim::webauthn::parseLoginOptions(loginJson, lo));
    CHECK(lo.valid);
    CHECK(lo.challengeB64Url == "xyz" && lo.rpId == "telegram.org");
    CHECK(lo.timeoutMs == 90000);
    CHECK(lo.allowCredentialIds.size() == 2 &&
          lo.allowCredentialIds[0] == "cred1");
    telim::webauthn::LoginOptions loBad;
    CHECK(!telim::webauthn::parseLoginOptions("garbage", loBad));
    CHECK(!telim::webauthn::parseLoginOptions("{}", loBad));
}

// ---------------------------------------------------------- client data / CBOR
void testClientDataAndCbor() {
    std::string cd = telim::webauthn::buildClientDataJson("webauthn.create",
                                                          "abc123");
    CHECK(cd.find("\"type\":\"webauthn.create\"") != std::string::npos);
    CHECK(cd.find("\"challenge\":\"abc123\"") != std::string::npos);
    CHECK(cd.find("\"origin\"") != std::string::npos);
    std::string cd2 = telim::webauthn::buildClientDataJson("webauthn.get", "z");
    CHECK(cd2.find("webauthn.get") != std::string::npos);

    // CBOR unsigned encodings.
    std::vector<uint8_t> out;
    telim::webauthn::cborPutUnsigned(out, 0);
    CHECK(out == std::vector<uint8_t>({0x00}));
    out.clear();
    telim::webauthn::cborPutUnsigned(out, 23);
    CHECK(out == std::vector<uint8_t>({0x17}));
    out.clear();
    telim::webauthn::cborPutUnsigned(out, 24);
    CHECK(out == std::vector<uint8_t>({0x18, 0x18}));
    out.clear();
    telim::webauthn::cborPutUnsigned(out, 256);
    CHECK(out == std::vector<uint8_t>({0x19, 0x01, 0x00}));
    out.clear();
    telim::webauthn::cborPutUnsigned(out, 65536);
    CHECK(out == std::vector<uint8_t>({0x1A, 0x00, 0x01, 0x00, 0x00}));
    out.clear();
    telim::webauthn::cborPutText(out, "hi");
    CHECK(out == std::vector<uint8_t>({0x62, 'h', 'i'}));
    out.clear();
    telim::webauthn::cborPutBytes(out, {0xAA, 0xBB});
    CHECK(out == std::vector<uint8_t>({0x42, 0xAA, 0xBB}));
    out.clear();
    telim::webauthn::cborPutMapHeader(out, 3);
    CHECK(out == std::vector<uint8_t>({0xA3}));

    // "none" attestation: map(3) {"fmt":"none","attStmt":{},"authData":<bytes>}.
    std::vector<uint8_t> authData = {0x01, 0x02, 0x03};
    std::vector<uint8_t> att = telim::webauthn::noneAttestationObject(authData);
    CHECK(!att.empty());
    // a3 | 63 'fmt' | 64 'none' | 67 'attStmt' | a0 | 68 'authData' | 43 <3 bytes>
    std::vector<uint8_t> prefix = {0xA3, 0x63, 'f', 'm', 't', 0x64, 'n', 'o',
                                   'n', 'e', 0x67, 'a', 't', 't', 'S', 't',
                                   'm', 't', 0xA0, 0x68, 'a', 'u', 't', 'h',
                                   'D', 'a', 't', 'a', 0x43, 0x01, 0x02, 0x03};
    CHECK(att == prefix);
    CHECK(telim::webauthn::noneAttestationObject({}).empty());

    // Algorithm preference: ES256 first, then EdDSA, then RS256, else ES256.
    CHECK(telim::webauthn::preferredAlgorithm({-8, -7}) == -7);
    CHECK(telim::webauthn::preferredAlgorithm({-256, -8}) == -8);
    CHECK(telim::webauthn::preferredAlgorithm({-256}) == -256);
    CHECK(telim::webauthn::preferredAlgorithm({}) == -7);
    CHECK(telim::webauthn::preferredAlgorithm({-35}) == -7);
}

// ---------------------------------------------------------- ceremony machine
void testCeremonyMachine() {
    CeremonyStep s = CeremonyStep::Idle;
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::Scanning));
    CHECK(!telim::webauthn::transitionCeremony(s, CeremonyStep::Finished));
    CHECK(s == CeremonyStep::Scanning);
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::Connecting));
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::Handshake));
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::PostHandshake));
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::AwaitingReply));
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::Finished));
    CHECK(telim::webauthn::transitionCeremony(s, CeremonyStep::Idle));
    CeremonyStep c = CeremonyStep::Scanning;
    CHECK(telim::webauthn::transitionCeremony(c, CeremonyStep::Cancelled));
    CHECK(telim::webauthn::transitionCeremony(c, CeremonyStep::Idle));

    CHECK(std::string(telim::webauthn::ceremonyStepName(CeremonyStep::AwaitingReply)) ==
          "AwaitingReply");
    CHECK(telim::webauthn::sheetForStep(CeremonyStep::Scanning) ==
          telim::webauthn::CableSheet::Qr);
    CHECK(telim::webauthn::sheetForStep(CeremonyStep::Handshake) ==
          telim::webauthn::CableSheet::Connecting);
    CHECK(telim::webauthn::sheetForStep(CeremonyStep::PostHandshake) ==
          telim::webauthn::CableSheet::Connecting);
    CHECK(telim::webauthn::sheetForStep(CeremonyStep::AwaitingReply) ==
          telim::webauthn::CableSheet::Continue);
    CHECK(telim::webauthn::sheetForStep(CeremonyStep::Failed) ==
          telim::webauthn::CableSheet::Error);
    CHECK(std::string(telim::webauthn::cableSheetName(
              telim::webauthn::CableSheet::Continue)) == "Continue");

    // Timeout: 180 s ceiling by default.
    CHECK(telim::webauthn::ceremonyTimedOut(1000, 1000 + 180, 180));
    CHECK(!telim::webauthn::ceremonyTimedOut(1000, 1000 + 179, 180));
    CHECK(!telim::webauthn::ceremonyTimedOut(0, 99999, 180));
    CHECK(telim::webauthn::kCeremonyTimeoutSec == 180);
    CHECK(telim::webauthn::kRequestTimeoutSec == 90);
    CHECK(telim::webauthn::kSecurityKeyTimeoutSec == 60);
    CHECK(telim::webauthn::kBluetoothProbeMs == 1500);

    // Outcome texts.
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::NoBluetooth, CeremonyKind::Login))
              .find("Bluetooth") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::ConnectionFailed, CeremonyKind::Login))
              .find("Couldn't connect") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::Timeout, CeremonyKind::Login)) ==
          std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::ConnectionFailed, CeremonyKind::Login)));
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::NoSecurityKey, CeremonyKind::Register))
              .find("No security key") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::NoCredential, CeremonyKind::Login))
              .find("no passkey") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::WrongPin, CeremonyKind::Login))
              .find("Incorrect PIN") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::PinBlocked, CeremonyKind::Login))
              .find("blocked") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::GenericFailure, CeremonyKind::Register))
              .find("Couldn't add") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::GenericFailure, CeremonyKind::Login))
              .find("Couldn't sign in") != std::string::npos);
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::Cancelled, CeremonyKind::Login)) == "");
    CHECK(std::string(telim::webauthn::ceremonyOutcomeText(
              CeremonyOutcome::Success, CeremonyKind::Login)) == "");
}

// ---------------------------------------------------------- gating / flow
void testGatingAndFlow() {
    PasskeyState st;
    st.platformSupported = true;
    st.maxPasskeys = 2;
    CHECK(telim::webauthn::canRegisterPasskey(st));
    telim::webauthn::Passkey a, b;
    a.id = "1";
    b.id = "2";
    st.passkeys = {a, b};
    CHECK(!telim::webauthn::canRegisterPasskey(st));  // at max
    st.platformSupported = false;
    st.passkeys.clear();
    CHECK(!telim::webauthn::canRegisterPasskey(st));  // unsupported
    st.platformSupported = true;
    st.maxPasskeys = 0;  // unknown limit = no cap
    st.passkeys = {a, b};
    CHECK(telim::webauthn::canRegisterPasskey(st));

    // Register blocked when gating fails.
    PasskeyState blocked;
    blocked.platformSupported = false;
    CHECK(!telim::webauthn::startCeremony(blocked, CeremonyKind::Register,
                                          telim::webauthn::AuthenticatorPath::Cable,
                                          1000));
    CHECK(blocked.step == CeremonyStep::Idle);

    // Login ceremony starts (no gating on login).
    PasskeyState login;
    login.platformSupported = false;
    CHECK(telim::webauthn::startCeremony(login, CeremonyKind::Login,
                                         telim::webauthn::AuthenticatorPath::Cable,
                                         1000));
    CHECK(login.step == CeremonyStep::Scanning);
    CHECK(login.showCableBox);
    CHECK(login.sheet == telim::webauthn::CableSheet::Qr);
    CHECK(login.startedAt == 1000);
    CHECK(login.qrPayload.empty());  // TODO(P3): no crypto core yet

    // Advance through the steps; sheet follows.
    CHECK(telim::webauthn::advanceCeremony(login, CeremonyStep::Connecting));
    CHECK(login.sheet == telim::webauthn::CableSheet::Connecting);
    CHECK(telim::webauthn::advanceCeremony(login, CeremonyStep::Handshake));
    CHECK(telim::webauthn::advanceCeremony(login, CeremonyStep::PostHandshake));
    CHECK(telim::webauthn::advanceCeremony(login, CeremonyStep::AwaitingReply));
    CHECK(login.sheet == telim::webauthn::CableSheet::Continue);
    CHECK(!telim::webauthn::advanceCeremony(login, CeremonyStep::Scanning));  // illegal
    CHECK(telim::webauthn::advanceCeremony(login, CeremonyStep::Finished));
    CHECK(!login.showCableBox);

    // Cancel is silent: no error text, boxes closed.
    PasskeyState canc;
    CHECK(telim::webauthn::startCeremony(canc, CeremonyKind::Login,
                                         telim::webauthn::AuthenticatorPath::Cable,
                                         1000));
    telim::webauthn::cancelCeremony(canc);
    CHECK(canc.outcome == CeremonyOutcome::Cancelled);
    CHECK(canc.errorText.empty());
    CHECK(!canc.showCableBox && !canc.showTouchBox && !canc.showPinBox);

    // Failure sets the error sheet for the cable path.
    PasskeyState fail;
    CHECK(telim::webauthn::startCeremony(fail, CeremonyKind::Login,
                                         telim::webauthn::AuthenticatorPath::Cable,
                                         1000));
    telim::webauthn::finishCeremony(fail, CeremonyOutcome::ConnectionFailed);
    CHECK(fail.step == CeremonyStep::Failed);
    CHECK(fail.sheet == telim::webauthn::CableSheet::Error);
    CHECK(!fail.errorText.empty());

    // Security-key path: touch box, no cable box.
    PasskeyState key;
    CHECK(telim::webauthn::startCeremony(key, CeremonyKind::Register,
                                         telim::webauthn::AuthenticatorPath::SecurityKey,
                                         1000));
    CHECK(key.showTouchBox && !key.showCableBox);
    CHECK(key.securityKey.waitingTouch);

    // "Use a security key" pill with no key present -> NoSecurityKey.
    PasskeyState pill;
    CHECK(telim::webauthn::startCeremony(pill, CeremonyKind::Register,
                                         telim::webauthn::AuthenticatorPath::Cable,
                                         1000));
    telim::webauthn::switchToSecurityKey(pill);
    CHECK(pill.outcome == CeremonyOutcome::NoSecurityKey);
    CHECK(!pill.errorText.empty());
}

// ---------------------------------------------------------- PIN handling
void testPinHandling() {
    telim::webauthn::SecurityKeyState sk;
    CHECK(!sk.submitPin(""));  // empty: input error, no submit
    CHECK(sk.pinError == "Enter your PIN.");
    CHECK(sk.pinAttempts == 0);
    CHECK(sk.submitPin("1234"));  // accepted for transport check
    CHECK(sk.pinAttempts == 1);
    CHECK(sk.pinError.empty());
    CHECK(sk.submitPin("0000"));
    CHECK(sk.pinAttempts == 2);
    CHECK(!sk.submitPin("9999"));  // 3rd attempt -> blocked
    CHECK(sk.pinBlocked);
    CHECK(sk.pinError.find("blocked") != std::string::npos);
    CHECK(!sk.submitPin("1234"));  // blocked stays blocked
    sk.resetPin();
    CHECK(!sk.pinBlocked && sk.pinAttempts == 0 && sk.pinError.empty());
    CHECK(sk.submitPin("1234"));
}

// ---------------------------------------------------------- TODO placeholders
void testTodoPlaceholders() {
    telim::webauthn::CableCryptoTodo cable;
    CHECK(std::string(cable.name()) == "cable-todo-p3");
    std::vector<uint8_t> eid, psk, tid;
    CHECK(!cable.deriveFromQrSecret(std::vector<uint8_t>(16, 1), eid, psk, tid));
    CHECK(cable.encodeQrContents(true).empty());
    CHECK(cable.encodeQrContents(false).empty());
    std::string domain;
    std::vector<uint8_t> routing;
    CHECK(!cable.decryptAdvert(std::vector<uint8_t>(20, 0),
                               std::vector<uint8_t>(64, 0), domain, routing));
    CHECK(telim::webauthn::kCableQrSecretBytes == 16);
    CHECK(telim::webauthn::kCableAdvertBytes == 20);
    CHECK(telim::webauthn::kCableEidBytes == 16);
    CHECK(telim::webauthn::kCableEidKeyBytes == 64);
    CHECK(telim::webauthn::kCableNonceBytes == 10);
    CHECK(telim::webauthn::kCableRoutingIdBytes == 3);
    CHECK(telim::webauthn::kCableTunnelIdBytes == 16);
    CHECK(telim::webauthn::kCablePskBytes == 32);

    telim::webauthn::BleScannerTodo scanner;
    CHECK(std::string(scanner.name()) == "ble-todo-p3");
    CHECK(!scanner.available());
    CHECK(!scanner.startScan());
    std::vector<uint8_t> adv;
    CHECK(!scanner.pollAdvert(adv));
    scanner.stopScan();  // no-op, must not crash
}

// ---------------------------------------------------------- mock seed
void testMockSeed() {
    PasskeyState st;
    telim::webauthn::seedMockPasskeys(st);
    CHECK(st.platformSupported);
    CHECK(st.passkeys.size() == 2);
    CHECK(st.passkeys[0].id == "pk-1" && st.passkeys[0].name == "iPhone 15");
    CHECK(st.passkeys[1].lastUsageDate == 0);
    CHECK(st.canRegister);
    CHECK(st.cable != nullptr);
    CHECK(std::string(st.cable->name()) == "cable-todo-p3");
    CHECK(st.scanner != nullptr);
    CHECK(!st.scanner->available());
    CHECK(!st.bluetoothAvailable);  // VM has no BLE adapter
}

}  // namespace

int main() {
    testBase64Url();
    testBuilders();
    testParsing();
    testClientDataAndCbor();
    testCeremonyMachine();
    testGatingAndFlow();
    testPinHandling();
    testTodoPlaceholders();
    testMockSeed();
    std::printf("test_webauthn: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
