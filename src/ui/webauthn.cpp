// Telim — webauthn/ implementation (fresh code; see webauthn.h).
//
// TODO(P3) — caBLE from scratch: CableCryptoTodo / BleScannerTodo are
// placeholders. The open package is: Noise handshake + CTAP2/CBOR over
// a WebSocket tunnel, QR contents encoding, BLE advert decryption,
// and the three OS BLE scanners (Linux BlueZ/D-Bus, macOS
// CoreBluetooth, Windows WinRT). Until they land, the caBLE QR sheet
// says so honestly and offers the security-key path.
// TODO(P3) — libfido2 HID transport: the touch/PIN dialogs and state
// machine here are real, but no HID calls exist yet; the security-key
// path reports "key not present" until the transport lands.
// UNVERIFIED — client-data origin ("https://telegram.org", see
// buildClientDataJson) and the max wrong-PIN count (kMaxPinAttempts)
// must be confirmed before live use; both are flagged where used.

#include "ui/webauthn.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace telim::webauthn {

namespace {

using telim::data::Session;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

std::string jsonStr(const Json &o, const char *key) {
    const Json *v = o.find(key);
    return v ? v->asString() : std::string();
}
int64_t jsonInt(const Json &o, const char *key, int64_t fallback = 0) {
    const Json *v = o.find(key);
    return v ? v->asInt(fallback) : fallback;
}

int64_t nowUnix() { return (int64_t)std::time(nullptr); }

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool smallButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.variant = CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

bool dangerButton(cui_ctx *ui, const char *label) {
    cui_button_opts o{};
    o.variant = CUI_BUTTON_DANGER;
    return cui_button_ex(ui, label, &o);
}

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

std::string dateLabel(int32_t unixSeconds) {
    if (unixSeconds <= 0) return "never";
    std::time_t t = (std::time_t)unixSeconds;
    std::tm tmv{};
    localtime_r(&t, &tmv);
    char buf[64];
    std::strftime(buf, sizeof buf, "%d %b %Y", &tmv);
    return buf;
}

void toastLine(cui_ctx *ui, PasskeyState &state) {
    if (state.toast.empty() || state.toastUntil == 0) return;
    if (nowUnix() > state.toastUntil) {
        state.toast.clear();
        return;
    }
    cui_text_ex(ui, state.toast.c_str(), nullptr);
}

}  // namespace

// ------------------------------------------------------------ base64url
namespace {
const char kB64Url[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
}

std::string base64UrlEncode(const std::vector<uint8_t> &data) {
    std::string out;
    for (size_t i = 0; i < data.size(); i += 3) {
        uint32_t v = (uint32_t)data[i] << 16;
        if (i + 1 < data.size()) v |= (uint32_t)data[i + 1] << 8;
        if (i + 2 < data.size()) v |= data[i + 2];
        out += kB64Url[(v >> 18) & 63];
        out += kB64Url[(v >> 12) & 63];
        if (i + 1 < data.size()) out += kB64Url[(v >> 6) & 63];
        if (i + 2 < data.size()) out += kB64Url[v & 63];
    }
    return out;  // no padding, per WebAuthn base64url
}

std::string base64UrlEncode(const std::string &data) {
    return base64UrlEncode(
        std::vector<uint8_t>(data.begin(), data.end()));
}

bool base64UrlDecode(const std::string &text, std::vector<uint8_t> &out) {
    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '-') return 62;
        if (c == '_') return 63;
        return -1;
    };
    out.clear();
    uint32_t acc = 0;
    int nbits = 0;
    for (char c : text) {
        if (c == '=') break;  // tolerate padding
        int v = val(c);
        if (v < 0) return false;
        acc = (acc << 6) | (uint32_t)v;
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            out.push_back((uint8_t)((acc >> nbits) & 0xFF));
        }
    }
    return true;
}

// ------------------------------------------------------------ request builders
Json buildGetPasskeyParameters() { return obj("getPasskeyParameters"); }

Json buildAddLoginPasskey(const std::string &clientDataJson,
                          const std::vector<uint8_t> &attestationObject) {
    Json req = obj("addLoginPasskey");
    req.set("client_data", Json::makeStr(clientDataJson));
    std::string raw(attestationObject.begin(), attestationObject.end());
    req.set("attestation_object", Json::makeStr(raw));
    return req;
}

Json buildGetLoginPasskeys() { return obj("getLoginPasskeys"); }

Json buildRemoveLoginPasskey(const std::string &passkeyId) {
    Json req = obj("removeLoginPasskey");
    req.set("passkey_id", Json::makeStr(passkeyId));
    return req;
}

Json buildGetAuthenticationPasskeyParameters() {
    return obj("getAuthenticationPasskeyParameters");
}

