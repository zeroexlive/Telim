// Telim wallet — toncenter HTTP request/response codecs. See toncenter.h.
//
// JSON goes through Telim's own dependency-free parser (src/json.h):
// int64 values arrive as strings in toncenter responses, int32/double
// as numbers, exactly the shapes the parser distinguishes.

#include "wallet/toncenter.h"

#include "json.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace telim::wallet {
namespace {

using telim::Json;

bool Usable(double value) {
    return std::isfinite(value) && value > 0.;
}

std::string Upper(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string Lower(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool IsHex64(const std::string &text) {
    if (text.size() != 64) {
        return false;
    }
    for (char c : text) {
        const bool hex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
                         (c >= 'A' && c <= 'F');
        if (!hex) {
            return false;
        }
    }
    return true;
}

// Strictly parses a non-negative int64 from a JSON value that may be a
// string of digits or an integral number (toncenter returns balances
// both ways). Anything else — negatives, fractions, trailing junk,
// overflow — is rejected.
std::optional<int64_t> ParseNonNegative(const Json *value) {
    if (!value) {
        return std::nullopt;
    }
    if (value->type == Json::Type::Number) {
        if (value->isInt) {
            return value->integer >= 0
                       ? std::make_optional(value->integer)
                       : std::optional<int64_t>();
        }
        const double d = value->number;
        if (d < 0. || d > 9007199254740992.0 || d != std::floor(d)) {
            return std::nullopt;
        }
        return static_cast<int64_t>(d);
    }
    if (value->type == Json::Type::String) {
        const std::string &s = value->str;
        if (s.empty()) {
            return std::nullopt;
        }
        uint64_t acc = 0;
        for (char c : s) {
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            const uint64_t digit = static_cast<uint64_t>(c - '0');
            if (acc > (UINT64_MAX - digit) / 10) {
                return std::nullopt;
            }
            acc = acc * 10 + digit;
        }
        if (acc > static_cast<uint64_t>(INT64_MAX)) {
            return std::nullopt;
        }
        return static_cast<int64_t>(acc);
    }
    return std::nullopt;
}

// Strictly parses a signed int64 from a JSON string of an optional '-'
// followed by digits. Used for total_fees, which toncenter returns as
// a decimal string.
std::optional<int64_t> ParseStrictInt64String(const Json *value) {
    if (!value || value->type != Json::Type::String) {
        return std::nullopt;
    }
    const std::string &s = value->str;
    if (s.empty()) {
        return std::nullopt;
    }
    size_t i = 0;
    bool negative = false;
    if (s[0] == '-') {
        negative = true;
        i = 1;
        if (s.size() == 1) {
            return std::nullopt;
        }
    }
    uint64_t acc = 0;
    const uint64_t limit =
        negative ? static_cast<uint64_t>(INT64_MAX) + 1
                 : static_cast<uint64_t>(INT64_MAX);
    for (; i < s.size(); ++i) {
        const char c = s[i];
        if (c < '0' || c > '9') {
            return std::nullopt;
        }
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (acc > (limit - digit) / 10) {
            return std::nullopt;
        }
        acc = acc * 10 + digit;
    }
    if (negative) {
        return acc == static_cast<uint64_t>(INT64_MAX) + 1
                   ? std::make_optional(INT64_MIN)
                   : std::make_optional(-static_cast<int64_t>(acc));
    }
    return static_cast<int64_t>(acc);
}

// Reads a JSON number as an int64 when it is integral (int or a whole
// double). Used for phase exit/result codes.
std::optional<int64_t> ParseIntegralNumber(const Json *value) {
    if (!value || value->type != Json::Type::Number) {
        return std::nullopt;
    }
    if (value->isInt) {
        return value->integer;
    }
    const double d = value->number;
    if (!std::isfinite(d) || d != std::floor(d) || d < -2147483648.0 ||
        d > 2147483647.0) {
        return std::nullopt;
    }
    return static_cast<int64_t>(d);
}

bool ParseJson(const std::string &text, Json &out) {
    return telim::jsonParse(text, out);
}

// ---------------------------------------------------------------------- NFT

struct FragmentCollection {
    const char *raw;      // canonical lowercase workchain:64-hex
    const char *segment;  // Fragment URL segment
    NftKind kind;
};

// Fragment collection table. Data, not behaviour: the two collection
// addresses are read from the reference source
// Telegram/SourceFiles/gram/api/gram_api_nft.cpp (kFragmentCollections)
// and recorded here in canonical lowercase form. Do not guess or extend
// them: a gift/number/username is what its Fragment collection says it
// is, and an address one hex digit off is a different collection.
constexpr FragmentCollection kFragmentCollections[] = {
    {
        "0:0e41dc1dc3c9067ed24248580e12b3359818d83dee0304fabcf80845eafafdb2",
        "number",
        NftKind::TelegramNumber,
    },
    {
        "0:80d78a35f955a14b679faa887ff4cd5bfc0f43b4a4eea2a7e6927f3701b273c2",
        "username",
        NftKind::TelegramUsername,
    },
};

const FragmentCollection *FragmentEntry(const std::string &collection) {
    const std::string raw = Upper(collection);
    for (const auto &entry : kFragmentCollections) {
        if (raw == Upper(entry.raw)) {
            return &entry;
        }
    }
    return nullptr;
}

bool IsSlugChar(char c) {
    return c == '_' || c == '-' ||
           ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9'));
}

std::string FragmentSlug(const std::string &uri, const std::string &segment) {
    const std::string prefix =
        "https://nft.fragment.com/" + segment + "/";
    if (uri.rfind(prefix, 0) != 0) {
        return std::string();
    }
    std::string slug = uri.substr(prefix.size());
    const std::string extension = ".json";
    if (slug.size() >= extension.size() &&
        slug.compare(slug.size() - extension.size(), extension.size(),
                     extension) == 0) {
        slug.resize(slug.size() - extension.size());
    }
    if (slug.empty()) {
        return std::string();
    }
    for (char c : slug) {
        if (c != '.' && !IsSlugChar(c)) {
            return std::string();
        }
    }
    return slug;
}

std::string FragmentMediaSlug(
    const std::string &url,
    const std::string &segment) {
    const std::string prefix =
        "https://nft.fragment.com/" + segment + "/";
    if (url.rfind(prefix, 0) != 0) {
        return std::string();
    }
    std::string slug = url.substr(prefix.size());
    const size_t dot = slug.find('.');
    if (dot != std::string::npos) {
        slug.resize(dot);
    }
    if (slug.empty()) {
        return std::string();
    }
    for (char c : slug) {
        if (!IsSlugChar(c)) {
            return std::string();
        }
    }
    return slug;
}

std::string MediaSlug(const NftItem &item, const std::string &segment) {
    const std::optional<NftWebDocument> *documents[] = {
        &item.image, &item.lottie, &item.imageSmall, &item.contentUrl,
    };
    for (const auto *document : documents) {
        if (*document) {
            std::string slug =
                FragmentMediaSlug((*document)->url, segment);
            if (!slug.empty()) {
                return slug;
            }
        }
    }
    return std::string();
}

std::string KeyFromName(const std::string &name, NftKind kind) {
    if (kind == NftKind::TelegramUsername) {
        const std::string key =
            !name.empty() && name[0] == '@' ? name.substr(1) : name;
        if (key.empty()) {
            return std::string();
        }
        for (char c : key) {
            if (c != '_' && !IsSlugChar(c)) {
                return std::string();
            }
        }
        return key;
    }
    if (kind == NftKind::TelegramNumber) {
        if (name.empty() || name[0] != '+') {
            return std::string();
        }
        std::string result;
        for (size_t i = 1; i < name.size(); ++i) {
            const char c = name[i];
            if (c >= '0' && c <= '9') {
                result += c;
            } else if (c != ' ') {
                return std::string();
            }
        }
        return result;
    }
    return std::string();
}

std::optional<NftItem> ParseNftItem(const Json &object) {
    if (object.type != Json::Type::Object) {
        return std::nullopt;
    }
    const std::string address =
        CanonicalRawAddress(object.find("address")
                                ? object.find("address")->asString()
                                : std::string());
    if (address.empty()) {
        return std::nullopt;
    }
    NftItem result;
    result.address = address;
    if (const Json *index = object.find("index")) {
        if (index->type == Json::Type::String) {
            result.index = index->str;
        }
    }
    if (const Json *collection = object.find("collection_address")) {
        result.collection = CanonicalRawAddress(collection->asString());
    }
    if (const Json *owner = object.find("real_owner")) {
        result.realOwner = CanonicalRawAddress(owner->asString());
    }
    if (const Json *content = object.find("content")) {
        if (content->type == Json::Type::Object) {
            if (const Json *uri = content->find("uri")) {
                if (uri->type == Json::Type::String) {
                    result.contentUri = uri->str;
                }
            }
            if (const Json *domain = content->find("domain")) {
                if (domain->type == Json::Type::String) {
                    result.domain = domain->str;
                }
            }
        }
    }
    if (const Json *onSale = object.find("on_sale")) {
        result.onSale = onSale->asBool(false);
    }
    ClassifyNftKind(result);
    return result;
}

// ------------------------------------------------------------------- stream

void AppendAccount(
    std::vector<std::string> &accounts,
    const Json *value) {
    if (!value || value->type != Json::Type::String || value->str.empty()) {
        return;
    }
    if (std::find(accounts.begin(), accounts.end(), value->str) ==
        accounts.end()) {
        accounts.push_back(value->str);
    }
}

StreamEvent ReadAccountStateEvent(const Json &object) {
    const Json *account = object.find("account");
    if (!account || account->type != Json::Type::String ||
        account->str.empty()) {
        return StreamEvent();
    }
    const Json *state = object.find("state");
    if (!state || state->type != Json::Type::Object) {
        return StreamEvent();
    }
    const Json *balance = state->find("balance");
    if (!balance || balance->type != Json::Type::String) {
        return StreamEvent();
    }
    StreamEvent result;
    result.kind = StreamEventKind::AccountState;
    AppendAccount(result.accounts, account);
    return result;
}

StreamEvent ReadTransactionsEvent(const Json &object) {
    const Json *hash = object.find("trace_external_hash_norm");
    const Json *transactions = object.find("transactions");
    if (!hash || hash->type != Json::Type::String ||
        !transactions || transactions->type != Json::Type::Array) {
        return StreamEvent();
    }
    StreamEvent result;
    result.kind = StreamEventKind::Transactions;
    for (const auto &entry : transactions->arr) {
        if (entry.type != Json::Type::Object) {
            continue;
        }
        AppendAccount(result.accounts, entry.find("account"));
    }
    return result;
}

StreamEvent ReadTraceInvalidatedEvent(const Json &object) {
    const Json *hash = object.find("trace_external_hash_norm");
    if (!hash || hash->type != Json::Type::String) {
        return StreamEvent();
    }
    StreamEvent result;
    result.kind = StreamEventKind::TraceInvalidated;
    return result;
}

// ------------------------------------------------------------------ emulate

// A phase succeeds when its `success` flag is true and its code is one
// of the allowed values. Both fields must be present and typed.
bool PhaseSucceeded(
    const Json &description,
    const char *phaseKey,
    const char *codeKey,
    bool (*codeAllowed)(int64_t)) {
    const Json *phase = description.find(phaseKey);
    if (!phase || phase->type != Json::Type::Object) {
        return false;
    }
    const Json *success = phase->find("success");
    const Json *code = phase->find(codeKey);
    if (!success || success->type != Json::Type::Bool ||
        !success->boolean) {
        return false;
    }
    const auto parsed = ParseIntegralNumber(code);
    return parsed.has_value() && codeAllowed(*parsed);
}

}  // namespace

// ------------------------------------------------------------------- plumbing

std::optional<ApiError> ParseApiError(const std::string &json) {
    Json document;
    if (!ParseJson(json, document) ||
        document.type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *error = document.find("error");
    if (!error || error->type != Json::Type::String) {
        return std::nullopt;
    }
    ApiError result;
    result.message = error->str;
    if (const Json *code = document.find("code")) {
        if (code->type == Json::Type::Number) {
            result.code = static_cast<int>(code->asInt(0));
        }
    }
    return result;
}

std::string PercentEncoded(const std::string &value) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : value) {
        const bool unreserved =
            (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' ||
            c == '~';
        if (unreserved) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[(c >> 4) & 0xF];
            out += kHex[c & 0xF];
        }
    }
    return out;
}

// -------------------------------------------------------------------- account

HttpRequest AddressInformationRequest(const std::string &address) {
    HttpRequest result;
    result.post = false;
    result.endpoint = "/api/v2/getAddressInformation";
    result.query = "address=" + PercentEncoded(address);
    return result;
}

std::optional<AddressFunds> ParseAddressFunds(const std::string &json) {
    Json document;
    if (!ParseJson(json, document) ||
        document.type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *ok = document.find("ok");
    const Json *result = document.find("result");
    if (!ok || ok->type != Json::Type::Bool || !ok->boolean || !result ||
        result->type != Json::Type::Object) {
        return std::nullopt;
    }
    const auto balance = ParseNonNegative(result->find("balance"));
    if (!balance) {
        return std::nullopt;
    }
    // A missing lt counts as used (neverUsed stays false); lt == 0 means
    // the account was never used.
    bool neverUsed = false;
    if (const Json *last = result->find("last_transaction_id")) {
        if (last->type == Json::Type::Object) {
            const auto lt = ParseNonNegative(last->find("lt"));
            neverUsed = lt.has_value() && *lt == 0;
        }
    }
    return AddressFunds{
        .balanceNano = *balance,
        .neverUsed = neverUsed,
    };
}

// ---------------------------------------------------------------------- rates

std::optional<CurrencyRates> MakeCurrencyRates(
    const std::vector<CurrencyRateEntry> &entries) {
    CurrencyRates result;
    for (const auto &entry : entries) {
        if (Usable(entry.value)) {
            result.values.emplace(Upper(entry.code), entry.value);
        }
    }
    if (result.values.empty()) {
        return std::nullopt;
    }
    return result;
}

std::optional<double> ComputePerGram(
    const CurrencyRates &rates,
    const std::string &code,
    double usdPerGram) {
    const auto i = rates.values.find(Upper(code));
    if (i == rates.values.end() || !Usable(usdPerGram)) {
        return std::nullopt;
    }
    const double result = i->second * usdPerGram;
    if (!Usable(result)) {
        return std::nullopt;
    }
    return result;
}

// ------------------------------------------------------------------------ NFT

std::string CanonicalRawAddress(const std::string &text) {
    const size_t colon = text.find(':');
    if (colon == std::string::npos) {
        return std::string();
    }
    const std::string hash = text.substr(colon + 1);
    if (!IsHex64(hash)) {
        return std::string();
    }
    const std::string workchainText = text.substr(0, colon);
    if (workchainText.empty()) {
        return std::string();
    }
    size_t i = 0;
    bool negative = false;
    if (workchainText[0] == '-') {
        negative = true;
        i = 1;
        if (workchainText.size() == 1) {
            return std::string();
        }
    } else if (workchainText[0] == '+') {
        return std::string();
    }
    int64_t workchain = 0;
    for (; i < workchainText.size(); ++i) {
        const char c = workchainText[i];
        if (c < '0' || c > '9') {
            return std::string();
        }
        workchain = workchain * 10 + (c - '0');
        if (workchain > 1000000) {
            return std::string();
        }
    }
    if (negative) {
        workchain = -workchain;
    }
    return std::to_string(workchain) + ':' + Lower(hash);
}

void ClassifyNftKind(NftItem &item) {
    // Numbers and usernames are gated by their one authoritative
    // collection.
    if (const auto *entry = FragmentEntry(item.collection)) {
        item.kind = entry->kind;
        item.key = FragmentSlug(item.contentUri, entry->segment);
        if (item.key.empty()) {
            item.key = MediaSlug(item, entry->segment);
        }
        if (item.key.empty()) {
            item.key = KeyFromName(item.name, entry->kind);
        }
    }
}

HttpRequest NftItemByAddressRequest(const std::string &item) {
    HttpRequest result;
    result.post = false;
    result.endpoint = "/api/v3/nft/items";
    result.query = "address=" + PercentEncoded(Upper(item));
    return result;
}

std::optional<NftPage> ParseNftItems(const std::string &json, int limit) {
    if (limit < 1) {
        return std::nullopt;
    }
    if (ParseApiError(json)) {
        return std::nullopt;
    }
    Json document;
    if (!ParseJson(json, document) ||
        document.type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *itemsValue = document.find("nft_items");
    if (!itemsValue || itemsValue->type != Json::Type::Array) {
        return std::nullopt;
    }
    NftPage page;
    for (const auto &value : itemsValue->arr) {
        auto item = ParseNftItem(value);
        if (!item) {
            return std::nullopt;
        }
        page.list.push_back(std::move(*item));
    }
    page.hasNext =
        static_cast<int>(itemsValue->arr.size()) >= limit;
    return page;
}

// --------------------------------------------------------------------- stream

std::optional<StreamEndpoint> ParseStreamEndpoint(const std::string &url) {
    constexpr int kSecurePort = 443;
    constexpr int kMaxPort = 65535;
    const size_t schemeEnd = url.find("://");
    if (schemeEnd == std::string::npos) {
        return std::nullopt;
    }
    const std::string scheme = Lower(url.substr(0, schemeEnd));
    if (scheme != "wss" && scheme != "https") {
        return std::nullopt;
    }
    const std::string rest = url.substr(schemeEnd + 3);
    if (rest.empty()) {
        return std::nullopt;
    }
    // Authority runs to the first '/', '?' or '#'.
    size_t authorityEnd = rest.find_first_of("/?#");
    if (authorityEnd == std::string::npos) {
        authorityEnd = rest.size();
    }
    const std::string authority = rest.substr(0, authorityEnd);
    if (authority.empty() || authority.find('@') != std::string::npos) {
        return std::nullopt;
    }
    std::string host;
    int port = kSecurePort;
    if (authority[0] == '[') {
        // Bracketed IPv6 literal.
        const size_t close = authority.find(']');
        if (close == std::string::npos) {
            return std::nullopt;
        }
        host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') {
                return std::nullopt;
            }
            const std::string portText = authority.substr(close + 2);
            if (portText.empty()) {
                return std::nullopt;
            }
            port = 0;
            for (char c : portText) {
                if (c < '0' || c > '9') {
                    return std::nullopt;
                }
                port = port * 10 + (c - '0');
                if (port > kMaxPort) {
                    return std::nullopt;
                }
            }
        }
    } else {
        const size_t colon = authority.find(':');
        if (colon != std::string::npos) {
            if (authority.find(':', colon + 1) != std::string::npos) {
                return std::nullopt;
            }
            host = authority.substr(0, colon);
            const std::string portText = authority.substr(colon + 1);
            if (portText.empty()) {
                return std::nullopt;
            }
            port = 0;
            for (char c : portText) {
                if (c < '0' || c > '9') {
                    return std::nullopt;
                }
                port = port * 10 + (c - '0');
                if (port > kMaxPort) {
                    return std::nullopt;
                }
            }
        } else {
            host = authority;
        }
    }
    if (host.empty() || port < 1 || port > kMaxPort) {
        return std::nullopt;
    }
    for (unsigned char c : rest) {
        if (c <= ' ') {
            return std::nullopt;
        }
    }
    StreamEndpoint result;
    result.host = Lower(host);
    result.port = port;
    std::string target;
    if (authorityEnd < rest.size() && rest[authorityEnd] == '/') {
        size_t end = rest.find_first_of("?#", authorityEnd);
        if (end == std::string::npos) {
            end = rest.size();
        }
        target = rest.substr(authorityEnd, end - authorityEnd);
        if (end < rest.size() && rest[end] == '?') {
            size_t queryEnd = rest.find('#', end);
            if (queryEnd == std::string::npos) {
                queryEnd = rest.size();
            }
            target += rest.substr(end, queryEnd - end);
        }
    } else if (authorityEnd < rest.size() && rest[authorityEnd] == '?') {
        size_t queryEnd = rest.find('#', authorityEnd);
        if (queryEnd == std::string::npos) {
            queryEnd = rest.size();
        }
        target = "/" + rest.substr(authorityEnd, queryEnd - authorityEnd);
    } else {
        target = "/";
    }
    result.requestTarget = target.empty() ? "/" : target;
    return result;
}

std::string StreamEndpointLabel(const StreamEndpoint &endpoint) {
    return endpoint.host + ':' + std::to_string(endpoint.port);
}

StreamEvent ParseStreamEvent(const std::string &frame) {
    Json document;
    if (!ParseJson(frame, document) ||
        document.type != Json::Type::Object) {
        return StreamEvent();
    }
    const Json *type = document.find("type");
    if (!type || type->type != Json::Type::String) {
        return StreamEvent();
    }
    if (type->str == "account_state_change") {
        return ReadAccountStateEvent(document);
    }
    if (type->str == "transactions") {
        return ReadTransactionsEvent(document);
    }
    if (type->str == "trace_invalidated") {
        return ReadTraceInvalidatedEvent(document);
    }
    return StreamEvent();
}

std::string StreamSubscribeMessage(const std::string &account, uint32_t id) {
    Json object = Json::makeObj();
    object.set("operation", Json::makeStr("subscribe"));
    object.set("id", Json::makeStr("sub-" + std::to_string(id)));
    Json types = Json::makeArr();
    types.push(Json::makeStr("account_state_change"));
    types.push(Json::makeStr("transactions"));
    object.set("types", std::move(types));
    Json addresses = Json::makeArr();
    addresses.push(Json::makeStr(account));
    object.set("addresses", std::move(addresses));
    object.set("min_finality", Json::makeStr("pending"));
    return object.dump();
}

std::string StreamPingMessage(uint32_t id) {
    Json object = Json::makeObj();
    object.set("operation", Json::makeStr("ping"));
    object.set("id", Json::makeStr("ping-" + std::to_string(id)));
    return object.dump();
}

// -------------------------------------------------------------------- emulate

HttpRequest EmulateTraceRequest(const std::string &bocBase64) {
    Json body = Json::makeObj();
    body.set("boc", Json::makeStr(bocBase64));
    body.set("ignore_chksig", Json::makeBool(true));
    body.set("include_code_data", Json::makeBool(false));
    body.set("include_address_book", Json::makeBool(false));
    body.set("include_metadata", Json::makeBool(false));
    body.set("with_actions", Json::makeBool(true));
    body.set("mc_block_seqno", Json());
    HttpRequest result;
    result.post = true;
    result.endpoint = "/api/emulate/v1/emulateTrace";
    result.payload = body.dump();
    return result;
}

std::optional<EmulatedTrace> ParseEmulatedTrace(const std::string &json) {
    Json document;
    if (!ParseJson(json, document) ||
        document.type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *trace = document.find("trace");
    if (!trace || trace->type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *hash = trace->find("tx_hash");
    if (!hash || hash->type != Json::Type::String || hash->str.empty()) {
        return std::nullopt;
    }
    const Json *transactions = document.find("transactions");
    if (!transactions || transactions->type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *root = transactions->find(hash->str.c_str());
    if (!root || root->type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *account = root->find("account");
    const Json *fees = root->find("total_fees");
    if (!account || account->type != Json::Type::String ||
        account->str.empty() || !fees) {
        return std::nullopt;
    }
    const auto feeNano = ParseStrictInt64String(fees);
    if (!feeNano || *feeNano < 0) {
        return std::nullopt;
    }
    const Json *description = root->find("description");
    if (!description || description->type != Json::Type::Object) {
        return std::nullopt;
    }
    const Json *aborted = description->find("aborted");
    if (!aborted || aborted->type != Json::Type::Bool ||
        aborted->boolean) {
        return std::nullopt;
    }
    const bool compute = PhaseSucceeded(
        *description, "compute_ph", "exit_code",
        [](int64_t code) { return code == 0 || code == 1; });
    const bool action = PhaseSucceeded(
        *description, "action", "result_code",
        [](int64_t code) { return code == 0; });
    if (!compute || !action) {
        return std::nullopt;
    }
    return EmulatedTrace{
        .feeNano = *feeNano,
        .account = account->str,
    };
}

}  // namespace telim::wallet
