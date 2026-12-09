// Telim — webauthn/ (passkeys).
//
// Behaviour reference: tdesktop `webauthn/` as documented in
// ~/workspace/analysis/tdesktop-review/webauthn.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec.
// Note the scope split the note stresses: `webauthn/` is the *platform*
// ceremony (caBLE + security keys); the feature shell (Settings page,
// list, register/login/delete flows against Telegram's API) lives in
// tdesktop's settings/passkeys components. This module implements both
// halves for Telim: the TDLib side + the CUI settings page and ceremony
// dialogs, with the platform ceremony behind an interface.
//
// TDLib verification (td_api.tl v1.8.71, grepped 9 Dec 2026):
//   * passkey type tl:213, passkeys tl:216.
//   * getAuthenticationPasskeyParameters tl:12756 (returns Text: JSON
//     options for login), checkAuthenticationPasskey tl:12759
//     (credential_id base64url, client_data JSON, authenticator_data
//     bytes, signature bytes, user_handle bytes).
//   * getPasskeyParameters tl:14404 (returns Text: JSON options for
//     creation), addLoginPasskey tl:14407 (client_data + attestation
//     object -> Passkey), getLoginPasskeys tl:14412,
//     removeLoginPasskey tl:14415.
//   * NOTE: tdesktop calls MTProto account.InitPasskeyRegistration /
//     account.RegisterPasskey / account.GetPasskeys /
//     account.DeletePasskey / auth.InitPasskeyLogin directly; TDLib
//     exposes the same operations through the functions above —
//     different API shape, same server operations (webauthn.md §5).
//   * suggestedActionAddLoginPasskey tl:11269.
//
// Custom P3 work, marked TODO(P3) and never faked:
//   * caBLE from scratch (~1,000 lines in tdesktop: Noise handshake,
//     CBOR, CTAP2, QR encoding, BLE advert decryption) + three BLE
//     scanners (Linux BlueZ/D-Bus, macOS CoreBluetooth, Windows WinRT).
//     There is NO OS caBLE API on Linux/macOS. This module wires the
//     TDLib side and the OS-API ceremony path (security key via
//     libfido2 / Windows webauthn.dll) and provides the caBLE ceremony
//     state machine + dialog, but CableCrypto / BleScanner below are
//     interfaces whose real implementations are the open P3 package.
//     Until they land, the caBLE QR sheet shows the honest "phone flow
//     not available yet" state and the security-key path is offered.
//   * libfido2 integration itself (device enumeration over udev,
//     touch prompt, PIN entry) is platform work behind the
//     SecurityKeyCeremony interface; the PIN/touch dialogs and state
//     machine here are real, the HID transport is the open item.
//   * Attestation is always "none": Telim synthesises a
//     none-attestation object around the raw authenticator data
//     (webauthn.md §4), exactly as tdesktop does — see
//     noneAttestationObject().
//   * Timeouts (webauthn.md §2.7/§5): 180 s ceremony ceiling,
//     90 s default request timeout, 60 s default libfido2 timeout.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::webauthn {

// Timeouts, seconds (webauthn.md §2.7/§5).
inline constexpr int kCeremonyTimeoutSec = 180;
inline constexpr int kRequestTimeoutSec = 90;
inline constexpr int kSecurityKeyTimeoutSec = 60;
// BLE probe before the QR sheet is shown (webauthn.md §2.7).
inline constexpr int kBluetoothProbeMs = 1500;
// Max wrong-PIN attempts before the key reports blocked.
// UNVERIFIED: the review note records the blocked state but not the
// count; 3 is Telim's own choice and must be confirmed against
// libfido2/CTAP2 behaviour (fido_dev_get_retry_count).
inline constexpr int kMaxPinAttempts = 3;

// ------------------------------------------------------------------- data
// One registered passkey (passkey tl:213).
struct Passkey {
    std::string id;
    std::string name;
    int32_t additionDate = 0;   // unix seconds
    int32_t lastUsageDate = 0;  // unix seconds, 0 = never
    int64_t softwareIconCustomEmojiId = 0;
};

