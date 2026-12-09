// Telim — passport/ implementation. Fresh code; behaviour reference only
// (see passport.h). TDLib field names verified against td_api.tl 1.8.71.

#include "ui/passport.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

namespace telim::passport {

namespace {

// Local request-object helper (same shape as dialogs.cpp's requestObj;
// each TU defines its own to avoid cross-TU linkage).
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

bool isLeapYear(int y) {
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

int daysInMonth(int m, int y) {
    static const int kDays[] = {31, 28, 31, 30, 31, 30,
                                31, 31, 30, 31, 30, 31};
    if (m < 1 || m > 12) return 0;
    if (m == 2) return isLeapYear(y) ? 29 : 28;
    return kDays[m - 1];
}

bool todayIsAfter(int d, int m, int y) {
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    int cy = tmv.tm_year + 1900, cm = tmv.tm_mon + 1, cd = tmv.tm_mday;
    if (y != cy) return y < cy;
    if (m != cm) return m < cm;
    return d < cd;
}

// "DD.MM.YYYY" -> d/m/y. Strict: exactly 10 chars, dots at 2 and 5.
bool parseDateField(const std::string &s, int &d, int &m, int &y) {
    if (s.size() != 10 || s[2] != '.' || s[5] != '.') return false;
    for (size_t i = 0; i < s.size(); i++) {
        if (i == 2 || i == 5) continue;
        if (!std::isdigit((unsigned char)s[i])) return false;
    }
    d = std::stoi(s.substr(0, 2));
    m = std::stoi(s.substr(3, 2));
    y = std::stoi(s.substr(6, 4));
    return true;
}

std::string formatDate(int d, int m, int y) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%02d.%02d.%04d", d, m, y);
    return buf;
}

Json dateJson(int d, int m, int y) {
    Json j = reqObj("date");
    j.set("day", Json::makeInt(d));
    j.set("month", Json::makeInt(m));
    j.set("year", Json::makeInt(y));
    return j;
}

Json inputFileLocal(const std::string &path) {
    Json j = reqObj("inputFileLocal");
    j.set("path", Json::makeStr(path));
    return j;
}

// CUI helpers (same conventions as ui/info.cpp).
void note(cui_ctx *ui, const char *text) { cui_muted(ui, text); }

bool actionRow(cui_ctx *ui, const char *label, bool primary) {
    cui_button_opts o{};
    o.full_width = true;
    o.variant = primary ? CUI_BUTTON_PRIMARY : CUI_BUTTON_DEFAULT;
    return cui_button_ex(ui, label, &o);
}

void inputRow(cui_ctx *ui, const char *id, char *buf, size_t cap,
              const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    (void)cui_input_ex(ui, id, buf, cap, &o);
}

// Like inputRow, but reports CUI_CHANGED so the caller can mark the
// draft dirty (cancel-with-unsaved-changes, passport.md §3).
bool inputRowDirty(cui_ctx *ui, const char *id, char *buf, size_t cap,
                   const char *label, const char *placeholder) {
    cui_input_opts o{};
    o.label = label;
    o.placeholder = placeholder;
    return (cui_input_ex(ui, id, buf, cap, &o) & CUI_CHANGED) != 0;
}

void showToast(cui_ctx *ui, PassportState &state) {
    if (!state.toast.empty()) {
        cui_toast_ex(ui, state.toast.c_str(), nullptr);
        state.toast.clear();
    }
}

const PassportElement *findElement(const PassportState &state,
                                   ElementType type) {
    for (const auto &e : state.elements)
        if (e.type == type) return &e;
    return nullptr;
}

PassportElement *findElementMut(PassportState &state, ElementType type) {
    for (auto &e : state.elements)
        if (e.type == type) return &e;
    return nullptr;
}

// The element type the scope's edit screen works on: the stored element
// when one exists, else the first suitable type.
ElementType editingTypeFor(const PassportState &state) {
    if (state.editingScope < 0 ||
        state.editingScope >= (int)state.form.scopes.size())
        return ElementType::Unknown;
    const PassportScope &scope = state.form.scopes[state.editingScope];
    for (const auto &req : scope.suitable) {
        const PassportElement *e = findElement(state, req.type);
        if (e && e->present) return req.type;
    }
    if (!scope.suitable.empty()) return scope.suitable[0].type;
    return ElementType::Unknown;
}

}  // namespace

// ---------------------------------------------------------------- element types
const char *elementTypeId(ElementType type) {
    switch (type) {
        case ElementType::PersonalDetails:
            return "passportElementTypePersonalDetails";
        case ElementType::Passport: return "passportElementTypePassport";
        case ElementType::DriverLicense:
            return "passportElementTypeDriverLicense";
        case ElementType::IdentityCard:
            return "passportElementTypeIdentityCard";
        case ElementType::InternalPassport:
            return "passportElementTypeInternalPassport";
        case ElementType::Address: return "passportElementTypeAddress";
        case ElementType::UtilityBill:
            return "passportElementTypeUtilityBill";
        case ElementType::BankStatement:
            return "passportElementTypeBankStatement";
        case ElementType::RentalAgreement:
            return "passportElementTypeRentalAgreement";
        case ElementType::PassportRegistration:
            return "passportElementTypePassportRegistration";
        case ElementType::TemporaryRegistration:
            return "passportElementTypeTemporaryRegistration";
        case ElementType::PhoneNumber:
            return "passportElementTypePhoneNumber";
        case ElementType::EmailAddress:
            return "passportElementTypeEmailAddress";
        case ElementType::Unknown: return "";
    }
    return "";
}

bool elementTypeFromId(const std::string &id, ElementType &out) {
    static const ElementType kAll[] = {
        ElementType::PersonalDetails, ElementType::Passport,
        ElementType::DriverLicense, ElementType::IdentityCard,
        ElementType::InternalPassport, ElementType::Address,
        ElementType::UtilityBill, ElementType::BankStatement,
        ElementType::RentalAgreement, ElementType::PassportRegistration,
        ElementType::TemporaryRegistration, ElementType::PhoneNumber,
        ElementType::EmailAddress,
    };
    for (ElementType t : kAll) {
        if (id == elementTypeId(t)) {
            out = t;
            return true;
        }
    }
    out = ElementType::Unknown;
    return false;
}

const char *elementTypeTitle(ElementType type) {
    switch (type) {
        case ElementType::PersonalDetails: return "Personal details";
        case ElementType::Passport: return "Passport";
        case ElementType::DriverLicense: return "Driver licence";
        case ElementType::IdentityCard: return "Identity card";
        case ElementType::InternalPassport: return "Internal passport";
        case ElementType::Address: return "Address";
        case ElementType::UtilityBill: return "Utility bill";
        case ElementType::BankStatement: return "Bank statement";
        case ElementType::RentalAgreement: return "Rental agreement";
        case ElementType::PassportRegistration:
            return "Passport registration";
        case ElementType::TemporaryRegistration:
            return "Temporary registration";
        case ElementType::PhoneNumber: return "Phone number";
        case ElementType::EmailAddress: return "Email address";
        case ElementType::Unknown: return "Unknown";
    }
    return "Unknown";
}

bool elementIsIdentityDocument(ElementType type) {
    return type == ElementType::Passport ||
           type == ElementType::DriverLicense ||
           type == ElementType::IdentityCard ||
           type == ElementType::InternalPassport;
}

bool elementIsPersonalDocument(ElementType type) {
    return type == ElementType::UtilityBill ||
           type == ElementType::BankStatement ||
           type == ElementType::RentalAgreement ||
           type == ElementType::PassportRegistration ||
           type == ElementType::TemporaryRegistration;
}

bool elementNeedsReverseSide(ElementType type) {
    return type == ElementType::DriverLicense ||
           type == ElementType::IdentityCard;
}

bool elementNeedsFrontSide(ElementType type) {
    return elementIsIdentityDocument(type);
}

// ---------------------------------------------------------------- scopes
const char *scopeKindTitle(ScopeKind kind) {
    switch (kind) {
        case ScopeKind::PersonalDetails: return "Personal details";
        case ScopeKind::Identity: return "Identity document";
        case ScopeKind::AddressDetails: return "Address";
        case ScopeKind::Address: return "Address document";
        case ScopeKind::Phone: return "Phone number";
        case ScopeKind::Email: return "Email address";
    }
    return "";
}

ScopeKind scopeKindForElement(ElementType type) {
    switch (type) {
        case ElementType::PersonalDetails: return ScopeKind::PersonalDetails;
        case ElementType::Passport:
        case ElementType::DriverLicense:
        case ElementType::IdentityCard:
        case ElementType::InternalPassport: return ScopeKind::Identity;
        case ElementType::Address: return ScopeKind::AddressDetails;
        case ElementType::UtilityBill:
        case ElementType::BankStatement:
        case ElementType::RentalAgreement:
        case ElementType::PassportRegistration:
        case ElementType::TemporaryRegistration: return ScopeKind::Address;
        case ElementType::PhoneNumber: return ScopeKind::Phone;
        case ElementType::EmailAddress: return ScopeKind::Email;
        case ElementType::Unknown: return ScopeKind::PersonalDetails;
    }
    return ScopeKind::PersonalDetails;
}

AuthorizationForm parsePassportAuthorizationForm(const Json &j,
                                                 const std::string &botName) {
    AuthorizationForm form;
    form.id = (int32_t)getInt(j, "id");
    form.botName = botName;
    form.privacyPolicyUrl = getStr(j, "privacy_policy_url");
    const Json *req = field(j, "required_elements");
    if (req && req->isArray()) {
        for (const Json &re : req->arr) {
            PassportScope scope;
            bool kindSet = false;
            const Json *suit = field(re, "suitable_elements");
            if (suit && suit->isArray()) {
                for (const Json &se : suit->arr) {
                    ScopeRequirement r;
                    const Json *t = field(se, "type");
                    ElementType et = ElementType::Unknown;
                    if (t && elementTypeFromId(t->tdType(), et)) r.type = et;
                    r.selfieRequired = getBool(se, "is_selfie_required");
                    r.translationRequired =
                        getBool(se, "is_translation_required");
                    r.nativeNameRequired =
                        getBool(se, "is_native_name_required");
                    if (!kindSet && r.type != ElementType::Unknown) {
                        scope.kind = scopeKindForElement(r.type);
                        kindSet = true;
                    }
                    scope.suitable.push_back(r);
                }
            }
            form.scopes.push_back(scope);
        }
    }
    return form;
}

// ---------------------------------------------------------------- parsing values
namespace {

PersonalDetails parsePersonalDetails(const Json &j) {
    PersonalDetails d;
    d.firstName = getStr(j, "first_name");
    d.middleName = getStr(j, "middle_name");
    d.lastName = getStr(j, "last_name");
    d.nativeFirstName = getStr(j, "native_first_name");
    d.nativeMiddleName = getStr(j, "native_middle_name");
    d.nativeLastName = getStr(j, "native_last_name");
    const Json *bd = field(j, "birthdate");
    if (bd) {
        d.birthDay = (int)getInt(*bd, "day");
        d.birthMonth = (int)getInt(*bd, "month");
        d.birthYear = (int)getInt(*bd, "year");
    }
    d.gender = getStr(j, "gender");
    d.countryCode = getStr(j, "country_code");
    d.residenceCountryCode = getStr(j, "residence_country_code");
    return d;
}

IdentityDocument parseIdentityDocument(const Json &j) {
    IdentityDocument d;
    d.number = getStr(j, "number");
    const Json *exp = field(j, "expiration_date");
    if (exp && !exp->isNull()) {
        d.hasExpiry = true;
        d.expiryDay = (int)getInt(*exp, "day");
        d.expiryMonth = (int)getInt(*exp, "month");
        d.expiryYear = (int)getInt(*exp, "year");
    }
    d.hasFrontSide = field(j, "front_side") != nullptr &&
                     !field(j, "front_side")->isNull();
    d.hasReverseSide = field(j, "reverse_side") != nullptr &&
                       !field(j, "reverse_side")->isNull();
    d.hasSelfie = field(j, "selfie") != nullptr &&
                  !field(j, "selfie")->isNull();
    const Json *tr = field(j, "translation");
    if (tr && tr->isArray()) d.translationCount = (int)tr->arr.size();
    return d;
}

AddressDetails parseAddress(const Json &j) {
    AddressDetails a;
    a.countryCode = getStr(j, "country_code");
    a.state = getStr(j, "state");
    a.city = getStr(j, "city");
    a.streetLine1 = getStr(j, "street_line1");
    a.streetLine2 = getStr(j, "street_line2");
    a.postalCode = getStr(j, "postal_code");
    return a;
}

}  // namespace

PassportElement parsePassportElement(const Json &j) {
    PassportElement e;
    std::string type = j.tdType();
    if (type == "passportElementPersonalDetails") {
        e.type = ElementType::PersonalDetails;
        const Json *d = field(j, "personal_details");
        if (d) e.details = parsePersonalDetails(*d);
    } else if (type == "passportElementPassport") {
        e.type = ElementType::Passport;
        const Json *d = field(j, "passport");
        if (d) e.document = parseIdentityDocument(*d);
    } else if (type == "passportElementDriverLicense") {
        e.type = ElementType::DriverLicense;
        const Json *d = field(j, "driver_license");
        if (d) e.document = parseIdentityDocument(*d);
    } else if (type == "passportElementIdentityCard") {
        e.type = ElementType::IdentityCard;
        const Json *d = field(j, "identity_card");
        if (d) e.document = parseIdentityDocument(*d);
    } else if (type == "passportElementInternalPassport") {
        e.type = ElementType::InternalPassport;
        const Json *d = field(j, "internal_passport");
        if (d) e.document = parseIdentityDocument(*d);
    } else if (type == "passportElementAddress") {
        e.type = ElementType::Address;
        const Json *d = field(j, "address");
        if (d) e.address = parseAddress(*d);
    } else if (type == "passportElementUtilityBill") {
        e.type = ElementType::UtilityBill;
        const Json *d = field(j, "utility_bill");
        if (d) {
            const Json *f = field(*d, "files");
            if (f && f->isArray()) e.scanCount = (int)f->arr.size();
            const Json *t = field(*d, "translation");
            if (t && t->isArray())
                e.document.translationCount = (int)t->arr.size();
        }
    } else if (type == "passportElementBankStatement") {
        e.type = ElementType::BankStatement;
        const Json *d = field(j, "bank_statement");
        if (d) {
            const Json *f = field(*d, "files");
            if (f && f->isArray()) e.scanCount = (int)f->arr.size();
        }
    } else if (type == "passportElementRentalAgreement") {
        e.type = ElementType::RentalAgreement;
        const Json *d = field(j, "rental_agreement");
        if (d) {
            const Json *f = field(*d, "files");
            if (f && f->isArray()) e.scanCount = (int)f->arr.size();
        }
    } else if (type == "passportElementPassportRegistration") {
        e.type = ElementType::PassportRegistration;
        const Json *d = field(j, "passport_registration");
        if (d) {
            const Json *f = field(*d, "files");
            if (f && f->isArray()) e.scanCount = (int)f->arr.size();
        }
    } else if (type == "passportElementTemporaryRegistration") {
        e.type = ElementType::TemporaryRegistration;
        const Json *d = field(j, "temporary_registration");
        if (d) {
            const Json *f = field(*d, "files");
            if (f && f->isArray()) e.scanCount = (int)f->arr.size();
        }
    } else if (type == "passportElementPhoneNumber") {
        e.type = ElementType::PhoneNumber;
        e.phone = getStr(j, "phone_number");
    } else if (type == "passportElementEmailAddress") {
        e.type = ElementType::EmailAddress;
        e.email = getStr(j, "email_address");
    }
    e.present = e.type != ElementType::Unknown;
    return e;
}

PassportElementError parsePassportElementError(const Json &j) {
    PassportElementError e;
    const Json *t = field(j, "type");
    if (t) elementTypeFromId(t->tdType(), e.type);
    e.message = getStr(j, "message");
    const Json *s = field(j, "source");
    if (s) e.source = s->tdType();
    return e;
}

// ---------------------------------------------------------------- validation
bool isValidCalendarDate(int day, int month, int year) {
    if (year < 1 || year > 9999) return false;
    if (month < 1 || month > 12) return false;
    if (day < 1 || day > daysInMonth(month, year)) return false;
    return true;
}

std::string validateName(const std::string &value, bool required) {
    if (value.empty()) return required ? "This field is required" : "";
    if (value.size() > kMaxNameLen)
        return "Too long (max 255 characters)";
    for (char c : value) {
        unsigned char u = (unsigned char)c;
        bool ok = (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') ||
                  (u >= '0' && u <= '9') || u == ' ' || u == '.' ||
                  u == ',' || u == '/' || u == '&' || u == '-' || u == '\'';
        if (!ok)
            return "Only Latin letters, digits and . , / & - ' are allowed";
    }
    return "";
}

std::string validateBirthDate(int day, int month, int year) {
    if (!isValidCalendarDate(day, month, year))
        return "Enter a valid date (DD.MM.YYYY)";
    if (year < 1900) return "Enter a valid birth date";
    std::time_t t = std::time(nullptr);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    int cy = tmv.tm_year + 1900, cm = tmv.tm_mon + 1, cd = tmv.tm_mday;
    if (year > cy || (year == cy && (month > cm || (month == cm && day > cd))))
        return "Birth date cannot be in the future";
    return "";
}

std::string validateDocNumber(const std::string &value) {
    if (value.empty()) return "Document number is required";
    if (value.size() > kMaxDocNumberLen)
        return "Too long (max 24 characters)";
    return "";
}

std::string validatePostcode(const std::string &value) {
    if (value.empty()) return "Postcode is required";
    if (value.size() < 2 || value.size() > kMaxPostcodeLen)
        return "Postcode must be 2-10 characters";
    for (char c : value) {
        unsigned char u = (unsigned char)c;
        if (!std::isalnum(u) && u != '-')
            return "Postcode may only contain letters, digits and -";
    }
    return "";
}

std::string validatePhone(const std::string &value) {
    std::string digits;
    for (size_t i = 0; i < value.size(); i++) {
        char c = value[i];
        if (i == 0 && c == '+') continue;
        if (!std::isdigit((unsigned char)c)) return "Phone number must be digits";
        digits += c;
    }
    if (digits.size() < 2 || digits.size() > 12)
        return "Phone number must be 2-12 digits";
    return "";
}

std::string validateEmail(const std::string &value) {
    size_t at = value.find('@');
    if (at == std::string::npos || at == 0 || at + 1 >= value.size())
        return "Enter a valid email address";
    if (value.find('.', at) == std::string::npos)
        return "Enter a valid email address";
    return "";
}

std::string validateCity(const std::string &value) {
    if (value.size() < 2) return "City must be at least 2 characters";
    if (value.size() > kMaxCityLen) return "Too long (max 64 characters)";
    return "";
}

std::string validateStreet(const std::string &value) {
    if (value.empty()) return "Street address is required";
    if (value.size() > kMaxStreetLen) return "Too long (max 64 characters)";
    return "";
}

static std::string validateCountryCode(const std::string &value) {
    if (value.empty()) return "Country is required";
    if (value.size() != 2) return "Enter a 2-letter country code (e.g. US)";
    if (!std::isalpha((unsigned char)value[0]) ||
        !std::isalpha((unsigned char)value[1]))
        return "Enter a 2-letter country code (e.g. US)";
    return "";
}

std::vector<FieldError> validatePersonalDetails(const PersonalDetails &d,
                                                bool nativeNameRequired) {
    std::vector<FieldError> errors;
    auto add = [&](const char *f, const std::string &m) {
        if (!m.empty()) errors.push_back(FieldError{f, m});
    };
    add("first_name", validateName(d.firstName, true));
    add("middle_name", validateName(d.middleName, false));
    add("last_name", validateName(d.lastName, true));
    if (nativeNameRequired) {
        add("native_first_name", validateName(d.nativeFirstName, true));
        add("native_last_name", validateName(d.nativeLastName, true));
    }
    add("birthdate", validateBirthDate(d.birthDay, d.birthMonth, d.birthYear));
    if (d.gender != "male" && d.gender != "female")
        errors.push_back(FieldError{"gender", "Choose Male or Female"});
    add("country_code", validateCountryCode(d.countryCode));
    add("residence_country_code",
        validateCountryCode(d.residenceCountryCode));
    return errors;
}

std::vector<FieldError> validateIdentityDocument(
    const IdentityDocument &doc, ElementType type, bool selfieRequired,
    bool translationRequired) {
    std::vector<FieldError> errors;
    std::string m = validateDocNumber(doc.number);
    if (!m.empty()) errors.push_back(FieldError{"number", m});
    if (doc.hasExpiry) {
        if (!isValidCalendarDate(doc.expiryDay, doc.expiryMonth,
                                 doc.expiryYear))
            errors.push_back(
                FieldError{"expiration_date", "Enter a valid expiry date"});
        else if (todayIsAfter(doc.expiryDay, doc.expiryMonth,
                              doc.expiryYear))
            errors.push_back(
                FieldError{"expiration_date", "Document has expired"});
    }
    if (elementNeedsFrontSide(type) && !doc.hasFrontSide)
        errors.push_back(FieldError{"front_side", "Front side is required"});
    if (elementNeedsReverseSide(type) && !doc.hasReverseSide)
        errors.push_back(
            FieldError{"reverse_side", "Reverse side is required"});
    if (selfieRequired && !doc.hasSelfie)
        errors.push_back(FieldError{"selfie", "Selfie is required"});
    if (translationRequired && doc.translationCount == 0)
        errors.push_back(
            FieldError{"translation", "Translation is required"});
    return errors;
}

std::vector<FieldError> validateAddressDetails(const AddressDetails &a) {
    std::vector<FieldError> errors;
    auto add = [&](const char *f, const std::string &m) {
        if (!m.empty()) errors.push_back(FieldError{f, m});
    };
    add("street_line1", validateStreet(a.streetLine1));
    if (a.streetLine2.size() > kMaxStreetLen)
        errors.push_back(
            FieldError{"street_line2", "Too long (max 64 characters)"});
    add("city", validateCity(a.city));
    add("country_code", validateCountryCode(a.countryCode));
    add("postal_code", validatePostcode(a.postalCode));
    return errors;
}

ScanError validateScanFile(int64_t sizeBytes, int width, int height,
                           bool readable) {
    if (!readable) return ScanError::CannotRead;
    if (width <= 0 || height <= 0) return ScanError::BadSize;
    if (sizeBytes > kMaxScanBytes) return ScanError::TooLarge;
    return ScanError::None;
}

const char *scanErrorText(ScanError e) {
    switch (e) {
        case ScanError::None: return "";
        case ScanError::TooLarge: return "File too large (max 10 MB)";
        case ScanError::CannotRead: return "Cannot read image";
        case ScanError::BadSize: return "Bad image size";
    }
    return "";
}

bool scanNeedsDownscale(int width, int height) {
    return width > kMaxScanDimension || height > kMaxScanDimension;
}

// ---------------------------------------------------------------- scope state
std::string scopeReadySummary(const PassportScope &scope,
                              const PassportElement *element) {
    if (!element || !element->present) return "";
    char buf[512];
    switch (scope.kind) {
        case ScopeKind::PersonalDetails: {
            const PersonalDetails &d = element->details;
            std::string gender = d.gender == "female" ? "Female" : "Male";
            std::snprintf(buf, sizeof buf, "%s %s, %s, %s",
                          d.firstName.c_str(), d.lastName.c_str(),
                          formatDate(d.birthDay, d.birthMonth, d.birthYear)
                              .c_str(),
                          gender.c_str());
            return buf;
        }
        case ScopeKind::Identity: {
            std::string s = elementTypeTitle(element->type);
            s += " " + element->document.number;
            if (element->document.hasExpiry)
                s += ", expires " +
                     formatDate(element->document.expiryDay,
                                element->document.expiryMonth,
                                element->document.expiryYear);
            return s;
        }
        case ScopeKind::AddressDetails: {
            const AddressDetails &a = element->address;
            return a.streetLine1 + ", " + a.city + ", " + a.countryCode;
        }
        case ScopeKind::Address:
            return std::string(elementTypeTitle(element->type)) + " — " +
                   std::to_string(element->scanCount) + " scan(s)";
        case ScopeKind::Phone: return element->phone;
        case ScopeKind::Email: return element->email;
    }
    return "";
}

void computeScopeState(PassportScope &scope, const PassportElement *element) {
    scope.ready = false;
    scope.summary.clear();
    scope.error.clear();
    auto missing = [&](const char *what) {
        scope.error = what;
    };
    if (!element || !element->present) {
        switch (scope.kind) {
            case ScopeKind::PersonalDetails:
                missing("Enter your personal details");
                break;
            case ScopeKind::Identity: missing("Upload your document"); break;
            case ScopeKind::AddressDetails: missing("Enter your address"); break;
            case ScopeKind::Address: missing("Upload your document"); break;
            case ScopeKind::Phone: missing("Enter your phone number"); break;
            case ScopeKind::Email: missing("Enter your email address"); break;
        }
        return;
    }
    if (!element->serverError.empty()) {
        scope.error = element->serverError;
        return;
    }
    std::vector<FieldError> errors;
    bool selfieRequired = false, translationRequired = false,
         nativeRequired = false;
    for (const auto &r : scope.suitable) {
        if (r.type == element->type) {
            selfieRequired = r.selfieRequired;
            translationRequired = r.translationRequired;
            nativeRequired = r.nativeNameRequired;
        }
    }
    switch (scope.kind) {
        case ScopeKind::PersonalDetails:
            errors = validatePersonalDetails(element->details, nativeRequired);
            break;
        case ScopeKind::Identity:
            errors = validateIdentityDocument(element->document, element->type,
                                              selfieRequired,
                                              translationRequired);
            break;
        case ScopeKind::AddressDetails:
            errors = validateAddressDetails(element->address);
            break;
        case ScopeKind::Address:
            if (element->scanCount == 0)
                errors.push_back(
                    FieldError{"files", "At least one scan is required"});
            if (translationRequired && element->document.translationCount == 0)
                errors.push_back(
                    FieldError{"translation", "Translation is required"});
            break;
        case ScopeKind::Phone: {
            std::string m = validatePhone(element->phone);
            if (!m.empty()) errors.push_back(FieldError{"phone_number", m});
            break;
        }
        case ScopeKind::Email: {
            std::string m = validateEmail(element->email);
            if (!m.empty()) errors.push_back(FieldError{"email_address", m});
            break;
        }
    }
    if (!element->fieldErrors.empty()) {
        scope.error = element->fieldErrors[0].message;
        return;
    }
    if (!errors.empty()) {
        scope.error = errors[0].message;
        return;
    }
    scope.ready = true;
    scope.summary = scopeReadySummary(scope, element);
}

ElementType leastFilledDocument(
    const PassportScope &scope,
    const std::vector<PassportElement> &elements) {
    if (scope.suitable.size() <= 1) return ElementType::Unknown;
    for (const auto &req : scope.suitable) {
        bool filled = false;
        for (const auto &e : elements)
            if (e.type == req.type && e.present) filled = true;
        if (!filled) return req.type;
    }
    return ElementType::Unknown;
}

// ---------------------------------------------------------------- crypto
bool passportCryptoAvailable() {
    // TODO(P3): OpenSSL AES-256-CBC + SHA-512 secret derivation, per-value
    // and per-file secrets (passport.md §4). TDLib does not do this.
    return false;
}

// ---------------------------------------------------------------- requests
Json buildGetPassportAuthorizationFormRequest(int64_t botUserId,
                                             const std::string &scope,
                                             const std::string &publicKey,
                                             const std::string &nonce) {
    Json j = reqObj("getPassportAuthorizationForm");
    j.set("bot_user_id", Json::makeInt(botUserId));
    j.set("scope", Json::makeStr(scope));
    j.set("public_key", Json::makeStr(publicKey));
    j.set("nonce", Json::makeStr(nonce));
    return j;
}

Json buildGetPassportAuthorizationFormAvailableElementsRequest(
    int32_t authorizationFormId, const std::string &password) {
    Json j = reqObj("getPassportAuthorizationFormAvailableElements");
    j.set("authorization_form_id", Json::makeInt(authorizationFormId));
    j.set("password", Json::makeStr(password));
    return j;
}

Json buildGetPassportElementRequest(ElementType type,
                                   const std::string &password) {
    Json j = reqObj("getPassportElement");
    Json t = reqObj(elementTypeId(type));
    j.set("type", std::move(t));
    j.set("password", Json::makeStr(password));
    return j;
}

Json buildGetAllPassportElementsRequest(const std::string &password) {
    Json j = reqObj("getAllPassportElements");
    j.set("password", Json::makeStr(password));
    return j;
}

namespace {

Json personalDetailsJson(const PersonalDetails &d) {
    Json j = reqObj("personalDetails");
    j.set("first_name", Json::makeStr(d.firstName));
    j.set("middle_name", Json::makeStr(d.middleName));
    j.set("last_name", Json::makeStr(d.lastName));
    j.set("native_first_name", Json::makeStr(d.nativeFirstName));
    j.set("native_middle_name", Json::makeStr(d.nativeMiddleName));
    j.set("native_last_name", Json::makeStr(d.nativeLastName));
    j.set("birthdate", dateJson(d.birthDay, d.birthMonth, d.birthYear));
    j.set("gender", Json::makeStr(d.gender));
    j.set("country_code", Json::makeStr(d.countryCode));
    j.set("residence_country_code", Json::makeStr(d.residenceCountryCode));
    return j;
}

Json inputIdentityDocumentJson(const IdentityDocument &doc) {
    Json j = reqObj("inputIdentityDocument");
    j.set("number", Json::makeStr(doc.number));
    if (doc.hasExpiry)
        j.set("expiration_date",
              dateJson(doc.expiryDay, doc.expiryMonth, doc.expiryYear));
    else
        j.set("expiration_date", nullJson());
    j.set("front_side",
          doc.hasFrontSide ? inputFileLocal(doc.frontPath) : nullJson());
    j.set("reverse_side",
          doc.hasReverseSide ? inputFileLocal(doc.reversePath) : nullJson());
    j.set("selfie", doc.hasSelfie ? inputFileLocal(doc.selfiePath)
                                  : nullJson());
    Json tr = Json::makeArr();
    for (const auto &p : doc.translationPaths) tr.push(inputFileLocal(p));
    j.set("translation", std::move(tr));
    return j;
}

Json addressJson(const AddressDetails &a) {
    Json j = reqObj("address");
    j.set("country_code", Json::makeStr(a.countryCode));
    j.set("state", Json::makeStr(a.state));
    j.set("city", Json::makeStr(a.city));
    j.set("street_line1", Json::makeStr(a.streetLine1));
    j.set("street_line2", Json::makeStr(a.streetLine2));
    j.set("postal_code", Json::makeStr(a.postalCode));
    return j;
}

Json inputPersonalDocumentJson(const PassportElement &e) {
    Json j = reqObj("inputPersonalDocument");
    Json files = Json::makeArr();
    for (const auto &p : e.scanPaths) files.push(inputFileLocal(p));
    j.set("files", std::move(files));
    Json tr = Json::makeArr();
    for (const auto &p : e.document.translationPaths)
        tr.push(inputFileLocal(p));
    j.set("translation", std::move(tr));
    return j;
}

}  // namespace

Json buildSetPassportElementRequest(const PassportElement &element,
                                   const std::string &password) {
    Json j = reqObj("setPassportElement");
    Json el = Json::makeObj();
    switch (element.type) {
        case ElementType::PersonalDetails:
            el = reqObj("inputPassportElementPersonalDetails");
            el.set("personal_details", personalDetailsJson(element.details));
            break;
        case ElementType::Passport:
            el = reqObj("inputPassportElementPassport");
            el.set("passport", inputIdentityDocumentJson(element.document));
            break;
        case ElementType::DriverLicense:
            el = reqObj("inputPassportElementDriverLicense");
            el.set("driver_license",
                   inputIdentityDocumentJson(element.document));
            break;
        case ElementType::IdentityCard:
            el = reqObj("inputPassportElementIdentityCard");
            el.set("identity_card",
                   inputIdentityDocumentJson(element.document));
            break;
        case ElementType::InternalPassport:
            el = reqObj("inputPassportElementInternalPassport");
            el.set("internal_passport",
                   inputIdentityDocumentJson(element.document));
            break;
        case ElementType::Address:
            el = reqObj("inputPassportElementAddress");
            el.set("address", addressJson(element.address));
            break;
        case ElementType::UtilityBill:
            el = reqObj("inputPassportElementUtilityBill");
            el.set("utility_bill", inputPersonalDocumentJson(element));
            break;
        case ElementType::BankStatement:
            el = reqObj("inputPassportElementBankStatement");
            el.set("bank_statement", inputPersonalDocumentJson(element));
            break;
        case ElementType::RentalAgreement:
            el = reqObj("inputPassportElementRentalAgreement");
            el.set("rental_agreement", inputPersonalDocumentJson(element));
            break;
        case ElementType::PassportRegistration:
            el = reqObj("inputPassportElementPassportRegistration");
            el.set("passport_registration", inputPersonalDocumentJson(element));
            break;
        case ElementType::TemporaryRegistration:
            el = reqObj("inputPassportElementTemporaryRegistration");
            el.set("temporary_registration",
                   inputPersonalDocumentJson(element));
            break;
        case ElementType::PhoneNumber:
            el = reqObj("inputPassportElementPhoneNumber");
            el.set("phone_number", Json::makeStr(element.phone));
            break;
        case ElementType::EmailAddress:
            el = reqObj("inputPassportElementEmailAddress");
            el.set("email_address", Json::makeStr(element.email));
            break;
        case ElementType::Unknown:
            el = reqObj("inputPassportElementPersonalDetails");
            el.set("personal_details", personalDetailsJson(element.details));
            break;
    }
    j.set("element", std::move(el));
    j.set("password", Json::makeStr(password));
    return j;
}

Json buildDeletePassportElementRequest(ElementType type) {
    Json j = reqObj("deletePassportElement");
    j.set("type", reqObj(elementTypeId(type)));
    return j;
}

Json buildSendPassportAuthorizationFormRequest(
    int32_t authorizationFormId, const std::vector<ElementType> &types) {
    Json j = reqObj("sendPassportAuthorizationForm");
    j.set("authorization_form_id", Json::makeInt(authorizationFormId));
    Json arr = Json::makeArr();
    for (ElementType t : types) arr.push(reqObj(elementTypeId(t)));
    j.set("types", std::move(arr));
    return j;
}

Json buildSendEmailAddressVerificationCodeRequest(
    const std::string &emailAddress) {
    Json j = reqObj("sendEmailAddressVerificationCode");
    j.set("email_address", Json::makeStr(emailAddress));
    return j;
}

Json buildResendEmailAddressVerificationCodeRequest() {
    return reqObj("resendEmailAddressVerificationCode");
}

Json buildCheckEmailAddressVerificationCodeRequest(const std::string &code) {
    Json j = reqObj("checkEmailAddressVerificationCode");
    j.set("code", Json::makeStr(code));
    return j;
}

Json buildGetPreferredCountryLanguageRequest(const std::string &countryCode) {
    Json j = reqObj("getPreferredCountryLanguage");
    j.set("country_code", Json::makeStr(countryCode));
    return j;
}

int64_t requestPassportAuthorizationForm(TdClient &td, int64_t botUserId,
                                         const std::string &scope,
                                         const std::string &publicKey,
                                         const std::string &nonce) {
    return td.send(buildGetPassportAuthorizationFormRequest(
        botUserId, scope, publicKey, nonce));
}

int64_t requestPassportAuthorizationFormAvailableElements(
    TdClient &td, int32_t authorizationFormId, const std::string &password) {
    return td.send(buildGetPassportAuthorizationFormAvailableElementsRequest(
        authorizationFormId, password));
}

int64_t requestPassportElement(TdClient &td, ElementType type,
                               const std::string &password) {
    return td.send(buildGetPassportElementRequest(type, password));
}

int64_t requestAllPassportElements(TdClient &td, const std::string &password) {
    return td.send(buildGetAllPassportElementsRequest(password));
}

int64_t requestSetPassportElement(TdClient &td, const PassportElement &element,
                                  const std::string &password) {
    return td.send(buildSetPassportElementRequest(element, password));
}

int64_t requestDeletePassportElement(TdClient &td, ElementType type) {
    return td.send(buildDeletePassportElementRequest(type));
}

int64_t requestSendPassportAuthorizationForm(
    TdClient &td, int32_t authorizationFormId,
    const std::vector<ElementType> &types) {
    return td.send(buildSendPassportAuthorizationFormRequest(
        authorizationFormId, types));
}

int64_t requestSendEmailAddressVerificationCode(TdClient &td,
                                                const std::string &email) {
    return td.send(buildSendEmailAddressVerificationCodeRequest(email));
}

int64_t requestResendEmailAddressVerificationCode(TdClient &td) {
    return td.send(buildResendEmailAddressVerificationCodeRequest());
}

int64_t requestCheckEmailAddressVerificationCode(TdClient &td,
                                                 const std::string &code) {
    return td.send(buildCheckEmailAddressVerificationCodeRequest(code));
}

int64_t requestPreferredCountryLanguage(TdClient &td,
                                        const std::string &countryCode) {
    return td.send(buildGetPreferredCountryLanguageRequest(countryCode));
}

// ---------------------------------------------------------------- responses
// Routes a TDLib response/update into the state. Returns true when the
// object was consumed. The parent matches @extra ids; this handles the
// payload by @type. Error objects are recognised by @type == "error"
// with a "message" field.
bool applyPassportResponse(PassportState &state, const Json &j) {
    std::string type = j.tdType();
    if (type == "error") {
        std::string msg = getStr(j, "message");
        if (msg == "PHONE_VERIFICATION_NEEDED") {
            state.box = PassportBox::VerifyPhone;
            return true;
        }
        if (msg == "EMAIL_VERIFICATION_NEEDED") {
            state.box = PassportBox::VerifyEmail;
            return true;
        }
        state.formError = msg.empty() ? "Request failed" : msg;
        state.screen = PassportScreen::CriticalError;
        state.saving = false;
        return true;
    }
    if (type == "passportAuthorizationForm") {
        state.form = parsePassportAuthorizationForm(j, state.form.botName);
        state.formRequested = false;
        state.screen = state.hasPassword ? PassportScreen::AskPassword
                                         : PassportScreen::CreatePassword;
        return true;
    }
    if (type == "passportElementsWithErrors") {
        state.elements.clear();
        const Json *els = field(j, "elements");
        if (els && els->isArray())
            for (const Json &e : els->arr)
                state.elements.push_back(parsePassportElement(e));
        const Json *errs = field(j, "errors");
        if (errs && errs->isArray()) {
            for (const Json &e : errs->arr) {
                PassportElementError pe = parsePassportElementError(e);
                for (auto &el : state.elements)
                    if (el.type == pe.type) {
                        el.serverError = pe.message;
                        el.fieldErrors.push_back(
                            FieldError{pe.source, pe.message});
                    }
            }
        }
        state.secretReady = true;
        state.elementsRequested = false;
        state.saving = false;
        for (auto &scope : state.form.scopes) {
            const PassportElement *el = nullptr;
            for (const auto &req : scope.suitable) {
                for (const auto &cand : state.elements)
                    if (cand.type == req.type && cand.present) el = &cand;
            }
            computeScopeState(scope, el);
        }
        state.screen = PassportScreen::Form;
        return true;
    }
    if (type == "passportElements") {
        state.elements.clear();
        const Json *els = field(j, "elements");
        if (els && els->isArray())
            for (const Json &e : els->arr)
                state.elements.push_back(parsePassportElement(e));
        state.elementsRequested = false;
        return true;
    }
    if (type.rfind("passportElement", 0) == 0 && type != "passportElements" &&
        type != "passportElementsWithErrors") {
        PassportElement el = parsePassportElement(j);
        if (el.type != ElementType::Unknown) {
            bool replaced = false;
            for (auto &old : state.elements)
                if (old.type == el.type) {
                    old = el;
                    replaced = true;
                }
            if (!replaced) state.elements.push_back(el);
            state.saving = false;
            state.screen = PassportScreen::Form;
            for (auto &scope : state.form.scopes) {
                const PassportElement *found = nullptr;
                for (const auto &req : scope.suitable)
                    for (const auto &cand : state.elements)
                        if (cand.type == req.type && cand.present)
                            found = &cand;
                computeScopeState(scope, found);
            }
        }
        return true;
    }
    if (type == "ok") {
        // Delete / verification-code check succeeded.
        state.saving = false;
        if (state.box == PassportBox::VerifyEmail ||
            state.box == PassportBox::VerifyPhone) {
            state.box = PassportBox::None;
            state.screen = PassportScreen::Form;
            state.toast = "Verified";
        }
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- state
void openPassport(PassportState &state, int64_t botUserId,
                  const std::string &scope, const std::string &publicKey,
                  const std::string &nonce, const std::string &botName) {
    state = PassportState{};
    state.open = true;
    state.form.botUserId = botUserId;
    state.form.scope = scope;
    state.form.publicKey = publicKey;
    state.form.nonce = nonce;
    state.form.botName = botName;
    state.screen = PassportScreen::AskPassword;  // replaced once the form loads
}

void closePassport(PassportState &state) {
    // passport.md §3: closing the panel cancels the authorization.
    state.open = false;
    state.screen = PassportScreen::None;
    state.box = PassportBox::None;
    state.passwordBuf[0] = '\0';  // never keep the password around
}

namespace {

void fillDraftFromElement(PassportEditDraft &draft,
                          const PassportElement *el, ElementType type) {
    draft = PassportEditDraft{};
    if (!el || !el->present) return;
    const PersonalDetails &d = el->details;
    std::snprintf(draft.firstName, sizeof draft.firstName, "%s",
                  d.firstName.c_str());
    std::snprintf(draft.middleName, sizeof draft.middleName, "%s",
                  d.middleName.c_str());
    std::snprintf(draft.lastName, sizeof draft.lastName, "%s",
                  d.lastName.c_str());
    std::snprintf(draft.nativeFirstName, sizeof draft.nativeFirstName, "%s",
                  d.nativeFirstName.c_str());
    std::snprintf(draft.nativeMiddleName, sizeof draft.nativeMiddleName, "%s",
                  d.nativeMiddleName.c_str());
    std::snprintf(draft.nativeLastName, sizeof draft.nativeLastName, "%s",
                  d.nativeLastName.c_str());
    if (d.birthDay && d.birthMonth && d.birthYear)
        std::snprintf(draft.birthDate, sizeof draft.birthDate, "%s",
                      formatDate(d.birthDay, d.birthMonth, d.birthYear)
                          .c_str());
    draft.gender = d.gender == "female" ? 1 : 0;
    std::snprintf(draft.countryCode, sizeof draft.countryCode, "%s",
                  d.countryCode.c_str());
    std::snprintf(draft.residenceCountryCode,
                  sizeof draft.residenceCountryCode, "%s",
                  d.residenceCountryCode.c_str());
    std::snprintf(draft.docNumber, sizeof draft.docNumber, "%s",
                  el->document.number.c_str());
    if (el->document.hasExpiry)
        std::snprintf(draft.expiryDate, sizeof draft.expiryDate, "%s",
                      formatDate(el->document.expiryDay,
                                 el->document.expiryMonth,
                                 el->document.expiryYear)
                          .c_str());
    std::snprintf(draft.streetLine1, sizeof draft.streetLine1, "%s",
                  el->address.streetLine1.c_str());
    std::snprintf(draft.streetLine2, sizeof draft.streetLine2, "%s",
                  el->address.streetLine2.c_str());
    std::snprintf(draft.city, sizeof draft.city, "%s",
                  el->address.city.c_str());
    std::snprintf(draft.state, sizeof draft.state, "%s",
                  el->address.state.c_str());
    std::snprintf(draft.postcode, sizeof draft.postcode, "%s",
                  el->address.postalCode.c_str());
    std::snprintf(draft.phone, sizeof draft.phone, "%s", el->phone.c_str());
    std::snprintf(draft.email, sizeof draft.email, "%s", el->email.c_str());
    (void)type;
}

}  // namespace

void startEditScope(PassportState &state, int scopeIndex) {
    if (scopeIndex < 0 || scopeIndex >= (int)state.form.scopes.size()) return;
    state.editingScope = scopeIndex;
    const PassportScope &scope = state.form.scopes[scopeIndex];
    // L8: several document types acceptable and none filled yet — ask
    // which one (only when there is no clear best).
    if ((scope.kind == ScopeKind::Identity ||
         scope.kind == ScopeKind::Address) &&
        scope.suitable.size() > 1) {
        bool anyFilled = false;
        for (const auto &req : scope.suitable) {
            const PassportElement *e = findElement(state, req.type);
            if (e && e->present) anyFilled = true;
        }
        if (!anyFilled) {
            state.box = PassportBox::DocTypeChooser;
            state.draft = PassportEditDraft{};
            state.screen = PassportScreen::Form;
            return;
        }
    }
    ElementType type = ElementType::Unknown;
    for (const auto &req : scope.suitable) {
        const PassportElement *e = findElement(state, req.type);
        if (e && e->present) {
            type = req.type;
            break;
        }
    }
    if (type == ElementType::Unknown && !scope.suitable.empty())
        type = scope.suitable[0].type;
    const PassportElement *el = findElement(state, type);
    fillDraftFromElement(state.draft, el, type);
    state.screen = (scope.kind == ScopeKind::Phone ||
                    scope.kind == ScopeKind::Email)
                       ? PassportScreen::EditContact
                       : PassportScreen::EditDocument;
}

void cancelEditScope(PassportState &state) {
    if (state.draft.dirty) {
        // L12: cancel with unsaved changes asks first.
        state.confirmText =
            "Are you sure you want to cancel? Unsaved changes will be lost.";
        state.box = PassportBox::Confirm;
        return;
    }
    state.editingScope = -1;
    state.screen = PassportScreen::Form;
}

PassportElement draftToElement(const PassportState &state) {
    PassportElement el;
    el.type = editingTypeFor(state);
    el.present = true;
    const PassportElement *stored = findElement(state, el.type);
    // Scan/file state lives on the stored element (soft-deleted until
    // save, passport.md §3); text fields come from the draft.
    if (stored) {
        el.document = stored->document;
        el.scanCount = stored->scanCount;
        el.scanPaths = stored->scanPaths;
    }
    PersonalDetails &d = el.details;
    d.firstName = state.draft.firstName;
    d.middleName = state.draft.middleName;
    d.lastName = state.draft.lastName;
    d.nativeFirstName = state.draft.nativeFirstName;
    d.nativeMiddleName = state.draft.nativeMiddleName;
    d.nativeLastName = state.draft.nativeLastName;
    int dd = 0, mm = 0, yy = 0;
    if (parseDateField(state.draft.birthDate, dd, mm, yy)) {
        d.birthDay = dd;
        d.birthMonth = mm;
        d.birthYear = yy;
    }
    d.gender = state.draft.gender == 1 ? "female" : "male";
    d.countryCode = state.draft.countryCode;
    d.residenceCountryCode = state.draft.residenceCountryCode;
    el.document.number = state.draft.docNumber;
    if (parseDateField(state.draft.expiryDate, dd, mm, yy)) {
        el.document.hasExpiry = true;
        el.document.expiryDay = dd;
        el.document.expiryMonth = mm;
        el.document.expiryYear = yy;
    } else {
        el.document.hasExpiry = false;
    }
    el.address.streetLine1 = state.draft.streetLine1;
    el.address.streetLine2 = state.draft.streetLine2;
    el.address.city = state.draft.city;
    el.address.state = state.draft.state;
    el.address.countryCode = state.draft.countryCode;
    el.address.postalCode = state.draft.postcode;
    el.phone = state.draft.phone;
    el.email = state.draft.email;
    return el;
}

void seedMockPassport(PassportState &state) {
    state = PassportState{};
    state.open = true;
    state.hasPassword = true;
    state.secretReady = true;
    state.screen = PassportScreen::Form;
    state.passwordHint = "Your usual hint";
    state.form.id = 12345;
    state.form.botUserId = 777000;
    state.form.botName = "Example Service";
    state.form.nonce = "mock-nonce";
    state.form.privacyPolicyUrl = "https://example.org/privacy";

    PassportScope personal;
    personal.kind = ScopeKind::PersonalDetails;
    personal.suitable.push_back(
        ScopeRequirement{ElementType::PersonalDetails, false, false, false});
    PassportScope identity;
    identity.kind = ScopeKind::Identity;
    identity.suitable.push_back(
        ScopeRequirement{ElementType::Passport, true, false, false});
    identity.suitable.push_back(
        ScopeRequirement{ElementType::IdentityCard, true, false, false});
    PassportScope phone;
    phone.kind = ScopeKind::Phone;
    phone.suitable.push_back(
        ScopeRequirement{ElementType::PhoneNumber, false, false, false});
    state.form.scopes = {personal, identity, phone};

    PassportElement details;
    details.type = ElementType::PersonalDetails;
    details.present = true;
    details.details.firstName = "John";
    details.details.lastName = "Smith";
    details.details.birthDay = 1;
    details.details.birthMonth = 1;
    details.details.birthYear = 1990;
    details.details.gender = "male";
    details.details.countryCode = "US";
    details.details.residenceCountryCode = "US";
    state.elements.push_back(details);

    PassportElement doc;
    doc.type = ElementType::Passport;
    doc.present = true;
    doc.document.number = "AB123456";
    doc.document.hasExpiry = true;
    doc.document.expiryDay = 1;
    doc.document.expiryMonth = 1;
    doc.document.expiryYear = 2030;
    doc.document.hasFrontSide = true;
    doc.document.hasSelfie = false;  // the missing piece: "Selfie needed"
    state.elements.push_back(doc);

    for (auto &scope : state.form.scopes) {
        const PassportElement *el = nullptr;
        for (const auto &req : scope.suitable)
            for (const auto &cand : state.elements)
                if (cand.type == req.type && cand.present) el = &cand;
        computeScopeState(scope, el);
    }
}

// ---------------------------------------------------------------- drawing
namespace {

// Submit the L1 password: unlocks the secret in mock mode; live mode
// asks TDLib for the available elements with this password, which is
// the server-side check (the secret itself is client-side, TODO P3).
void submitPassportPassword(cui_ctx *ui, PassportState &state, ApiWrap &api,
                            bool mock) {
    (void)ui;
    if (state.passwordBuf[0] == '\0') {
        state.passwordError = "Enter your password";
        return;
    }
    state.passwordError.clear();
    if (mock) {
        state.secretReady = true;
        state.screen = PassportScreen::Form;
        state.toast = "Password accepted (mock)";
        return;
    }
    (void)api.client().send(buildGetPassportAuthorizationFormAvailableElementsRequest(
        state.form.id, state.passwordBuf));
    state.elementsRequested = true;
    state.toast = "Checking password…";
}

bool saveEdit(cui_ctx *ui, PassportState &state, ApiWrap &api, bool mock) {
    PassportElement el = draftToElement(state);
    std::vector<FieldError> errors;
    PassportScope *scope =
        state.editingScope >= 0
            ? &state.form.scopes[state.editingScope]
            : nullptr;
    bool selfieRequired = false, translationRequired = false,
         nativeRequired = false;
    if (scope)
        for (const auto &r : scope->suitable)
            if (r.type == el.type) {
                selfieRequired = r.selfieRequired;
                translationRequired = r.translationRequired;
                nativeRequired = r.nativeNameRequired;
            }
    switch (el.type) {
        case ElementType::PersonalDetails:
            errors = validatePersonalDetails(el.details, nativeRequired);
            break;
        case ElementType::Passport:
        case ElementType::DriverLicense:
        case ElementType::IdentityCard:
        case ElementType::InternalPassport:
            errors = validateIdentityDocument(el.document, el.type,
                                              selfieRequired,
                                              translationRequired);
            break;
        case ElementType::Address:
            errors = validateAddressDetails(el.address);
            break;
        case ElementType::PhoneNumber: {
            std::string m = validatePhone(el.phone);
            if (!m.empty()) errors.push_back(FieldError{"phone_number", m});
            break;
        }
        case ElementType::EmailAddress: {
            std::string m = validateEmail(el.email);
            if (!m.empty()) errors.push_back(FieldError{"email_address", m});
            break;
        }
        default:
            if (el.scanCount == 0 && elementIsPersonalDocument(el.type))
                errors.push_back(FieldError{"files", "Upload at least one scan"});
            break;
    }
    if (!errors.empty()) {
        state.draft.error = errors[0].message;
        return false;
    }
    state.draft.error.clear();
    if (state.saving) return false;  // already saving — ignored
    if (mock) {
        bool replaced = false;
        for (auto &old : state.elements)
            if (old.type == el.type) {
                old = el;
                replaced = true;
            }
        if (!replaced) state.elements.push_back(el);
        for (auto &s : state.form.scopes) {
            const PassportElement *found = nullptr;
            for (const auto &req : s.suitable)
                for (const auto &cand : state.elements)
                    if (cand.type == req.type && cand.present) found = &cand;
            computeScopeState(s, found);
        }
        // Saving a new phone/email starts verification (passport.md L10).
        if ((el.type == ElementType::PhoneNumber ||
             el.type == ElementType::EmailAddress)) {
            state.box = el.type == ElementType::PhoneNumber
                            ? PassportBox::VerifyPhone
                            : PassportBox::VerifyEmail;
            state.screen = PassportScreen::Form;
            state.editingScope = -1;
            return true;
        }
        state.editingScope = -1;
        state.screen = PassportScreen::Form;
        state.toast = "Saved (mock)";
        return true;
    }
    if (state.passwordBuf[0] == '\0') {
        state.draft.error = "Enter your cloud password on the first screen, "
                            "then save again";
        return false;
    }
    state.saving = true;
    (void)api.client().send(
        buildSetPassportElementRequest(el, state.passwordBuf));
    (void)ui;
    return true;
}

}  // namespace

void drawPassportAskPassword(cui_ctx *ui, PassportState &state, ApiWrap &api,
                             bool mock) {
    std::string bot = state.form.botName.empty() ? "This service"
                                                 : state.form.botName;
    cui_avatar_opts ao{};
    ao.size = 56;
    cui_avatar_ex(ui, bot.c_str(), &ao);
    cui_label(ui, (bot + " requests your Passport data").c_str());
    note(ui, "Your data is encrypted and only shared if you authorize it.");
    cui_input_opts io{};
    io.label = "Password";
    io.placeholder = "Cloud password";
    io.password = true;
    io.autofocus = true;
    if (!state.passwordHint.empty()) io.hint = state.passwordHint.c_str();
    if (!state.passwordError.empty()) io.error = state.passwordError.c_str();
    int flags = cui_input_ex(ui, "passport-password", state.passwordBuf,
                             sizeof(state.passwordBuf), &io);
    if (flags & CUI_CHANGED) state.passwordError.clear();
    if (flags & CUI_SUBMITTED) submitPassportPassword(ui, state, api, mock);
    if (actionRow(ui, "Next", true)) submitPassportPassword(ui, state, api, mock);
    cui_button_opts lo{};
    lo.variant = CUI_BUTTON_LINK;
    if (cui_button_ex(ui, "Forgot password?", &lo)) {
        // Recovery delegates to the shared cloud-password flow
        // (passport.md §6.5); not owned by passport/ — honest note.
        state.informText = "Password recovery opens the shared "
                           "cloud-password recovery flow (TODO P3 wiring).";
        state.box = PassportBox::Inform;
    }
}

void drawPassportCreatePassword(cui_ctx *ui, PassportState &state,
                                ApiWrap &api, bool mock) {
    std::string bot = state.form.botName.empty() ? "This service"
                                                 : state.form.botName;
    cui_label(ui, (bot + " requests your Passport data").c_str());
    note(ui, "Telegram Passport needs a cloud password to encrypt your "
             "identity data. Create one to continue.");
    if (!state.emailCodeSent) {
        note(ui, "Create a password");
        if (actionRow(ui, "Create password", true)) {
            if (mock) {
                state.hasPassword = true;
                state.screen = PassportScreen::AskPassword;
                state.toast = "Password created (mock)";
            } else {
                // L11: opens the shared PasscodeBox; not owned here.
                state.box = PassportBox::CloudPasswordSetup;
            }
        }
    } else {
        cui_label(ui, ("Confirmation code sent to " + state.emailPattern)
                          .c_str());
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        cui_row_begin(ui, &row);
        if (cui_button_ex(ui, "Cancel", nullptr)) {
            state.confirmText = "Stop password setup?";
            state.box = PassportBox::Confirm;
        }
        cui_button_opts po{};
        po.variant = CUI_BUTTON_PRIMARY;
        if (cui_button_ex(ui, "Validate", &po)) {
            state.emailCodeSent = false;
            state.hasPassword = true;
            state.screen = PassportScreen::AskPassword;
        }
        cui_box_end(ui);
    }
    (void)api;
}

void drawPassportCriticalError(cui_ctx *ui, PassportState &state) {
    note(ui, "Could not load the Passport form.");
    if (!state.formError.empty()) cui_label(ui, state.formError.c_str());
    note(ui, "Close the panel and try the link again.");
    if (actionRow(ui, "Close", false)) closePassport(state);
}

void drawPassportForm(cui_ctx *ui, PassportState &state, ApiWrap &api,
                      bool mock) {
    std::string bot = state.form.botName.empty() ? "This service"
                                                 : state.form.botName;
    cui_avatar_opts ao{};
    ao.size = 48;
    cui_avatar_ex(ui, bot.c_str(), &ao);
    cui_label(ui, (bot + " requests your Passport data").c_str());
    cui_separator(ui);
    cui_heading(ui, "Your data", 3);
    for (size_t i = 0; i < state.form.scopes.size(); i++) {
        PassportScope &scope = state.form.scopes[i];
        std::string label = std::string(scope.ready ? "✓ " : "") +
                            scopeKindTitle(scope.kind);
        if (cui_button_ex(ui, label.c_str(), nullptr)) startEditScope(state, (int)i);
        if (!scope.summary.empty()) note(ui, scope.summary.c_str());
        if (!scope.error.empty())
            cui_label(ui, ("Error: " + scope.error).c_str());
        else if (scope.summary.empty())
            note(ui, "Not filled yet");
    }
    cui_separator(ui);
    std::string consent = "Allow " + bot + " to use your data.";
    if (!state.form.privacyPolicyUrl.empty())
        consent += " See its privacy policy: " + state.form.privacyPolicyUrl;
    note(ui, consent.c_str());
    if (actionRow(ui, "Authorize", true)) {
        bool allReady = true;
        for (auto &scope : state.form.scopes) {
            const PassportElement *el = nullptr;
            for (const auto &req : scope.suitable)
                for (const auto &cand : state.elements)
                    if (cand.type == req.type && cand.present) el = &cand;
            computeScopeState(scope, el);
            if (!scope.ready) allReady = false;
        }
        if (!allReady) {
            state.toast = "Fill in all required data first";
            return;
        }
        std::vector<ElementType> types;
        for (auto &scope : state.form.scopes) {
            bool pushed = false;
            for (const auto &req : scope.suitable) {
                const PassportElement *el = findElement(state, req.type);
                if (el && el->present) {
                    types.push_back(req.type);
                    pushed = true;
                    break;
                }
            }
            if (!pushed && !scope.suitable.empty())
                types.push_back(scope.suitable[0].type);
        }
        if (mock) {
            state.informText = "Mock authorization complete — no real "
                               "data was shared.";
            state.box = PassportBox::Inform;
            return;
        }
        (void)api.client().send(buildSendPassportAuthorizationFormRequest(
            state.form.id, types));
        state.toast = "Authorizing…";
    }
    cui_button_opts co{};
    co.variant = CUI_BUTTON_GHOST;
    if (cui_button_ex(ui, "Cancel", &co)) {
        // Close is a cancel with a confirmation path (passport.md §2).
        state.confirmText = "Are you sure you want to cancel?";
        state.box = PassportBox::Confirm;
    }
}

// Scan section (L7) inside the edit-document screen.
namespace {

void drawScanSection(cui_ctx *ui, PassportState &state, ElementType type,
                     bool mock) {
    PassportElement *el = findElementMut(state, type);
    if (!el) return;
    cui_heading(ui, elementTypeTitle(type), 3);
    auto scanRow = [&](const char *slot, bool present, const char *uploadLabel) {
        cui_box row{};
        row.dir = CUI_ROW;
        row.width = CUI_FILL;
        row.gap = 8;
        row.align = CUI_ALIGN_CENTER;
        cui_row_begin(ui, &row);
        cui_label(ui, slot);
        cui_spacer(ui);
        cui_muted(ui, present ? "Uploaded" : "Missing");
        if (cui_button_ex(ui, present ? "Re-upload" : uploadLabel, nullptr)) {
            if (mock) {
                if (std::strcmp(slot, "Front side") == 0 ||
                    std::strcmp(slot, "Main page") == 0)
                    el->document.hasFrontSide = true;
                else if (std::strcmp(slot, "Reverse side") == 0)
                    el->document.hasReverseSide = true;
                else if (std::strcmp(slot, "Selfie") == 0)
                    el->document.hasSelfie = true;
                else
                    el->scanCount++;
                state.toast = "Scan added (mock)";
            } else {
                // TODO(P3): OS file picker + encrypted secure-file upload.
                // TDLib has no named inputSecureFileUploaded equivalent.
                state.informText = "Scan upload needs the OS file picker "
                                   "and secure-file upload (TODO P3).";
                state.box = PassportBox::Inform;
            }
        }
        cui_box_end(ui);
    };
    if (elementIsIdentityDocument(type)) {
        scanRow(elementTypeTitle(type) == std::string("Passport")
                    ? "Main page"
                    : "Front side",
                el->document.hasFrontSide, "Upload");
        if (elementNeedsReverseSide(type))
            scanRow("Reverse side", el->document.hasReverseSide, "Upload");
        scanRow("Selfie", el->document.hasSelfie, "Upload");
        if (el->document.translationCount > 0) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "Translations: %d file(s)",
                          el->document.translationCount);
            note(ui, buf);
        }
    }
    if (elementIsPersonalDocument(type)) {
        for (int i = 0; i < el->scanCount; i++) {
            char slot[32];
            std::snprintf(slot, sizeof slot, "Scan %d", i + 1);
            cui_box row{};
            row.dir = CUI_ROW;
            row.width = CUI_FILL;
            row.gap = 8;
            row.align = CUI_ALIGN_CENTER;
            cui_row_begin(ui, &row);
            cui_label(ui, slot);
            cui_spacer(ui);
            cui_muted(ui, "Uploaded");
            cui_button_opts xo{};
            xo.variant = CUI_BUTTON_GHOST;
            if (cui_button_ex(ui, "×", &xo)) {
                el->scanCount--;
                state.toast = "Scan deleted (restored on next upload)";
            }
            cui_box_end(ui);
        }
        if (cui_button_ex(ui, el->scanCount ? "Upload more" : "Upload scans",
                           nullptr)) {
            if (mock) {
                if (el->scanCount >= kMaxScans)
                    state.toast = "Scan limit reached (20)";
                else {
                    el->scanCount++;
                    state.toast = "Scan added (mock)";
                }
            } else {
                state.informText = "Scan upload needs the OS file picker "
                                   "and secure-file upload (TODO P3).";
                state.box = PassportBox::Inform;
            }
        }
    }
    (void)mock;
}

bool nativeNameRequired(const PassportState &state) {
    if (state.editingScope < 0) return false;
    const PassportScope &scope = state.form.scopes[state.editingScope];
    ElementType type = editingTypeFor(state);
    for (const auto &r : scope.suitable)
        if (r.type == type) return r.nativeNameRequired;
    return false;
}

}  // namespace

void drawPassportEditDocument(cui_ctx *ui, PassportState &state, ApiWrap &api,
                              bool mock) {
    ElementType type = editingTypeFor(state);
    PassportScope *scope =
        state.editingScope >= 0 ? &state.form.scopes[state.editingScope]
                                : nullptr;
    if (scope) {
        cui_heading(ui, scopeKindTitle(scope->kind), 2);
        const PassportElement *stored = findElement(state, type);
        if (stored && !stored->serverError.empty())
            cui_label(ui, stored->serverError.c_str());
    }
    if (elementIsIdentityDocument(type) || elementIsPersonalDocument(type))
        drawScanSection(ui, state, type, mock);
    PassportEditDraft &d = state.draft;
    if (scope && scope->kind == ScopeKind::PersonalDetails) {
        cui_heading(ui, "Personal details", 3);
        if (inputRowDirty(ui, "pp-first", d.firstName, sizeof d.firstName,
                          "First name", "John"))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-middle", d.middleName, sizeof d.middleName,
                          "Middle name", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-last", d.lastName, sizeof d.lastName,
                          "Last name", "Smith"))
            d.dirty = true;
        if (nativeNameRequired(state)) {
            cui_heading(ui, "Name in the language of your residence", 3);
            if (inputRowDirty(ui, "pp-nfirst", d.nativeFirstName,
                              sizeof d.nativeFirstName, "First name (native)",
                              ""))
                d.dirty = true;
            if (inputRowDirty(ui, "pp-nmiddle", d.nativeMiddleName,
                              sizeof d.nativeMiddleName,
                              "Middle name (native)", ""))
                d.dirty = true;
            if (inputRowDirty(ui, "pp-nlast", d.nativeLastName,
                              sizeof d.nativeLastName, "Last name (native)",
                              ""))
                d.dirty = true;
        }
        if (inputRowDirty(ui, "pp-birth", d.birthDate, sizeof d.birthDate,
                          "Birth date", "DD.MM.YYYY"))
            d.dirty = true;
        cui_label(ui, "Gender");
        if (cui_radio_ex(ui, "Male", &d.gender, 0, nullptr)) d.dirty = true;
        if (cui_radio_ex(ui, "Female", &d.gender, 1, nullptr)) d.dirty = true;
        if (inputRowDirty(ui, "pp-country", d.countryCode,
                          sizeof d.countryCode, "Country code", "US"))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-residence", d.residenceCountryCode,
                          sizeof d.residenceCountryCode,
                          "Residence country code", "US"))
            d.dirty = true;
    } else if (scope && scope->kind == ScopeKind::Identity) {
        cui_heading(ui, "Document details", 3);
        if (inputRowDirty(ui, "pp-docnum", d.docNumber, sizeof d.docNumber,
                          "Document number", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-expiry", d.expiryDate, sizeof d.expiryDate,
                          "Expiry date", "DD.MM.YYYY (optional)"))
            d.dirty = true;
    } else if (scope && scope->kind == ScopeKind::AddressDetails) {
        cui_heading(ui, "Address", 3);
        if (inputRowDirty(ui, "pp-street1", d.streetLine1,
                          sizeof d.streetLine1, "Street line 1", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-street2", d.streetLine2,
                          sizeof d.streetLine2, "Street line 2", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-city", d.city, sizeof d.city, "City", ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-state", d.state, sizeof d.state, "State",
                          ""))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-country2", d.countryCode,
                          sizeof d.countryCode, "Country code", "US"))
            d.dirty = true;
        if (inputRowDirty(ui, "pp-postcode", d.postcode, sizeof d.postcode,
                          "Postcode", ""))
            d.dirty = true;
    }
    if (!d.error.empty()) cui_label(ui, d.error.c_str());
    if (actionRow(ui, "Save", true)) (void)saveEdit(ui, state, api, mock);
    const PassportElement *stored = findElement(state, type);
    if (stored && stored->present) {
        cui_button_opts del{};
        del.variant = CUI_BUTTON_DANGER;
        del.full_width = true;
        if (cui_button_ex(ui, "Delete", &del)) {
            state.box = PassportBox::DeleteConfirm;
            state.draft.deleteAlsoDetails = false;
        }
    }
}

