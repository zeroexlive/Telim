// Passport tests: pure logic only (element types, field/scan validation,
// scope computation, form/element parsing, TDLib request builders,
// mock seed + response routing). No CUI calls are executed here —
// rendering is verified by screenshot, not by unit test — but the
// module's translation unit is compiled and linked (with libcui.a) so
// the render functions are at least link-checked.
// Compile: g++ -std=c++17 -Wall -Wextra -I src -I build/_deps/cui-src/include
//          tests/test_passport.cpp src/ui/passport.cpp
//          src/data/model.cpp src/data/profile.cpp
//          src/api/managers.cpp src/apiwrap/api_wrap.cpp
//          src/tdlib_client.cpp build/_deps/cui-build/libcui.a
//          -o /tmp/test_passport && /tmp/test_passport

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "json.h"
#include "ui/passport.h"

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
using namespace telim::passport;

Json obj(const char *type) {
    Json j = Json::makeObj();
    j.set("@type", Json::makeStr(type));
    return j;
}

PersonalDetails validDetails() {
    PersonalDetails d;
    d.firstName = "John";
    d.middleName = "James";
    d.lastName = "Smith";
    d.birthDay = 1;
    d.birthMonth = 1;
    d.birthYear = 1990;
    d.gender = "male";
    d.countryCode = "US";
    d.residenceCountryCode = "US";
    return d;
}

IdentityDocument validPassportDoc() {
    IdentityDocument d;
    d.number = "AB123456";
    d.hasExpiry = true;
    d.expiryDay = 1;
    d.expiryMonth = 1;
    d.expiryYear = 2030;
    d.hasFrontSide = true;
    return d;
}

void testElementTypes() {
    // Round-trip every type through its td_api id (td_api.tl:5694-5730).
    const ElementType kAll[] = {
        ElementType::PersonalDetails, ElementType::Passport,
        ElementType::DriverLicense, ElementType::IdentityCard,
        ElementType::InternalPassport, ElementType::Address,
        ElementType::UtilityBill, ElementType::BankStatement,
        ElementType::RentalAgreement, ElementType::PassportRegistration,
        ElementType::TemporaryRegistration, ElementType::PhoneNumber,
        ElementType::EmailAddress,
    };
    CHECK(sizeof(kAll) / sizeof(kAll[0]) == 13);
    for (ElementType t : kAll) {
        std::string id = elementTypeId(t);
        CHECK(!id.empty());
        CHECK(id.rfind("passportElementType", 0) == 0);
        ElementType back = ElementType::Unknown;
        CHECK(elementTypeFromId(id, back));
        CHECK(back == t);
        CHECK(elementTypeTitle(t) != nullptr);
        CHECK(std::strlen(elementTypeTitle(t)) > 0);
    }
    ElementType out = ElementType::Passport;
    CHECK(!elementTypeFromId("passportElementTypeNope", out));
    CHECK(out == ElementType::Unknown);
    CHECK(!elementTypeFromId("", out));
    // Document families.
    CHECK(elementIsIdentityDocument(ElementType::Passport));
    CHECK(elementIsIdentityDocument(ElementType::DriverLicense));
    CHECK(elementIsIdentityDocument(ElementType::IdentityCard));
    CHECK(elementIsIdentityDocument(ElementType::InternalPassport));
    CHECK(!elementIsIdentityDocument(ElementType::UtilityBill));
    CHECK(!elementIsIdentityDocument(ElementType::PersonalDetails));
    CHECK(elementIsPersonalDocument(ElementType::UtilityBill));
    CHECK(elementIsPersonalDocument(ElementType::BankStatement));
    CHECK(elementIsPersonalDocument(ElementType::RentalAgreement));
    CHECK(elementIsPersonalDocument(ElementType::PassportRegistration));
    CHECK(elementIsPersonalDocument(ElementType::TemporaryRegistration));
    CHECK(!elementIsPersonalDocument(ElementType::Passport));
    // Reverse side only for driver licence and identity card.
    CHECK(elementNeedsReverseSide(ElementType::DriverLicense));
    CHECK(elementNeedsReverseSide(ElementType::IdentityCard));
    CHECK(!elementNeedsReverseSide(ElementType::Passport));
    CHECK(!elementNeedsReverseSide(ElementType::InternalPassport));
    CHECK(elementNeedsFrontSide(ElementType::Passport));
    CHECK(!elementNeedsFrontSide(ElementType::UtilityBill));
    // Scope mapping (passport.md §4: 6 scope types).
    CHECK(scopeKindForElement(ElementType::PersonalDetails) ==
          ScopeKind::PersonalDetails);
    CHECK(scopeKindForElement(ElementType::Passport) == ScopeKind::Identity);
    CHECK(scopeKindForElement(ElementType::DriverLicense) ==
          ScopeKind::Identity);
    CHECK(scopeKindForElement(ElementType::Address) ==
          ScopeKind::AddressDetails);
    CHECK(scopeKindForElement(ElementType::UtilityBill) == ScopeKind::Address);
    CHECK(scopeKindForElement(ElementType::PhoneNumber) == ScopeKind::Phone);
    CHECK(scopeKindForElement(ElementType::EmailAddress) == ScopeKind::Email);
    CHECK(std::strlen(scopeKindTitle(ScopeKind::PersonalDetails)) > 0);
    CHECK(std::strlen(scopeKindTitle(ScopeKind::Phone)) > 0);
}

