// Telim — payments/ implementation. Fresh code; behaviour reference only
// (see payments.h). TDLib field names verified against td_api.tl 1.8.71.

#include "ui/payments.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace telim::payments {

namespace {

// Local request-object helper (same shape as dialogs.cpp's requestObj).
Json reqObj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

Json nullJson() { return Json(); }

const Json *field(const Json &j, const char *key) { return j.find(key); }

std::string getStr(const Json &j, const char *key,
                   const std::string &fallback = "") {
    const Json *v = field(j, key);
    return v ? v->asString(fallback) : fallback;
}

int64_t getInt(const Json &j, const char *key, int64_t fallback = 0) {
    const Json *v = field(j, key);
    return v ? v->asInt(fallback) : fallback;
}

bool getBool(const Json &j, const char *key, bool fallback = false) {
    const Json *v = field(j, key);
    return v ? v->asBool(fallback) : fallback;
}

std::vector<PricePart> parsePriceParts(const Json &j) {
    std::vector<PricePart> out;
    const Json *parts = field(j, "price_parts");
    if (parts && parts->isArray())
        for (const Json &p : parts->arr) {
            PricePart pp;
            pp.label = getStr(p, "label");
            pp.amount = getInt(p, "amount");
            out.push_back(pp);
        }
    return out;
}

std::string jsonEscape(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else out += c;
    }
    return out;
}

void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

void showToast(cui_ctx *ui, PaymentState &state) {
    if (!state.toast.empty()) {
        cui_toast_ex(ui, state.toast.c_str(), nullptr);
        state.toast.clear();
    }
}

}  // namespace

// ---------------------------------------------------------------- money
int64_t pricePartsTotal(const std::vector<PricePart> &parts) {
    int64_t total = 0;
    for (const auto &p : parts) total += p.amount;
    return total;
}

int64_t invoiceSubtotal(const Invoice &invoice) {
    return pricePartsTotal(invoice.priceParts);
}

int64_t shippingOptionTotal(const ShippingOption &option) {
    return pricePartsTotal(option.priceParts);
}

int64_t invoiceTotal(const Invoice &invoice, int64_t shippingAmount,
                     int64_t tipAmount) {
    return invoiceSubtotal(invoice) + shippingAmount + tipAmount;
}

bool isZeroDecimalCurrency(const std::string &currency) {
    static const char *kZero[] = {"JPY", "KRW", "VND", "CLP", "PYG",
                                  "XAF", "XOF", "XPF", "BIF", "DJF",
                                  "GNF", "KMF", "RWF", "UGX"};
    for (const char *c : kZero)
        if (currency == c) return true;
    return false;
}

std::string formatAmount(int64_t minorAmount, const std::string &currency) {
    char buf[64];
    if (isZeroDecimalCurrency(currency)) {
        std::snprintf(buf, sizeof buf, "%lld %s", (long long)minorAmount,
                      currency.c_str());
        return buf;
    }
    int64_t major = minorAmount / 100;
    int64_t rem = minorAmount % 100;
    if (rem < 0) rem = -rem;
    std::snprintf(buf, sizeof buf, "%lld.%02lld %s", (long long)major,
                  (long long)rem, currency.c_str());
    return buf;
}

// ---------------------------------------------------------------- parsing
Invoice parseInvoice(const Json &j) {
    Invoice inv;
    inv.currency = getStr(j, "currency");
    inv.priceParts = parsePriceParts(j);
    inv.subscriptionPeriod = (int32_t)getInt(j, "subscription_period");
    inv.maxTipAmount = getInt(j, "max_tip_amount");
    const Json *tips = field(j, "suggested_tip_amounts");
    if (tips && tips->isArray())
        for (const Json &t : tips->arr) inv.suggestedTipAmounts.push_back(t.asInt());
    inv.recurringTermsUrl = getStr(j, "recurring_payment_terms_of_service_url");
    inv.termsUrl = getStr(j, "terms_of_service_url");
    inv.isTest = getBool(j, "is_test");
    inv.needName = getBool(j, "need_name");
    inv.needPhoneNumber = getBool(j, "need_phone_number");
    inv.needEmailAddress = getBool(j, "need_email_address");
    inv.needShippingAddress = getBool(j, "need_shipping_address");
    inv.sendPhoneNumberToProvider = getBool(j, "send_phone_number_to_provider");
    inv.sendEmailAddressToProvider =
        getBool(j, "send_email_address_to_provider");
    inv.isFlexible = getBool(j, "is_flexible");
    return inv;
}

ShippingOption parseShippingOption(const Json &j) {
    ShippingOption o;
    o.id = getStr(j, "id");
    o.title = getStr(j, "title");
    o.priceParts = parsePriceParts(j);
    return o;
}

OrderInfo parseOrderInfo(const Json &j) {
    OrderInfo info;
    info.name = getStr(j, "name");
    info.phone = getStr(j, "phone_number");
    info.email = getStr(j, "email_address");
    const Json *addr = field(j, "shipping_address");
    if (addr && !addr->isNull()) {
        info.countryCode = getStr(*addr, "country_code");
        info.state = getStr(*addr, "state");
        info.city = getStr(*addr, "city");
        info.streetLine1 = getStr(*addr, "street_line1");
        info.streetLine2 = getStr(*addr, "street_line2");
        info.postcode = getStr(*addr, "postal_code");
    }
    return info;
}

PaymentForm parsePaymentForm(const Json &j) {
    PaymentForm form;
    form.id = getInt(j, "id");
    form.sellerBotId = getInt(j, "seller_bot_user_id");
    const Json *product = field(j, "product_info");
    if (product) {
        form.productTitle = getStr(*product, "title");
        const Json *desc = field(*product, "description");
        if (desc) form.productDescription = getStr(*desc, "text");
    }
    const Json *type = field(j, "type");
    if (!type) return form;
    std::string t = type->tdType();
    if (t == "paymentFormTypeStars") {
        form.isStars = true;
        form.starCount = getInt(*type, "star_count");
        return form;
    }
    if (t == "paymentFormTypeStarSubscription") {
        form.isStars = true;
        form.isStarSubscription = true;
        return form;
    }
    if (t != "paymentFormTypeRegular") return form;
    form.invoice = parseInvoice(*field(*type, "invoice"));
    form.providerBotId = getInt(*type, "payment_provider_user_id");
    const Json *provider = field(*type, "payment_provider");
    if (provider) form.providerKind = detectNativeProviderKind(*provider);
    if (provider) {
        std::string pt = provider->tdType();
        if (pt == "paymentProviderStripe") {
            form.publishableKey = getStr(*provider, "publishable_key");
            form.needCountry = getBool(*provider, "need_country");
            form.needPostalCode = getBool(*provider, "need_postal_code");
            form.needCardholderName =
                getBool(*provider, "need_cardholder_name");
        } else if (pt == "paymentProviderSmartGlocal") {
            form.publicToken = getStr(*provider, "public_token");
            form.tokenizeUrl = getStr(*provider, "tokenize_url");
        } else if (pt == "paymentProviderOther") {
            form.providerUrl = getStr(*provider, "url");
        }
    }
    const Json *addl = field(*type, "additional_payment_options");
    if (addl && addl->isArray())
        for (const Json &o : addl->arr) {
            PaymentOption po;
            po.title = getStr(o, "title");
            po.url = getStr(o, "url");
            form.additionalOptions.push_back(po);
        }
    const Json *saved = field(*type, "saved_order_info");
    if (saved && !saved->isNull()) {
        form.savedOrderInfo = parseOrderInfo(*saved);
        form.hasSavedOrderInfo = true;
    }
    const Json *creds = field(*type, "saved_credentials");
    if (creds && creds->isArray())
        for (const Json &c : creds->arr) {
            SavedCredential sc;
            sc.id = getStr(c, "id");
            sc.title = getStr(c, "title");
            form.savedCredentials.push_back(sc);
        }
    form.canSaveCredentials = getBool(*type, "can_save_credentials");
    form.needPassword = getBool(*type, "need_password");
    return form;
}

ValidatedOrderInfo parseValidatedOrderInfo(const Json &j) {
    ValidatedOrderInfo out;
    out.orderInfoId = getStr(j, "order_info_id");
    const Json *opts = field(j, "shipping_options");
    if (opts && opts->isArray())
        for (const Json &o : opts->arr) out.shippingOptions.push_back(parseShippingOption(o));
    return out;
}