Json buildCheckAuthenticationPasskey(
    const std::string &credentialIdB64Url, const std::string &clientDataJson,
    const std::vector<uint8_t> &authenticatorData,
    const std::vector<uint8_t> &signature,
    const std::vector<uint8_t> &userHandle) {
    Json req = obj("checkAuthenticationPasskey");
    req.set("credential_id", Json::makeStr(credentialIdB64Url));
    req.set("client_data", Json::makeStr(clientDataJson));
    req.set("authenticator_data",
            Json::makeStr(std::string(authenticatorData.begin(),
                                      authenticatorData.end())));
    req.set("signature",
            Json::makeStr(std::string(signature.begin(), signature.end())));
    req.set("user_handle",
            Json::makeStr(std::string(userHandle.begin(), userHandle.end())));
    return req;
}

// ------------------------------------------------------------ parsing
bool parsePasskey(const Json &passkeyObj, Passkey &out) {
    if (passkeyObj.tdType() != "passkey") return false;
    out.id = jsonStr(passkeyObj, "id");
    out.name = jsonStr(passkeyObj, "name");
    out.additionDate = (int32_t)jsonInt(passkeyObj, "addition_date");
    out.lastUsageDate = (int32_t)jsonInt(passkeyObj, "last_usage_date");
    out.softwareIconCustomEmojiId =
        jsonInt(passkeyObj, "software_icon_custom_emoji_id");
    return !out.id.empty();
}

bool parsePasskeys(const Json &passkeysObj, std::vector<Passkey> &out) {
    if (passkeysObj.tdType() != "passkeys") return false;
    const Json *list = passkeysObj.find("passkeys");
    if (!list || !list->isArray()) return false;
    out.clear();
    for (const Json &p : list->arr) {
        Passkey pk;
        if (parsePasskey(p, pk)) out.push_back(pk);
    }
    return true;
}

namespace {
// The options JSON may be bare or wrapped in a "publicKey" object
// (WebAuthn's PublicKeyCredentialCreationOptions shape). Accept both.
const Json *unwrapOptions(const Json &root) {
    if (root.find("publicKey")) return root.find("publicKey");
    return &root;
}
}  // namespace

bool parseRegisterOptions(const std::string &jsonText, RegisterOptions &out) {
    Json root;
    if (!jsonParse(jsonText, root)) return false;
    const Json *o = unwrapOptions(root);
    out = RegisterOptions{};
    out.challengeB64Url = jsonStr(*o, "challenge");
    const Json *rp = o->find("rp");
    if (rp) {
        out.rpId = jsonStr(*rp, "id");
        out.rpName = jsonStr(*rp, "name");
    }
    const Json *user = o->find("user");
    if (user) {
        out.userIdB64Url = jsonStr(*user, "id");
        out.userName = jsonStr(*user, "name");
        out.userDisplayName = jsonStr(*user, "displayName");
    }
    const Json *params = o->find("pubKeyCredParams");
    if (params && params->isArray()) {
        for (const Json &p : params->arr) {
            int64_t alg = jsonInt(p, "alg", 0);
            if (alg != 0) out.algorithms.push_back((int32_t)alg);
        }
    }
    int64_t timeout = jsonInt(*o, "timeout", 60000);
    out.timeoutMs = (int32_t)timeout;
    out.valid = !out.challengeB64Url.empty() && !out.rpId.empty() &&
                !out.userIdB64Url.empty();
    return out.valid;
}

bool parseLoginOptions(const std::string &jsonText, LoginOptions &out) {
    Json root;
    if (!jsonParse(jsonText, root)) return false;
    const Json *o = unwrapOptions(root);
    out = LoginOptions{};
    out.challengeB64Url = jsonStr(*o, "challenge");
    out.rpId = jsonStr(*o, "rpId");
    if (out.rpId.empty()) {
        const Json *rp = o->find("rp");
        if (rp) out.rpId = jsonStr(*rp, "id");
    }
    const Json *allow = o->find("allowCredentials");
    if (allow && allow->isArray()) {
        for (const Json &c : allow->arr) {
            std::string id = jsonStr(c, "id");
            if (!id.empty()) out.allowCredentialIds.push_back(id);
        }
    }
    int64_t timeout = jsonInt(*o, "timeout", 60000);
    out.timeoutMs = (int32_t)timeout;
    out.valid = !out.challengeB64Url.empty();
    return out.valid;
}

// ------------------------------------------------------------ client data
std::string buildClientDataJson(const std::string &type,
                                const std::string &challengeB64Url) {
    // UNVERIFIED origin — see the header note. The type + challenge
    // shape is verified (webauthn.md §4).
    std::string out = "{\"type\":\"";
    out += type;
    out += "\",\"challenge\":\"";
    out += challengeB64Url;
    out += "\",\"origin\":\"https://telegram.org\"}";
    return out;
}