void testNameValidation() {
    CHECK(validateName("John", true).empty());
    CHECK(validateName("Mary-Jane O'Brien", true).empty());
    CHECK(validateName("John Smith Jr.", true).empty());
    CHECK(validateName("A/B & Co.", true).empty());
    CHECK(validateName("John2", true).empty());
    CHECK(!validateName("", true).empty());
    CHECK(validateName("", false).empty());
    CHECK(!validateName("John!", true).empty());
    CHECK(!validateName("John#", true).empty());
    CHECK(!validateName(std::string(256, 'A'), true).empty());
    CHECK(validateName(std::string(255, 'A'), true).empty());
}

void testDateValidation() {
    CHECK(isValidCalendarDate(1, 1, 1990));
    CHECK(isValidCalendarDate(29, 2, 2020));   // leap year
    CHECK(!isValidCalendarDate(29, 2, 2019));  // not a leap year
    CHECK(!isValidCalendarDate(29, 2, 1900));  // century, not leap
    CHECK(isValidCalendarDate(29, 2, 2000));   // century divisible by 400
    CHECK(!isValidCalendarDate(31, 4, 1990));
    CHECK(isValidCalendarDate(31, 12, 9999));
    CHECK(!isValidCalendarDate(0, 1, 1990));
    CHECK(!isValidCalendarDate(1, 0, 1990));
    CHECK(!isValidCalendarDate(1, 13, 1990));
    CHECK(!isValidCalendarDate(1, 1, 0));
    CHECK(validateBirthDate(1, 1, 1990).empty());
    CHECK(!validateBirthDate(31, 2, 1990).empty());
    CHECK(!validateBirthDate(29, 2, 2019).empty());
    CHECK(!validateBirthDate(1, 1, 3000).empty());  // in the future
    CHECK(!validateBirthDate(1, 1, 1800).empty());  // before 1900
    CHECK(!validateBirthDate(1, 1, 2030).empty());  // future year
}