PaymentReceipt parsePaymentReceipt(const Json &j) {
    PaymentReceipt r;
    const Json *product = field(j, "product_info");
    if (product) {
        r.productTitle = getStr(*product, "title");
        const Json *desc = field(*product, "description");
        if (desc) r.productDescription = getStr(*desc, "text");
    }
    r.date = getInt(j, "date");
    r.sellerBotId = getInt(j, "seller_bot_user_id");
    const Json *type = field(j, "type");
    if (!type) return r;
    std::string t = type->tdType();
    if (t == "paymentReceiptTypeStars") {
        r.isStars = true;
        r.starCount = getInt(*type, "star_count");
        r.transactionId = getStr(*type, "transaction_id");
        return r;
    }
    if (t == "paymentReceiptTypeRegular") {
        r.invoice = parseInvoice(*field(*type, "invoice"));
        const Json *oi = field(*type, "order_info");
        if (oi && !oi->isNull()) {
            r.orderInfo = parseOrderInfo(*oi);
            r.hasOrderInfo = true;
        }
        const Json *so = field(*type, "shipping_option");
        if (so && !so->isNull()) {
            r.shippingOption = parseShippingOption(*so);
            r.hasShippingOption = true;
        }
        r.credentialsTitle = getStr(*type, "credentials_title");
        r.tipAmount = getInt(*type, "tip_amount");
    }
    return r;
}

PaymentResult parsePaymentResult(const Json &j) {
    PaymentResult r;
    r.success = getBool(j, "success");
    r.verificationUrl = getStr(j, "verification_url");
    return r;
}

bool isStarsPaymentForm(const PaymentForm &form) { return form.isStars; }

// ---------------------------------------------------------------- cards
CardBrand detectCardBrand(const std::string &digits) {
    if (digits.empty()) return CardBrand::Unknown;
    if (digits[0] == '4') return CardBrand::Visa;
    if (digits.size() >= 2) {
        std::string p2 = digits.substr(0, 2);
        if (p2 == "34" || p2 == "37") return CardBrand::Amex;
        if (p2 == "65") return CardBrand::Discover;
        int two = 0;
        try {
            two = std::stoi(p2);
        } catch (...) {
        }
        if (two >= 51 && two <= 55) return CardBrand::Mastercard;
        if (digits.size() >= 3) {
            int three = 0;
            try {
                three = std::stoi(digits.substr(0, 3));
            } catch (...) {
            }
            if (three >= 644 && three <= 649) return CardBrand::Discover;
        }
        if (digits.size() >= 4) {
            int four = 0;
            try {
                four = std::stoi(digits.substr(0, 4));
            } catch (...) {
            }
            if (four == 6011) return CardBrand::Discover;
            if (four >= 2221 && four <= 2720) return CardBrand::Mastercard;
        }
    }
    return CardBrand::Unknown;
}

const char *cardBrandName(CardBrand brand) {
    switch (brand) {
        case CardBrand::Visa: return "Visa";
        case CardBrand::Mastercard: return "Mastercard";
        case CardBrand::Amex: return "American Express";
        case CardBrand::Discover: return "Discover";
        case CardBrand::Unknown: return "Unknown";
    }
    return "Unknown";
}

bool luhnCheck(const std::string &digits) {
    if (digits.empty()) return false;
    int sum = 0;
    bool doubleIt = false;
    for (int i = (int)digits.size() - 1; i >= 0; i--) {
        if (!std::isdigit((unsigned char)digits[i])) return false;
        int d = digits[i] - '0';
        if (doubleIt) {
            d *= 2;
            if (d > 9) d -= 9;
        }
        sum += d;
        doubleIt = !doubleIt;
    }
    return sum % 10 == 0;
}

std::string digitsOnly(const std::string &value) {
    std::string out;
    for (char c : value)
        if (std::isdigit((unsigned char)c)) out += c;
    return out;
}

std::string groupCardNumber(const std::string &digits) {
    std::string d = digitsOnly(digits);
    std::string out;
    if (detectCardBrand(d) == CardBrand::Amex) {
        static const int kGroups[] = {4, 6, 5};
        size_t pos = 0;
        for (int g : kGroups) {
            if (pos >= d.size()) break;
            if (!out.empty()) out += ' ';
            out += d.substr(pos, g);
            pos += g;
        }
        return out;
    }
    for (size_t i = 0; i < d.size(); i++) {
        if (i && i % 4 == 0) out += ' ';
        out += d[i];
    }
    return out;
}

int cardNumberMaxLength(CardBrand brand) {
    return brand == CardBrand::Amex ? 15 : 16;
}

int cvcLength(CardBrand brand) {
    return brand == CardBrand::Amex ? 4 : 3;
}

std::string validateCardNumber(const std::string &number) {
    std::string d = digitsOnly(number);
    if (d.empty()) return "Card number is required";
    CardBrand brand = detectCardBrand(d);
    size_t minLen = 12, maxLen = 19;
    switch (brand) {
        case CardBrand::Visa: minLen = 13; maxLen = 19; break;
        case CardBrand::Mastercard: minLen = 16; maxLen = 16; break;
        case CardBrand::Amex: minLen = 15; maxLen = 15; break;
        case CardBrand::Discover: minLen = 16; maxLen = 16; break;
        case CardBrand::Unknown: break;
    }
    if (d.size() < minLen || d.size() > maxLen)
        return "Invalid card number";
    if (!luhnCheck(d)) return "Invalid card number";
    return "";
}

std::string validateExpiry(int month, int year, int nowYear, int nowMonth) {
    if (month < 1 || month > 12) return "Invalid expiry month";
    if (year < nowYear || (year == nowYear && month < nowMonth))
        return "Card has expired";
    return "";
}

int expiryThresholdYear(bool phoneStartsWith7, int nowYear) {
    // payments.md §7: Russian-phone quirk — threshold 2022-02-01.
    return phoneStartsWith7 ? 2022 : nowYear;
}

std::string validateCvc(const std::string &cvc, CardBrand brand) {
    if (cvc.empty()) return "CVC is required";
    for (char c : cvc)
        if (!std::isdigit((unsigned char)c)) return "CVC must be digits";
    if ((int)cvc.size() != cvcLength(brand))
        return std::string("CVC must be ") + std::to_string(cvcLength(brand)) +
               " digits";
    return "";
}

bool parseExpiry(const std::string &text, int &month, int &year) {
    if (text.size() != 5 || text[2] != '/') return false;
    for (size_t i = 0; i < text.size(); i++) {
        if (i == 2) continue;
        if (!std::isdigit((unsigned char)text[i])) return false;
    }
    month = std::stoi(text.substr(0, 2));
    year = 2000 + std::stoi(text.substr(3, 2));
    return month >= 1 && month <= 12;
}

std::string formatExpiryDigits(const std::string &digits) {
    std::string d = digitsOnly(digits);
    if (d.size() > 4) d = d.substr(0, 4);
    if (d.size() <= 2) return d;
    return d.substr(0, 2) + "/" + d.substr(2);
}

std::string buildStripeTokenCredentials(const std::string &token) {
    return "{\"type\":\"card\",\"id\":\"" + jsonEscape(token) + "\"}";
}

std::string buildSmartGlocalTokenCredentials(const std::string &token) {
    return "{\"token\":\"" + jsonEscape(token) + "\",\"type\":\"card\"}";
}

std::string detectNativeProviderKind(const Json &providerObject) {
    std::string t = providerObject.tdType();
    if (t == "paymentProviderStripe") {
        return getStr(providerObject, "publishable_key").empty() ? "other"
                                                                  : "stripe";
    }
    if (t == "paymentProviderSmartGlocal") {
        bool ok = !getStr(providerObject, "public_token").empty() &&
                  !getStr(providerObject, "tokenize_url").empty();
        return ok ? "smartglocal" : "other";
    }
    if (t == "paymentProviderOther") return "other";
    return "";
}

// ---------------------------------------------------------------- order info
std::string validateEmailField(const std::string &email) {
    if (email.empty()) return "Email address is required";
    if (email.size() > 128) return "Too long (max 128 characters)";
    size_t at = email.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= email.size())
        return "Enter a valid email address";
    if (email.find('.', at) == std::string::npos)
        return "Enter a valid email address";
    return "";
}

std::string validatePhoneField(const std::string &phone) {
    if (phone.empty()) return "Phone number is required";
    if (phone.size() > 16) return "Too long (max 16 characters)";
    std::string digits;
    for (size_t i = 0; i < phone.size(); i++) {
        char c = phone[i];
        if (i == 0 && c == '+') continue;
        if (c == ' ') continue;
        if (!std::isdigit((unsigned char)c))
            return "Phone number must be digits";
        digits += c;
    }
    if (digits.empty()) return "Phone number is required";
    return "";
}

