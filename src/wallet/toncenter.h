// Telim wallet — toncenter HTTP request/response codecs.
//
// Fresh implementation of the behaviour described in the tdesktop review
// note (gram.md §3.2–§3.7), written from the note plus the reference
// request builders' documented endpoints and field names. No tdesktop
// code is copied.
//
// This module only builds request structs and parses byte buffers. There
// is NO transport here: no HTTP client, no WebSocket, no network calls.
// The caller sends HttpRequest values and feeds responses back to the
// Parse* functions. The client takes its endpoint from configuration:
// the public toncenter endpoint below is the default. Never hardcode
// credentials — toncenter needs none for these calls.
//
// Error model: every parser returns std::optional and yields nullopt on
// any malformed input — no exceptions, no partial results (a page fails
// as a whole if one item is unparseable). ParseApiError is the single
// error detector; callers check it first.

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace telim::wallet {

// Default toncenter base URL for the client configuration. The transport
// decides how to reach it (direct HTTPS, or TDLib's
// sendTonCenterApiRequest — present in td_api.tl v1.8.71 — proxied over
// MTProto as the reference does).
inline constexpr const char *kDefaultToncenterEndpoint =
    "https://toncenter.com";

// ---------------------------------------------------------------- plumbing

struct HttpRequest {
    bool post = false;
    std::string endpoint;
    std::string query;
    std::string payload;
};

struct ApiError {
    int code = 0;
    std::string message;
};

// Detects an error object in a toncenter JSON response: a top-level
// "error" string (with an optional numeric "code"). Nullopt when the
// document carries no such error — including when it is not JSON at all,
// in which case the caller's own parser reports the failure.
[[nodiscard]] std::optional<ApiError> ParseApiError(
    const std::string &json);

// Percent-encoding for query parameters (RFC 3986 unreserved characters
// pass through; everything else becomes %XX with uppercase hex).
[[nodiscard]] std::string PercentEncoded(const std::string &value);

// ------------------------------------------------------------------ account

struct AddressFunds {
    int64_t balanceNano = 0;
    bool neverUsed = false;
};

// GET /api/v2/getAddressInformation — the same read the engine refreshes
// its own account with.
[[nodiscard]] HttpRequest AddressInformationRequest(
    const std::string &address);

// Parses balance + never-used flag from the response. The balance may be
// a JSON string or an integral number; last_transaction_id.lt == 0 means
// the account was never used (a missing lt counts as used).
[[nodiscard]] std::optional<AddressFunds> ParseAddressFunds(
    const std::string &json);

// -------------------------------------------------------------------- rates

struct CurrencyRateEntry {
    std::string code;
    double value = 0;
};

struct CurrencyRates {
    std::map<std::string, double> values;  // keyed by upper-case code
};

// Builds a validated rates map: unusable entries (non-finite or <= 0)
// are dropped, codes are upper-cased. Nullopt when nothing usable
// remains.
[[nodiscard]] std::optional<CurrencyRates> MakeCurrencyRates(
    const std::vector<CurrencyRateEntry> &entries);

// Converts a USD-per-gram price into a per-gram price in the requested
// fiat currency. Nullopt for an unknown currency or an unusable price.
[[nodiscard]] std::optional<double> ComputePerGram(
    const CurrencyRates &rates,
    const std::string &code,
    double usdPerGram);

// ---------------------------------------------------------------------- NFT

enum class NftKind {
    Generic,
    TelegramGift,
    TelegramNumber,
    TelegramUsername,
};

struct NftWebDocument {
    std::string url;
    uint64_t accessHash = 0;
    std::string mimeType;
};

struct NftItem {
    // Canonical raw addresses, lowercase `workchain:64-hex`.
    std::string address;
    std::string collection;
    std::string realOwner;
    std::string index;
    std::string contentUri;
    std::string domain;
    std::string key;
    std::string collectionName;
    std::string name;
    // Telegram web-file references to an image; populated by the wallet
    // layer, not by the toncenter parser below.
    std::optional<NftWebDocument> image;
    std::optional<NftWebDocument> imageSmall;
    std::optional<NftWebDocument> contentUrl;
    std::optional<NftWebDocument> lottie;
    NftKind kind = NftKind::Generic;
    bool onSale = false;
};

struct NftPage {
    std::vector<NftItem> list;
    bool hasNext = false;
};

// Canonicalises a raw address to lowercase `workchain:64-hex`. Returns
// an empty string when the text is not a raw address (no colon, a
// non-integer workchain, or a hash that is not exactly 64 hex digits).
[[nodiscard]] std::string CanonicalRawAddress(const std::string &text);

// GET /api/v3/nft/items with address= (upper-cased, percent-encoded).
[[nodiscard]] HttpRequest NftItemByAddressRequest(const std::string &item);

// Parses the `nft_items` array. Nullopt on an API error, a non-object
// document, a non-array items field, or any non-object / unparseable
// item. `hasNext` is set when the returned count reaches the requested
// limit — simple limit-based paging, no server cursor. `limit` must be
// >= 1.
[[nodiscard]] std::optional<NftPage> ParseNftItems(
    const std::string &json,
    int limit);

// Numbers and usernames are gated by their one authoritative Fragment
// collection: a collection entry decides the kind and the slug/key,
// derived from the content URI, then the media slug, then the name.
// Other collections stay Generic.
void ClassifyNftKind(NftItem &item);

// ------------------------------------------------------------------- stream

struct StreamEndpoint {
    std::string host;
    std::string requestTarget;
    int port = 0;
};

enum class StreamEventKind {
    Unknown,
    AccountState,
    Transactions,
    TraceInvalidated,
};

// Accounts carry the provider's account strings verbatim, deduplicated
// by string. A frame may name the same account in raw or user-friendly
// form and both are kept as distinct entries; normalising them to decide
// whether one is ours is the wallet stream's job, not this parser's.
struct StreamEvent {
    StreamEventKind kind = StreamEventKind::Unknown;
    std::vector<std::string> accounts;
};

// Parses the streaming WebSocket URL the server hands out into
// host/target/port. Only wss/https URLs without userinfo are accepted;
// the port defaults to 443.
[[nodiscard]] std::optional<StreamEndpoint> ParseStreamEndpoint(
    const std::string &url);

// `host:port` display string.
[[nodiscard]] std::string StreamEndpointLabel(
    const StreamEndpoint &endpoint);

// Classifies one WebSocket frame. Malformed frames yield an Unknown
// event (never nullopt — the stream keeps running on garbage).
[[nodiscard]] StreamEvent ParseStreamEvent(const std::string &frame);

// Subscribe / ping frames (JSON with a numeric message id).
[[nodiscard]] std::string StreamSubscribeMessage(
    const std::string &account,
    uint32_t id);
[[nodiscard]] std::string StreamPingMessage(uint32_t id);

// ------------------------------------------------------------------ emulate

struct EmulatedTrace {
    int64_t feeNano = 0;
    std::string account;
};

// POST /api/emulate/v1/emulateTrace with the body the engine's own
// emulation sends: the signed BOC as the engine serialises it (standard
// padded base64), signature checks ignored, no code/data, address book
// or metadata, actions requested, the latest masterchain block.
[[nodiscard]] HttpRequest EmulateTraceRequest(const std::string &bocBase64);

// Reads the root transaction's own fee the way the engine reads it:
// trace.tx_hash names the root, transactions[hash] is it, total_fees is
// the fee; the root must not be aborted and both its compute phase (exit
// code 0 or 1) and action phase (result code 0) must succeed. Nullopt
// for anything else — the caller treats it as a failed emulation. The
// account is returned unnormalised for the caller's identity check.
[[nodiscard]] std::optional<EmulatedTrace> ParseEmulatedTrace(
    const std::string &json);

}  // namespace telim::wallet