void testFieldValidation() {
    CHECK(validateDocNumber("AB123456").empty());
    CHECK(!validateDocNumber("").empty());
    CHECK(!validateDocNumber(std::string(25, 'A')).empty());
    CHECK(validateDocNumber(std::string(24, 'A')).empty());
    CHECK(validatePostcode("SW1A1AA").empty());
    CHECK(validatePostcode("12345-6789").empty());
    CHECK(!validatePostcode("").empty());
    CHECK(!validatePostcode("A").empty());
    CHECK(!validatePostcode(std::string(11, '1')).empty());
    CHECK(!validatePostcode("SW1A 1AA").empty());  // spaces not allowed
    CHECK(validatePhone("+15550100").empty());
    CHECK(validatePhone("123456789012").empty());
    CHECK(!validatePhone("1").empty());
    CHECK(!validatePhone("1234567890123").empty());
    CHECK(!validatePhone("abc").empty());
    CHECK(!validatePhone("+1-555").empty());
    CHECK(validateEmail("john@example.com").empty());
    CHECK(!validateEmail("johnexample.com").empty());
    CHECK(!validateEmail("john@").empty());
    CHECK(!validateEmail("@example.com").empty());
    CHECK(!validateEmail("john@example").empty());
    CHECK(validateCity("Tehran").empty());
    CHECK(!validateCity("A").empty());
    CHECK(!validateCity(std::string(65, 'A')).empty());
    CHECK(validateStreet("123 Main St").empty());
    CHECK(!validateStreet("").empty());
    CHECK(!validateStreet(std::string(65, 'A')).empty());
}

void testDetailsValidation() {
    CHECK(validatePersonalDetails(validDetails(), false).empty());
    PersonalDetails d = validDetails();
    d.firstName = "";
    CHECK(validatePersonalDetails(d, false).size() == 1);
    d = validDetails();
    d.gender = "other";
    bool foundGender = false;
    for (auto &e : validatePersonalDetails(d, false))
        if (e.field == "gender") foundGender = true;
    CHECK(foundGender);
    d = validDetails();
    d.countryCode = "USA";  // must be 2 letters
    CHECK(!validatePersonalDetails(d, false).empty());
    d = validDetails();
    // Native names required but empty.
    CHECK(!validatePersonalDetails(d, true).empty());
    d.nativeFirstName = "John";
    d.nativeLastName = "Smith";
    CHECK(validatePersonalDetails(d, true).empty());
    // Identity document.
    CHECK(validateIdentityDocument(validPassportDoc(), ElementType::Passport,
                                   false, false)
              .empty());
    IdentityDocument doc = validPassportDoc();
    doc.hasFrontSide = false;
    CHECK(!validateIdentityDocument(doc, ElementType::Passport, false, false)
               .empty());
    doc = validPassportDoc();
    CHECK(!validateIdentityDocument(doc, ElementType::DriverLicense, false,
                                   false)
               .empty());  // reverse side missing
    doc.hasReverseSide = true;
    CHECK(validateIdentityDocument(doc, ElementType::DriverLicense, false,
                                   false)
              .empty());
    doc = validPassportDoc();
    CHECK(!validateIdentityDocument(doc, ElementType::Passport, true, false)
               .empty());  // selfie required, missing
    doc.hasSelfie = true;
    CHECK(validateIdentityDocument(doc, ElementType::Passport, true, false)
              .empty());
    doc = validPassportDoc();
    CHECK(!validateIdentityDocument(doc, ElementType::Passport, false, true)
               .empty());  // translation required, missing
    doc.translationCount = 1;
    CHECK(validateIdentityDocument(doc, ElementType::Passport, false, true)
              .empty());
    doc = validPassportDoc();
    doc.expiryYear = 2020;  // expired
    bool foundExpired = false;
    for (auto &e : validateIdentityDocument(doc, ElementType::Passport,
                                            false, false))
        if (e.field == "expiration_date") foundExpired = true;
    CHECK(foundExpired);
    doc = validPassportDoc();
    doc.number = "";
    CHECK(!validateIdentityDocument(doc, ElementType::Passport, false, false)
               .empty());
    // Address.
    AddressDetails a;
    a.countryCode = "US";
    a.city = "Springfield";
    a.streetLine1 = "123 Main St";
    a.postalCode = "12345";
    CHECK(validateAddressDetails(a).empty());
    a.city = "X";
    CHECK(!validateAddressDetails(a).empty());
    a.city = "Springfield";
    a.postalCode = "";
    CHECK(!validateAddressDetails(a).empty());
}