std::vector<FieldError> validateOrderInfoLocal(const OrderInfo &info,
                                               const Invoice &invoice) {
    std::vector<FieldError> errors;
    auto add = [&](const char *f, const std::string &m) {
        if (!m.empty()) errors.push_back(FieldError{f, m});
    };
    if (invoice.needName) {
        if (info.name.empty()) add("name", "Name is required");
        else if (info.name.size() > 64)
            add("name", "Too long (max 64 characters)");
    }
    if (invoice.needPhoneNumber) add("phone_number", validatePhoneField(info.phone));
    if (invoice.needEmailAddress) add("email_address", validateEmailField(info.email));
    if (invoice.needShippingAddress) {
        if (info.streetLine1.empty())
            add("street_line1", "Street address is required");
        else if (info.streetLine1.size() > 64)
            add("street_line1", "Too long (max 64 characters)");
        if (info.streetLine2.size() > 64)
            add("street_line2", "Too long (max 64 characters)");
        if (info.city.size() < 2)
            add("city", "City must be at least 2 characters");
        else if (info.city.size() > 64)
            add("city", "Too long (max 64 characters)");
        if (info.countryCode.empty())
            add("country_code", "Country is required");
        if (info.postcode.empty())
            add("postal_code", "Postcode is required");
        else if (info.postcode.size() > 10)
            add("postal_code", "Too long (max 10 characters)");
        else {
            bool ok = true;
            for (char c : info.postcode)
                if (!std::isalnum((unsigned char)c) && c != '-') ok = false;
            if (!ok)
                add("postal_code",
                    "Postcode may only contain letters, digits and -");
        }
    }
    return errors;
}

// ---------------------------------------------------------------- tips
bool tipWithinMax(int64_t tip, int64_t maxTipAmount) {
    return tip >= 0 && tip <= maxTipAmount;
}

int64_t toggleSuggestedTip(int64_t currentTip, int64_t presetAmount) {
    return currentTip == presetAmount ? 0 : presetAmount;
}

// ---------------------------------------------------------------- state machine
SubmitGate nextSubmitGate(const CheckoutState &state) {
    if (state.result != CheckoutResult::None) return SubmitGate::Done;
    if (state.isReceipt) return SubmitGate::Done;
    if (state.submitState == SubmitState::Finishing) {
        if (!state.verificationUrl.empty())
            return SubmitGate::NeedVerification;  // 3-D Secure webview
        return SubmitGate::Sending;
    }
    if (state.hasShippingOptions && state.chosenShippingId.empty())
        return SubmitGate::NeedShippingOption;
    const Invoice &inv = state.form.invoice;
    bool needsInfo = inv.needName || inv.needPhoneNumber ||
                     inv.needEmailAddress || inv.needShippingAddress;
    if (needsInfo && !state.infoValidated) return SubmitGate::NeedInfoValidation;
    if (state.chosenMethodId.empty() && !state.hasNewCard)
        return SubmitGate::NeedPaymentMethod;
    if (state.chosenMethodId == "__new__" && !state.hasNewCard)
        return SubmitGate::NeedPaymentMethod;
    if (!inv.termsUrl.empty() && !state.termsAccepted)
        return SubmitGate::NeedTerms;
    if (state.tmpPasswordNeeded && !state.tmpPasswordValid)
        return SubmitGate::NeedTmpPassword;
    if (!state.botTrusted) return SubmitGate::NeedBotTrust;
    return SubmitGate::Sending;
}

void applySubmitEvent(CheckoutState &state, SubmitEvent event,
                      const std::string &arg) {
    switch (event) {
        case SubmitEvent::ShippingChosen:
            state.chosenShippingId = arg;
            break;
        case SubmitEvent::InfoValidated:
            state.infoValidated = true;
            state.orderInfoId = arg;
            state.submitState = SubmitState::Validated;
            break;
        case SubmitEvent::InfoValidationFailed:
            state.submitState = SubmitState::None;
            state.error = arg;
            break;
        case SubmitEvent::MethodChosen:
            state.chosenMethodId = arg;
            if (arg == "__new__") {
                state.hasNewCard = false;
                state.newCardTokenJson.clear();
            }
            break;
        case SubmitEvent::TermsAccepted:
            state.termsAccepted = true;
            break;
        case SubmitEvent::TmpPasswordReady:
            state.tmpPasswordValid = true;
            break;
        case SubmitEvent::BotTrusted:
            state.botTrusted = true;
            break;
        case SubmitEvent::SendSucceeded:
            state.result = CheckoutResult::Paid;
            state.submitState = SubmitState::None;
            break;
        case SubmitEvent::VerificationNeeded:
            state.verificationUrl = arg;
            state.submitState = SubmitState::Finishing;
            break;
        case SubmitEvent::SendFailed:
            state.result = CheckoutResult::Failed;
            state.error = arg;
            state.submitState = SubmitState::None;
            break;
        case SubmitEvent::Cancelled:
            state.result = CheckoutResult::Cancelled;
            state.submitState = SubmitState::None;
            break;
    }
    state.gate = nextSubmitGate(state);
}

bool checkoutHasChanges(const CheckoutState &state) {
    // payments.md L12: edited info, a tokenising card, or new credentials.
    return state.infoValidated || state.hasNewCard;
}

// ---------------------------------------------------------------- error mapping
MappedError mapSendError(const std::string &code) {
    MappedError e;
    if (code == "INVOICE_ALREADY_PAID") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Invoice already paid";
    } else if (code == "PAYMENT_FAILED" || code == "BOT_PRECHECKOUT_FAILED" ||
               code == "BOT_PRECHECKOUT_TIMEOUT") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Payment failed";
    } else if (code == "REQUESTED_INFO_INVALID" ||
               code == "SHIPPING_OPTION_INVALID" ||
               code == "PAYMENT_CREDENTIALS_INVALID") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Payment failed. Error: " + code +
                    ". Your card has not been billed.";
    } else if (code == "TMP_PASSWORD_INVALID") {
        e.kind = MappedError::Kind::ReaskPassword;
        e.message = "Temporary password invalid — enter your password again";
    } else {
        e.kind = MappedError::Kind::Toast;
        e.message = "Error: " + code;
    }
    return e;
}

MappedError mapValidateError(const std::string &code) {
    MappedError e;
    auto openInfo = [&](const char *f, const std::string &msg) {
        e.kind = MappedError::Kind::OpenInfo;
        e.field = f;
        e.message = msg;
    };
    if (code == "REQ_INFO_NAME_INVALID")
        openInfo("name", "Invalid name");
    else if (code == "REQ_INFO_PHONE_INVALID")
        openInfo("phone_number", "Invalid phone number");
    else if (code == "REQ_INFO_EMAIL_INVALID")
        openInfo("email_address", "Invalid email address");
    else if (code == "ADDRESS_STREET_LINE1_INVALID")
        openInfo("street_line1", "Invalid street address");
    else if (code == "ADDRESS_STREET_LINE2_INVALID")
        openInfo("street_line2", "Invalid street address");
    else if (code == "ADDRESS_CITY_INVALID")
        openInfo("city", "Invalid city");
    else if (code == "ADDRESS_STATE_INVALID")
        openInfo("state", "Invalid state");
    else if (code == "ADDRESS_POSTCODE_INVALID")
        openInfo("postal_code", "Invalid postcode");
    else if (code == "ADDRESS_COUNTRY_INVALID")
        openInfo("country_code", "Invalid country");
    else if (code == "SHIPPING_BOT_TIMEOUT") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Bot Timeout!";
    } else if (code == "SHIPPING_NOT_AVAILABLE") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Shipping not available";
    } else if (code.rfind("LOCAL_CARD_", 0) == 0) {
        e.kind = MappedError::Kind::Field;
        if (code.find("NUMBER") != std::string::npos) e.field = "card_number";
        else if (code.find("EXPIRY") != std::string::npos)
            e.field = "card_expiry";
        else if (code.find("CVC") != std::string::npos)
            e.field = "card_cvc";
        e.message = "Invalid card details";
    } else {
        e.kind = MappedError::Kind::Toast;
        e.message = "Error: " + code;
    }
    return e;
}

MappedError mapStripeError(const std::string &code) {
    MappedError e;
    if (code == "InvalidNumber" || code == "IncorrectNumber") {
        e.kind = MappedError::Kind::Field;
        e.field = "card_number";
        e.message = "Invalid card number";
    } else if (code == "InvalidCVC" || code == "IncorrectCVC") {
        e.kind = MappedError::Kind::Field;
        e.field = "card_cvc";
        e.message = "Invalid CVC";
    } else if (code == "InvalidExpiryMonth" || code == "InvalidExpiryYear" ||
               code == "ExpiredCard") {
        e.kind = MappedError::Kind::Field;
        e.field = "card_expiry";
        e.message = "Invalid expiry date";
    } else if (code == "CardDeclined") {
        e.kind = MappedError::Kind::Toast;
        e.message = "Card declined";
    } else if (code == "ProcessingError") {
        e.kind = MappedError::Kind::Toast;
        e.message = "A processing error occurred";
    } else {
        e.kind = MappedError::Kind::Toast;
        e.message = "Stripe Error: " + code;
    }
    return e;
}

MappedError mapSmartGlocalError(const std::string &code) {
    MappedError e;
    e.kind = MappedError::Kind::Toast;
    e.message = "SmartGlocal Error: " + code;
    return e;
}

