// Telim — payments/ bot payments + checkout flow.
//
// Behaviour reference: tdesktop `payments/` as documented in
// ~/workspace/analysis/tdesktop-review/payments.md (behaviour reference
// only — tdesktop is GPLv3, no code copied). The note's §5 is the spec;
// §2–§4 are the layouts/buttons/functionality implemented here.
//
// TDLib verification against td_api.tl 1.8.71 (this repo's
// ../tdlib/td/generate/scheme/td_api.tl) — done 9 Dec 2026:
//   * getPaymentForm (:17154), validateOrderInfo (:17160),
//     sendPaymentForm (:17169), getPaymentReceipt (:17172),
//     getBankCardInfo (:18091) — VERIFIED.
//   * getSavedOrderInfo / deleteSavedOrderInfo (:17175/:17178) — VERIFIED.
//   * paymentFormTypeRegular carries the full invoice, payment provider
//     (Stripe publishable_key + need_country/need_postal_code/
//     need_cardholder_name; SmartGlocal public_token + tokenize_url),
//     additional options, saved order info, saved credentials,
//     can_save_credentials, need_password (:5582) — VERIFIED, so the
//     note §5 field-parity question resolves YES for the regular form.
//   * inputCredentialsSaved / inputCredentialsNew (:5537/:5542) —
//     VERIFIED.
//   * Stars: getStarPaymentOptions (:18307), getStarTransactions
//     (:18322) — VERIFIED.
//   * UNVERIFIED → ABSENT: no getTmpPassword / account.GetTmpPassword
//     exists anywhere in td_api.tl 1.8.71 (grep for tmp_password finds
//     nothing). TDLib's own comment on inputCredentialsSaved says saved
//     credentials require "a valid temporary password", but no TDLib
//     call issues one. The NeedTmpPassword gate therefore exists in the
//     state machine but ends in an honest TODO(P3) disabled state; saved
//     cards cannot be submitted until that is resolved.
//   * UNVERIFIED: the TDLib call behind a paid-reaction Stars spend
//     (tdesktop charges the Stars balance, then adds the reaction
//     locally) — no named mapping; TODO(P3).
//   * Card tokenisation is NOT TDLib: Stripe (api.stripe.com/v1) and
//     SmartGlocal (provider tokenize_url, path-pinned /cds/v1/tokenize/card)
//     are direct HTTPS clients. Card data is tokenised directly, never
//     sent via Telegram (payments.md §7). The HTTPS clients are TODO(P3);
//     this slice builds the validation, the credentials-JSON shapes, and
//     the mock token path only. No real money moves in this sandbox:
//     live checkout is wired to TDLib but marked unverified, and mock
//     mode never sends.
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