// ------------------------------------------------------------ CBOR
void cborPutUnsigned(std::vector<uint8_t> &out, uint64_t value) {
    if (value < 24) {
        out.push_back((uint8_t)value);
    } else if (value < 256) {
        out.push_back(0x18);
        out.push_back((uint8_t)value);
    } else if (value < 65536) {
        out.push_back(0x19);
        out.push_back((uint8_t)(value >> 8));
        out.push_back((uint8_t)value);
    } else if (value < 4294967296ULL) {
        out.push_back(0x1A);
        for (int i = 3; i >= 0; i--)
            out.push_back((uint8_t)(value >> (8 * i)));
    } else {
        out.push_back(0x1B);
        for (int i = 7; i >= 0; i--)
            out.push_back((uint8_t)(value >> (8 * i)));
    }
}

namespace {
void cborPutHeader(std::vector<uint8_t> &out, uint8_t major, uint64_t value) {
    if (value < 24) {
        out.push_back((uint8_t)((major << 5) | value));
    } else if (value < 256) {
        out.push_back((uint8_t)((major << 5) | 24));
        out.push_back((uint8_t)value);
    } else if (value < 65536) {
        out.push_back((uint8_t)((major << 5) | 25));
        out.push_back((uint8_t)(value >> 8));
        out.push_back((uint8_t)value);
    } else {
        out.push_back((uint8_t)((major << 5) | 26));
        for (int i = 3; i >= 0; i--)
            out.push_back((uint8_t)(value >> (8 * i)));
    }
}
}  // namespace

void cborPutText(std::vector<uint8_t> &out, const std::string &text) {
    cborPutHeader(out, 3, text.size());
    out.insert(out.end(), text.begin(), text.end());
}

void cborPutBytes(std::vector<uint8_t> &out,
                  const std::vector<uint8_t> &data) {
    cborPutHeader(out, 2, data.size());
    out.insert(out.end(), data.begin(), data.end());
}

void cborPutMapHeader(std::vector<uint8_t> &out, size_t count) {
    cborPutHeader(out, 5, count);
}

std::vector<uint8_t> noneAttestationObject(
    const std::vector<uint8_t> &authenticatorData) {
    if (authenticatorData.empty()) return {};
    std::vector<uint8_t> out;
    cborPutMapHeader(out, 3);
    cborPutText(out, "fmt");
    cborPutText(out, "none");
    cborPutText(out, "attStmt");
    cborPutMapHeader(out, 0);
    cborPutText(out, "authData");
    cborPutBytes(out, authenticatorData);
    return out;
}

int32_t preferredAlgorithm(const std::vector<int32_t> &algorithms) {
    for (int32_t a : algorithms)
        if (a == -7) return -7;  // ES256 first
    for (int32_t a : algorithms)
        if (a == -8) return -8;  // EdDSA
    for (int32_t a : algorithms)
        if (a == -256) return -256;  // RS256
    return -7;  // else ES256
}

// ------------------------------------------------------------ ceremony
const char *ceremonyOutcomeText(CeremonyOutcome outcome, CeremonyKind kind) {
    switch (outcome) {
        case CeremonyOutcome::Success: return "";
        case CeremonyOutcome::Cancelled: return "";
        case CeremonyOutcome::NoBluetooth:
            return "Bluetooth is unavailable. Turn on Bluetooth to sign "
                   "in with a phone.";
        case CeremonyOutcome::ConnectionFailed:
        case CeremonyOutcome::Timeout:
            return "Couldn't connect to your phone. Please try again.";
        case CeremonyOutcome::NoSecurityKey:
            return "No security key found. Insert one and try again.";
        case CeremonyOutcome::NoCredential:
            return "This security key has no passkey for your account.";
        case CeremonyOutcome::WrongPin:
            return "Incorrect PIN. Please try again.";
        case CeremonyOutcome::PinBlocked:
            return "The security key PIN is blocked. Reconnect the key "
                   "or reset it.";
        case CeremonyOutcome::GenericFailure:
            return kind == CeremonyKind::Register
                       ? "Couldn't add a passkey with the security key."
                       : "Couldn't sign in with the security key.";
    }
    return "";
}

const char *ceremonyStepName(CeremonyStep step) {
    switch (step) {
        case CeremonyStep::Idle: return "Idle";
        case CeremonyStep::Scanning: return "Scanning";
        case CeremonyStep::Connecting: return "Connecting";
        case CeremonyStep::Handshake: return "Handshake";
        case CeremonyStep::PostHandshake: return "PostHandshake";
        case CeremonyStep::AwaitingReply: return "AwaitingReply";
        case CeremonyStep::Finished: return "Finished";
        case CeremonyStep::Failed: return "Failed";
        case CeremonyStep::Cancelled: return "Cancelled";
    }
    return "Idle";
}