// ---------------------------------------------------------------- Stars + reactions
std::string validatePaidReactionAmount(const PaidReactionRequest &req) {
    if (req.amount < 1) return "Minimum is 1 Star";
    if (req.amount > req.maxAmount)
        return "Maximum is " + std::to_string(req.maxAmount) + " Stars";
    return "";
}

bool paidReactionNeedsTopUp(const PaidReactionRequest &req) {
    return req.amount > req.balance;
}

// ---------------------------------------------------------------- requests
Json buildInputInvoiceMessage(int64_t chatId, int64_t messageId) {
    Json j = reqObj("inputInvoiceMessage");
    j.set("chat_id", Json::makeInt(chatId));
    j.set("message_id", Json::makeInt(messageId));
    return j;
}

Json buildInputInvoiceName(const std::string &name) {
    Json j = reqObj("inputInvoiceName");
    j.set("name", Json::makeStr(name));
    return j;
}

Json buildGetPaymentFormRequest(const Json &inputInvoice) {
    Json j = reqObj("getPaymentForm");
    j.set("input_invoice", inputInvoice);
    j.set("theme", nullJson());
    return j;
}

Json buildOrderInfoJson(const OrderInfo &info) {
    Json j = reqObj("orderInfo");
    j.set("name", Json::makeStr(info.name));
    j.set("phone_number", Json::makeStr(info.phone));
    j.set("email_address", Json::makeStr(info.email));
    Json addr = reqObj("address");
    addr.set("country_code", Json::makeStr(info.countryCode));
    addr.set("state", Json::makeStr(info.state));
    addr.set("city", Json::makeStr(info.city));
    addr.set("street_line1", Json::makeStr(info.streetLine1));
    addr.set("street_line2", Json::makeStr(info.streetLine2));
    addr.set("postal_code", Json::makeStr(info.postcode));
    j.set("shipping_address", std::move(addr));
    return j;
}

Json buildValidateOrderInfoRequest(const Json &inputInvoice,
                                  const Json *orderInfo, bool allowSave) {
    Json j = reqObj("validateOrderInfo");
    j.set("input_invoice", inputInvoice);
    if (orderInfo) j.set("order_info", *orderInfo);
    else j.set("order_info", nullJson());
    j.set("allow_save", Json::makeBool(allowSave));
    return j;
}

Json buildInputCredentialsSaved(const std::string &savedCredentialsId) {
    Json j = reqObj("inputCredentialsSaved");
    j.set("saved_credentials_id", Json::makeStr(savedCredentialsId));
    return j;
}

Json buildInputCredentialsNew(const std::string &data, bool allowSave) {
    Json j = reqObj("inputCredentialsNew");
    j.set("data", Json::makeStr(data));
    j.set("allow_save", Json::makeBool(allowSave));
    return j;
}

Json buildSendPaymentFormRequest(const Json &inputInvoice,
                                int64_t paymentFormId,
                                const std::string &orderInfoId,
                                const std::string &shippingOptionId,
                                const Json *credentials, int64_t tipAmount) {
    Json j = reqObj("sendPaymentForm");
    j.set("input_invoice", inputInvoice);
    j.set("payment_form_id", Json::makeInt(paymentFormId));
    j.set("order_info_id", Json::makeStr(orderInfoId));
    j.set("shipping_option_id", Json::makeStr(shippingOptionId));
    if (credentials) j.set("credentials", *credentials);
    else j.set("credentials", nullJson());
    j.set("tip_amount", Json::makeInt(tipAmount));
    return j;
}

Json buildGetPaymentReceiptRequest(int64_t chatId, int64_t messageId) {
    Json j = reqObj("getPaymentReceipt");
    j.set("chat_id", Json::makeInt(chatId));
    j.set("message_id", Json::makeInt(messageId));
    return j;
}

Json buildGetBankCardInfoRequest(const std::string &bankCardNumber) {
    Json j = reqObj("getBankCardInfo");
    j.set("bank_card_number", Json::makeStr(bankCardNumber));
    return j;
}

Json buildGetSavedOrderInfoRequest() { return reqObj("getSavedOrderInfo"); }

Json buildDeleteSavedOrderInfoRequest() {
    return reqObj("deleteSavedOrderInfo");
}

int64_t requestPaymentForm(TdClient &td, const Json &inputInvoice) {
    return td.send(buildGetPaymentFormRequest(inputInvoice));
}

int64_t requestValidateOrderInfo(TdClient &td, const Json &inputInvoice,
                                 const Json *orderInfo, bool allowSave) {
    return td.send(
        buildValidateOrderInfoRequest(inputInvoice, orderInfo, allowSave));
}

int64_t requestSendPaymentForm(TdClient &td, const Json &inputInvoice,
                               int64_t paymentFormId,
                               const std::string &orderInfoId,
                               const std::string &shippingOptionId,
                               const Json *credentials, int64_t tipAmount) {
    return td.send(buildSendPaymentFormRequest(inputInvoice, paymentFormId,
                                               orderInfoId, shippingOptionId,
                                               credentials, tipAmount));
}

int64_t requestPaymentReceipt(TdClient &td, int64_t chatId, int64_t messageId) {
    return td.send(buildGetPaymentReceiptRequest(chatId, messageId));
}

int64_t requestBankCardInfo(TdClient &td, const std::string &bankCardNumber) {
    return td.send(buildGetBankCardInfoRequest(bankCardNumber));
}

int64_t requestSavedOrderInfo(TdClient &td) {
    return td.send(buildGetSavedOrderInfoRequest());
}