// WebAuthn creation options, parsed from the JSON text returned by
// getPasskeyParameters (tdesktop: DeserializeRegisterData).
struct RegisterOptions {
    std::string challengeB64Url;  // base64url, no padding
    std::string rpId;
    std::string rpName;
    std::string userIdB64Url;     // base64url user id bytes
    std::string userName;
    std::string userDisplayName;
    int32_t timeoutMs = 60000;
    // pubKeyCredParams algorithms, preferred first (ES256 -7 first).
    std::vector<int32_t> algorithms;
    bool valid = false;
};

// WebAuthn login options, parsed from the JSON text returned by
// getAuthenticationPasskeyParameters.
struct LoginOptions {
    std::string challengeB64Url;
    std::string rpId;
    int32_t timeoutMs = 60000;
    // allowCredentials credential ids (base64url).
    std::vector<std::string> allowCredentialIds;
    bool valid = false;
};

// --- request builders (pure Json; the caller sends via TdClient::send).
Json buildGetPasskeyParameters();
Json buildAddLoginPasskey(const std::string &clientDataJson,
                          const std::vector<uint8_t> &attestationObject);
Json buildGetLoginPasskeys();
Json buildRemoveLoginPasskey(const std::string &passkeyId);
Json buildGetAuthenticationPasskeyParameters();
Json buildCheckAuthenticationPasskey(
    const std::string &credentialIdB64Url, const std::string &clientDataJson,
    const std::vector<uint8_t> &authenticatorData,
    const std::vector<uint8_t> &signature,
    const std::vector<uint8_t> &userHandle);

// --- response parsing.
// Parses a `passkeys` object (tl:216) into rows. Returns false on a bad
// object (wrong @type / missing list).
bool parsePasskeys(const Json &passkeysObj, std::vector<Passkey> &out);
bool parsePasskey(const Json &passkeyObj, Passkey &out);
// Parses the JSON *text* (the .text of a Text object) returned by
// getPasskeyParameters / getAuthenticationPasskeyParameters.
bool parseRegisterOptions(const std::string &jsonText, RegisterOptions &out);
bool parseLoginOptions(const std::string &jsonText, LoginOptions &out);

// --- base64url (WebAuthn wire encoding, no padding).
std::string base64UrlEncode(const std::vector<uint8_t> &data);
std::string base64UrlEncode(const std::string &data);
bool base64UrlDecode(const std::string &text, std::vector<uint8_t> &out);

// --- client-data JSON (webauthn.md §4: built locally, type
// webauthn.create / webauthn.get, challenge base64url-encoded).
// UNVERIFIED: the origin value. tdesktop's exact origin string was not
// quoted in the review note; "https://telegram.org" is used here and
// must be confirmed against data/data_passkey_deserialize.cpp before
// live use.
std::string buildClientDataJson(const std::string &type,
                                const std::string &challengeB64Url);

// --- "none" attestation (webauthn.md §4/§7): Telegram receives no real
// attestation from desktop registrations; the client synthesises
// {"fmt":"none","attStmt":{},"authData":<raw authenticator data>} as a
// CBOR map. Returns the CBOR bytes; empty on a bad input.
std::vector<uint8_t> noneAttestationObject(
    const std::vector<uint8_t> &authenticatorData);
// Minimal CBOR helpers (used by noneAttestationObject and by the
// future caBLE CTAP2 implementation; tested here).
void cborPutUnsigned(std::vector<uint8_t> &out, uint64_t value);
void cborPutText(std::vector<uint8_t> &out, const std::string &text);
void cborPutBytes(std::vector<uint8_t> &out,
                  const std::vector<uint8_t> &data);
void cborPutMapHeader(std::vector<uint8_t> &out, size_t count);

// Algorithm preference (webauthn.md §4): ES256 (-7) first, then EdDSA
// (-8) or RS256 (-256), else ES256.
int32_t preferredAlgorithm(const std::vector<int32_t> &algorithms);