void drawPassportEditContact(cui_ctx *ui, PassportState &state, ApiWrap &api,
                             bool mock) {
    PassportScope *scope =
        state.editingScope >= 0 ? &state.form.scopes[state.editingScope]
                                : nullptr;
    bool isPhone = scope && scope->kind == ScopeKind::Phone;
    cui_heading(ui, isPhone ? "Phone number" : "Email address", 2);
    const PassportElement *stored = nullptr;
    if (scope)
        for (const auto &req : scope->suitable) {
            const PassportElement *e = findElement(state, req.type);
            if (e && e->present) stored = e;
        }
    // "Use existing" — the account's own phone/email when it differs.
    if (cui_button_ex(ui,
                      isPhone ? "Use existing +1 555 0100"
                              : "Use existing user@example.com",
                      nullptr)) {
        if (mock) {
            std::snprintf(state.draft.phone, sizeof state.draft.phone,
                          "+15550100");
            std::snprintf(state.draft.email, sizeof state.draft.email,
                          "user@example.com");
            state.draft.dirty = true;
        } else {
            state.informText = "Reading the account's own phone/email "
                               "needs the account data (TODO P3).";
            state.box = PassportBox::Inform;
        }
    }
    if (isPhone)
        inputRow(ui, "pp-phone", state.draft.phone, sizeof state.draft.phone,
                 "New phone", "+1 ...");
    else
        inputRow(ui, "pp-email", state.draft.email, sizeof state.draft.email,
                 "New email", "you@example.com");
    note(ui, "A verification code will be sent to confirm it.");
    if (!state.draft.error.empty()) cui_label(ui, state.draft.error.c_str());
    if (actionRow(ui, "Save", true)) (void)saveEdit(ui, state, api, mock);
    if (stored && stored->present) {
        cui_button_opts del{};
        del.variant = CUI_BUTTON_DANGER;
        del.full_width = true;
        if (cui_button_ex(ui, "Delete", &del))
            state.box = PassportBox::DeleteConfirm;
    }
}