// ---------------------------------------------------------------- responses
bool applyPaymentResponse(PaymentState &state, const Json &j) {
    std::string type = j.tdType();
    if (type == "error") {
        std::string msg = getStr(j, "message");
        if (state.sending) {
            state.sending = false;
            MappedError me = mapSendError(msg);
            if (me.kind == MappedError::Kind::ReaskPassword) {
                state.screen = PaymentScreen::EnterPassword;
                state.passwordError = me.message;
            } else {
                applySubmitEvent(state.checkout, SubmitEvent::SendFailed,
                                 me.message);
                state.toast = me.message;
            }
            return true;
        }
        if (state.validating) {
            state.validating = false;
            MappedError me = mapValidateError(msg);
            if (me.kind == MappedError::Kind::OpenInfo) {
                state.infoFocusField = me.field;
                state.screen = PaymentScreen::EditInfo;
                state.draft.error = me.message;
            } else if (me.kind == MappedError::Kind::Field) {
                state.cardError = me.message;
                state.screen = PaymentScreen::EditCard;
            } else {
                state.toast = me.message;
            }
            applySubmitEvent(state.checkout,
                             SubmitEvent::InfoValidationFailed, me.message);
            return true;
        }
        state.formError = msg.empty() ? "Request failed" : msg;
        state.screen = PaymentScreen::CriticalError;
        return true;
    }
    if (type == "paymentForm") {
        state.checkout.form = parsePaymentForm(j);
        state.formRequested = false;
        state.screen = state.checkout.form.isStars
                           ? PaymentScreen::StarsBox
                           : PaymentScreen::Summary;
        return true;
    }
    if (type == "validatedOrderInfo") {
        ValidatedOrderInfo v = parseValidatedOrderInfo(j);
        state.shippingOptions = v.shippingOptions;
        state.checkout.hasShippingOptions = !v.shippingOptions.empty();
        state.validating = false;
        applySubmitEvent(state.checkout, SubmitEvent::InfoValidated,
                         v.orderInfoId);
        state.screen = PaymentScreen::Summary;
        return true;
    }
    if (type == "paymentResult") {
        PaymentResult r = parsePaymentResult(j);
        state.sending = false;
        if (r.success) {
            applySubmitEvent(state.checkout, SubmitEvent::SendSucceeded);
            state.toast = "Payment successful";
        } else if (!r.verificationUrl.empty()) {
            applySubmitEvent(state.checkout, SubmitEvent::VerificationNeeded,
                             r.verificationUrl);
            state.screen = PaymentScreen::Webview;
        } else {
            applySubmitEvent(state.checkout, SubmitEvent::SendFailed,
                             "Payment failed");
        }
        return true;
    }
    if (type == "paymentReceipt") {
        state.receipt = parsePaymentReceipt(j);
        state.checkout.isReceipt = true;
        state.screen = PaymentScreen::Summary;
        return true;
    }
    if (type == "bankCardInfo") return true;  // consumed; parent may use it
    if (type == "orderInfo") {
        state.checkout.form.savedOrderInfo = parseOrderInfo(j);
        state.checkout.form.hasSavedOrderInfo = true;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- state
void openPayment(PaymentState &state, const Json &inputInvoice) {
    state = PaymentState{};
    state.open = true;
    state.inputInvoice = inputInvoice;
    state.hasInputInvoice = true;
    state.screen = PaymentScreen::Summary;
}

void openPaymentReceipt(PaymentState &state, int64_t chatId,
                        int64_t messageId) {
    state = PaymentState{};
    state.open = true;
    state.chatId = chatId;
    state.messageId = messageId;
    state.checkout.isReceipt = true;
    state.screen = PaymentScreen::Summary;
}

void closePayment(PaymentState &state) {
    // Card data must never linger: wipe the card buffers on close.
    std::memset(state.draft.cardNumber, 0, sizeof state.draft.cardNumber);
    std::memset(state.draft.cardCvc, 0, sizeof state.draft.cardCvc);
    std::memset(state.passwordBuf, 0, sizeof state.passwordBuf);
    state.open = false;
    state.screen = PaymentScreen::None;
}

void seedMockPayment(PaymentState &state) {
    state = PaymentState{};
    state.open = true;
    state.hasInputInvoice = true;
    state.inputInvoice = buildInputInvoiceMessage(100, 200);
    state.chatId = 100;
    state.messageId = 200;
    state.screen = PaymentScreen::Summary;
    CheckoutState &c = state.checkout;
    c.form.id = 424242;
    c.form.productTitle = "Premium gift";
    c.form.productDescription = "A gift of Telegram Premium for Alice.";
    c.form.providerBotId = 777000;
    c.form.providerKind = "stripe";
    c.form.publishableKey = "pk_test_mock";
    c.form.needCountry = true;
    c.form.needPostalCode = true;
    c.form.needCardholderName = true;
    c.form.canSaveCredentials = true;
    c.form.needPassword = true;
    Invoice &inv = c.form.invoice;
    inv.currency = "USD";
    inv.priceParts = {PricePart{"Premium gift", 999}};
    inv.maxTipAmount = 500;
    inv.suggestedTipAmounts = {100, 200, 500};
    inv.termsUrl = "https://example.org/terms";
    inv.isTest = true;
    inv.needName = true;
    inv.needPhoneNumber = true;
    inv.needEmailAddress = true;
    inv.needShippingAddress = true;
    inv.sendPhoneNumberToProvider = true;
    inv.sendEmailAddressToProvider = true;
    c.form.savedCredentials = {SavedCredential{"visa_4242", "Visa •••• 4242"}};
    c.form.additionalOptions = {PaymentOption{"PayPal", "https://example.org/paypal"}};
    c.form.savedOrderInfo = OrderInfo{};
    c.form.savedOrderInfo.name = "John Smith";
    c.form.savedOrderInfo.email = "john@example.com";
    c.form.hasSavedOrderInfo = true;
    state.shippingOptions = {
        ShippingOption{"std", "Standard shipping", {PricePart{"Shipping", 0}}},
        ShippingOption{"exp", "Express shipping", {PricePart{"Shipping", 499}}},
    };
    c.hasShippingOptions = true;
    c.gate = nextSubmitGate(c);
    state.reaction = PaidReactionRequest{};
    state.reaction.balance = 1000;
}

void seedMockStarsPayment(PaymentState &state) {
    seedMockPayment(state);
    state.checkout.form = PaymentForm{};
    state.checkout.form.id = 424243;
    state.checkout.form.isStars = true;
    state.checkout.form.starCount = 500;
    state.checkout.form.productTitle = "Stars gift";
    state.checkout.form.productDescription = "500 Stars for Alice.";
    state.screen = PaymentScreen::StarsBox;
}

// ---------------------------------------------------------------- drawing
namespace {

// The Pay button: walks the six-gate machine (payments.md §3/§4).
// Returns false when the press was ignored (already validating/finishing).
bool pressPay(cui_ctx *ui, PaymentState &state, ApiWrap &api, bool mock) {
    (void)ui;
    CheckoutState &c = state.checkout;
    if (c.isReceipt) {
        applySubmitEvent(c, SubmitEvent::SendSucceeded);
        state.open = false;
        return true;
    }
    if (c.submitState == SubmitState::Validating ||
        c.submitState == SubmitState::Finishing)
        return false;  // already validating/finishing — ignored
    SubmitGate gate = nextSubmitGate(c);
    switch (gate) {
        case SubmitGate::NeedShippingOption:
            state.screen = PaymentScreen::ShippingChooser;
            return true;
        case SubmitGate::NeedInfoValidation: {
            if (mock) {
                // Silent validation result (payments.md §4): the saved
                // info validates and the server returns shipping options.
                applySubmitEvent(c, SubmitEvent::InfoValidated,
                                 "mock-order-info");
                state.toast = "Information validated (mock)";
                return true;
            }
            c.submitState = SubmitState::Validating;
            state.validating = true;
            Json info = buildOrderInfoJson(c.form.savedOrderInfo);
            (void)api.client().send(buildValidateOrderInfoRequest(
                state.inputInvoice, &info, c.saveInfo));
            return true;
        }
        case SubmitGate::NeedPaymentMethod:
            state.screen = PaymentScreen::MethodChooser;
            return true;
        case SubmitGate::NeedTerms:
            state.screen = PaymentScreen::Terms;
            return true;
        case SubmitGate::NeedTmpPassword:
            // No TDLib call issues a temporary password (see payments.h):
            // the screen explains this honestly instead of faking it.
            state.screen = PaymentScreen::EnterPassword;
            return true;
        case SubmitGate::NeedBotTrust:
            state.screen = PaymentScreen::Warning;
            return true;
        case SubmitGate::Sending: {
            c.submitState = SubmitState::Finishing;
            if (mock) {
                applySubmitEvent(c, SubmitEvent::SendSucceeded);
                state.toast = "Mock payment complete — no real money moved";
                return true;
            }
            state.sending = true;
            Json creds;
            const Json *credPtr = nullptr;
            if (c.hasNewCard) {
                creds = buildInputCredentialsNew(c.newCardTokenJson,
                                                 c.saveCard);
                credPtr = &creds;
            } else if (!c.chosenMethodId.empty() &&
                       c.chosenMethodId != "__new__") {
                creds = buildInputCredentialsSaved(c.chosenMethodId);
                credPtr = &creds;
            }
            (void)api.client().send(buildSendPaymentFormRequest(
                state.inputInvoice, c.form.id, c.orderInfoId,
                c.chosenShippingId, credPtr, c.tipAmount));
            return true;
        }
        case SubmitGate::NeedVerification:
            state.screen = PaymentScreen::Webview;
            return true;
        case SubmitGate::Done:
        case SubmitGate::None:
            return false;
    }
    return false;
}

int64_t chosenShippingAmount(const PaymentState &state) {
    for (const auto &o : state.shippingOptions)
        if (o.id == state.checkout.chosenShippingId)
            return shippingOptionTotal(o);
    return 0;
}

std::string chosenMethodTitle(const PaymentState &state) {
    const CheckoutState &c = state.checkout;
    if (c.hasNewCard) return "New card (tokenised)";
    for (const auto &s : c.form.savedCredentials)
        if (s.id == c.chosenMethodId) return s.title;
    return "";
}

OrderInfo draftToOrderInfo(const PaymentState &state) {
    OrderInfo info;
    info.streetLine1 = state.draft.streetLine1;
    info.streetLine2 = state.draft.streetLine2;
    info.city = state.draft.city;
    info.state = state.draft.state;
    info.countryCode = state.draft.countryCode;
    info.postcode = state.draft.postcode;
    info.name = state.draft.name;
    info.email = state.draft.email;
    info.phone = state.draft.phone;
    return info;
}

bool inputRowDirty(cui_ctx *ui, const char *id, char *buf, size_t cap,
                   const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    return (cui_input_ex(ui, id, buf, cap, &o) & CUI_CHANGED) != 0;
}

}  // namespace

void drawPaymentSummary(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                        bool mock) {
    CheckoutState &c = state.checkout;
    const Invoice &inv = c.form.invoice;
    bool receipt = c.isReceipt;
    cui_heading(ui, c.form.productTitle.c_str(), 2);
    if (!c.form.productDescription.empty())
        note(ui, c.form.productDescription.c_str());
    if (inv.isTest) note(ui, "Test invoice — no real payment.");
    if (receipt && state.receipt.date) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "Paid on %lld", (long long)state.receipt.date);
        cui_label(ui, buf);
    }
    cui_separator(ui);
    // Price rows.
    for (const auto &p : inv.priceParts) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        cui_row_begin(ui, &row);
        cui_label(ui, p.label.c_str());
        cui_spacer(ui);
        cui_label(ui, formatAmount(p.amount, inv.currency).c_str());
        cui_box_end(ui);
    }
    if (!c.chosenShippingId.empty()) {
        for (const auto &o : state.shippingOptions)
            if (o.id == c.chosenShippingId) {
                cui_box row{};
                row.dir = CUI_ROW;
                row.width = CUI_FILL;
                cui_row_begin(ui, &row);
                cui_label(ui, o.title.c_str());
                cui_spacer(ui);
                cui_label(ui, formatAmount(shippingOptionTotal(o),
                                           inv.currency)
                                   .c_str());
                cui_box_end(ui);
            }
    }
    if (inv.maxTipAmount > 0) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        cui_row_begin(ui, &row);
        cui_label(ui, "Tips");
        cui_spacer(ui);
        cui_label(ui, formatAmount(c.tipAmount, inv.currency).c_str());
        if (!receipt && cui_button_ex(ui, "Change", nullptr))
            state.screen = PaymentScreen::Tips;
        cui_box_end(ui);
        if (!receipt && !inv.suggestedTipAmounts.empty()) {
            cui_box chips{};
            chips.dir = CUI_ROW;
            chips.width = CUI_FILL;
            chips.gap = 8;
            chips.wrap = true;
            cui_row_begin(ui, &chips);
            for (int64_t preset : inv.suggestedTipAmounts) {
                std::string label = formatAmount(preset, inv.currency);
                cui_button_opts bo{};
                bo.selected = c.tipAmount == preset && preset != 0;
                if (cui_button_ex(ui, label.c_str(), &bo))
                    c.tipAmount = toggleSuggestedTip(c.tipAmount, preset);
            }
            cui_box_end(ui);
        }
    }
    cui_box total{};
    total.dir = CUI_ROW;
    total.width = CUI_FILL;
    cui_row_begin(ui, &total);
    cui_label(ui, "Total");
    cui_spacer(ui);
    int64_t totalAmount =
        invoiceTotal(inv, chosenShippingAmount(state), c.tipAmount);
    cui_label(ui, formatAmount(totalAmount, inv.currency).c_str());
    cui_box_end(ui);
    cui_separator(ui);
    // Section rows (only the requested ones; inert in receipt mode).
    auto sectionRow = [&](const char *label, const char *value,
                          PaymentScreen target, const char *focusField) {
        if (receipt) {
            cui_label(ui, label);
            if (value && value[0]) note(ui, value);
            return;
        }
        std::string text = std::string(label);
        if (value && value[0]) {
            text += ": ";
            text += value;
        }
        if (cui_button_ex(ui, text.c_str(), nullptr)) {
            state.infoFocusField = focusField ? focusField : "";
            state.screen = target;
        }
    };
    sectionRow("Payment method", chosenMethodTitle(state).c_str(),
               PaymentScreen::MethodChooser, nullptr);
    if (inv.needShippingAddress)
        sectionRow("Shipping address",
                   c.form.hasSavedOrderInfo
                       ? c.form.savedOrderInfo.streetLine1.c_str()
                       : "",
                   PaymentScreen::EditInfo, "street_line1");
    if (state.checkout.hasShippingOptions) {
        std::string shipTitle;
        for (const auto &o : state.shippingOptions)
            if (o.id == c.chosenShippingId) shipTitle = o.title;
        sectionRow("Shipping method", shipTitle.c_str(),
                   PaymentScreen::ShippingChooser, nullptr);
    }
    if (inv.needName)
        sectionRow("Name",
                   c.form.hasSavedOrderInfo
                       ? c.form.savedOrderInfo.name.c_str()
                       : "",
                   PaymentScreen::EditInfo, "name");
    if (inv.needEmailAddress)
        sectionRow("Email",
                   c.form.hasSavedOrderInfo
                       ? c.form.savedOrderInfo.email.c_str()
                       : "",
                   PaymentScreen::EditInfo, "email_address");
    if (inv.needPhoneNumber)
        sectionRow("Phone",
                   c.form.hasSavedOrderInfo
                       ? c.form.savedOrderInfo.phone.c_str()
                       : "",
                   PaymentScreen::EditInfo, "phone_number");
    if (receipt) {
        if (actionRow(ui, "Done", true)) {
            applySubmitEvent(c, SubmitEvent::SendSucceeded);
            state.open = false;
        }
        return;
    }
    std::string payLabel =
        "Pay " + formatAmount(totalAmount, inv.currency);
    cui_button_opts pay{};
    pay.variant = CUI_BUTTON_PRIMARY;
    pay.full_width = true;
    pay.loading = state.sending || state.validating;
    if (cui_button_ex(ui, payLabel.c_str(), &pay)) (void)pressPay(ui, state, api, mock);
    if (cui_button_ex(ui, "Cancel", nullptr)) {
        if (checkoutHasChanges(c)) {
            state.screen = PaymentScreen::CloseConfirm;
        } else {
            applySubmitEvent(c, SubmitEvent::Cancelled);
            state.open = false;
        }
    }
}