// ------------------------------------------------------------- ceremony
enum class CeremonyKind { Register, Login };
// Ceremony steps (webauthn.md §2.7, Ceremony::Step): Scanning ->
// Connecting -> Handshake -> PostHandshake -> AwaitingReply -> Finished.
enum class CeremonyStep {
    Idle,
    Scanning,
    Connecting,
    Handshake,
    PostHandshake,
    AwaitingReply,
    Finished,
    Failed,
    Cancelled,
};
// Dialog sheets (cable_box.h Sheet enum): Qr / Connecting / Continue /
// Error. Connecting and Continue share one layout.
enum class CableSheet { Qr, Connecting, Continue, Error };
// Which authenticator path is in use.
enum class AuthenticatorPath { Cable, SecurityKey, WindowsNative };
// Ceremony failure reasons and their user-visible text (webauthn.md §4).
enum class CeremonyOutcome {
    Success,
    Cancelled,       // silent — no toast, no error sheet
    NoBluetooth,     // "Bluetooth is unavailable…"
    ConnectionFailed,  // "Couldn't connect to your phone. Please try again."
    Timeout,           // same generic text as ConnectionFailed
    NoSecurityKey,     // "No security key found. Insert one and try again."
    NoCredential,      // "This security key has no passkey for your account."
    WrongPin,          // PIN box reappears with "Incorrect PIN…"
    PinBlocked,        // "The security key PIN is blocked…"
    GenericFailure,    // "Couldn't add a passkey…" / "Couldn't sign in…"
};
const char *ceremonyOutcomeText(CeremonyOutcome outcome, CeremonyKind kind);
const char *ceremonyStepName(CeremonyStep step);
const char *cableSheetName(CableSheet sheet);
// Sheet for a step (Qr while scanning, Connecting for
// Connecting/Handshake/PostHandshake, Continue while awaiting reply,
// Error on failure).
CableSheet sheetForStep(CeremonyStep step);
// Allowed ceremony transitions; false leaves `from` untouched.
bool transitionCeremony(CeremonyStep &from, CeremonyStep to);
bool ceremonyTimedOut(int64_t startedAtUnix, int64_t nowUnix,
                      int32_t timeoutSec = kCeremonyTimeoutSec);

// --- caBLE protocol package (TODO(P3) — the open item).
// Constants (webauthn.md §4, cable_core.h): P-256 keys (65-byte
// uncompressed points), 16-byte QR secret, 20-byte adverts, 16-byte
// EIDs, 64-byte EID key, 10-byte nonce, 3-byte routing id, 16-byte
// tunnel id, 32-byte PSK.
inline constexpr size_t kCableQrSecretBytes = 16;
inline constexpr size_t kCableAdvertBytes = 20;
inline constexpr size_t kCableEidBytes = 16;
inline constexpr size_t kCableEidKeyBytes = 64;
inline constexpr size_t kCableNonceBytes = 10;
inline constexpr size_t kCableRoutingIdBytes = 3;
inline constexpr size_t kCableTunnelIdBytes = 16;
inline constexpr size_t kCablePskBytes = 32;

// The caBLE crypto core: Noise handshake (SHA-256 + HMAC-SHA-256 +
// HKDF-SHA-256 deriving the EID key, PSK and tunnel id from the QR
// secret), CBOR/CTAP2 request building and response parsing, QR
// contents encoding, BLE advert decryption. tdesktop implements all of
// this from scratch (~1,000 lines, cable_core.cpp). Telim has no such
// implementation yet — this interface is the landing point, and the
// default implementation below reports the open state honestly.
// TODO(P3): implement CableCryptoImpl (Noise + CBOR + CTAP2 + QR) and
// the three BleScanner backends; see the integration note in
// webauthn.cpp. What is still missing, concretely:
//   * Noise handshake over the tunnel (initial message, response,
//     Crypter establishment) — needs an EC P-256 + HKDF implementation
//     (OpenSSL EC primitives in tdesktop; verify availability in
//     Telim's toolchain).
//   * CTAP2 makeCredential/getAssertion request builders + response
//     parsers (CBOR encode/decode — the cborPut* helpers above are the
//     start, not the whole codec: decoding is still missing).
//   * QR contents encoding (QR key + register/login flag + timestamp)
//     and the tunnel-server domain from the BLE advert (never
//     hardcoded).
//   * BLE advert decryption with the EID key and tunnel connect over
//     TLS WebSocket (port 443, `fido.cable` subprotocol, path
//     /cable/connect/<routingId>/<tunnelId>).
class CableCrypto {
public:
    virtual ~CableCrypto() = default;
    virtual const char *name() const = 0;
    // Derives the EID key / PSK / tunnel id from the QR secret.
    // Returns false while unimplemented.
    virtual bool deriveFromQrSecret(const std::vector<uint8_t> &qrSecret,
                                    std::vector<uint8_t> &eidKey,
                                    std::vector<uint8_t> &psk,
                                    std::vector<uint8_t> &tunnelId) = 0;
    // Encodes the QR contents (QR key + register/login flag +
    // timestamp) as the string the QR code renders. Empty = unimplemented.
    virtual std::string encodeQrContents(bool isRegister) = 0;
    // Decrypts one BLE advert with the EID key; on match fills the
    // tunnel server domain + routing id. False = no match / unimplemented.
    virtual bool decryptAdvert(const std::vector<uint8_t> &advert,
                               const std::vector<uint8_t> &eidKey,
                               std::string &tunnelServerDomain,
                               std::vector<uint8_t> &routingId) = 0;
};