void testScanValidation() {
    CHECK(validateScanFile(1024 * 1024, 1000, 1000, true) == ScanError::None);
    CHECK(validateScanFile(10 * 1024 * 1024, 1000, 1000, true) ==
          ScanError::None);  // exactly 10 MB is allowed
    CHECK(validateScanFile(10 * 1024 * 1024 + 1, 1000, 1000, true) ==
          ScanError::TooLarge);
    CHECK(validateScanFile(1024, 1000, 1000, false) == ScanError::CannotRead);
    CHECK(validateScanFile(1024, 0, 1000, true) == ScanError::BadSize);
    CHECK(validateScanFile(1024, 1000, 0, true) == ScanError::BadSize);
    CHECK(std::strlen(scanErrorText(ScanError::None)) == 0);
    CHECK(std::strlen(scanErrorText(ScanError::TooLarge)) > 0);
    CHECK(std::strlen(scanErrorText(ScanError::CannotRead)) > 0);
    CHECK(std::strlen(scanErrorText(ScanError::BadSize)) > 0);
    CHECK(!scanNeedsDownscale(2048, 2048));
    CHECK(scanNeedsDownscale(2049, 100));
    CHECK(scanNeedsDownscale(100, 3000));
    CHECK(!scanNeedsDownscale(100, 100));
    CHECK(kMaxScans == 20);
    CHECK(kMaxTranslations == 20);
    CHECK(kMaxScanDimension == 2048);
}