void drawPaymentEditInfo(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                         bool mock) {
    const Invoice &inv = state.checkout.form.invoice;
    PaymentEditDraft &d = state.draft;
    cui_heading(ui, "Shipping / contact information", 2);
    if (inv.needShippingAddress) {
        if (inputRowDirty(ui, "pay-street1", d.streetLine1,
                          sizeof d.streetLine1, "Street line 1", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pay-street2", d.streetLine2,
                          sizeof d.streetLine2, "Street line 2", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pay-city", d.city, sizeof d.city, "City", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pay-state", d.state, sizeof d.state, "State",
                          ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pay-country", d.countryCode,
                          sizeof d.countryCode, "Country code", "US"))
            d.dirty = true;
        if (inputRowDirty(ui, "pay-postcode", d.postcode, sizeof d.postcode,
                          "Postcode", ""))
            d.dirty = true;
    }
    if (inv.needName &&
        inputRowDirty(ui, "pay-name", d.name, sizeof d.name, "Name", ""))
        d.dirty = true;
    if (inv.needEmailAddress &&
        inputRowDirty(ui, "pay-email", d.email, sizeof d.email, "Email", ""))
        d.dirty = true;
    if (inv.needPhoneNumber &&
        inputRowDirty(ui, "pay-phone", d.phone, sizeof d.phone, "Phone", ""))
        d.dirty = true;
    if (inv.sendPhoneNumberToProvider || inv.sendEmailAddressToProvider)
        note(ui, "Your phone number and email will be sent to the payment "
                 "provider.");
    if (!d.error.empty()) cui_label(ui, d.error.c_str());
    cui_checkbox_ex(ui, "Save information", &state.checkout.saveInfo, nullptr);
    if (actionRow(ui, "Save", true)) {
        OrderInfo info = draftToOrderInfo(state);
        std::vector<FieldError> errors = validateOrderInfoLocal(info, inv);
        if (!errors.empty()) {
            d.error = errors[0].message;
            state.infoFocusField = errors[0].field;
            return;
        }
        d.error.clear();
        if (mock) {
            state.checkout.form.savedOrderInfo = info;
            state.checkout.form.hasSavedOrderInfo = true;
            applySubmitEvent(state.checkout, SubmitEvent::InfoValidated,
                             "mock-order-info");
            state.screen = PaymentScreen::Summary;
            state.toast = "Information saved (mock)";
            return;
        }
        state.validating = true;
        state.checkout.submitState = SubmitState::Validating;
        Json infoJson = buildOrderInfoJson(info);
        (void)api.client().send(buildValidateOrderInfoRequest(
            state.inputInvoice, &infoJson, state.checkout.saveInfo));
    }
    if (cui_button_ex(ui, "Cancel", nullptr)) {
        if (state.checkout.submitState == SubmitState::Validating ||
            state.checkout.submitState == SubmitState::Finishing)
            return;  // ignored while a submit is in flight
        state.screen = PaymentScreen::Summary;
    }
}