const char *cableSheetName(CableSheet sheet) {
    switch (sheet) {
        case CableSheet::Qr: return "Qr";
        case CableSheet::Connecting: return "Connecting";
        case CableSheet::Continue: return "Continue";
        case CableSheet::Error: return "Error";
    }
    return "Qr";
}

CableSheet sheetForStep(CeremonyStep step) {
    switch (step) {
        case CeremonyStep::Scanning: return CableSheet::Qr;
        case CeremonyStep::Connecting:
        case CeremonyStep::Handshake:
        case CeremonyStep::PostHandshake: return CableSheet::Connecting;
        case CeremonyStep::AwaitingReply: return CableSheet::Continue;
        case CeremonyStep::Failed: return CableSheet::Error;
        default: return CableSheet::Qr;
    }
}

bool transitionCeremony(CeremonyStep &from, CeremonyStep to) {
    static const struct { CeremonyStep from, to; } kEdges[] = {
        {CeremonyStep::Idle, CeremonyStep::Scanning},
        {CeremonyStep::Idle, CeremonyStep::Connecting},  // security-key path
        {CeremonyStep::Scanning, CeremonyStep::Connecting},
        {CeremonyStep::Scanning, CeremonyStep::Failed},
        {CeremonyStep::Scanning, CeremonyStep::Cancelled},
        {CeremonyStep::Connecting, CeremonyStep::Handshake},
        {CeremonyStep::Connecting, CeremonyStep::Failed},
        {CeremonyStep::Connecting, CeremonyStep::Cancelled},
        {CeremonyStep::Handshake, CeremonyStep::PostHandshake},
        {CeremonyStep::Handshake, CeremonyStep::Failed},
        {CeremonyStep::Handshake, CeremonyStep::Cancelled},
        {CeremonyStep::PostHandshake, CeremonyStep::AwaitingReply},
        {CeremonyStep::PostHandshake, CeremonyStep::Failed},
        {CeremonyStep::PostHandshake, CeremonyStep::Cancelled},
        {CeremonyStep::AwaitingReply, CeremonyStep::Finished},
        {CeremonyStep::AwaitingReply, CeremonyStep::Failed},
        {CeremonyStep::AwaitingReply, CeremonyStep::Cancelled},
        {CeremonyStep::Finished, CeremonyStep::Idle},
        {CeremonyStep::Failed, CeremonyStep::Idle},
        {CeremonyStep::Cancelled, CeremonyStep::Idle},
    };
    for (const auto &e : kEdges) {
        if (e.from == from && e.to == to) {
            from = to;
            return true;
        }
    }
    return false;
}

bool ceremonyTimedOut(int64_t startedAtUnix, int64_t nowUnix,
                      int32_t timeoutSec) {
    if (startedAtUnix <= 0) return false;
    return nowUnix - startedAtUnix >= timeoutSec;
}

bool canRegisterPasskey(const PasskeyState &state) {
    if (!state.platformSupported) return false;
    if (state.maxPasskeys > 0 &&
        (int32_t)state.passkeys.size() >= state.maxPasskeys)
        return false;
    return true;
}

bool startCeremony(PasskeyState &state, CeremonyKind kind,
                   AuthenticatorPath path, int64_t nowUnix) {
    if (kind == CeremonyKind::Register && !canRegisterPasskey(state))
        return false;
    state.kind = kind;
    state.path = path;
    state.outcome = CeremonyOutcome::Success;
    state.errorText.clear();
    state.startedAt = nowUnix;
    state.timeoutSec = kCeremonyTimeoutSec;
    state.step = CeremonyStep::Idle;
    if (path == AuthenticatorPath::SecurityKey ||
        path == AuthenticatorPath::WindowsNative) {
        state.showTouchBox = true;
        state.showCableBox = false;
        state.securityKey.waitingTouch = true;
        (void)transitionCeremony(state.step, CeremonyStep::Connecting);
    } else {
        state.showCableBox = true;
        state.showTouchBox = false;
        state.sheet = CableSheet::Qr;
        (void)transitionCeremony(state.step, CeremonyStep::Scanning);
        // TODO(P3): the QR payload needs the caBLE crypto core. Until
        // it lands, qrPayload stays empty and the QR sheet says so.
        state.qrPayload = state.cable ? state.cable->encodeQrContents(
                                            kind == CeremonyKind::Register)
                                      : "";
    }
    return true;
}