void testParsing() {
    // passportAuthorizationForm (td_api.tl:5919).
    Json form = obj("passportAuthorizationForm");
    form.set("id", Json::makeInt(77));
    form.set("privacy_policy_url",
             Json::makeStr("https://example.org/privacy"));
    Json req = Json::makeArr();
    Json re1 = Json::makeObj();
    Json suit1 = Json::makeArr();
    Json se1 = Json::makeObj();
    se1.set("type", obj("passportElementTypePersonalDetails"));
    se1.set("is_selfie_required", Json::makeBool(false));
    se1.set("is_translation_required", Json::makeBool(false));
    se1.set("is_native_name_required", Json::makeBool(true));
    suit1.push(std::move(se1));
    re1.set("suitable_elements", std::move(suit1));
    req.push(std::move(re1));
    Json re2 = Json::makeObj();
    Json suit2 = Json::makeArr();
    Json se2 = Json::makeObj();
    se2.set("type", obj("passportElementTypePassport"));
    se2.set("is_selfie_required", Json::makeBool(true));
    se2.set("is_translation_required", Json::makeBool(false));
    se2.set("is_native_name_required", Json::makeBool(false));
    suit2.push(std::move(se2));
    Json se3 = Json::makeObj();
    se3.set("type", obj("passportElementTypeIdentityCard"));
    se3.set("is_selfie_required", Json::makeBool(true));
    se3.set("is_translation_required", Json::makeBool(false));
    se3.set("is_native_name_required", Json::makeBool(false));
    suit2.push(std::move(se3));
    re2.set("suitable_elements", std::move(suit2));
    req.push(std::move(re2));
    form.set("required_elements", std::move(req));
    AuthorizationForm parsed = parsePassportAuthorizationForm(form, "SvcBot");
    CHECK(parsed.id == 77);
    CHECK(parsed.botName == "SvcBot");
    CHECK(parsed.privacyPolicyUrl == "https://example.org/privacy");
    CHECK(parsed.scopes.size() == 2);
    CHECK(parsed.scopes[0].kind == ScopeKind::PersonalDetails);
    CHECK(parsed.scopes[0].suitable.size() == 1);
    CHECK(parsed.scopes[0].suitable[0].nativeNameRequired);
    CHECK(parsed.scopes[1].kind == ScopeKind::Identity);
    CHECK(parsed.scopes[1].suitable.size() == 2);
    CHECK(parsed.scopes[1].suitable[0].selfieRequired);
    CHECK(parsed.scopes[1].suitable[0].type == ElementType::Passport);

    // passportElementPersonalDetails (td_api.tl:5781).
    Json el = obj("passportElementPersonalDetails");
    Json pd = obj("personalDetails");
    pd.set("first_name", Json::makeStr("John"));
    pd.set("middle_name", Json::makeStr(""));
    pd.set("last_name", Json::makeStr("Smith"));
    pd.set("native_first_name", Json::makeStr(""));
    pd.set("native_middle_name", Json::makeStr(""));
    pd.set("native_last_name", Json::makeStr(""));
    Json bd = obj("date");
    bd.set("day", Json::makeInt(1));
    bd.set("month", Json::makeInt(1));
    bd.set("year", Json::makeInt(1990));
    pd.set("birthdate", std::move(bd));
    pd.set("gender", Json::makeStr("male"));
    pd.set("country_code", Json::makeStr("US"));
    pd.set("residence_country_code", Json::makeStr("US"));
    el.set("personal_details", std::move(pd));
    PassportElement pe = parsePassportElement(el);
    CHECK(pe.type == ElementType::PersonalDetails);
    CHECK(pe.present);
    CHECK(pe.details.firstName == "John");
    CHECK(pe.details.lastName == "Smith");
    CHECK(pe.details.birthYear == 1990);
    CHECK(pe.details.gender == "male");

    // passportElementPassport with a front side and no selfie.
    Json el2 = obj("passportElementPassport");
    Json doc = obj("identityDocument");
    doc.set("number", Json::makeStr("AB123456"));
    Json exp = obj("date");
    exp.set("day", Json::makeInt(1));
    exp.set("month", Json::makeInt(1));
    exp.set("year", Json::makeInt(2030));
    doc.set("expiration_date", std::move(exp));
    Json front = obj("datedFile");
    front.set("date", Json::makeInt(1700000000));
    doc.set("front_side", std::move(front));
    doc.set("reverse_side", Json());
    doc.set("selfie", Json());
    doc.set("translation", Json::makeArr());
    el2.set("passport", std::move(doc));
    PassportElement pe2 = parsePassportElement(el2);
    CHECK(pe2.type == ElementType::Passport);
    CHECK(pe2.document.number == "AB123456");
    CHECK(pe2.document.hasFrontSide);
    CHECK(!pe2.document.hasSelfie);
    CHECK(pe2.document.expiryYear == 2030);

    // Phone + email elements.
    Json el3 = obj("passportElementPhoneNumber");
    el3.set("phone_number", Json::makeStr("+15550100"));
    PassportElement pe3 = parsePassportElement(el3);
    CHECK(pe3.type == ElementType::PhoneNumber);
    CHECK(pe3.phone == "+15550100");
    Json el4 = obj("passportElementEmailAddress");
    el4.set("email_address", Json::makeStr("a@b.com"));
    CHECK(parsePassportElement(el4).email == "a@b.com");
    // Unknown type -> not present.
    CHECK(!parsePassportElement(obj("somethingElse")).present);

    // passportElementError (td_api.tl:5901).
    Json err = obj("passportElementError");
    err.set("type", obj("passportElementTypePassport"));
    err.set("message", Json::makeStr("Bad selfie"));
    err.set("source", obj("passportElementErrorSourceSelfie"));
    PassportElementError pee = parsePassportElementError(err);
    CHECK(pee.type == ElementType::Passport);
    CHECK(pee.message == "Bad selfie");
    CHECK(pee.source == "passportElementErrorSourceSelfie");
}