void drawPaymentEditCard(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                         bool mock) {
    const PaymentForm &form = state.checkout.form;
    PaymentEditDraft &d = state.draft;
    cui_heading(ui, "New card", 2);
    note(ui, "Card details are tokenised directly with the payment "
             "provider — they are never sent to Telegram.");
    cui_input_opts no{};
    no.label = "Card number";
    no.placeholder = "4242 4242 4242 4242";
    int flags = cui_input_ex(ui, "pay-card-number", d.cardNumber,
                             sizeof d.cardNumber, &no);
    if (flags & CUI_CHANGED) {
        // Auto-group with spaces per brand.
        std::string grouped = groupCardNumber(d.cardNumber);
        std::snprintf(d.cardNumber, sizeof d.cardNumber, "%s",
                      grouped.c_str());
        d.dirty = true;
    }
    cui_input_opts eo{};
    eo.label = "Expiry (MM/YY)";
    eo.placeholder = "MM/YY";
    int eflags = cui_input_ex(ui, "pay-card-expiry", d.cardExpiry,
                              sizeof d.cardExpiry, &eo);
    if (eflags & CUI_CHANGED) {
        std::string formatted = formatExpiryDigits(d.cardExpiry);
        std::snprintf(d.cardExpiry, sizeof d.cardExpiry, "%s",
                      formatted.c_str());
        d.dirty = true;
    }
    cui_input_opts co{};
    co.label = "CVC";
    co.placeholder = "123";
    if (cui_input_ex(ui, "pay-card-cvc", d.cardCvc, sizeof d.cardCvc, &co) &
        CUI_CHANGED)
        d.dirty = true;
    if (form.needCardholderName &&
        inputRowDirty(ui, "pay-card-name", d.cardName, sizeof d.cardName,
                      "Cardholder name (UPPERCASE)", ""))
        d.dirty = true;
    if (form.needCountry || form.needPostalCode) {
        cui_heading(ui, "Billing address", 3);
        if (form.needCountry &&
            inputRowDirty(ui, "pay-card-country", d.cardCountry,
                          sizeof d.cardCountry, "Country code", "US"))
            d.dirty = true;
        if (form.needPostalCode &&
            inputRowDirty(ui, "pay-card-zip", d.cardZip, sizeof d.cardZip,
                          "ZIP / postcode", ""))
            d.dirty = true;
    }
    if (!state.cardError.empty()) cui_label(ui, state.cardError.c_str());
    if (form.canSaveCredentials)
        cui_checkbox_ex(ui, "Save information", &state.checkout.saveCard,
                        nullptr);
    if (actionRow(ui, "Done", true)) {
        std::string digits = digitsOnly(d.cardNumber);
        CardBrand brand = detectCardBrand(digits);
        std::string err = validateCardNumber(d.cardNumber);
        int month = 0, year = 0;
        if (err.empty() && !parseExpiry(d.cardExpiry, month, year))
            err = "Enter the expiry date as MM/YY";
        if (err.empty()) {
            // Current date for the expiry check.
            std::time_t t = std::time(nullptr);
            std::tm tmv{};
#ifdef _WIN32
            localtime_s(&tmv, &t);
#else
            localtime_r(&t, &tmv);
#endif
            err = validateExpiry(month, year, tmv.tm_year + 1900,
                                 tmv.tm_mon + 1);
        }
        if (err.empty()) err = validateCvc(d.cardCvc, brand);
        if (err.empty() && form.needCardholderName && d.cardName[0] == '\0')
            err = "Cardholder name is required";
        if (!err.empty()) {
            state.cardError = err;
            return;
        }
        state.cardError.clear();
        // Saving credentials needs a cloud password (L10).
        if (state.checkout.saveCard && form.needPassword) {
            state.screen = PaymentScreen::SetPassword;
            return;
        }
        if (mock) {
            // Mock tokenisation: only the token JSON is kept, and the
            // card buffers are wiped immediately after.
            std::string token = "tok_mock_4242";
            state.checkout.newCardTokenJson =
                form.providerKind == "smartglocal"
                    ? buildSmartGlocalTokenCredentials(token)
                    : buildStripeTokenCredentials(token);
            state.checkout.hasNewCard = true;
            state.checkout.chosenMethodId = "__new__";
            applySubmitEvent(state.checkout, SubmitEvent::MethodChosen,
                             "__new__");
            std::memset(d.cardNumber, 0, sizeof d.cardNumber);
            std::memset(d.cardCvc, 0, sizeof d.cardCvc);
            state.screen = PaymentScreen::Summary;
            state.toast = "Card tokenised (mock — no real card data sent)";
            return;
        }
        // Live tokenisation needs the Stripe / SmartGlocal HTTPS client.
        state.cardError = "Card tokenisation is not wired yet — the "
                          "Stripe/SmartGlocal HTTPS client is TODO (P3).";
        (void)api;
    }
    if (cui_button_ex(ui, "Cancel", nullptr)) {
        if (state.checkout.submitState == SubmitState::Finishing) return;
        state.screen = PaymentScreen::Summary;
    }
}

void drawPaymentWebview(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                        bool mock) {
    const PaymentForm &form = state.checkout.form;
    cui_heading(ui, "Provider page", 2);
    note(ui, "The provider's card page would open in an embedded webview "
             "here. CUI has no webview host yet (TODO P3).");
    if (!form.providerUrl.empty())
        cui_label(ui, form.providerUrl.c_str());
    if (!form.tokenizeUrl.empty())
        cui_label(ui, form.tokenizeUrl.c_str());
    if (!state.checkout.verificationUrl.empty())
        cui_label(ui, state.checkout.verificationUrl.c_str());
    note(ui, "Processed by the payment provider. When the verification "
             "page navigates to an external URL, the payment counts as "
             "paid (payments.md §7).");
    if (form.canSaveCredentials)
        cui_checkbox_ex(ui, "Save information", &state.checkout.saveCard,
                        nullptr);
    if (cui_button_ex(ui, "Cancel", nullptr))
        state.screen = PaymentScreen::Summary;
    (void)api;
    (void)mock;
}