// TODO(P3) placeholder: every method reports the open state.
class CableCryptoTodo : public CableCrypto {
public:
    const char *name() const override { return "cable-todo-p3"; }
    bool deriveFromQrSecret(const std::vector<uint8_t> &,
                            std::vector<uint8_t> &, std::vector<uint8_t> &,
                            std::vector<uint8_t> &) override {
        return false;
    }
    std::string encodeQrContents(bool) override { return ""; }
    bool decryptAdvert(const std::vector<uint8_t> &,
                       const std::vector<uint8_t> &, std::string &,
                       std::vector<uint8_t> &) override {
        return false;
    }
};

// BLE scanner interface (cable_scanner.h BleScanner): one backend per
// OS — Linux BlueZ over D-Bus (org.bluez.xml), macOS CoreBluetooth,
// Windows WinRT advertisement watcher. All scan for the Google caBLE
// UUID and the FIDO caBLE UUID.
class BleScanner {
public:
    virtual ~BleScanner() = default;
    virtual const char *name() const = 0;
    virtual bool available() const = 0;  // adapter present + powered on
    virtual bool startScan() = 0;
    virtual void stopScan() = 0;
    // One decrypted advert match, if any arrived since the last call.
    virtual bool pollAdvert(std::vector<uint8_t> &advert) = 0;
};

// TODO(P3) placeholder scanner: reports no adapter on every platform.
class BleScannerTodo : public BleScanner {
public:
    const char *name() const override { return "ble-todo-p3"; }
    bool available() const override { return false; }
    bool startScan() override { return false; }
    void stopScan() override {}
    bool pollAdvert(std::vector<uint8_t> &) override { return false; }
};

// Security-key (libfido2 / Windows webauthn.dll) ceremony state.
// The dialogs and state machine here are real; the HID transport
// (fido_dev_make_cred / fido_dev_get_assert with resident key on,
// user verification omitted) is platform work behind this state.
struct SecurityKeyState {
    bool keyPresent = false;
    bool waitingTouch = false;
    bool pinRequired = false;
    int pinAttempts = 0;
    bool pinBlocked = false;
    std::string pinError;  // "" = none; "Incorrect PIN. Please try again."
    // Submitting an empty PIN shows an input error and refocuses
    // instead of submitting (webauthn.md §2.6).
    bool submitPin(const std::string &pin);
    void resetPin();
};

