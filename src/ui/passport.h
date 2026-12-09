// Telim — passport/ Telegram Passport forms + panels.
//
// Behaviour reference: tdesktop `passport/` as documented in
// ~/workspace/analysis/tdesktop-review/passport.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec;
// §2–§4 are the layouts/buttons/functionality implemented here.
//
// TDLib verification against td_api.tl 1.8.71 (this repo's
// ../tdlib/td/generate/scheme/td_api.tl) — done 9 Dec 2026:
//   * getPassportAuthorizationForm (td_api.tl:18136) — VERIFIED.
//   * getPassportAuthorizationFormAvailableElements (:18141) — VERIFIED.
//   * sendPassportAuthorizationForm (:18147) — VERIFIED. This resolves
//     the note §5 open question: the final submit step DOES have a
//     TDLib call (authorization_form_id + types); tdesktop's
//     account.AcceptAuthorization with an RSA-encrypted credentials JSON
//     has no TDLib equivalent and is NOT used here.
//   * getPassportElement (:18095), getAllPassportElements (:18098),
//     setPassportElement (:18104), deletePassportElement (:18107) —
//     VERIFIED.
//   * sendEmailAddressVerificationCode / resendEmailAddressVerificationCode
//     / checkEmailAddressVerificationCode (:18118–:18130) — VERIFIED.
//     (The note §7 surprise — tdesktop's email Resend link is dead
//     because it passes a null resend callback — is deliberately NOT
//     copied: Telim wires resend to the TDLib call above.)
//   * getPreferredCountryLanguage (:18113) — VERIFIED (native-name
//     language lookup).
//   * getPasswordState / setPassword (:12847/:12856) — VERIFIED (L1/L2
//     cloud-password gate).
//   * UNVERIFIED — secure-file upload: setPassportElement takes
//     InputPassportElement with InputFile; tdesktop uploads scans as
//     inputSecureFileUploaded, which has no named TDLib equivalent.
//     Scan upload is TODO(P3) (see passport.cpp).
//   * UNVERIFIED — Passport phone verification: TDLib 1.8.71 has email
//     verification calls only; no phone-code call for Passport values
//     was found. Phone verification UI is present; the send/check calls
//     are TODO(P3).
//   * UNVERIFIED — Passport crypto: AES-256-CBC + SHA-512 secret
//     derivation and per-value/per-file secrets (passport.md §4) are
//     Telim-managed, not TDLib. No crypto is implemented in this slice;
//     passportCryptoAvailable() returns false and the submit path uses
//     sendPassportAuthorizationForm, which needs no client-side crypto.
//     TODO(P3): OpenSSL-based encryption layer.
//
// Live data cannot load in this sandbox (egress gateway intercepts
// direct TCP to Telegram). All draw functions take `mock` and render
// seeded mock data when true; request functions go through TdClient::send
// and are only called when !mock.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cui/cui.h>

#include "apiwrap/api_wrap.h"
#include "data/model.h"
#include "json.h"
#include "tdlib_client.h"