void cancelCeremony(PasskeyState &state) {
    // Silent cancel (webauthn.md §4): no toast, no error sheet.
    state.outcome = CeremonyOutcome::Cancelled;
    (void)transitionCeremony(state.step, CeremonyStep::Cancelled);
    state.showCableBox = false;
    state.showTouchBox = false;
    state.showPinBox = false;
    state.securityKey.waitingTouch = false;
}

void finishCeremony(PasskeyState &state, CeremonyOutcome outcome) {
    state.outcome = outcome;
    if (outcome == CeremonyOutcome::Success) {
        (void)transitionCeremony(state.step, CeremonyStep::Finished);
        state.showCableBox = false;
        state.showTouchBox = false;
        state.showPinBox = false;
    } else if (outcome == CeremonyOutcome::Cancelled) {
        cancelCeremony(state);
    } else {
        state.errorText = ceremonyOutcomeText(outcome, state.kind);
        (void)transitionCeremony(state.step, CeremonyStep::Failed);
        state.sheet = CableSheet::Error;
        // The error sheet shows in the cable box; the security-key
        // path surfaces the same text as a toast instead.
        if (state.path != AuthenticatorPath::Cable) {
            state.showCableBox = false;
            state.toast = state.errorText;
            state.toastUntil = nowUnix() + 3;
        }
    }
}

bool advanceCeremony(PasskeyState &state, CeremonyStep next) {
    if (!transitionCeremony(state.step, next)) return false;
    state.sheet = sheetForStep(next);
    if (next == CeremonyStep::Finished) {
        // Success closes the box itself (cable_ceremony.cpp:139-143).
        state.showCableBox = false;
        state.showTouchBox = false;
        state.showPinBox = false;
    }
    return true;
}

void switchToSecurityKey(PasskeyState &state) {
    state.path = AuthenticatorPath::SecurityKey;
    state.showCableBox = false;
    if (!state.securityKey.keyPresent) {
        finishCeremony(state, CeremonyOutcome::NoSecurityKey);
        return;
    }
    state.showTouchBox = true;
    state.securityKey.waitingTouch = true;
    (void)transitionCeremony(state.step, CeremonyStep::Connecting);
}

bool SecurityKeyState::submitPin(const std::string &pin) {
    if (pin.empty()) {
        pinError = "Enter your PIN.";
        return false;
    }
    if (pinBlocked) {
        pinError = "The security key PIN is blocked. Reconnect the key "
                   "or reset it.";
        return false;
    }
    pinAttempts++;
    if (pinAttempts >= kMaxPinAttempts) {
        pinBlocked = true;
        pinError = "The security key PIN is blocked. Reconnect the key "
                   "or reset it.";
        return false;
    }
    // The real check happens against the key (TODO(P3) HID transport);
    // here a wrong PIN is reported by the caller via pinError. This
    // records the attempt; the caller sets pinError on failure.
    pinError.clear();
    return true;
}

void SecurityKeyState::resetPin() {
    pinAttempts = 0;
    pinBlocked = false;
    pinError.clear();
}

// ------------------------------------------------------------ mock seed
void seedMockPasskeys(PasskeyState &state) {
    state.platformSupported = true;
    state.maxPasskeys = 10;
    state.listLoading = false;
    state.listRequested = true;
    Passkey a;
    a.id = "pk-1";
    a.name = "iPhone 15";
    a.additionDate = 1764000000;
    a.lastUsageDate = 1765000000;
    Passkey b;
    b.id = "pk-2";
    b.name = "YubiKey 5";
    b.additionDate = 1762000000;
    b.lastUsageDate = 0;
    state.passkeys = {a, b};
    state.canRegister = canRegisterPasskey(state);
    state.cable = &state.cableTodo;
    state.scanner = &state.scannerTodo;
    state.bluetoothAvailable = false;  // VM has no BLE adapter
}