namespace telim::payments {

// ---------------------------------------------------------------- money
struct PricePart {
    std::string label;
    int64_t amount = 0;  // smallest units of the currency
};

// invoice (td_api.tl:5514).
struct Invoice {
    std::string currency;  // e.g. "USD"
    std::vector<PricePart> priceParts;
    int32_t subscriptionPeriod = 0;  // seconds; 0 = not a subscription
    int64_t maxTipAmount = 0;
    std::vector<int64_t> suggestedTipAmounts;
    std::string recurringTermsUrl;
    std::string termsUrl;
    bool isTest = false;
    bool needName = false, needPhoneNumber = false, needEmailAddress = false;
    bool needShippingAddress = false;
    bool sendPhoneNumberToProvider = false, sendEmailAddressToProvider = false;
    bool isFlexible = false;
};

// shippingOption (td_api.tl:5527).
struct ShippingOption {
    std::string id, title;
    std::vector<PricePart> priceParts;
};

int64_t pricePartsTotal(const std::vector<PricePart> &parts);
int64_t invoiceSubtotal(const Invoice &invoice);
int64_t shippingOptionTotal(const ShippingOption &option);
// Total = invoice subtotal + shipping + tip.
int64_t invoiceTotal(const Invoice &invoice, int64_t shippingAmount,
                     int64_t tipAmount);

// Currencies with no minor units (ISO 4217 zero-decimal set, subset).
bool isZeroDecimalCurrency(const std::string &currency);
// "10.00 USD" / "500 JPY". Minor units -> major with 2 decimals, or
// whole units for zero-decimal currencies.
std::string formatAmount(int64_t minorAmount, const std::string &currency);

// ---------------------------------------------------------------- parsed form
struct SavedCredential {
    std::string id, title;  // savedCredentials (td_api.tl:5530)
};

struct PaymentOption {
    std::string title, url;  // paymentOption (td_api.tl:5568)
};

struct OrderInfo {
    std::string name, phone, email;
    std::string streetLine1, streetLine2, city, state, countryCode, postcode;
};

// paymentForm (td_api.tl:5596) + paymentFormTypeRegular (:5582).
struct PaymentForm {
    int64_t id = 0;
    bool isStars = false;      // paymentFormTypeStars
    int64_t starCount = 0;     // Stars to pay (Stars forms)
    bool isStarSubscription = false;
    Invoice invoice;
    int64_t sellerBotId = 0;
    int64_t providerBotId = 0;
    std::string productTitle, productDescription;
    // Native provider ("" = webview/other). "stripe" needs
    // publishableKey; "smartglocal" needs publicToken + tokenizeUrl.
    std::string providerKind;  // "stripe" | "smartglocal" | "other" | ""
    std::string publishableKey;  // Stripe
    bool needCountry = false, needPostalCode = false,
         needCardholderName = false;  // Stripe flags
    std::string publicToken, tokenizeUrl;  // SmartGlocal
    std::string providerUrl;               // paymentProviderOther
    std::vector<PaymentOption> additionalOptions;
    std::vector<SavedCredential> savedCredentials;
    OrderInfo savedOrderInfo;
    bool hasSavedOrderInfo = false;
    bool canSaveCredentials = false;
    bool needPassword = false;  // can save credentials if a password is set
};

// validatedOrderInfo (td_api.tl:5605).
struct ValidatedOrderInfo {
    std::string orderInfoId;  // valid for one hour
    std::vector<ShippingOption> shippingOptions;
};

// paymentReceipt (td_api.tl:5631) + paymentReceiptTypeRegular (:5618).
struct PaymentReceipt {
    std::string productTitle, productDescription;
    int64_t date = 0;  // unix seconds
    int64_t sellerBotId = 0;
    bool isStars = false;
    int64_t starCount = 0;
    std::string transactionId;  // Stars receipts
    std::string credentialsTitle;
    int64_t tipAmount = 0;
    Invoice invoice;
    OrderInfo orderInfo;
    bool hasOrderInfo = false;
    ShippingOption shippingOption;
    bool hasShippingOption = false;
};

// paymentResult (td_api.tl:5611).
struct PaymentResult {
    bool success = false;
    std::string verificationUrl;  // non-empty => 3-D Secure webview
};

Invoice parseInvoice(const Json &j);
ShippingOption parseShippingOption(const Json &j);
OrderInfo parseOrderInfo(const Json &j);
PaymentForm parsePaymentForm(const Json &j);
ValidatedOrderInfo parseValidatedOrderInfo(const Json &j);
PaymentReceipt parsePaymentReceipt(const Json &j);
PaymentResult parsePaymentResult(const Json &j);
bool isStarsPaymentForm(const PaymentForm &form);

// ---------------------------------------------------------------- card validation
// stripe/stripe_card_validator.cpp behaviour (payments.md §4).
enum class CardBrand { Unknown, Visa, Mastercard, Amex, Discover };

CardBrand detectCardBrand(const std::string &digits);
const char *cardBrandName(CardBrand brand);
bool luhnCheck(const std::string &digits);
std::string digitsOnly(const std::string &value);
// Auto-grouped with spaces per brand (Amex 4-6-5, others 4-4-4-4).
std::string groupCardNumber(const std::string &digits);
int cardNumberMaxLength(CardBrand brand);
int cvcLength(CardBrand brand);
// Each returns "" when valid, else the error text.
std::string validateCardNumber(const std::string &number);
std::string validateExpiry(int month, int year, int nowYear, int nowMonth);
// Russian-phone quirk (payments.md §7): expiry threshold overridden to
// 2022-02-01 for numbers starting with 7. Returns the threshold year
// (2022 when overridden, else the current year).
int expiryThresholdYear(bool phoneStartsWith7, int nowYear);
std::string validateCvc(const std::string &cvc, CardBrand brand);
// "MM/YY" -> month + 2000+year. False when malformed.
bool parseExpiry(const std::string &text, int &month, int &year);
// Digits typed so far -> "MM/YY" with the slash inserted.
std::string formatExpiryDigits(const std::string &digits);

// Token credentials JSON (payments.md §4). The token — never the card
// number — is what goes to Telegram inside inputCredentialsNew.
// Stripe: {"type":"card","id":token}; SmartGlocal: {"token":…,"type":"card"}.
std::string buildStripeTokenCredentials(const std::string &token);
std::string buildSmartGlocalTokenCredentials(const std::string &token);
// Native-provider detection (payments.md §4): "stripe" needs a
// publishable_key, "smartglocal" needs public_token + tokenize_url,
// anything else is "other" (webview fallback).
std::string detectNativeProviderKind(const Json &providerObject);

// ---------------------------------------------------------------- order-info validation
struct FieldError {
    std::string field;    // td_api field name, e.g. "street_line1"
    std::string message;
};

// Local required-field + limits check (payments.md L2: street 64,
// city 2–64, postcode 1–10, name 1–64, email 1–128, phone 1–16).
// Only the fields the invoice requests are required.
std::vector<FieldError> validateOrderInfoLocal(const OrderInfo &info,
                                               const Invoice &invoice);
std::string validateEmailField(const std::string &email);
std::string validatePhoneField(const std::string &phone);

// ---------------------------------------------------------------- tips
bool tipWithinMax(int64_t tip, int64_t maxTipAmount);
// Suggested-tip preset toggle: tapping the selected preset clears to 0.
int64_t toggleSuggestedTip(int64_t currentTip, int64_t presetAmount);

// ---------------------------------------------------------------- submit state machine
// payments.md §7: the Pay button runs a six-gate sequence, not a single
// request. Gate order (checkout_process panelSubmit, then Form::submit):
// shipping choice -> info validation -> method choice -> terms ->
// tmp password (saved card) -> bot trust -> send -> possible 3-D Secure.
enum class SubmitState { None, Validating, Validated, Finishing };

enum class SubmitGate {
    None,
    NeedShippingOption,
    NeedInfoValidation,
    NeedPaymentMethod,
    NeedTerms,
    NeedTmpPassword,
    NeedBotTrust,
    Sending,
    NeedVerification,  // 3-D Secure webview (paymentVerificationNeeded)
    Done,
};

enum class CheckoutResult { None, Paid, Pending, Cancelled, Failed, Free };

enum class SubmitEvent {
    ShippingChosen,
    InfoValidated,
    InfoValidationFailed,
    MethodChosen,
    TermsAccepted,
    TmpPasswordReady,
    BotTrusted,
    SendSucceeded,
    VerificationNeeded,
    SendFailed,
    Cancelled,
};

struct CheckoutState {
    PaymentForm form;
    bool isReceipt = false;
    // Gate inputs.
    std::string chosenShippingId;  // "" = none chosen
    bool hasShippingOptions = false;
    bool infoValidated = false;
    std::string orderInfoId;  // from validateOrderInfo
    std::string chosenMethodId;  // saved credential id, "" = none
    bool hasNewCard = false;     // a new card was tokenised
    std::string newCardTokenJson;  // credentials JSON (token only)
    bool termsAccepted = false;
    bool botTrusted = false;
    bool tmpPasswordValid = false;
    bool tmpPasswordNeeded = false;  // a saved card is chosen
    SubmitState submitState = SubmitState::None;
    SubmitGate gate = SubmitGate::None;
    CheckoutResult result = CheckoutResult::None;
    std::string verificationUrl;
    std::string error;
    int64_t tipAmount = 0;
    bool saveInfo = true;   // L2 checkbox (checked by default)
    bool saveCard = false;  // L3 checkbox (unchecked by default)
};

// Pure next-gate computation from the current state.
SubmitGate nextSubmitGate(const CheckoutState &state);
// Applies one event; updates gate/submitState/result. `arg` carries the
// verification URL (VerificationNeeded) or the error text (SendFailed).
void applySubmitEvent(CheckoutState &state, SubmitEvent event,
                      const std::string &arg = "");
// Form::hasChanges (payments.md L12): edited info, a tokenising card, or
// new credentials — closing then asks for confirmation.
bool checkoutHasChanges(const CheckoutState &state);

// ---------------------------------------------------------------- error mapping
// payments.md §4 handleError. Kind decides where the error surfaces.
struct MappedError {
    enum class Kind { Toast, Field, OpenInfo, ReaskPassword };
    Kind kind = Kind::Toast;
    std::string field;    // field to focus for Field/OpenInfo kinds
    std::string message;  // text to show
};

MappedError mapSendError(const std::string &code);
MappedError mapValidateError(const std::string &code);
MappedError mapStripeError(const std::string &code);
MappedError mapSmartGlocalError(const std::string &code);

// ---------------------------------------------------------------- Stars + paid reactions
struct PaidReactionRequest {
    int64_t amount = 50;      // default 50 Stars
    int64_t maxAmount = 10000;  // stars_paid_reaction_amount_max fallback
    int64_t balance = 0;        // user's Stars balance
    bool showInTop = true;
};

// "" when valid, else the error text. Min 1 Star.
std::string validatePaidReactionAmount(const PaidReactionRequest &req);
bool paidReactionNeedsTopUp(const PaidReactionRequest &req);

// ---------------------------------------------------------------- TDLib requests
Json buildInputInvoiceMessage(int64_t chatId, int64_t messageId);
Json buildInputInvoiceName(const std::string &name);
Json buildGetPaymentFormRequest(const Json &inputInvoice);
Json buildOrderInfoJson(const OrderInfo &info);  // orderInfo object
Json buildValidateOrderInfoRequest(const Json &inputInvoice,
                                  const Json *orderInfo, bool allowSave);
Json buildInputCredentialsSaved(const std::string &savedCredentialsId);
Json buildInputCredentialsNew(const std::string &data, bool allowSave);
Json buildSendPaymentFormRequest(const Json &inputInvoice,
                                int64_t paymentFormId,
                                const std::string &orderInfoId,
                                const std::string &shippingOptionId,
                                const Json *credentials, int64_t tipAmount);
Json buildGetPaymentReceiptRequest(int64_t chatId, int64_t messageId);
Json buildGetBankCardInfoRequest(const std::string &bankCardNumber);
Json buildGetSavedOrderInfoRequest();
Json buildDeleteSavedOrderInfoRequest();

int64_t requestPaymentForm(TdClient &td, const Json &inputInvoice);
int64_t requestValidateOrderInfo(TdClient &td, const Json &inputInvoice,
                                 const Json *orderInfo, bool allowSave);
int64_t requestSendPaymentForm(TdClient &td, const Json &inputInvoice,
                               int64_t paymentFormId,
                               const std::string &orderInfoId,
                               const std::string &shippingOptionId,
                               const Json *credentials, int64_t tipAmount);
int64_t requestPaymentReceipt(TdClient &td, int64_t chatId, int64_t messageId);
int64_t requestBankCardInfo(TdClient &td, const std::string &bankCardNumber);
int64_t requestSavedOrderInfo(TdClient &td);

// ---------------------------------------------------------------- state + UI
// payments.md §2: L1 summary/receipt, L2 edit info, L3 edit card,
// L4 provider webview, L5 method chooser, L6 shipping chooser, L7 tips,
// L8 terms, L9 untrusted-bot warning, L10 set-password prompt,
// L11 enter-password (saved card), L12 close confirm, L13 critical
// error, L14 Stars box, L15 Stars receipt, L16 paid-reaction box.
enum class PaymentScreen {
    None,
    Summary,        // L1 (checkout home; receipt mode when isReceipt)
    EditInfo,       // L2
    EditCard,       // L3
    Webview,        // L4 (placeholder — TODO P3, see payments.cpp)
    MethodChooser,  // L5
    ShippingChooser,  // L6
    Tips,           // L7
    Terms,          // L8
    Warning,        // L9 untrusted bot
    SetPassword,    // L10
    EnterPassword,  // L11 (saved card)
    CloseConfirm,   // L12
    CriticalError,  // L13
    StarsBox,       // L14
    StarsReceipt,   // L15
    PaidReaction,   // L16
};

struct PaymentEditDraft {
    // L2 order info.
    char streetLine1[128] = "";
    char streetLine2[128] = "";
    char city[128] = "";
    char state[128] = "";
    char countryCode[8] = "";
    char postcode[16] = "";
    char name[128] = "";
    char email[256] = "";
    char phone[32] = "";
    // L3 card (never stored, never logged, never sent to Telegram).
    char cardNumber[32] = "";
    char cardExpiry[8] = "";  // MM/YY
    char cardCvc[8] = "";
    char cardName[128] = "";
    char cardCountry[8] = "";
    char cardZip[16] = "";
    // L7 tips.
    char tipsBuf[32] = "";
    std::string error;  // first validation error shown inline
    bool dirty = false;
    // L16 paid reaction.
    float reactionStars = 50;
    bool reactionShowInTop = true;
};

struct PaymentState {
    bool open = false;
    PaymentScreen screen = PaymentScreen::None;
    CheckoutState checkout;
    PaymentReceipt receipt;
    std::vector<ShippingOption> shippingOptions;  // from validateOrderInfo
    PaymentEditDraft draft;
    PaidReactionRequest reaction;
    char passwordBuf[256] = "";  // L11 cloud password (never stored)
    std::string passwordError;
    std::string formError;  // L13 critical-error text
    std::string toast;
    std::string infoFocusField;  // field L2 opens focused on
    std::string cardError;       // L3 field error
    int methodChoice = -1;       // L5 radio index
    int shippingChoice = -1;     // L6 radio index
    bool termsChecked = false;   // L8 checkbox
    std::string termsError;
    bool formRequested = false;
    bool validating = false;  // validateOrderInfo in flight
    bool sending = false;     // sendPaymentForm in flight
    bool tokenising = false;  // Stripe/SmartGlocal tokenise in flight
    Json inputInvoice;        // inputInvoiceMessage / inputInvoiceName
    bool hasInputInvoice = false;
    int64_t chatId = 0, messageId = 0;  // receipt lookup
};

void openPayment(PaymentState &state, const Json &inputInvoice);
void openPaymentReceipt(PaymentState &state, int64_t chatId,
                        int64_t messageId);
void closePayment(PaymentState &state);
// Routes a TDLib response/update into the state. Returns true when
// the object was consumed.
bool applyPaymentResponse(PaymentState &state, const Json &response);
// Mock data for headless screenshots (mock mode only, no live requests).
void seedMockPayment(PaymentState &state);
// Mock Stars invoice (L14/L15) instead of the regular checkout.
void seedMockStarsPayment(PaymentState &state);

// Draw the checkout panel (392 px wide per payments.style:12). Returns
// true while the panel is open. `mock` = mock data (no live requests).
bool drawPaymentsDialog(cui_ctx *ui, PaymentState &state,
                        data::Session &session, ApiWrap &api, bool mock);
void drawPaymentSummary(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                        bool mock);
void drawPaymentEditInfo(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                         bool mock);
void drawPaymentEditCard(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                         bool mock);
void drawPaymentWebview(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                        bool mock);
void drawPaymentBoxes(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                      bool mock);

}  // namespace telim::payments