// ------------------------------------------------------------------- state
struct PasskeyState {
    CeremonyKind kind = CeremonyKind::Register;
    CeremonyStep step = CeremonyStep::Idle;
    CableSheet sheet = CableSheet::Qr;
    AuthenticatorPath path = AuthenticatorPath::Cable;
    CeremonyOutcome outcome = CeremonyOutcome::Success;
    std::string errorText;
    // Settings page.
    std::vector<Passkey> passkeys;
    bool pageOpen = false;  // Passkeys settings page (dialog)
    bool listLoading = false;
    bool listRequested = false;
    bool platformSupported = true;  // Platform::WebAuthn::IsSupported()
    bool canRegister = false;       // supported && under server max
    int32_t maxPasskeys = 0;        // 0 = unknown / no server limit seen
    bool showIntroBox = false;      // "Protect your account" box
    std::string deleteConfirmId;    // "" = no delete box open
    std::string deleteConfirmName;
    // Ceremony.
    bool showCableBox = false;
    bool showTouchBox = false;
    bool showPinBox = false;
    bool bluetoothAvailable = false;
    int64_t startedAt = 0;  // unix seconds, 0 = not started
    int32_t timeoutSec = kCeremonyTimeoutSec;
    std::string qrPayload;  // cable QR contents ("" until crypto lands)
    std::string clientDataJson;
    std::string challengeB64Url;
    char pinBuf[64] = "";
    SecurityKeyState securityKey;
    std::string toast;
    int64_t toastUntil = 0;
    // Platform backends (TODO(P3) placeholders until implemented).
    CableCrypto *cable = nullptr;
    BleScanner *scanner = nullptr;
    CableCryptoTodo cableTodo;
    BleScannerTodo scannerTodo;
    // Login-screen link state.
    bool loginPasskeyStarted = false;
};

// Registration gating (webauthn.md §2.2): the "Add Passkey" button is
// shown only while the platform supports WebAuthn AND the account is
// under the server's max-passkeys limit.
bool canRegisterPasskey(const PasskeyState &state);
// Starts a ceremony: sets kind/step/sheet, records startedAt, opens
// the cable box (or the touch box for the security-key path). Returns
// false when registration is impossible (Register kind + !canRegister).
bool startCeremony(PasskeyState &state, CeremonyKind kind,
                   AuthenticatorPath path, int64_t nowUnix);
// Cancels silently (no toast, no error sheet — webauthn.md §4).
void cancelCeremony(PasskeyState &state);
// Finishes with an outcome: Failed/Cancelled close the box; on
// Success the caller completes the Telegram API call.
void finishCeremony(PasskeyState &state, CeremonyOutcome outcome);
// Advances the ceremony one step (drives sheet + box visibility).
// Returns false on an illegal transition.
bool advanceCeremony(PasskeyState &state, CeremonyStep next);
// Switches from the caBLE flow to the security-key flow (the "Use a
// security key" pill). When no key is present the outcome is
// NoSecurityKey (toast, not an error sheet).
void switchToSecurityKey(PasskeyState &state);

// Mock seeding for headless screenshots (parent wires via
// TELIM_DEBUG_PASSKEYS=1, see the integration note in webauthn.cpp).
void seedMockPasskeys(PasskeyState &state);

// ------------------------------------------------------------------ drawing
// Settings → Passkeys page (list + "Add Passkey"). Follows the info/
// pattern: (cui_ctx*, State&, Session&, TdClient&, bool mock).
bool drawPasskeysPage(cui_ctx *ui, PasskeyState &state,
                      data::Session &session, TdClient &td, bool mock);
// "Protect your account" intro box (PasskeysNoneBox, §2.3).
bool drawPasskeysIntroBox(cui_ctx *ui, PasskeyState &state,
                          data::Session &session, TdClient &td, bool mock);
// Delete confirmation box (§2.4).
bool drawDeletePasskeyDialog(cui_ctx *ui, PasskeyState &state,
                             data::Session &session, TdClient &td,
                             bool mock);
// The caBLE dialog box: Qr / Connecting / Continue / Error sheets (§2.5).
bool drawCableBox(cui_ctx *ui, PasskeyState &state, data::Session &session,
                  TdClient &td, bool mock);
// Security-key touch box (§2.6) and PIN box (§2.6).
bool drawTouchBox(cui_ctx *ui, PasskeyState &state, data::Session &session,
                  TdClient &td, bool mock);
bool drawPinBox(cui_ctx *ui, PasskeyState &state, data::Session &session,
                TdClient &td, bool mock);
// "Sign in with a passkey" link for the QR login screen (§2.1).
// Returns true when clicked.
bool drawLoginPasskeyLink(cui_ctx *ui, PasskeyState &state,
                          data::Session &session, TdClient &td, bool mock);

}  // namespace telim::webauthn