namespace telim::passport {

// ---------------------------------------------------------------- constants
// passport.md §4: scan rules.
inline constexpr int kMaxScanDimension = 2048;  // larger images downscaled
inline constexpr int64_t kMaxScanBytes = 10 * 1024 * 1024;  // 10 MB cap
inline constexpr int kMaxScans = 20;             // per value
inline constexpr int kMaxTranslations = 20;      // per value
// passport.md §4: field limits.
inline constexpr size_t kMaxNameLen = 255;
inline constexpr size_t kMaxDocNumberLen = 24;
inline constexpr size_t kMaxStreetLen = 64;
inline constexpr size_t kMaxCityLen = 64;
inline constexpr size_t kMaxPostcodeLen = 10;

// ---------------------------------------------------------------- element types
// td_api.tl:5694-5730 (passportElementType*).
enum class ElementType {
    Unknown,
    PersonalDetails,
    Passport,
    DriverLicense,
    IdentityCard,
    InternalPassport,
    Address,
    UtilityBill,
    BankStatement,
    RentalAgreement,
    PassportRegistration,
    TemporaryRegistration,
    PhoneNumber,
    EmailAddress,
};

const char *elementTypeId(ElementType type);  // e.g. "passportElementTypePassport"
bool elementTypeFromId(const std::string &id, ElementType &out);
const char *elementTypeTitle(ElementType type);  // e.g. "Passport"
bool elementIsIdentityDocument(ElementType type);  // passport/driver/ID/internal
bool elementIsPersonalDocument(ElementType type);  // utility/bank/rental/reg.
bool elementNeedsReverseSide(ElementType type);    // driver licence, ID card
bool elementNeedsFrontSide(ElementType type);      // any identity document

// ---------------------------------------------------------------- scopes
// passport.md §4: ComputeScopes groups requests into 6 scope types.
enum class ScopeKind {
    PersonalDetails,
    Identity,        // one identity document (+ inlined details)
    AddressDetails,  // address fields (passportElementTypeAddress)
    Address,         // address documents (utility bill, bank statement, ...)
    Phone,
    Email,
};

const char *scopeKindTitle(ScopeKind kind);
ScopeKind scopeKindForElement(ElementType type);

struct ScopeRequirement {
    ElementType type = ElementType::Unknown;
    bool selfieRequired = false;
    bool translationRequired = false;
    bool nativeNameRequired = false;
};

struct PassportScope {
    ScopeKind kind = ScopeKind::PersonalDetails;
    std::vector<ScopeRequirement> suitable;  // any one suffices
    bool ready = false;
    std::string summary;  // ready text, e.g. "John Smith, 01.01.1990, Male"
    std::string error;    // first error text, "" when none
};

struct AuthorizationForm {
    int32_t id = 0;
    std::string botName;  // display name of the requesting bot ("")
    int64_t botUserId = 0;
    std::string scope;         // raw scope string from the tg:// link
    std::string publicKey;     // service RSA public key (unused by TDLib path)
    std::string nonce;
    std::vector<PassportScope> scopes;
    std::string privacyPolicyUrl;
};

// passportAuthorizationForm JSON -> AuthorizationForm. The bot name is not
// part of the TDLib object; pass it in (from the session) when known.
AuthorizationForm parsePassportAuthorizationForm(const Json &j,
                                                 const std::string &botName);

// ---------------------------------------------------------------- values
struct FieldError {
    std::string field;    // td_api field name, e.g. "first_name"
    std::string message;  // human-readable error
};

// personalDetails (td_api.tl:5752).
struct PersonalDetails {
    std::string firstName, middleName, lastName;
    std::string nativeFirstName, nativeMiddleName, nativeLastName;
    int birthDay = 0, birthMonth = 0, birthYear = 0;
    std::string gender;  // "male" | "female"
    std::string countryCode;           // ISO 3166-1 alpha-2
    std::string residenceCountryCode;  // ISO 3166-1 alpha-2
};

// identityDocument (td_api.tl:5772). Paths are local files to upload;
// front/reverse/selfie presence is tracked separately from the paths so
// mock data can mark a slot filled without a real file.
struct IdentityDocument {
    std::string number;
    bool hasExpiry = false;
    int expiryDay = 0, expiryMonth = 0, expiryYear = 0;
    bool hasFrontSide = false, hasReverseSide = false, hasSelfie = false;
    std::string frontPath, reversePath, selfiePath;
    int translationCount = 0;
    std::vector<std::string> translationPaths;
};

// address (td_api.tl:5482).
struct AddressDetails {
    std::string countryCode, state, city, streetLine1, streetLine2,
        postalCode;
};

struct PassportElement {
    ElementType type = ElementType::Unknown;
    bool present = false;  // a stored value exists for this type
    PersonalDetails details;
    IdentityDocument document;
    AddressDetails address;
    std::string phone, email;
    int scanCount = 0;  // personal-document scan pages
    std::vector<std::string> scanPaths;
    std::string serverError;  // error string returned by the server, ""
    std::vector<FieldError> fieldErrors;
};

// passportElement JSON -> PassportElement (by @type).
PassportElement parsePassportElement(const Json &j);
// passportElementsWithErrors JSON -> (elements, errors).
struct PassportElementError {
    ElementType type = ElementType::Unknown;
    std::string message;
    std::string source;  // source @type, e.g. "passportElementErrorSourceSelfie"
};
PassportElementError parsePassportElementError(const Json &j);

// ---------------------------------------------------------------- validation
// All validators return "" when valid, else the error text (passport.md
// §4 field schemas). Names: max 255, Latin letters/digits/.,/&-' space.
std::string validateName(const std::string &value, bool required);
std::string validateBirthDate(int day, int month, int year);
bool isValidCalendarDate(int day, int month, int year);
std::string validateDocNumber(const std::string &value);
std::string validatePostcode(const std::string &value);
std::string validatePhone(const std::string &value);  // 2-12 digits
std::string validateEmail(const std::string &value);  // contains @ then .
std::string validateCity(const std::string &value);   // 2-64 chars
std::string validateStreet(const std::string &value); // 1-64 chars
std::vector<FieldError> validatePersonalDetails(const PersonalDetails &d,
                                                bool nativeNameRequired);
std::vector<FieldError> validateIdentityDocument(
    const IdentityDocument &doc, ElementType type, bool selfieRequired,
    bool translationRequired);
std::vector<FieldError> validateAddressDetails(const AddressDetails &a);

// Scan file validation (passport.md §4). `readable` = the file could be
// decoded as an image at all.
enum class ScanError { None, TooLarge, CannotRead, BadSize };
ScanError validateScanFile(int64_t sizeBytes, int width, int height,
                           bool readable);
const char *scanErrorText(ScanError e);
bool scanNeedsDownscale(int width, int height);  // any side > 2048

// Scope readiness (passport.md §4: ready only when every required field
// validates and all required scans exist). `element` may be nullptr
// (nothing stored yet) — the scope is then not ready and `error` names
// what is missing.
void computeScopeState(PassportScope &scope, const PassportElement *element);
// Ready summary for a scope, e.g. "John Smith, 01.01.1990, Male" or
// "Passport AB123456, expires 01.01.2030". "" when nothing is stored.
std::string scopeReadySummary(const PassportScope &scope,
                              const PassportElement *element);
// The least-filled document type for the type-chooser box (passport.md
// L8): the first suitable type with no stored element, or Unknown when
// one is already filled / there is a single choice.
ElementType leastFilledDocument(const PassportScope &scope,
                                const std::vector<PassportElement> &elements);

// ---------------------------------------------------------------- crypto (TODO P3)
// passport.md §4/§5: AES-256-CBC + SHA-512 secret derivation, per-value
// and per-file secrets, credentials JSON + RSA encryption. TDLib does not
// do Passport crypto for the client. Not implemented in this slice.
bool passportCryptoAvailable();  // false until the OpenSSL layer lands

// ---------------------------------------------------------------- TDLib requests
// Pure JSON builders (td_api.tl field names verbatim) — unit-tested.
// Senders take TdClient& and return the @extra id, following the
// dialogs.cpp pattern (api.client().send(req)).
Json buildGetPassportAuthorizationFormRequest(int64_t botUserId,
                                             const std::string &scope,
                                             const std::string &publicKey,
                                             const std::string &nonce);
Json buildGetPassportAuthorizationFormAvailableElementsRequest(
    int32_t authorizationFormId, const std::string &password);
Json buildGetPassportElementRequest(ElementType type,
                                   const std::string &password);
Json buildGetAllPassportElementsRequest(const std::string &password);
Json buildSetPassportElementRequest(const PassportElement &element,
                                   const std::string &password);
Json buildDeletePassportElementRequest(ElementType type);
Json buildSendPassportAuthorizationFormRequest(
    int32_t authorizationFormId, const std::vector<ElementType> &types);
Json buildSendEmailAddressVerificationCodeRequest(
    const std::string &emailAddress);
Json buildResendEmailAddressVerificationCodeRequest();
Json buildCheckEmailAddressVerificationCodeRequest(const std::string &code);
Json buildGetPreferredCountryLanguageRequest(const std::string &countryCode);

int64_t requestPassportAuthorizationForm(TdClient &td, int64_t botUserId,
                                         const std::string &scope,
                                         const std::string &publicKey,
                                         const std::string &nonce);
int64_t requestPassportAuthorizationFormAvailableElements(
    TdClient &td, int32_t authorizationFormId, const std::string &password);
int64_t requestPassportElement(TdClient &td, ElementType type,
                               const std::string &password);
int64_t requestAllPassportElements(TdClient &td, const std::string &password);
int64_t requestSetPassportElement(TdClient &td, const PassportElement &element,
                                  const std::string &password);
int64_t requestDeletePassportElement(TdClient &td, ElementType type);
int64_t requestSendPassportAuthorizationForm(
    TdClient &td, int32_t authorizationFormId,
    const std::vector<ElementType> &types);
int64_t requestSendEmailAddressVerificationCode(TdClient &td,
                                                const std::string &email);
int64_t requestResendEmailAddressVerificationCode(TdClient &td);
int64_t requestCheckEmailAddressVerificationCode(TdClient &td,
                                                 const std::string &code);
int64_t requestPreferredCountryLanguage(TdClient &td,
                                        const std::string &countryCode);

// ---------------------------------------------------------------- state + UI
// passport.md §2: L1 password gate, L2 create password, L3 critical
// error, L4 main form, L5 edit document/details, L6 edit phone/email,
// L7 scan editing (inside L5), L8 type chooser, L9 delete confirm,
// L10 phone/email verification, L11 cloud-password setup (shared box),
// L12 confirm/inform boxes.
enum class PassportScreen {
    None,
    AskPassword,     // L1
    CreatePassword,  // L2
    CriticalError,   // L3
    Form,            // L4
    EditDocument,    // L5 (details / identity / address document)
    EditContact,     // L6 (phone / email)
};

enum class PassportBox {
    None,
    DocTypeChooser,      // L8
    DeleteConfirm,       // L9
    VerifyPhone,         // L10 phone
    VerifyEmail,         // L10 email
    CloudPasswordSetup,  // L11 (shared PasscodeBox — TODO(P3) wiring)
    Confirm,             // L12 generic confirm (cancel / reset secret)
    Inform,              // L12 generic inform (server error text)
};

// Edit draft: fixed buffers so CUI inputs can bind directly (same
// convention as InfoState in ui/info.h).
struct PassportEditDraft {
    char firstName[256] = "";
    char middleName[256] = "";
    char lastName[256] = "";
    char nativeFirstName[256] = "";
    char nativeMiddleName[256] = "";
    char nativeLastName[256] = "";
    char birthDate[16] = "";  // DD.MM.YYYY
    int gender = 0;           // 0 = male, 1 = female
    char countryCode[8] = "";
    char residenceCountryCode[8] = "";
    char docNumber[32] = "";
    char expiryDate[16] = "";  // DD.MM.YYYY, "" = no expiry
    char streetLine1[128] = "";
    char streetLine2[128] = "";
    char city[128] = "";
    char state[128] = "";
    char postcode[16] = "";
    char phone[32] = "";
    char email[256] = "";
    int docTypeChoice = -1;  // L8 radio index into the scope's suitable list
    bool deleteAlsoDetails = false;  // L9 checkbox
    std::string error;               // first validation error shown inline
    bool dirty = false;
};

struct PassportState {
    bool open = false;
    PassportScreen screen = PassportScreen::None;
    PassportBox box = PassportBox::None;
    AuthorizationForm form;
    std::vector<PassportElement> elements;
    int editingScope = -1;  // index into form.scopes, -1 = none
    PassportEditDraft draft;
    char passwordBuf[256] = "";  // L1 cloud password (never logged/stored)
    char codeBuf[32] = "";       // L10 verification code
    std::string passwordHint;    // shown under the L1 field when set
    std::string passwordError;   // L1 wrong-password line
    std::string formError;       // critical-error screen text (L3)
    std::string informText;      // L12 inform box text
    std::string confirmText;     // L12 confirm box text
    std::string toast;           // transient toast text ("" = none)
    bool hasPassword = false;    // account has a cloud password (L1 vs L2)
    bool secretReady = false;    // Passport secret decrypted
    bool emailCodeSent = false;  // L2 state (b): code sent to recovery email
    std::string emailPattern;    // L2 "code sent to [pattern]"
    bool formRequested = false;  // getPassportAuthorizationForm in flight
    bool elementsRequested = false;
    bool saving = false;         // a save is in flight (Save ignored)
    bool closeConfirmed = false; // L12 cancel confirm accepted
};

void openPassport(PassportState &state, int64_t botUserId,
                  const std::string &scope, const std::string &publicKey,
                  const std::string &nonce, const std::string &botName);
// Routes a TDLib response/update into the state (see passport.cpp).
// Returns true when the object was consumed.
bool applyPassportResponse(PassportState &state, const Json &response);
void closePassport(PassportState &state);
// Fill the draft from a stored element (or blank for a new value) and
// switch to the edit screen for that scope.
void startEditScope(PassportState &state, int scopeIndex);
void cancelEditScope(PassportState &state);  // back to L4 (confirm if dirty)
PassportElement draftToElement(const PassportState &state);
// Mock data for headless screenshots (mock mode only, no live requests).
void seedMockPassport(PassportState &state);

// Draw the Passport panel (392 px wide per passport.style:37). Returns
// true while the panel is open. `mock` = mock data (no live requests).
bool drawPassportDialog(cui_ctx *ui, PassportState &state,
                        data::Session &session, ApiWrap &api, bool mock);
void drawPassportAskPassword(cui_ctx *ui, PassportState &state, ApiWrap &api,
                             bool mock);
void drawPassportCreatePassword(cui_ctx *ui, PassportState &state,
                                ApiWrap &api, bool mock);
void drawPassportCriticalError(cui_ctx *ui, PassportState &state);
void drawPassportForm(cui_ctx *ui, PassportState &state, ApiWrap &api,
                      bool mock);
void drawPassportEditDocument(cui_ctx *ui, PassportState &state, ApiWrap &api,
                              bool mock);
void drawPassportEditContact(cui_ctx *ui, PassportState &state, ApiWrap &api,
                             bool mock);
void drawPassportBoxes(cui_ctx *ui, PassportState &state, ApiWrap &api,
                       bool mock);

}  // namespace telim::passport