void testScopeState() {
    PassportScope personal;
    personal.kind = ScopeKind::PersonalDetails;
    personal.suitable.push_back(
        ScopeRequirement{ElementType::PersonalDetails, false, false, false});
    computeScopeState(personal, nullptr);
    CHECK(!personal.ready);
    CHECK(personal.error == "Enter your personal details");

    PassportElement el;
    el.type = ElementType::PersonalDetails;
    el.present = true;
    el.details = validDetails();
    computeScopeState(personal, &el);
    CHECK(personal.ready);
    CHECK(personal.summary.find("John Smith") != std::string::npos);
    CHECK(personal.summary.find("01.01.1990") != std::string::npos);
    CHECK(personal.summary.find("Male") != std::string::npos);

    // Identity scope missing the required selfie.
    PassportScope identity;
    identity.kind = ScopeKind::Identity;
    identity.suitable.push_back(
        ScopeRequirement{ElementType::Passport, true, false, false});
    PassportElement doc;
    doc.type = ElementType::Passport;
    doc.present = true;
    doc.document = validPassportDoc();  // front present, no selfie
    computeScopeState(identity, &doc);
    CHECK(!identity.ready);
    CHECK(identity.error == "Selfie is required");
    doc.document.hasSelfie = true;
    computeScopeState(identity, &doc);
    CHECK(identity.ready);
    CHECK(identity.summary.find("AB123456") != std::string::npos);
    CHECK(identity.summary.find("expires 01.01.2030") != std::string::npos);

    // Server error wins over field state.
    doc.document.hasSelfie = false;
    doc.serverError = "Document rejected by the service";
    computeScopeState(identity, &doc);
    CHECK(!identity.ready);
    CHECK(identity.error == "Document rejected by the service");
    doc.serverError.clear();

    // Phone scope.
    PassportScope phone;
    phone.kind = ScopeKind::Phone;
    phone.suitable.push_back(
        ScopeRequirement{ElementType::PhoneNumber, false, false, false});
    PassportElement ph;
    ph.type = ElementType::PhoneNumber;
    ph.present = true;
    ph.phone = "1";
    computeScopeState(phone, &ph);
    CHECK(!phone.ready);
    ph.phone = "+15550100";
    computeScopeState(phone, &ph);
    CHECK(phone.ready);
    CHECK(phone.summary == "+15550100");

    // leastFilledDocument: first unfilled suitable type wins.
    PassportScope multi;
    multi.kind = ScopeKind::Identity;
    multi.suitable.push_back(
        ScopeRequirement{ElementType::Passport, false, false, false});
    multi.suitable.push_back(
        ScopeRequirement{ElementType::IdentityCard, false, false, false});
    std::vector<PassportElement> els;
    CHECK(leastFilledDocument(multi, els) == ElementType::Passport);
    els.push_back(doc);  // passport present
    CHECK(leastFilledDocument(multi, els) == ElementType::IdentityCard);
    PassportElement idc;
    idc.type = ElementType::IdentityCard;
    idc.present = true;
    els.push_back(idc);
    CHECK(leastFilledDocument(multi, els) == ElementType::Unknown);
    PassportScope single;
    single.suitable.push_back(
        ScopeRequirement{ElementType::Passport, false, false, false});
    CHECK(leastFilledDocument(single, els) == ElementType::Unknown);
}