void drawPaymentBoxes(cui_ctx *ui, PaymentState &state, ApiWrap &api,
                      bool mock) {
    CheckoutState &c = state.checkout;
    switch (state.screen) {
        case PaymentScreen::MethodChooser: {
            cui_heading(ui, "Payment method", 2);
            std::vector<const char *> items;
            std::vector<std::string> labels;
            labels.push_back("New card");
            for (const auto &s : c.form.savedCredentials)
                labels.push_back(s.title);
            for (const auto &o : c.form.additionalOptions)
                labels.push_back(o.title);
            for (const auto &l : labels) items.push_back(l.c_str());
            int prev = state.methodChoice;
            if (!items.empty())
                cui_radio_group(ui, "pay-method", items.data(),
                                (int)items.size(), &state.methodChoice);
            if (state.methodChoice >= 0 && state.methodChoice != prev) {
                int idx = state.methodChoice;
                if (idx == 0) {
                    applySubmitEvent(c, SubmitEvent::MethodChosen, "__new__");
                    state.screen =
                        c.form.providerKind == "stripe" ||
                                c.form.providerKind == "smartglocal"
                            ? PaymentScreen::EditCard
                            : PaymentScreen::Webview;
                } else if (idx - 1 < (int)c.form.savedCredentials.size()) {
                    SavedCredential sc =
                        c.form.savedCredentials[idx - 1];
                    applySubmitEvent(c, SubmitEvent::MethodChosen, sc.id);
                    c.tmpPasswordNeeded = true;
                    state.screen = PaymentScreen::Summary;
                } else {
                    int addIdx = idx - 1 - (int)c.form.savedCredentials.size();
                    (void)addIdx;
                    state.screen = PaymentScreen::Webview;
                }
                state.methodChoice = -1;
                return;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::ShippingChooser: {
            cui_heading(ui, "Shipping method", 2);
            std::vector<const char *> items;
            std::vector<std::string> labels;
            for (const auto &o : state.shippingOptions)
                labels.push_back(o.title + " — " +
                                 formatAmount(shippingOptionTotal(o),
                                              c.form.invoice.currency));
            for (const auto &l : labels) items.push_back(l.c_str());
            int prev = state.shippingChoice;
            if (!items.empty())
                cui_radio_group(ui, "pay-shipping", items.data(),
                                (int)items.size(), &state.shippingChoice);
            if (state.shippingChoice >= 0 && state.shippingChoice != prev) {
                std::string id = state.shippingOptions[state.shippingChoice].id;
                applySubmitEvent(c, SubmitEvent::ShippingChosen, id);
                state.shippingChoice = -1;
                state.screen = PaymentScreen::Summary;
                return;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::Tips: {
            cui_heading(ui, "Tips", 2);
            char maxBuf[64];
            std::snprintf(maxBuf, sizeof maxBuf, "Maximum tip: %s",
                          formatAmount(c.form.invoice.maxTipAmount,
                                       c.form.invoice.currency)
                              .c_str());
            note(ui, maxBuf);
            cui_input_opts io{};
            io.label = "Tip amount";
            io.placeholder = "0";
            (void)cui_input_ex(ui, "pay-tips", state.draft.tipsBuf,
                               sizeof state.draft.tipsBuf, &io);
            if (actionRow(ui, "Save", true)) {
                int64_t tip = 0;
                try {
                    tip = std::stoll(state.draft.tipsBuf);
                } catch (...) {
                    tip = -1;
                }
                if (!tipWithinMax(tip, c.form.invoice.maxTipAmount)) {
                    state.draft.error = "Tip is above the maximum";
                    cui_label(ui, state.draft.error.c_str());
                    return;
                }
                c.tipAmount = tip;
                state.draft.error.clear();
                state.screen = PaymentScreen::Summary;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::Terms: {
            cui_heading(ui, "Terms of service", 2);
            if (!c.form.invoice.termsUrl.empty())
                cui_label(ui, c.form.invoice.termsUrl.c_str());
            if (!c.form.invoice.recurringTermsUrl.empty())
                note(ui, "This is a recurring payment — see the recurring "
                         "terms at the URL above.");
            cui_checkbox_ex(ui, "I agree to the terms",
                            &state.termsChecked, nullptr);
            if (!state.termsError.empty())
                cui_label(ui, state.termsError.c_str());
            if (actionRow(ui, "Accept", true)) {
                if (!state.termsChecked) {
                    state.termsError = "Tick the box to accept the terms";
                    return;
                }
                state.termsError.clear();
                applySubmitEvent(c, SubmitEvent::TermsAccepted);
                state.screen = PaymentScreen::Summary;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::Warning: {
            cui_heading(ui, "Warning", 2);
            cui_label(ui, "This bot is not in your trusted payments list. "
                         "The payment provider will receive your payment "
                         "data, and the payment provider will process this "
                         "payment.");
            if (actionRow(ui, "Continue", true)) {
                applySubmitEvent(c, SubmitEvent::BotTrusted);
                state.screen = PaymentScreen::Summary;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::SetPassword: {
            cui_heading(ui, "Cloud password needed", 2);
            note(ui, "A cloud password is needed to save payment "
                     "credentials.");
            if (actionRow(ui, "Continue", true)) {
                if (mock) {
                    c.form.needPassword = false;
                    state.screen = PaymentScreen::EditCard;
                    state.toast = "Password set (mock)";
                } else {
                    // L10: opens the shared PasscodeBox setup flow.
                    state.formError =
                        "Cloud-password setup opens the shared PasscodeBox "
                        "flow (TODO P3 wiring).";
                    state.screen = PaymentScreen::CriticalError;
                }
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::EditCard;
            return;
        }
        case PaymentScreen::EnterPassword: {
            cui_heading(ui, "Enter your password", 2);
            std::string desc = "Enter your cloud password to use " +
                               chosenMethodTitle(state) + ".";
            note(ui, desc.c_str());
            cui_input_opts io{};
            io.label = "Password";
            io.password = true;
            io.autofocus = true;
            if (!state.passwordError.empty())
                io.error = state.passwordError.c_str();
            int flags = cui_input_ex(ui, "pay-password", state.passwordBuf,
                                     sizeof(state.passwordBuf), &io);
            if (flags & CUI_SUBMITTED) {
                // Fall through to the Continue handling below.
            }
            if (actionRow(ui, "Continue", true) ||
                (flags & CUI_SUBMITTED)) {
                if (mock) {
                    c.tmpPasswordValid = true;
                    applySubmitEvent(c, SubmitEvent::TmpPasswordReady);
                    std::memset(state.passwordBuf, 0,
                                sizeof state.passwordBuf);
                    state.screen = PaymentScreen::Summary;
                    state.toast = "Temporary password ready (mock)";
                } else {
                    // No TDLib call issues a temporary password in
                    // 1.8.71 (see payments.h): honest disabled state.
                    state.passwordError =
                        "Saved cards need a temporary password, and TDLib "
                        "1.8.71 has no call to fetch one (TODO P3).";
                }
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::CloseConfirm: {
            cui_label(ui, "Are you sure you want to close?");
            if (actionRow(ui, "Close", true)) {
                applySubmitEvent(c, SubmitEvent::Cancelled);
                state.open = false;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.screen = PaymentScreen::Summary;
            return;
        }
        case PaymentScreen::CriticalError: {
            note(ui, "Something went wrong.");
            if (!state.formError.empty()) cui_label(ui, state.formError.c_str());
            if (actionRow(ui, "Close", false)) state.open = false;
            return;
        }
        case PaymentScreen::StarsBox: {
            cui_heading(ui, "Pay with Stars", 2);
            cui_label(ui, (std::to_string(c.form.starCount) + " Stars").c_str());
            if (!c.form.productTitle.empty())
                note(ui, c.form.productTitle.c_str());
            char bal[64];
            std::snprintf(bal, sizeof bal, "Your balance: %lld Stars",
                          (long long)state.reaction.balance);
            note(ui, bal);
            if (actionRow(ui, "Pay with Stars", true)) {
                if (mock) {
                    applySubmitEvent(c, SubmitEvent::SendSucceeded);
                    state.toast =
                        "Mock Stars payment — no real Stars moved";
                    state.open = false;
                    return;
                }
                state.sending = true;
                (void)api.client().send(buildSendPaymentFormRequest(
                    state.inputInvoice, c.form.id, "", "", nullptr, 0));
            }
            if (cui_button_ex(ui, "Cancel", nullptr)) {
                applySubmitEvent(c, SubmitEvent::Cancelled);
                state.open = false;
            }
            return;
        }
        case PaymentScreen::StarsReceipt: {
            cui_heading(ui, "Stars receipt", 2);
            cui_label(ui, (std::to_string(state.receipt.starCount) +
                           " Stars")
                              .c_str());
            if (!state.receipt.transactionId.empty())
                note(ui, ("Transaction: " + state.receipt.transactionId)
                             .c_str());
            if (actionRow(ui, "Done", true)) state.open = false;
            return;
        }
        case PaymentScreen::PaidReaction: {
            cui_heading(ui, "Paid reaction", 2);
            note(ui, "Send Stars with your reaction. The reaction is "
                     "added only after the balance flow reports success.");
            cui_slider_opts so{};
            so.show_value = true;
            float v = state.draft.reactionStars;
            (void)cui_slider_ex(ui, "Stars", &v, 1,
                                (float)state.reaction.maxAmount, &so);
            state.draft.reactionStars = v;
            char bal[64];
            std::snprintf(bal, sizeof bal, "Balance: %lld Stars",
                          (long long)state.reaction.balance);
            note(ui, bal);
            cui_checkbox_ex(ui, "Show in top", &state.draft.reactionShowInTop,
                            nullptr);
            PaidReactionRequest req;
            req.amount = (int64_t)v;
            req.maxAmount = state.reaction.maxAmount;
            req.balance = state.reaction.balance;
            req.showInTop = state.draft.reactionShowInTop;
            std::string err = validatePaidReactionAmount(req);
            if (!err.empty()) cui_label(ui, err.c_str());
            if (paidReactionNeedsTopUp(req))
                note(ui, "Balance too low — top up Stars first (the "
                         "top-up flow lives in settings, TODO P3).");
            if (actionRow(ui, "Send", true)) {
                if (!err.empty() || paidReactionNeedsTopUp(req)) return;
                if (mock) {
                    state.toast = "Paid reaction sent (mock)";
                    state.open = false;
                    return;
                }
                // TODO(P3): the TDLib call behind the paid-reaction
                // Stars spend has no named mapping (see payments.h).
                state.formError = "Paid reactions need the Stars-spend "
                                  "call, which has no TDLib mapping yet "
                                  "(TODO P3).";
                state.screen = PaymentScreen::CriticalError;
            }
            if (cui_button_ex(ui, "Cancel", nullptr)) state.open = false;
            return;
        }
        default:
            return;
    }
    (void)mock;
}

bool drawPaymentsDialog(cui_ctx *ui, PaymentState &state,
                        data::Session &session, ApiWrap &api, bool mock) {
    (void)session;
    if (!state.open) return false;
    showToast(ui, state);
    std::string title = "Checkout";
    if (state.checkout.form.invoice.isTest) title += " (Test)";
    cui_dialog_opts dopts{};
    dopts.width = 392;  // payments.style:12 paymentsPanelSize
    bool open = state.open;
    if (!cui_dialog_begin(ui, title.c_str(), &open, &dopts)) return false;
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        closePayment(state);
        return false;
    }
    if (!mock && state.hasInputInvoice && !state.formRequested &&
        state.checkout.form.id == 0) {
        state.formRequested = true;
        (void)api.client().send(
            buildGetPaymentFormRequest(state.inputInvoice));
    }
    if (!mock && state.checkout.isReceipt && !state.formRequested &&
        state.receipt.date == 0) {
        state.formRequested = true;
        (void)api.client().send(
            buildGetPaymentReceiptRequest(state.chatId, state.messageId));
    }
    if (state.screen == PaymentScreen::EditInfo ||
        state.screen == PaymentScreen::EditCard ||
        state.screen == PaymentScreen::Webview) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        if (cui_button_ex(ui, "< Back", &bo)) {
            if (state.checkout.submitState != SubmitState::Finishing)
                state.screen = PaymentScreen::Summary;
        }
    }
    cui_scroll_opts sc{};
    sc.id = "payments-scroll";
    cui_scroll_begin(ui, &sc);
    switch (state.screen) {
        case PaymentScreen::None:
            break;
        case PaymentScreen::Summary:
            drawPaymentSummary(ui, state, api, mock);
            break;
        case PaymentScreen::EditInfo:
            drawPaymentEditInfo(ui, state, api, mock);
            break;
        case PaymentScreen::EditCard:
            drawPaymentEditCard(ui, state, api, mock);
            break;
        case PaymentScreen::Webview:
            drawPaymentWebview(ui, state, api, mock);
            break;
        default:
            drawPaymentBoxes(ui, state, api, mock);
            break;
    }
    cui_scroll_end(ui);
    showToast(ui, state);
    cui_dialog_end(ui);
    return state.open;
}

}  // namespace telim::payments