void drawPassportBoxes(cui_ctx *ui, PassportState &state, ApiWrap &api,
                       bool mock) {
    switch (state.box) {
        case PassportBox::None:
            return;
        case PassportBox::DocTypeChooser: {
            if (state.editingScope < 0) {
                state.box = PassportBox::None;
                return;
            }
            const PassportScope &scope = state.form.scopes[state.editingScope];
            cui_heading(ui,
                        scope.kind == ScopeKind::Identity
                            ? "Identity document"
                            : "Address document",
                        3);
            cui_label(ui, "Document type");
            std::vector<const char *> items;
            for (const auto &req : scope.suitable)
                items.push_back(elementTypeTitle(req.type));
            if (!items.empty())
                cui_radio_group(ui, "pp-doctype", items.data(),
                                (int)items.size(), &state.draft.docTypeChoice);
            note(ui, "Choose the document type you want to upload.");
            cui_button_opts up{};
            up.variant = CUI_BUTTON_PRIMARY;
            up.disabled = state.draft.docTypeChoice < 0;
            if (cui_button_ex(ui, "Upload document", &up)) {
                // Opens the edit screen for the chosen type.
                ElementType chosen =
                    scope.suitable[state.draft.docTypeChoice].type;
                const PassportElement *el = findElement(state, chosen);
                fillDraftFromElement(state.draft, el, chosen);
                state.box = PassportBox::None;
                state.screen = PassportScreen::EditDocument;
            }
            if (cui_button_ex(ui, "Cancel", nullptr)) {
                state.box = PassportBox::None;
                state.editingScope = -1;
            }
            return;
        }
        case PassportBox::DeleteConfirm: {
            ElementType type = editingTypeFor(state);
            std::string text = "Are you sure you want to delete this " +
                               std::string(elementTypeTitle(type)) + "?";
            cui_label(ui, text.c_str());
            if (elementIsIdentityDocument(type) ||
                elementIsPersonalDocument(type)) {
                cui_checkbox_ex(ui, "Also delete personal details",
                                &state.draft.deleteAlsoDetails, nullptr);
            }
            cui_button_opts del{};
            del.variant = CUI_BUTTON_DANGER;
            if (cui_button_ex(ui, "Delete", &del)) {
                if (mock) {
                    for (auto &e : state.elements)
                        if (e.type == type) {
                            e.present = false;
                            e.details = PersonalDetails{};
                            e.document = IdentityDocument{};
                            e.address = AddressDetails{};
                        }
                    if (state.draft.deleteAlsoDetails)
                        for (auto &e : state.elements)
                            if (e.type == ElementType::PersonalDetails)
                                e.present = false;
                    for (auto &s : state.form.scopes) {
                        const PassportElement *found = nullptr;
                        for (const auto &req : s.suitable)
                            for (const auto &cand : state.elements)
                                if (cand.type == req.type && cand.present)
                                    found = &cand;
                        computeScopeState(s, found);
                    }
                    state.box = PassportBox::None;
                    state.editingScope = -1;
                    state.screen = PassportScreen::Form;
                    state.toast = "Deleted (mock)";
                } else {
                    state.saving = true;
                    (void)api.client().send(
                        buildDeletePassportElementRequest(type));
                    state.box = PassportBox::None;
                    state.editingScope = -1;
                    state.screen = PassportScreen::Form;
                }
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.box = PassportBox::None;
            return;
        }
        case PassportBox::VerifyPhone:
        case PassportBox::VerifyEmail: {
            bool isPhone = state.box == PassportBox::VerifyPhone;
            cui_heading(ui, isPhone ? "Phone number" : "Email", 3);
            cui_label(ui, isPhone
                             ? "Enter the code sent to your phone"
                             : "Enter the code sent to your email");
            cui_input_opts io{};
            io.label = "Code";
            io.placeholder = "123456";
            int flags = cui_input_ex(ui, "pp-verify-code", state.codeBuf,
                                     sizeof(state.codeBuf), &io);
            bool submit = (flags & CUI_SUBMITTED) != 0 ||
                          std::strlen(state.codeBuf) >= 6;
            if (isPhone)
                note(ui, "Phone verification for Passport values has no "
                         "TDLib call in 1.8.71 (TODO P3).");
            else if (cui_button_ex(ui, "Resend", nullptr)) {
                if (mock) {
                    state.toast = "Code re-sent (mock)";
                } else {
                    (void)api.client().send(
                        buildResendEmailAddressVerificationCodeRequest());
                    state.toast = "Code re-sent";
                }
            }
            if (submit || actionRow(ui, "Submit", true)) {
                if (mock) {
                    state.box = PassportBox::None;
                    state.codeBuf[0] = '\0';
                    state.toast = "Verified (mock)";
                } else if (!isPhone) {
                    // Clear the buffer first so the auto-submit at 6
                    // chars cannot re-send on the next frame.
                    std::string code = state.codeBuf;
                    state.codeBuf[0] = '\0';
                    state.saving = true;
                    (void)api.client().send(
                        buildCheckEmailAddressVerificationCodeRequest(code));
                } else {
                    state.informText =
                        "Phone verification for Passport values is not "
                        "available through TDLib 1.8.71 (TODO P3).";
                    state.box = PassportBox::Inform;
                }
            }
            if (cui_button_ex(ui, "Cancel", nullptr)) {
                state.box = PassportBox::None;
                state.codeBuf[0] = '\0';
            }
            return;
        }
        case PassportBox::CloudPasswordSetup: {
            cui_heading(ui, "Create a cloud password", 3);
            note(ui, "Password setup opens the shared cloud-password flow. "
                     "That flow lives outside passport/ and is not wired "
                     "here yet (TODO P3).");
            cui_button_opts dis{};
            dis.disabled = true;
            (void)cui_button_ex(ui, "Create password", &dis);
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.box = PassportBox::None;
            return;
        }
        case PassportBox::Confirm: {
            cui_label(ui, state.confirmText.c_str());
            cui_button_opts go{};
            go.variant = CUI_BUTTON_PRIMARY;
            if (cui_button_ex(ui, "Continue", &go)) {
                state.box = PassportBox::None;
                // The only Confirm use in this slice is cancel-with-
                // unsaved-changes: discard the draft and return to L4.
                state.draft = PassportEditDraft{};
                state.editingScope = -1;
                state.screen = PassportScreen::Form;
            }
            if (cui_button_ex(ui, "Cancel", nullptr))
                state.box = PassportBox::None;
            return;
        }
        case PassportBox::Inform: {
            cui_label(ui, state.informText.c_str());
            if (cui_button_ex(ui, "OK", nullptr)) state.box = PassportBox::None;
            return;
        }
    }
}

bool drawPassportDialog(cui_ctx *ui, PassportState &state,
                        data::Session &session, ApiWrap &api, bool mock) {
    (void)session;
    if (!state.open) return false;
    showToast(ui, state);
    cui_dialog_opts dopts{};
    dopts.width = 392;  // passport.style:37 passportPanelSize
    bool open = state.open;
    if (!cui_dialog_begin(ui, "Telegram Passport", &open, &dopts))
        return false;
    state.open = open;
    if (!open) {
        cui_dialog_end(ui);
        closePassport(state);
        return false;
    }
    if (!mock && !state.formRequested && state.form.id == 0) {
        // First paint: fetch the authorization form for the tg:// link.
        state.formRequested = true;
        (void)api.client().send(buildGetPassportAuthorizationFormRequest(
            state.form.botUserId, state.form.scope, state.form.publicKey,
            state.form.nonce));
    }
    if (state.screen == PassportScreen::EditDocument ||
        state.screen == PassportScreen::EditContact) {
        cui_button_opts bo{};
        bo.variant = CUI_BUTTON_GHOST;
        if (cui_button_ex(ui, "< Back", &bo)) cancelEditScope(state);
    }
    cui_scroll_opts sc{};
    sc.id = "passport-scroll";
    cui_scroll_begin(ui, &sc);
    switch (state.screen) {
        case PassportScreen::None: break;
        case PassportScreen::AskPassword:
            drawPassportAskPassword(ui, state, api, mock);
            break;
        case PassportScreen::CreatePassword:
            drawPassportCreatePassword(ui, state, api, mock);
            break;
        case PassportScreen::CriticalError:
            drawPassportCriticalError(ui, state);
            break;
        case PassportScreen::Form:
            drawPassportForm(ui, state, api, mock);
            break;
        case PassportScreen::EditDocument:
            drawPassportEditDocument(ui, state, api, mock);
            break;
        case PassportScreen::EditContact:
            drawPassportEditContact(ui, state, api, mock);
            break;
    }
    cui_scroll_end(ui);
    drawPassportBoxes(ui, state, api, mock);
    showToast(ui, state);
    cui_dialog_end(ui);
    return state.open;
}

}  // namespace telim::passport
