// Payments tests: pure logic only (money formatting, invoice/form/
// receipt parsing, card validation, order-info validation, tips, the
// six-gate submit state machine, error mapping, Stars/paid-reaction
// rules, TDLib request builders, mock seed + response routing). No CUI
// calls are executed here — rendering is verified by screenshot, not
// by unit test — but the module's translation unit is compiled and
// linked (with libcui.a) so the render functions are at least
// link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_payments.cpp src/ui/payments.cpp
//          src/data/model.cpp src/data/profile.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_payments && /tmp/test_payments

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "json.h"
#include "ui/payments.h"

static int failures = 0;
static int checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        checks++;                                                       \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                 \
        }                                                               \
    } while (0)

namespace {

using telim::Json;
using namespace telim::payments;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

// A full regular payment form, mirroring td_api.tl paymentForm (5596)
// + paymentFormTypeRegular (5582).
Json stripeProviderJson() {
    Json provider = obj("paymentProviderStripe");
    provider.set("publishable_key", Json::makeStr("pk_test_123"));
    provider.set("need_country", Json::makeBool(true));
    provider.set("need_postal_code", Json::makeBool(true));
    provider.set("need_cardholder_name", Json::makeBool(true));
    return provider;
}

Json mockPaymentFormJsonWithProvider(const Json &provider) {
    Json form = obj("paymentForm");
    form.set("id", Json::makeInt(424242));
    form.set("seller_bot_user_id", Json::makeInt(123456));
    Json product = obj("productInfo");
    product.set("title", Json::makeStr("Premium gift"));
    Json desc = obj("formattedText");
    desc.set("text", Json::makeStr("A gift of Telegram Premium."));
    product.set("description", std::move(desc));
    form.set("product_info", std::move(product));
    Json type = obj("paymentFormTypeRegular");
    Json invoice = obj("invoice");
    invoice.set("currency", Json::makeStr("USD"));
    Json parts = Json::makeArr();
    Json p1 = obj("labeledPricePart");
    p1.set("label", Json::makeStr("Premium gift"));
    p1.set("amount", Json::makeInt(999));
    parts.push(std::move(p1));
    invoice.set("price_parts", std::move(parts));
    invoice.set("subscription_period", Json::makeInt(0));
    invoice.set("max_tip_amount", Json::makeInt(500));
    Json tips = Json::makeArr();
    tips.push(Json::makeInt(100));
    tips.push(Json::makeInt(200));
    tips.push(Json::makeInt(500));
    invoice.set("suggested_tip_amounts", std::move(tips));
    invoice.set("recurring_payment_terms_of_service_url", Json::makeStr(""));
    invoice.set("terms_of_service_url",
                Json::makeStr("https://example.org/terms"));
    invoice.set("is_test", Json::makeBool(true));
    invoice.set("need_name", Json::makeBool(true));
    invoice.set("need_phone_number", Json::makeBool(true));
    invoice.set("need_email_address", Json::makeBool(true));
    invoice.set("need_shipping_address", Json::makeBool(true));
    invoice.set("send_phone_number_to_provider", Json::makeBool(true));
    invoice.set("send_email_address_to_provider", Json::makeBool(false));
    invoice.set("is_flexible", Json::makeBool(false));
    type.set("invoice", std::move(invoice));
    type.set("payment_provider_user_id", Json::makeInt(777000));
    type.set("payment_provider", provider);
    type.set("additional_payment_options", Json::makeArr());
    Json savedInfo = obj("orderInfo");
    savedInfo.set("name", Json::makeStr("John Smith"));
    savedInfo.set("phone_number", Json::makeStr("+15550100"));
    savedInfo.set("email_address", Json::makeStr("john@example.com"));
    Json addr = obj("address");
    addr.set("country_code", Json::makeStr("US"));
    addr.set("state", Json::makeStr("CA"));
    addr.set("city", Json::makeStr("Springfield"));
    addr.set("street_line1", Json::makeStr("123 Main St"));
    addr.set("street_line2", Json::makeStr(""));
    addr.set("postal_code", Json::makeStr("12345"));
    savedInfo.set("shipping_address", std::move(addr));
    type.set("saved_order_info", std::move(savedInfo));
    Json creds = Json::makeArr();
    Json c1 = obj("savedCredentials");
    c1.set("id", Json::makeStr("visa_4242"));
    c1.set("title", Json::makeStr("Visa •••• 4242"));
    creds.push(std::move(c1));
    type.set("saved_credentials", std::move(creds));
    type.set("can_save_credentials", Json::makeBool(true));
    type.set("need_password", Json::makeBool(true));
    form.set("type", std::move(type));
    return form;
}

Json mockPaymentFormJson() {
    return mockPaymentFormJsonWithProvider(stripeProviderJson());
}

Json mockInvoiceJson() {
    Json invoice = obj("invoice");
    invoice.set("currency", Json::makeStr("USD"));
    Json parts = Json::makeArr();
    Json p1 = obj("labeledPricePart");
    p1.set("label", Json::makeStr("Premium gift"));
    p1.set("amount", Json::makeInt(999));
    parts.push(std::move(p1));
    invoice.set("price_parts", std::move(parts));
    invoice.set("subscription_period", Json::makeInt(0));
    invoice.set("max_tip_amount", Json::makeInt(500));
    invoice.set("suggested_tip_amounts", Json::makeArr());
    invoice.set("recurring_payment_terms_of_service_url", Json::makeStr(""));
    invoice.set("terms_of_service_url", Json::makeStr(""));
    invoice.set("is_test", Json::makeBool(true));
    invoice.set("need_name", Json::makeBool(false));
    invoice.set("need_phone_number", Json::makeBool(false));
    invoice.set("need_email_address", Json::makeBool(false));
    invoice.set("need_shipping_address", Json::makeBool(false));
    invoice.set("send_phone_number_to_provider", Json::makeBool(false));
    invoice.set("send_email_address_to_provider", Json::makeBool(false));
    invoice.set("is_flexible", Json::makeBool(false));
    return invoice;
}

Invoice fullInvoice() {
    Invoice inv;
    inv.currency = "USD";
    inv.priceParts = {PricePart{"Item", 999}};
    inv.maxTipAmount = 500;
    inv.suggestedTipAmounts = {100, 200, 500};
    inv.termsUrl = "https://example.org/terms";
    inv.needName = true;
    inv.needPhoneNumber = true;
    inv.needEmailAddress = true;
    inv.needShippingAddress = true;
    return inv;
}

OrderInfo validOrderInfo() {
    OrderInfo info;
    info.name = "John Smith";
    info.phone = "+15550100";
    info.email = "john@example.com";
    info.streetLine1 = "123 Main St";
    info.city = "Springfield";
    info.state = "CA";
    info.countryCode = "US";
    info.postcode = "12345";
    return info;
}

// A checkout needing every gate: shipping options, info, method,
// terms, tmp password (saved card), bot trust.
CheckoutState gatedCheckout() {
    CheckoutState c;
    c.form.invoice = fullInvoice();
    c.hasShippingOptions = true;
    c.gate = nextSubmitGate(c);
    return c;
}

void testMoney() {
    CHECK(formatAmount(999, "USD") == "9.99 USD");
    CHECK(formatAmount(10050, "USD") == "100.50 USD");
    CHECK(formatAmount(0, "USD") == "0.00 USD");
    CHECK(formatAmount(1, "USD") == "0.01 USD");
    CHECK(formatAmount(500, "JPY") == "500 JPY");
    CHECK(formatAmount(500, "KRW") == "500 KRW");
    CHECK(isZeroDecimalCurrency("JPY"));
    CHECK(isZeroDecimalCurrency("KRW"));
    CHECK(isZeroDecimalCurrency("VND"));
    CHECK(!isZeroDecimalCurrency("USD"));
    CHECK(!isZeroDecimalCurrency("EUR"));
    CHECK(!isZeroDecimalCurrency(""));
    Invoice inv;
    inv.currency = "USD";
    inv.priceParts = {PricePart{"A", 700}, PricePart{"B", 299}};
    CHECK(pricePartsTotal(inv.priceParts) == 999);
    CHECK(invoiceSubtotal(inv) == 999);
    CHECK(invoiceTotal(inv, 499, 100) == 1598);
    CHECK(invoiceTotal(inv, 0, 0) == 999);
    ShippingOption o;
    o.id = "exp";
    o.title = "Express";
    o.priceParts = {PricePart{"Shipping", 499}};
    CHECK(shippingOptionTotal(o) == 499);
    CHECK(pricePartsTotal({}) == 0);
}

void testParsing() {
    PaymentForm form = parsePaymentForm(mockPaymentFormJson());
    CHECK(form.id == 424242);
    CHECK(form.sellerBotId == 123456);
    CHECK(form.productTitle == "Premium gift");
    CHECK(form.productDescription == "A gift of Telegram Premium.");
    CHECK(!form.isStars);
    CHECK(form.invoice.currency == "USD");
    CHECK(form.invoice.priceParts.size() == 1);
    CHECK(form.invoice.priceParts[0].amount == 999);
    CHECK(form.invoice.maxTipAmount == 500);
    CHECK(form.invoice.suggestedTipAmounts.size() == 3);
    CHECK(form.invoice.suggestedTipAmounts[1] == 200);
    CHECK(form.invoice.termsUrl == "https://example.org/terms");
    CHECK(form.invoice.isTest);
    CHECK(form.invoice.needName && form.invoice.needPhoneNumber);
    CHECK(form.invoice.needEmailAddress && form.invoice.needShippingAddress);
    CHECK(form.invoice.sendPhoneNumberToProvider);
    CHECK(!form.invoice.sendEmailAddressToProvider);
    CHECK(form.providerBotId == 777000);
    CHECK(form.providerKind == "stripe");
    CHECK(form.publishableKey == "pk_test_123");
    CHECK(form.needCountry && form.needPostalCode && form.needCardholderName);
    CHECK(form.savedCredentials.size() == 1);
    CHECK(form.savedCredentials[0].id == "visa_4242");
    CHECK(form.savedCredentials[0].title == "Visa •••• 4242");
    CHECK(form.hasSavedOrderInfo);
    CHECK(form.savedOrderInfo.name == "John Smith");
    CHECK(form.savedOrderInfo.city == "Springfield");
    CHECK(form.savedOrderInfo.postcode == "12345");
    CHECK(form.canSaveCredentials);
    CHECK(form.needPassword);

    // Stars form.
    Json stars = obj("paymentForm");
    stars.set("id", Json::makeInt(9));
    Json stype = obj("paymentFormTypeStars");
    stype.set("star_count", Json::makeInt(500));
    stars.set("type", std::move(stype));
    PaymentForm sf = parsePaymentForm(stars);
    CHECK(sf.isStars);
    CHECK(sf.starCount == 500);
    CHECK(isStarsPaymentForm(sf));
    CHECK(!isStarsPaymentForm(form));

    // SmartGlocal provider.
    Json sg = obj("paymentProviderSmartGlocal");
    sg.set("public_token", Json::makeStr("pubtok"));
    sg.set("tokenize_url",
           Json::makeStr("https://example.org/cds/v1/tokenize/card"));
    PaymentForm pf2 = parsePaymentForm(mockPaymentFormJsonWithProvider(sg));
    CHECK(pf2.providerKind == "smartglocal");
    CHECK(pf2.publicToken == "pubtok");
    CHECK(pf2.tokenizeUrl.find("tokenize/card") != std::string::npos);

    // validatedOrderInfo (td_api.tl:5605).
    Json v = obj("validatedOrderInfo");
    v.set("order_info_id", Json::makeStr("ord-1"));
    Json opts = Json::makeArr();
    Json o1 = obj("shippingOption");
    o1.set("id", Json::makeStr("std"));
    o1.set("title", Json::makeStr("Standard"));
    Json op = Json::makeArr();
    Json pp = obj("labeledPricePart");
    pp.set("label", Json::makeStr("Shipping"));
    pp.set("amount", Json::makeInt(0));
    op.push(std::move(pp));
    o1.set("price_parts", std::move(op));
    opts.push(std::move(o1));
    v.set("shipping_options", std::move(opts));
    ValidatedOrderInfo voi = parseValidatedOrderInfo(v);
    CHECK(voi.orderInfoId == "ord-1");
    CHECK(voi.shippingOptions.size() == 1);
    CHECK(voi.shippingOptions[0].id == "std");
    CHECK(shippingOptionTotal(voi.shippingOptions[0]) == 0);

    // paymentReceipt, regular (td_api.tl:5631/5618).
    Json r = obj("paymentReceipt");
    Json rp = obj("productInfo");
    rp.set("title", Json::makeStr("Premium gift"));
    Json rd = obj("formattedText");
    rd.set("text", Json::makeStr("Gift"));
    rp.set("description", std::move(rd));
    r.set("product_info", std::move(rp));
    r.set("date", Json::makeInt(1700000000));
    r.set("seller_bot_user_id", Json::makeInt(123456));
    Json rt = obj("paymentReceiptTypeRegular");
    rt.set("payment_provider_user_id", Json::makeInt(777000));
    rt.set("invoice", mockInvoiceJson());
    rt.set("order_info", Json());
    rt.set("shipping_option", Json());
    rt.set("credentials_title", Json::makeStr("Visa •••• 4242"));
    rt.set("tip_amount", Json::makeInt(100));
    r.set("type", std::move(rt));
    PaymentReceipt pr = parsePaymentReceipt(r);
    CHECK(pr.date == 1700000000);
    CHECK(!pr.isStars);
    CHECK(pr.credentialsTitle == "Visa •••• 4242");
    CHECK(pr.tipAmount == 100);
    CHECK(!pr.hasOrderInfo);
    // Stars receipt.
    Json rs = obj("paymentReceipt");
    rs.set("date", Json::makeInt(1700000001));
    Json rst = obj("paymentReceiptTypeStars");
    rst.set("star_count", Json::makeInt(500));
    rst.set("transaction_id", Json::makeStr("tx-1"));
    rs.set("type", std::move(rst));
    PaymentReceipt psr = parsePaymentReceipt(rs);
    CHECK(psr.isStars);
    CHECK(psr.starCount == 500);
    CHECK(psr.transactionId == "tx-1");

    // paymentResult (td_api.tl:5611).
    Json pres = obj("paymentResult");
    pres.set("success", Json::makeBool(true));
    pres.set("verification_url", Json::makeStr(""));
    PaymentResult pr1 = parsePaymentResult(pres);
    CHECK(pr1.success);
    CHECK(pr1.verificationUrl.empty());
    pres.set("success", Json::makeBool(false));
    pres.set("verification_url",
             Json::makeStr("https://3ds.example.org/verify"));
    PaymentResult pr2 = parsePaymentResult(pres);
    CHECK(!pr2.success);
    CHECK(pr2.verificationUrl == "https://3ds.example.org/verify");
}

void testCards() {
    CHECK(detectCardBrand("4242424242424242") == CardBrand::Visa);
    CHECK(detectCardBrand("4111111111111111") == CardBrand::Visa);
    CHECK(detectCardBrand("5111111111111111") == CardBrand::Mastercard);
    CHECK(detectCardBrand("5511111111111111") == CardBrand::Mastercard);
    CHECK(detectCardBrand("2221000000000000") == CardBrand::Mastercard);
    CHECK(detectCardBrand("2720000000000000") == CardBrand::Mastercard);
    CHECK(detectCardBrand("378282246310005") == CardBrand::Amex);
    CHECK(detectCardBrand("371449635398431") == CardBrand::Amex);
    CHECK(detectCardBrand("6011111111111117") == CardBrand::Discover);
    CHECK(detectCardBrand("6511111111111111") == CardBrand::Discover);
    CHECK(detectCardBrand("9999999999999999") == CardBrand::Unknown);
    CHECK(detectCardBrand("") == CardBrand::Unknown);
    CHECK(std::string(cardBrandName(CardBrand::Visa)) == "Visa");
    CHECK(std::string(cardBrandName(CardBrand::Amex)) == "American Express");
    CHECK(luhnCheck("4242424242424242"));
    CHECK(luhnCheck("378282246310005"));
    CHECK(luhnCheck("6011111111111117"));
    CHECK(!luhnCheck("4242424242424241"));
    CHECK(!luhnCheck(""));
    CHECK(!luhnCheck("4242x4242424242"));
    CHECK(digitsOnly("4242 4242-4242") == "424242424242");
    CHECK(groupCardNumber("4242424242424242") == "4242 4242 4242 4242");
    CHECK(groupCardNumber("378282246310005") == "3782 822463 10005");
    CHECK(cardNumberMaxLength(CardBrand::Amex) == 15);
    CHECK(cardNumberMaxLength(CardBrand::Visa) == 16);
    CHECK(cvcLength(CardBrand::Amex) == 4);
    CHECK(cvcLength(CardBrand::Visa) == 3);
    CHECK(validateCardNumber("4242 4242 4242 4242").empty());
    CHECK(validateCardNumber("378282246310005").empty());
    CHECK(!validateCardNumber("").empty());
    CHECK(!validateCardNumber("4242").empty());
    CHECK(!validateCardNumber("4242424242424241").empty());  // bad Luhn
    CHECK(!validateCardNumber("37828224631000").empty());    // Amex short
    CHECK(validateExpiry(12, 2030, 2026, 12).empty());
    CHECK(validateExpiry(12, 2026, 2026, 12).empty());  // this month is ok
    CHECK(!validateExpiry(11, 2026, 2026, 12).empty());
    CHECK(!validateExpiry(1, 2020, 2026, 12).empty());
    CHECK(!validateExpiry(13, 2030, 2026, 12).empty());
    CHECK(!validateExpiry(0, 2030, 2026, 12).empty());
    // Russian-phone override (payments.md §7): threshold 2022-02-01.
    CHECK(expiryThresholdYear(true, 2026) == 2022);
    CHECK(expiryThresholdYear(false, 2026) == 2026);
    int m = 0, y = 0;
    CHECK(parseExpiry("12/30", m, y) && m == 12 && y == 2030);
    CHECK(parseExpiry("01/25", m, y) && m == 1 && y == 2025);
    CHECK(!parseExpiry("13/30", m, y));
    CHECK(!parseExpiry("1/30", m, y));
    CHECK(!parseExpiry("12-30", m, y));
    CHECK(!parseExpiry("12/3", m, y));
    CHECK(formatExpiryDigits("1") == "1");
    CHECK(formatExpiryDigits("12") == "12");
    CHECK(formatExpiryDigits("123") == "12/3");
    CHECK(formatExpiryDigits("1234") == "12/34");
    CHECK(formatExpiryDigits("12345") == "12/34");
    CHECK(validateCvc("123", CardBrand::Visa).empty());
    CHECK(!validateCvc("12", CardBrand::Visa).empty());
    CHECK(!validateCvc("1234", CardBrand::Visa).empty());
    CHECK(validateCvc("1234", CardBrand::Amex).empty());
    CHECK(!validateCvc("123", CardBrand::Amex).empty());
    CHECK(!validateCvc("12a", CardBrand::Visa).empty());
    CHECK(buildStripeTokenCredentials("tok_123") ==
          "{\"type\":\"card\",\"id\":\"tok_123\"}");
    CHECK(buildSmartGlocalTokenCredentials("tok_123") ==
          "{\"token\":\"tok_123\",\"type\":\"card\"}");
    // Native-provider detection (payments.md §4).
    Json stripe = obj("paymentProviderStripe");
    stripe.set("publishable_key", Json::makeStr("pk_1"));
    CHECK(detectNativeProviderKind(stripe) == "stripe");
    stripe.set("publishable_key", Json::makeStr(""));
    CHECK(detectNativeProviderKind(stripe) == "other");
    Json sg = obj("paymentProviderSmartGlocal");
    sg.set("public_token", Json::makeStr("tok"));
    sg.set("tokenize_url", Json::makeStr("https://x/tokenize/card"));
    CHECK(detectNativeProviderKind(sg) == "smartglocal");
    sg.set("tokenize_url", Json::makeStr(""));
    CHECK(detectNativeProviderKind(sg) == "other");
    Json other = obj("paymentProviderOther");
    other.set("url", Json::makeStr("https://x/pay"));
    CHECK(detectNativeProviderKind(other) == "other");
    CHECK(detectNativeProviderKind(Json()) == "");
}

void testOrderInfoValidation() {
    Invoice inv = fullInvoice();
    CHECK(validateOrderInfoLocal(validOrderInfo(), inv).empty());
    OrderInfo empty;
    auto errs = validateOrderInfoLocal(empty, inv);
    // name, phone, email, street, city, country, postcode.
    CHECK(errs.size() == 7);
    OrderInfo bad = validOrderInfo();
    bad.streetLine1 = std::string(65, 'A');
    CHECK(validateOrderInfoLocal(bad, inv).size() == 1);
    bad = validOrderInfo();
    bad.city = "X";
    bool cityErr = false;
    for (auto &e : validateOrderInfoLocal(bad, inv))
        if (e.field == "city") cityErr = true;
    CHECK(cityErr);
    bad = validOrderInfo();
    bad.postcode = std::string(11, '1');
    CHECK(!validateOrderInfoLocal(bad, inv).empty());
    bad = validOrderInfo();
    bad.postcode = "12 34";  // spaces not allowed
    CHECK(!validateOrderInfoLocal(bad, inv).empty());
    bad = validOrderInfo();
    bad.email = "not-an-email";
    CHECK(!validateOrderInfoLocal(bad, inv).empty());
    bad = validOrderInfo();
    bad.phone = "abc";
    CHECK(!validateOrderInfoLocal(bad, inv).empty());
    bad = validOrderInfo();
    bad.name = std::string(65, 'A');
    CHECK(!validateOrderInfoLocal(bad, inv).empty());
    // An invoice requesting nothing validates empty info.
    Invoice none;
    CHECK(validateOrderInfoLocal(empty, none).empty());
    // Email/phone field validators.
    CHECK(validateEmailField("a@b.com").empty());
    CHECK(!validateEmailField("").empty());
    CHECK(!validateEmailField(std::string(129, 'a')).empty());
    CHECK(validatePhoneField("+15550100").empty());
    CHECK(!validatePhoneField("").empty());
    CHECK(!validatePhoneField(std::string(17, '1')).empty());
    CHECK(!validatePhoneField("12a34").empty());
}

void testTips() {
    CHECK(tipWithinMax(0, 500));
    CHECK(tipWithinMax(500, 500));
    CHECK(!tipWithinMax(501, 500));
    CHECK(!tipWithinMax(-1, 500));
    CHECK(toggleSuggestedTip(0, 100) == 100);
    CHECK(toggleSuggestedTip(100, 100) == 0);  // tap again clears
    CHECK(toggleSuggestedTip(200, 100) == 100);
}

void testSubmitMachine() {
    // Full gate walk, in order (payments.md §3/§4).
    CheckoutState c = gatedCheckout();
    CHECK(nextSubmitGate(c) == SubmitGate::NeedShippingOption);
    applySubmitEvent(c, SubmitEvent::ShippingChosen, "std");
    CHECK(c.chosenShippingId == "std");
    CHECK(nextSubmitGate(c) == SubmitGate::NeedInfoValidation);
    applySubmitEvent(c, SubmitEvent::InfoValidated, "ord-1");
    CHECK(c.infoValidated);
    CHECK(c.orderInfoId == "ord-1");
    CHECK(c.submitState == SubmitState::Validated);
    CHECK(nextSubmitGate(c) == SubmitGate::NeedPaymentMethod);
    applySubmitEvent(c, SubmitEvent::MethodChosen, "visa_4242");
    c.tmpPasswordNeeded = true;  // a saved card needs a tmp password
    CHECK(nextSubmitGate(c) == SubmitGate::NeedTerms);
    applySubmitEvent(c, SubmitEvent::TermsAccepted);
    CHECK(nextSubmitGate(c) == SubmitGate::NeedTmpPassword);
    applySubmitEvent(c, SubmitEvent::TmpPasswordReady);
    CHECK(nextSubmitGate(c) == SubmitGate::NeedBotTrust);
    applySubmitEvent(c, SubmitEvent::BotTrusted);
    CHECK(nextSubmitGate(c) == SubmitGate::Sending);
    applySubmitEvent(c, SubmitEvent::SendSucceeded);
    CHECK(c.result == CheckoutResult::Paid);
    CHECK(nextSubmitGate(c) == SubmitGate::Done);
    // Receipt mode goes straight to Done.
    CheckoutState r;
    r.isReceipt = true;
    CHECK(nextSubmitGate(r) == SubmitGate::Done);
    // Finishing (3-D Secure in flight) reports Sending.
    CheckoutState f = gatedCheckout();
    f.submitState = SubmitState::Finishing;
    f.chosenShippingId = "std";
    f.infoValidated = true;
    f.chosenMethodId = "visa_4242";
    f.termsAccepted = true;
    f.botTrusted = true;
    CHECK(nextSubmitGate(f) == SubmitGate::Sending);
    // New-card method without a token bounces back to the method gate.
    CheckoutState n = gatedCheckout();
    n.chosenShippingId = "std";
    n.infoValidated = true;
    applySubmitEvent(n, SubmitEvent::MethodChosen, "__new__");
    CHECK(nextSubmitGate(n) == SubmitGate::NeedPaymentMethod);
    n.hasNewCard = true;
    n.newCardTokenJson = "{\"type\":\"card\",\"id\":\"tok_1\"}";
    CHECK(nextSubmitGate(n) == SubmitGate::NeedTerms);
    // VerificationNeeded opens the webview gate.
    CheckoutState v = gatedCheckout();
    v.chosenShippingId = "std";
    v.infoValidated = true;
    v.chosenMethodId = "visa_4242";
    v.termsAccepted = true;
    v.botTrusted = true;
    applySubmitEvent(v, SubmitEvent::VerificationNeeded,
                     "https://3ds.example.org/");
    CHECK(v.gate == SubmitGate::NeedVerification);
    CHECK(v.verificationUrl == "https://3ds.example.org/");
    CHECK(v.submitState == SubmitState::Finishing);
    // SendFailed / Cancelled are terminal.
    CheckoutState s = gatedCheckout();
    applySubmitEvent(s, SubmitEvent::SendFailed, "PAYMENT_FAILED");
    CHECK(s.result == CheckoutResult::Failed);
    CHECK(s.error == "PAYMENT_FAILED");
    CHECK(nextSubmitGate(s) == SubmitGate::Done);
    CheckoutState x = gatedCheckout();
    applySubmitEvent(x, SubmitEvent::Cancelled);
    CHECK(x.result == CheckoutResult::Cancelled);
    // InfoValidationFailed clears the validating state.
    CheckoutState iv = gatedCheckout();
    iv.submitState = SubmitState::Validating;
    applySubmitEvent(iv, SubmitEvent::InfoValidationFailed, "bad email");
    CHECK(iv.submitState == SubmitState::None);
    CHECK(iv.error == "bad email");
    // hasChanges: edited info / new credentials (payments.md L12).
    CheckoutState h;
    CHECK(!checkoutHasChanges(h));
    h.infoValidated = true;
    CHECK(checkoutHasChanges(h));
    h.infoValidated = false;
    h.hasNewCard = true;
    CHECK(checkoutHasChanges(h));
}

void testErrorMapping() {
    MappedError e = mapSendError("INVOICE_ALREADY_PAID");
    CHECK(e.kind == MappedError::Kind::Toast);
    CHECK(e.message.find("already paid") != std::string::npos);
    e = mapSendError("PAYMENT_FAILED");
    CHECK(e.kind == MappedError::Kind::Toast);
    e = mapSendError("BOT_PRECHECKOUT_TIMEOUT");
    CHECK(e.kind == MappedError::Kind::Toast);
    e = mapSendError("PAYMENT_CREDENTIALS_INVALID");
    CHECK(e.kind == MappedError::Kind::Toast);
    CHECK(e.message.find("not been billed") != std::string::npos);
    e = mapSendError("TMP_PASSWORD_INVALID");
    CHECK(e.kind == MappedError::Kind::ReaskPassword);
    e = mapSendError("SOME_UNKNOWN_CODE");
    CHECK(e.kind == MappedError::Kind::Toast);
    CHECK(e.message.find("SOME_UNKNOWN_CODE") != std::string::npos);

    e = mapValidateError("REQ_INFO_EMAIL_INVALID");
    CHECK(e.kind == MappedError::Kind::OpenInfo);
    CHECK(e.field == "email_address");
    e = mapValidateError("REQ_INFO_NAME_INVALID");
    CHECK(e.field == "name");
    e = mapValidateError("REQ_INFO_PHONE_INVALID");
    CHECK(e.field == "phone_number");
    e = mapValidateError("ADDRESS_CITY_INVALID");
    CHECK(e.kind == MappedError::Kind::OpenInfo);
    CHECK(e.field == "city");
    e = mapValidateError("ADDRESS_POSTCODE_INVALID");
    CHECK(e.field == "postal_code");
    e = mapValidateError("ADDRESS_COUNTRY_INVALID");
    CHECK(e.field == "country_code");
    e = mapValidateError("SHIPPING_BOT_TIMEOUT");
    CHECK(e.kind == MappedError::Kind::Toast);
    CHECK(e.message == "Bot Timeout!");
    e = mapValidateError("SHIPPING_NOT_AVAILABLE");
    CHECK(e.kind == MappedError::Kind::Toast);
    e = mapValidateError("LOCAL_CARD_NUMBER_INVALID");
    CHECK(e.kind == MappedError::Kind::Field);
    CHECK(e.field == "card_number");
    e = mapValidateError("LOCAL_CARD_CVC_INVALID");
    CHECK(e.field == "card_cvc");

    e = mapStripeError("InvalidNumber");
    CHECK(e.kind == MappedError::Kind::Field);
    CHECK(e.field == "card_number");
    e = mapStripeError("IncorrectCVC");
    CHECK(e.field == "card_cvc");
    e = mapStripeError("ExpiredCard");
    CHECK(e.field == "card_expiry");
    e = mapStripeError("CardDeclined");
    CHECK(e.kind == MappedError::Kind::Toast);
    CHECK(e.message == "Card declined");
    e = mapStripeError("ProcessingError");
    CHECK(e.message == "A processing error occurred");
    e = mapStripeError("WeirdCode");
    CHECK(e.message.find("Stripe Error: WeirdCode") != std::string::npos);
    e = mapSmartGlocalError("BadToken");
    CHECK(e.message.find("SmartGlocal Error: BadToken") != std::string::npos);
}

void testStarsAndReactions() {
    PaidReactionRequest req;
    req.amount = 50;
    req.maxAmount = 10000;
    req.balance = 1000;
    CHECK(validatePaidReactionAmount(req).empty());
    CHECK(!paidReactionNeedsTopUp(req));
    req.amount = 0;
    CHECK(!validatePaidReactionAmount(req).empty());
    req.amount = 10001;
    CHECK(!validatePaidReactionAmount(req).empty());
    req.amount = 10000;
    CHECK(validatePaidReactionAmount(req).empty());
    req.amount = 1500;
    CHECK(paidReactionNeedsTopUp(req));
    req.amount = 1000;
    CHECK(!paidReactionNeedsTopUp(req));  // exactly the balance is fine
}

void testRequests() {
    Json inv = buildInputInvoiceMessage(100, 200);
    CHECK(inv.tdType() == "inputInvoiceMessage");
    CHECK(inv.find("chat_id")->asInt() == 100);
    CHECK(inv.find("message_id")->asInt() == 200);
    Json invName = buildInputInvoiceName("slug-1");
    CHECK(invName.tdType() == "inputInvoiceName");
    CHECK(invName.find("name")->asString() == "slug-1");

    Json gf = buildGetPaymentFormRequest(inv);
    CHECK(gf.tdType() == "getPaymentForm");
    CHECK(gf.find("input_invoice")->tdType() == "inputInvoiceMessage");
    CHECK(gf.find("theme")->isNull());

    Json oi = buildOrderInfoJson(validOrderInfo());
    CHECK(oi.tdType() == "orderInfo");
    CHECK(oi.find("name")->asString() == "John Smith");
    CHECK(oi.find("phone_number")->asString() == "+15550100");
    const Json *addr = oi.find("shipping_address");
    CHECK(addr->find("city")->asString() == "Springfield");
    CHECK(addr->find("postal_code")->asString() == "12345");

    Json vo = buildValidateOrderInfoRequest(inv, &oi, true);
    CHECK(vo.tdType() == "validateOrderInfo");
    CHECK(vo.find("allow_save")->asBool());
    CHECK(vo.find("order_info")->tdType() == "orderInfo");
    Json vo2 = buildValidateOrderInfoRequest(inv, nullptr, false);
    CHECK(vo2.find("order_info")->isNull());

    Json saved = buildInputCredentialsSaved("visa_4242");
    CHECK(saved.tdType() == "inputCredentialsSaved");
    CHECK(saved.find("saved_credentials_id")->asString() == "visa_4242");
    Json fresh = buildInputCredentialsNew("{\"type\":\"card\",\"id\":\"t\"}", true);
    CHECK(fresh.tdType() == "inputCredentialsNew");
    CHECK(fresh.find("data")->asString() == "{\"type\":\"card\",\"id\":\"t\"}");
    CHECK(fresh.find("allow_save")->asBool());

    Json send = buildSendPaymentFormRequest(inv, 424242, "ord-1", "std",
                                            &fresh, 100);
    CHECK(send.tdType() == "sendPaymentForm");
    CHECK(send.find("payment_form_id")->asInt() == 424242);
    CHECK(send.find("order_info_id")->asString() == "ord-1");
    CHECK(send.find("shipping_option_id")->asString() == "std");
    CHECK(send.find("tip_amount")->asInt() == 100);
    CHECK(send.find("credentials")->tdType() == "inputCredentialsNew");
    Json sendStars = buildSendPaymentFormRequest(inv, 9, "", "", nullptr, 0);
    CHECK(sendStars.find("credentials")->isNull());  // Stars: null creds

    Json rec = buildGetPaymentReceiptRequest(100, 200);
    CHECK(rec.tdType() == "getPaymentReceipt");
    CHECK(rec.find("chat_id")->asInt() == 100);
    Json bank = buildGetBankCardInfoRequest("4242424242424242");
    CHECK(bank.tdType() == "getBankCardInfo");
    CHECK(bank.find("bank_card_number")->asString() == "4242424242424242");
    CHECK(buildGetSavedOrderInfoRequest().tdType() == "getSavedOrderInfo");
    CHECK(buildDeleteSavedOrderInfoRequest().tdType() ==
          "deleteSavedOrderInfo");
}

void testStateAndResponses() {
    PaymentState state;
    seedMockPayment(state);
    CHECK(state.open);
    CHECK(state.screen == PaymentScreen::Summary);
    CHECK(state.checkout.form.id == 424242);
    CHECK(state.checkout.form.invoice.isTest);
    CHECK(invoiceTotal(state.checkout.form.invoice, 0, 0) == 999);
    CHECK(nextSubmitGate(state.checkout) == SubmitGate::NeedShippingOption);
    CHECK(state.shippingOptions.size() == 2);
    CHECK(state.checkout.form.savedCredentials.size() == 1);

    PaymentState stars;
    seedMockStarsPayment(stars);
    CHECK(stars.checkout.form.isStars);
    CHECK(stars.checkout.form.starCount == 500);
    CHECK(stars.screen == PaymentScreen::StarsBox);

    // Response routing: paymentForm -> Summary.
    PaymentState s2;
    s2.open = true;
    s2.hasInputInvoice = true;
    CHECK(applyPaymentResponse(s2, mockPaymentFormJson()));
    CHECK(s2.screen == PaymentScreen::Summary);
    CHECK(s2.checkout.form.id == 424242);
    // validatedOrderInfo -> info validated + shipping options stored.
    Json v = obj("validatedOrderInfo");
    v.set("order_info_id", Json::makeStr("ord-9"));
    Json opts = Json::makeArr();
    Json o1 = obj("shippingOption");
    o1.set("id", Json::makeStr("std"));
    o1.set("title", Json::makeStr("Standard"));
    o1.set("price_parts", Json::makeArr());
    opts.push(std::move(o1));
    v.set("shipping_options", std::move(opts));
    CHECK(applyPaymentResponse(s2, v));
    CHECK(s2.checkout.infoValidated);
    CHECK(s2.checkout.orderInfoId == "ord-9");
    CHECK(s2.shippingOptions.size() == 1);
    // paymentResult success -> Paid.
    Json pres = obj("paymentResult");
    pres.set("success", Json::makeBool(true));
    pres.set("verification_url", Json::makeStr(""));
    CHECK(applyPaymentResponse(s2, pres));
    CHECK(s2.checkout.result == CheckoutResult::Paid);
    // paymentResult with a verification URL -> webview.
    PaymentState s3;
    s3.open = true;
    s3.sending = true;
    Json pres2 = obj("paymentResult");
    pres2.set("success", Json::makeBool(false));
    pres2.set("verification_url",
              Json::makeStr("https://3ds.example.org/verify"));
    CHECK(applyPaymentResponse(s3, pres2));
    CHECK(s3.screen == PaymentScreen::Webview);
    CHECK(s3.checkout.verificationUrl == "https://3ds.example.org/verify");
    // Form-load error -> critical error screen.
    PaymentState s4;
    s4.open = true;
    Json err = obj("error");
    err.set("code", Json::makeInt(400));
    err.set("message", Json::makeStr("INVOICE_ALREADY_PAID"));
    CHECK(applyPaymentResponse(s4, err));
    CHECK(s4.screen == PaymentScreen::CriticalError);
    // Validate error while validating -> edit info, focused field.
    PaymentState s5;
    s5.open = true;
    s5.validating = true;
    Json verr = obj("error");
    verr.set("code", Json::makeInt(400));
    verr.set("message", Json::makeStr("REQ_INFO_EMAIL_INVALID"));
    CHECK(applyPaymentResponse(s5, verr));
    CHECK(s5.screen == PaymentScreen::EditInfo);
    CHECK(s5.infoFocusField == "email_address");
    CHECK(!s5.validating);
    // Send error while sending -> Failed.
    PaymentState s6;
    s6.open = true;
    s6.sending = true;
    Json serr = obj("error");
    serr.set("code", Json::makeInt(400));
    serr.set("message", Json::makeStr("PAYMENT_FAILED"));
    CHECK(applyPaymentResponse(s6, serr));
    CHECK(s6.checkout.result == CheckoutResult::Failed);
    CHECK(!s6.sending);
    // Unknown payloads are not consumed.
    CHECK(!applyPaymentResponse(s6, obj("chat")));
    // open/close round-trip wipes card buffers.
    PaymentState s7;
    openPayment(s7, buildInputInvoiceMessage(1, 2));
    CHECK(s7.open);
    CHECK(s7.hasInputInvoice);
    std::snprintf(s7.draft.cardNumber, sizeof s7.draft.cardNumber,
                  "4242424242424242");
    closePayment(s7);
    CHECK(!s7.open);
    CHECK(s7.draft.cardNumber[0] == '\0');
    PaymentState s8;
    openPaymentReceipt(s8, 100, 200);
    CHECK(s8.open);
    CHECK(s8.checkout.isReceipt);
    CHECK(s8.chatId == 100 && s8.messageId == 200);
}

}  // namespace

int main() {
    testMoney();
    testParsing();
    testCards();
    testOrderInfoValidation();
    testTips();
    testSubmitMachine();
    testErrorMapping();
    testStarsAndReactions();
    testRequests();
    testStateAndResponses();
    if (failures == 0) {
        std::printf("test_payments: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_payments: %d FAILURES (%d checks)\n", failures, checks);
    return 1;
}