// ------------------------------------------------------------ drawing
bool drawPasskeysPage(cui_ctx *ui, PasskeyState &state,
                      data::Session &session, TdClient &td, bool mock) {
    (void)session;
    if (!state.pageOpen) return false;
    // The page is a dialog, not in-flow content — in flow it landed
    // below the window edge and the list was clipped.
    bool open = state.pageOpen;
    cui_dialog_opts dopts{};
    dopts.width = 560;
    if (!cui_dialog_begin(ui, "Passkeys", &open, &dopts)) {
        state.pageOpen = false;
        return false;
    }
    state.pageOpen = open;
    if (!open) {
        cui_dialog_end(ui);
        return false;
    }
    cui_label(ui, "Passkeys");
    note(ui, "Manage your passkey, stored safely in the cloud service "
             "you choose.");
    if (!state.listRequested && !mock) {
        (void)td.send(buildGetLoginPasskeys());
        state.listRequested = true;
        state.listLoading = true;
    }
    if (state.listLoading) {
        note(ui, "Loading passkeys…");
        if (mock) state.listLoading = false;
    }
    state.canRegister = canRegisterPasskey(state);
    if (state.canRegister) {
        if (actionRow(ui, "Add Passkey", true)) state.showIntroBox = true;
    } else if (!state.platformSupported) {
        note(ui, "Passkeys are not supported on this platform.");
    } else {
        note(ui, "You have reached the maximum number of passkeys.");
    }
    note(ui, "Your passkey is stored securely in your password manager.");
    cui_separator(ui);
    if (state.passkeys.empty()) {
        note(ui, "No passkeys yet. Add one to sign in with your face, "
                 "fingerprint, or screen lock.");
    }
    for (const auto &pk : state.passkeys) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_avatar_opts ao{};
        ao.size = 36;
        cui_avatar_ex(ui, pk.name.c_str(), &ao);
        cui_box col{};
        col.width = CUI_FILL;
        col.gap = 2;
        cui_column_begin(ui, &col);
        cui_label(ui, pk.name.c_str());
        std::string sub = "Created " + dateLabel(pk.additionDate) +
                          " · Last used " + dateLabel(pk.lastUsageDate);
        cui_text_ex(ui, sub.c_str(), nullptr);
        cui_box_end(ui);
        if (smallButton(ui, "Delete")) {
            state.deleteConfirmId = pk.id;
            state.deleteConfirmName = pk.name;
        }
        cui_box_end(ui);
    }
    toastLine(ui, state);
    cui_dialog_end(ui);
    return true;
}

bool drawPasskeysIntroBox(cui_ctx *ui, PasskeyState &state,
                          data::Session &, TdClient &, bool mock) {
    if (!state.showIntroBox) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 480;
    if (!cui_dialog_begin(ui, "Protect your account", &open, &dopts))
        return true;
    if (!open) {
        state.showIntroBox = false;
        cui_dialog_end(ui);
        return true;
    }
    note(ui, "Log in safely and keep your account secure.");
    cui_label(ui, "Create a Passkey");
    note(ui, "Make a passkey to sign in easily and safely.");
    cui_label(ui, "Log in with face recognition");
    note(ui, "Use your face, fingerprint, or screen lock to sign in.");
    cui_label(ui, "Store Passkey securely");
    note(ui, "Your passkey is stored safely in the cloud service you "
             "choose.");
    cui_dialog_footer_begin(ui);
    if (!state.platformSupported) {
        if (smallButton(ui, "Unsupported")) state.showIntroBox = false;
    } else if (actionRow(ui, "Create Passkey", true)) {
        state.showIntroBox = false;
        if (!mock) (void)0;  // getPasskeyParameters is sent by the parent
        (void)startCeremony(state, CeremonyKind::Register,
                            AuthenticatorPath::Cable, nowUnix());
    }
    if (smallButton(ui, "Cancel")) state.showIntroBox = false;
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showIntroBox;
}

bool drawDeletePasskeyDialog(cui_ctx *ui, PasskeyState &state,
                             data::Session &, TdClient &td, bool mock) {
    if (state.deleteConfirmId.empty()) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 440;
    if (!cui_dialog_begin(ui, "Delete Passkey", &open, &dopts)) return true;
    if (!open) {
        state.deleteConfirmId.clear();
        cui_dialog_end(ui);
        return true;
    }
    std::string text = "Once deleted, ";
    text += state.deleteConfirmName.empty() ? "this passkey"
                                            : state.deleteConfirmName;
    text += " can't be used to log in.";
    cui_text_ex(ui, text.c_str(), nullptr);
    note(ui, "Don't forget to remove it from your password manager too.");
    cui_dialog_footer_begin(ui);
    if (dangerButton(ui, "Delete")) {
        if (!mock) (void)td.send(buildRemoveLoginPasskey(state.deleteConfirmId));
        auto &list = state.passkeys;
        list.erase(std::remove_if(list.begin(), list.end(),
                                  [&](const Passkey &p) {
                                      return p.id == state.deleteConfirmId;
                                  }),
                   list.end());
        state.deleteConfirmId.clear();
        state.toast = "Passkey deleted.";
        state.toastUntil = nowUnix() + 3;
    }
    if (smallButton(ui, "Cancel")) state.deleteConfirmId.clear();
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return !state.deleteConfirmId.empty();
}

namespace {
// Shared cable-box bottom button: "Cancel" on Qr/Connecting/Continue,
// "Close" on the Error sheet (webauthn.md §2.5).
const char *cableBottomLabel(const PasskeyState &state) {
    return state.sheet == CableSheet::Error ? "Close" : "Cancel";
}
}  // namespace

