// Telim wallet — wallet session model + signing interface.
//
// The data layer the wallet UI codes against. Fresh code, written from
// the behaviour described in the tdesktop review note (wallet.md §4):
// presence, device custody modes, balance/history/collectibles state,
// the 0.1 TON minimum transfer, gasless terms, amount formatting and
// TON address validation.
//
// What is deliberately NOT here:
//   * No seed phrases, no key generation, no key storage. The signing
//     engine is external and out of scope for this tranche; ISigner is
//     the seam it will plug into, and StubSigner always refuses.
//   * No network. TonClientConfig only carries the endpoint and
//     timeouts; the transport (direct HTTPS, or TDLib's
//     sendTonCenterApiRequest) is a separate decision.
//   * Never fake a signature, a transaction or a balance: the stub
//     refuses, and mockWalletState() is labelled mock data for UI
//     development and smoke runs only.

#pragma once

#include "wallet/toncenter.h"

#include <cstdint>
#include <string>
#include <vector>

namespace telim::wallet {

// One TON = 1,000,000,000 nano-TON.
inline constexpr int64_t kNanoPerTon = 1000000000LL;

// Default minimum transfer: 0.1 TON. The same floor applies to gasless
// transfers, and history rows below it are hidden from the list. The
// server can configure a different minimum; this is the default.
inline constexpr int64_t kMinTransferNano = 100000000LL;

enum class Presence {
    Unknown,
    Provisioning,
    Missing,
    Unavailable,
    AddressUnreadable,
    Ready,
};

enum class DeviceMode {
    Unknown,
    Full,
    ReadOnlyRestorable,
    ReadOnlyNotRestorable,
};

struct TxItem {
    std::string id;
    bool incoming = false;
    int64_t amountNano = 0;
    int64_t feeNano = 0;
    std::string date;
    std::string comment;
    std::string address;
    std::string status;
    bool isCollectible = false;
    std::string giftName;
};

struct Collectible {
    std::string name;
    std::string kind;
    std::string address;
    bool onSale = false;
};

struct WalletState {
    Presence presence = Presence::Unknown;
    DeviceMode mode = DeviceMode::Full;
    std::string address;
    int64_t balanceNano = 0;
    std::string currency = "USD";
    double fiatRate = 0.0;  // fiat per 1 TON, 0 when unavailable
    std::vector<TxItem> history;
    std::vector<Collectible> collectibles;
    bool hasCollectibles() const { return !collectibles.empty(); }
};

// Formats a nano-TON amount as TON, e.g. "12.345 TON", "0.1 TON",
// "1 TON". The fractional part is trimmed of trailing zeros; negative
// amounts get a leading '-'.
[[nodiscard]] std::string formatTon(int64_t nano);

// Formats the fiat equivalent of a nano-TON amount at the given rate
// (fiat per 1 TON) with two decimals, e.g. "66.91 USD". Returns an empty
// string when the rate is unavailable (<= 0 or non-finite) — fiat shows
// as unavailable, never as zero.
[[nodiscard]] std::string formatFiat(
    int64_t nano,
    double rate,
    const std::string &code);

// Validates a TON address in either form:
//   * raw: `workchain:64-hex` (workchain -1 for masterchain, 0 for
//     basechain; hex case-insensitive);
//   * user-friendly: 48 base64url characters (bounceable or not,
//     mainnet or testnet) with a valid CRC-16 checksum.
// Anything else — wrong length, bad checksum, unknown workchain or
// flags — is not an address.
[[nodiscard]] bool isValidTonAddress(const std::string &address);

enum class SignResult {
    Ok,
    RefusedNoEngine,
    Locked,
    Invalid,
};

// Signing seam for the external signing engine. The engine is not part
// of this tranche; see StubSigner.
struct ISigner {
    virtual ~ISigner() = default;
    // Signs a BOC (standard padded base64) and writes the signed BOC
    // (same form) to outSigned. Returns Ok only when a real engine
    // produced a signature.
    virtual SignResult sign(
        const std::string &bocBase64,
        std::string &outSigned) = 0;
};

// Stand-in signer used until a real engine is linked. Always refuses
// with RefusedNoEngine and leaves outSigned empty — a quote or a send
// must never proceed on a faked signature.
class StubSigner : public ISigner {
public:
    SignResult sign(const std::string &, std::string &outSigned) override;
    // Human-readable reason for the refusal, for error surfaces.
    [[nodiscard]] std::string reason() const;
};

// Gasless (sponsored) transfer terms: the relayer that pays the fee,
// the minimum amount a gasless transfer accepts, and how many free
// transfers remain. Eligibility is checked per amount.
struct GaslessTerms {
    std::string relayer;
    int64_t minimumNano = kMinTransferNano;
    int64_t remainingFreeTransfers = 0;
    [[nodiscard]] bool eligible(int64_t amountNano) const;
};

// Toncenter client configuration. Carries the endpoint and timeouts
// only — there is no network implementation in this module. The
// transport is a separate decision; the default endpoint is the public
// toncenter API. No credentials are involved or stored.
struct TonClientConfig {
    std::string endpoint = kDefaultToncenterEndpoint;
    int connectTimeoutMs = 10000;
    int requestTimeoutMs = 30000;
};

// Labelled mock data for the UI worker and smoke runs. Synthetic
// addresses and amounts only — never a real wallet, balance or
// transaction.
[[nodiscard]] WalletState mockWalletState();

}  // namespace telim::wallet