void testRequests() {
    Json r = buildGetPassportAuthorizationFormRequest(
        777000, "personal_details,passport", "PUBKEY", "nonce-1");
    CHECK(r.tdType() == "getPassportAuthorizationForm");
    CHECK(r.find("bot_user_id")->asInt() == 777000);
    CHECK(r.find("scope")->asString() == "personal_details,passport");
    CHECK(r.find("public_key")->asString() == "PUBKEY");
    CHECK(r.find("nonce")->asString() == "nonce-1");

    Json av = buildGetPassportAuthorizationFormAvailableElementsRequest(
        77, "pw");
    CHECK(av.tdType() == "getPassportAuthorizationFormAvailableElements");
    CHECK(av.find("authorization_form_id")->asInt() == 77);
    CHECK(av.find("password")->asString() == "pw");

    Json ge = buildGetPassportElementRequest(ElementType::Passport, "pw");
    CHECK(ge.tdType() == "getPassportElement");
    CHECK(ge.find("type")->tdType() == "passportElementTypePassport");
    Json all = buildGetAllPassportElementsRequest("pw");
    CHECK(all.tdType() == "getAllPassportElements");

    Json del = buildDeletePassportElementRequest(ElementType::EmailAddress);
    CHECK(del.tdType() == "deletePassportElement");
    CHECK(del.find("type")->tdType() == "passportElementTypeEmailAddress");

    Json send = buildSendPassportAuthorizationFormRequest(
        77, {ElementType::PersonalDetails, ElementType::Passport});
    CHECK(send.tdType() == "sendPassportAuthorizationForm");
    CHECK(send.find("authorization_form_id")->asInt() == 77);
    const Json *types = send.find("types");
    CHECK(types && types->isArray() && types->arr.size() == 2);
    CHECK(types->arr[0].tdType() == "passportElementTypePersonalDetails");
    CHECK(types->arr[1].tdType() == "passportElementTypePassport");

    Json ec = buildSendEmailAddressVerificationCodeRequest("a@b.com");
    CHECK(ec.tdType() == "sendEmailAddressVerificationCode");
    CHECK(ec.find("email_address")->asString() == "a@b.com");
    CHECK(buildResendEmailAddressVerificationCodeRequest().tdType() ==
          "resendEmailAddressVerificationCode");
    Json cc = buildCheckEmailAddressVerificationCodeRequest("123456");
    CHECK(cc.tdType() == "checkEmailAddressVerificationCode");
    CHECK(cc.find("code")->asString() == "123456");
    Json lang = buildGetPreferredCountryLanguageRequest("IR");
    CHECK(lang.tdType() == "getPreferredCountryLanguage");
    CHECK(lang.find("country_code")->asString() == "IR");

    // setPassportElement: personal details.
    PassportElement el;
    el.type = ElementType::PersonalDetails;
    el.present = true;
    el.details = validDetails();
    Json set = buildSetPassportElementRequest(el, "pw");
    CHECK(set.tdType() == "setPassportElement");
    CHECK(set.find("password")->asString() == "pw");
    const Json *elem = set.find("element");
    CHECK(elem->tdType() == "inputPassportElementPersonalDetails");
    const Json *pd = elem->find("personal_details");
    CHECK(pd->find("first_name")->asString() == "John");
    CHECK(pd->find("gender")->asString() == "male");
    const Json *bd = pd->find("birthdate");
    CHECK(bd->find("year")->asInt() == 1990);

    // setPassportElement: passport document with a front-side file.
    PassportElement doc;
    doc.type = ElementType::Passport;
    doc.present = true;
    doc.document = validPassportDoc();
    doc.document.frontPath = "/tmp/front.jpg";
    Json set2 = buildSetPassportElementRequest(doc, "pw");
    const Json *el2 = set2.find("element");
    CHECK(el2->tdType() == "inputPassportElementPassport");
    const Json *idd = el2->find("passport");
    CHECK(idd->find("number")->asString() == "AB123456");
    const Json *front = idd->find("front_side");
    CHECK(front->tdType() == "inputFileLocal");
    CHECK(front->find("path")->asString() == "/tmp/front.jpg");
    CHECK(idd->find("selfie")->isNull());  // no selfie yet
    CHECK(!idd->find("expiration_date")->isNull());

    // setPassportElement: phone.
    PassportElement ph;
    ph.type = ElementType::PhoneNumber;
    ph.present = true;
    ph.phone = "+15550100";
    Json set3 = buildSetPassportElementRequest(ph, "pw");
    CHECK(set3.find("element")->tdType() ==
          "inputPassportElementPhoneNumber");
    CHECK(set3.find("element")->find("phone_number")->asString() ==
          "+15550100");

    // Crypto is not implemented in this slice (TODO P3).
    CHECK(!passportCryptoAvailable());
}