bool drawCableBox(cui_ctx *ui, PasskeyState &state, data::Session &,
                  TdClient &, bool mock) {
    if (!state.showCableBox) return false;
    // Timeout: the ceremony fails after the request's timeout if given,
    // else 180 s (webauthn.md §2.7).
    if (ceremonyTimedOut(state.startedAt, nowUnix(), state.timeoutSec))
        finishCeremony(state, CeremonyOutcome::Timeout);
    std::string title;
    switch (state.sheet) {
        case CableSheet::Qr:
            title = state.kind == CeremonyKind::Register
                        ? "Add a passkey"
                        : "Sign in with a passkey";
            break;
        case CableSheet::Connecting:
            title = "Connecting to your phone…";
            break;
        case CableSheet::Continue:
            title = "Continue on your phone";
            break;
        case CableSheet::Error:
            title = "Something went wrong";
            break;
    }
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 440;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) return true;
    if (!open) {
        cancelCeremony(state);  // closing fires the cancelled callback
        cui_dialog_end(ui);
        return true;
    }
    switch (state.sheet) {
        case CableSheet::Qr: {
            if (!state.bluetoothAvailable) {
                cui_text_ex(ui,
                            "Bluetooth is unavailable. Turn on Bluetooth "
                            "to sign in with a phone.",
                            nullptr);
            } else if (state.qrPayload.empty()) {
                // TODO(P3): the QR payload needs the caBLE crypto core.
                cui_text_ex(ui,
                            "Scan this QR code with the camera on the "
                            "phone or tablet where you want to save your "
                            "passkey.",
                            nullptr);
                note(ui, "Phone sign-in via QR needs the caBLE protocol "
                         "package (TODO(P3)) — the QR code cannot be "
                         "generated yet. Use a security key instead.");
            } else {
                cui_text_ex(ui,
                            state.kind == CeremonyKind::Register
                                ? "Scan this QR code with the camera on "
                                  "the phone or tablet where you want to "
                                  "save your passkey."
                                : "Scan this QR code with the camera on "
                                  "the phone or tablet that has your "
                                  "passkey.",
                            nullptr);
                note(ui, ("QR payload: " + state.qrPayload).c_str());
                note(ui, "Keep Bluetooth on — your phone connects to "
                         "this device over Bluetooth.");
            }
            if (smallButton(ui, "Use a security key"))
                switchToSecurityKey(state);
            note(ui, "Insert and touch your security key.");
            break;
        }
        case CableSheet::Connecting:
            note(ui, "Connecting to your phone…");
            break;
        case CableSheet::Continue:
            note(ui, "Follow the instructions on your phone.");
            break;
        case CableSheet::Error:
            cui_text_ex(ui, state.errorText.c_str(), nullptr);
            break;
    }
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, cableBottomLabel(state))) {
        if (state.sheet == CableSheet::Error) {
            state.showCableBox = false;
            state.step = CeremonyStep::Idle;
        } else {
            cancelCeremony(state);
        }
    }
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showCableBox;
}

bool drawTouchBox(cui_ctx *ui, PasskeyState &state, data::Session &,
                  TdClient &, bool mock) {
    if (!state.showTouchBox) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 400;
    if (!cui_dialog_begin(ui, "Touch your security key", &open, &dopts))
        return true;
    if (!open) {
        cancelCeremony(state);  // closing cancels (fido_dev_cancel)
        cui_dialog_end(ui);
        return true;
    }
    note(ui, "Insert your security key, then touch it to continue.");
    if (!state.securityKey.keyPresent)
        note(ui, "No security key found. Insert one and try again. "
                 "(TODO(P3): libfido2 HID transport not landed yet.)");
    (void)mock;
    cui_dialog_footer_begin(ui);
    if (smallButton(ui, "Cancel")) cancelCeremony(state);
    cui_dialog_footer_end(ui);
    cui_dialog_end(ui);
    return state.showTouchBox;
}