void testStateAndResponses() {
    PassportState state;
    seedMockPassport(state);
    CHECK(state.open);
    CHECK(state.screen == PassportScreen::Form);
    CHECK(state.form.scopes.size() == 3);
    CHECK(state.form.scopes[0].ready);   // personal details ready
    CHECK(!state.form.scopes[1].ready);  // passport: selfie needed
    CHECK(state.form.scopes[1].error == "Selfie is required");
    CHECK(!state.form.scopes[2].ready);  // phone not filled
    CHECK(state.form.botName == "Example Service");

    startEditScope(state, 0);
    CHECK(state.screen == PassportScreen::EditDocument);
    CHECK(state.editingScope == 0);
    PassportElement el = draftToElement(state);
    CHECK(el.details.firstName == "John");
    CHECK(el.details.lastName == "Smith");
    cancelEditScope(state);  // clean draft -> straight back
    CHECK(state.screen == PassportScreen::Form);
    CHECK(state.editingScope == -1);

    // Row tap on the identity scope with nothing filled would open the
    // type chooser; the mock passport is filled, so it edits directly.
    startEditScope(state, 1);
    CHECK(state.screen == PassportScreen::EditDocument);
    cancelEditScope(state);

    // Response routing: elements-with-errors unlocks the form.
    PassportState s2;
    s2.form.id = 77;
    s2.hasPassword = true;
    PassportScope scope;
    scope.kind = ScopeKind::PersonalDetails;
    scope.suitable.push_back(
        ScopeRequirement{ElementType::PersonalDetails, false, false, false});
    s2.form.scopes = {scope};
    Json resp = obj("passportElementsWithErrors");
    Json els = Json::makeArr();
    Json elJson = obj("passportElementPersonalDetails");
    Json pd = obj("personalDetails");
    pd.set("first_name", Json::makeStr("Jane"));
    pd.set("middle_name", Json::makeStr(""));
    pd.set("last_name", Json::makeStr("Doe"));
    pd.set("native_first_name", Json::makeStr(""));
    pd.set("native_middle_name", Json::makeStr(""));
    pd.set("native_last_name", Json::makeStr(""));
    Json bd = obj("date");
    bd.set("day", Json::makeInt(2));
    bd.set("month", Json::makeInt(2));
    bd.set("year", Json::makeInt(1985));
    pd.set("birthdate", std::move(bd));
    pd.set("gender", Json::makeStr("female"));
    pd.set("country_code", Json::makeStr("GB"));
    pd.set("residence_country_code", Json::makeStr("GB"));
    elJson.set("personal_details", std::move(pd));
    els.push(std::move(elJson));
    resp.set("elements", std::move(els));
    resp.set("errors", Json::makeArr());
    CHECK(applyPassportResponse(s2, resp));
    CHECK(s2.secretReady);
    CHECK(s2.screen == PassportScreen::Form);
    CHECK(s2.elements.size() == 1);
    CHECK(s2.elements[0].details.firstName == "Jane");
    CHECK(s2.form.scopes[0].ready);

    // Error routing: verification-needed errors open the verify boxes.
    PassportState s3;
    Json err = obj("error");
    err.set("code", Json::makeInt(400));
    err.set("message", Json::makeStr("PHONE_VERIFICATION_NEEDED"));
    CHECK(applyPassportResponse(s3, err));
    CHECK(s3.box == PassportBox::VerifyPhone);
    err.set("message", Json::makeStr("EMAIL_VERIFICATION_NEEDED"));
    CHECK(applyPassportResponse(s3, err));
    CHECK(s3.box == PassportBox::VerifyEmail);
    err.set("message", Json::makeStr("SOMETHING_ELSE"));
    CHECK(applyPassportResponse(s3, err));
    CHECK(s3.screen == PassportScreen::CriticalError);
    CHECK(!s3.formError.empty());
    // Unknown payloads are not consumed.
    CHECK(!applyPassportResponse(s3, obj("chat")));
    // open/close round-trip wipes the password buffer.
    PassportState s4;
    openPassport(s4, 777000, "scope", "key", "nonce", "Bot");
    CHECK(s4.open);
    std::snprintf(s4.passwordBuf, sizeof s4.passwordBuf, "secret");
    closePassport(s4);
    CHECK(!s4.open);
    CHECK(s4.passwordBuf[0] == '\0');
}

}  // namespace

int main() {
    testElementTypes();
    testNameValidation();
    testDateValidation();
    testFieldValidation();
    testDetailsValidation();
    testScanValidation();
    testParsing();
    testScopeState();
    testRequests();
    testStateAndResponses();
    if (failures == 0) {
        std::printf("test_passport: all %d checks passed\n", checks);
        return 0;
    }
    std::printf("test_passport: %d FAILURES (%d checks)\n", failures, checks);
    return 1;
}