bool drawPinBox(cui_ctx *ui, PasskeyState &state, data::Session &,
                TdClient &, bool mock) {
    if (!state.showPinBox) return false;
    bool open = true;
    cui_dialog_opts dopts{};
    dopts.width = 400;
    if (!cui_dialog_begin(ui, "Security key PIN", &open, &dopts))
        return true;
    if (!open) {
        cancelCeremony(state);
        cui_dialog_end(ui);
        return true;
    }
    if (!state.securityKey.pinError.empty())
        note(ui, state.securityKey.pinError.c_str());
    else
        note(ui, "Enter the PIN of your security key.");
    cui_input_opts io{};
    io.label = "PIN";
    io.placeholder = "PIN";
    io.password = true;
    io.autofocus = true;
    int flags = cui_input_ex(ui, "security-pin", state.pinBuf,
                             sizeof state.pinBuf, &io);
    (void)mock;
    cui_dialog_footer_begin(ui);
    bool confirm = actionRow(ui, "Confirm", true);
    if (smallButton(ui, "Cancel")) cancelCeremony(state);
    cui_dialog_footer_end(ui);
    // Enter in the field submits (webauthn.md §2.6).
    if (confirm || (flags & CUI_SUBMITTED)) {
        if (state.pinBuf[0] == '\0') {
            // Empty PIN: input error + refocus, no submit.
            state.securityKey.pinError = "Enter your PIN.";
        } else if (!state.securityKey.submitPin(state.pinBuf)) {
            // Blocked (or empty): pinError already set; the box stays
            // open unless the key is blocked, which ends the ceremony.
            if (state.securityKey.pinBlocked)
                finishCeremony(state, CeremonyOutcome::PinBlocked);
        } else {
            // The real check runs against the key (TODO(P3) HID
            // transport); on success the caller closes the box and
            // completes the ceremony. Here we keep the box open and
            // record that a PIN was submitted.
            state.pinBuf[0] = '\0';
            note(ui, "PIN submitted — waiting for the security key "
                     "(TODO(P3): HID transport not landed yet).");
        }
    }
    cui_dialog_end(ui);
    return state.showPinBox;
}

bool drawLoginPasskeyLink(cui_ctx *ui, PasskeyState &state,
                          data::Session &, TdClient &, bool mock) {
    cui_button_opts bo{};
    bo.variant = CUI_BUTTON_LINK;
    bool clicked = cui_button_ex(ui, "Sign in with a passkey", &bo);
    if (clicked) {
        // Unsigned builds show an error instead
        // (lng_settings_passkeys_unsigned_error); Telim builds are
        // unsigned in this VM, so the link starts the ceremony and
        // the parent reports the build state. The ceremony itself is
        // started here; the caller completes the login on success.
        state.loginPasskeyStarted = true;
        (void)startCeremony(state, CeremonyKind::Login,
                            AuthenticatorPath::Cable, nowUnix());
    }
    (void)mock;
    return clicked;
}

}  // namespace telim::webauthn

// ---------------------------------------------------------------- integration
// Parent wiring (main.cpp — NOT done by this tranche):
//   * Own a `telim::webauthn::PasskeyState g_passkeys;` next to the
//     other UI states. On startup, when TELIM_DEBUG_PASSKEYS=1 (mock
//     mode), call telim::webauthn::seedMockPasskeys(g_passkeys).
//     Follow the existing TELIM_DEBUG_SETTINGS handling in main.cpp.
//   * Settings page: add a "Passkeys" entry to the settings index
//     (deep link tg://settings/passkeys, section id "passkeys") that
//     calls drawPasskeysPage() + drawPasskeysIntroBox() +
//     drawDeletePasskeyDialog(). The page requests the list once via
//     buildGetLoginPasskeys() (drawPasskeysPage does this when
//     listRequested is false and mock is false); feed the
//     `passkeys` response through parsePasskeys().
//   * Registration flow: "Create Passkey" -> parent sends
//     buildGetPasskeyParameters(); on the Text response, parse with
//     parseRegisterOptions(), build the client-data JSON with
//     buildClientDataJson("webauthn.create", challenge), run the
//     ceremony (drawCableBox / drawTouchBox / drawPinBox), then send
//     buildAddLoginPasskey(clientDataJson, noneAttestationObject(
//     authenticatorData)).
//   * Login flow: the QR login screen calls drawLoginPasskeyLink();
//     on click the parent sends buildGetAuthenticationPasskeyParameters(),
//     parses with parseLoginOptions(), runs the ceremony, then sends
//     buildCheckAuthenticationPasskey(credentialId, clientDataJson,
//     authenticatorData, signature, userHandle).
//   * Platform backends: g_passkeys.cable / .scanner default to the
//     TODO(P3) placeholders (seedMockPasskeys wires them). When the
//     caBLE package lands, assign the real implementations there; the
//     ceremony code calls cable->encodeQrContents() and the scanner
//     only through those pointers. On Windows the security-key path
//     must use the native webauthn.dll system UI (Windows Hello
//     prompt), not the touch/PIN boxes — set path to WindowsNative.
//   * Timeouts: the cable box fails the ceremony after
//     kCeremonyTimeoutSec (180 s); the request default is
//     kRequestTimeoutSec (90 s); the security-key default is
//     kSecurityKeyTimeoutSec (60 s).
