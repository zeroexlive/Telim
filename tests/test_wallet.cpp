// Telim wallet tests: amount/fiat formatting, TON address validation,
// gasless eligibility, StubSigner refusal, mock state shape, client
// config defaults. Pure logic only — no network, no signing engine, no
// CUI calls.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_wallet.cpp
//          src/wallet/wallet.cpp -o /tmp/test_wallet && /tmp/test_wallet

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "wallet/wallet.h"

static int failures = 0;
static int checks = 0;
static int sectionStartFailures = 0;
#define CHECK(cond)                                                    \
    do {                                                               \
        checks++;                                                      \
        if (!(cond)) {                                                 \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                \
        }                                                              \
    } while (0)

static void beginSection(const char *name) {
    sectionStartFailures = failures;
    std::printf("--- %s\n", name);
}

static void endSection(const char *name) {
    if (failures == sectionStartFailures) {
        std::printf("PASS %s\n", name);
    } else {
        std::printf("FAIL %s\n", name);
    }
}

namespace {

using telim::wallet::Collectible;
using telim::wallet::DeviceMode;
using telim::wallet::GaslessTerms;
using telim::wallet::Presence;
using telim::wallet::SignResult;
using telim::wallet::StubSigner;
using telim::wallet::TonClientConfig;
using telim::wallet::TxItem;
using telim::wallet::WalletState;
using telim::wallet::formatFiat;
using telim::wallet::formatTon;
using telim::wallet::isValidTonAddress;
using telim::wallet::kMinTransferNano;
using telim::wallet::kNanoPerTon;
using telim::wallet::mockWalletState;

// ------------------------------------------------------------- formatting

void testFormatTon() {
    beginSection("wallet: formatTon");
    CHECK(kNanoPerTon == 1000000000LL);
    CHECK(kMinTransferNano == 100000000LL);  // 0.1 TON
    CHECK(formatTon(0) == "0 TON");
    CHECK(formatTon(1) == "0.000000001 TON");
    CHECK(formatTon(1000) == "0.000001 TON");
    CHECK(formatTon(1000000) == "0.001 TON");
    CHECK(formatTon(100000000) == "0.1 TON");  // minimum transfer
    CHECK(formatTon(250000000) == "0.25 TON");
    CHECK(formatTon(1000000000LL) == "1 TON");
    CHECK(formatTon(1200000000LL) == "1.2 TON");
    CHECK(formatTon(1500000000LL) == "1.5 TON");
    CHECK(formatTon(12345000000LL) == "12.345 TON");
    CHECK(formatTon(1000000001LL) == "1.000000001 TON");
    CHECK(formatTon(1010000000LL) == "1.01 TON");
    CHECK(formatTon(1001000000LL) == "1.001 TON");
    CHECK(formatTon(123456789012345LL) == "123456.789012345 TON");
    CHECK(formatTon(-1) == "-0.000000001 TON");
    CHECK(formatTon(-100000000LL) == "-0.1 TON");
    CHECK(formatTon(-2500000000LL) == "-2.5 TON");
    CHECK(formatTon(-1000000000LL) == "-1 TON");
    CHECK(formatTon(INT64_MIN) == "-9223372036.854775808 TON");
    CHECK(formatTon(INT64_MAX) == "9223372036.854775807 TON");
    // Trailing zeros are trimmed, never the significant digits.
    CHECK(formatTon(1100000000LL) == "1.1 TON");
    CHECK(formatTon(10100000000LL) == "10.1 TON");
    CHECK(formatTon(10000000000LL) == "10 TON");
    endSection("wallet: formatTon");
}

void testFormatFiat() {
    beginSection("wallet: formatFiat");
    CHECK(formatFiat(12345000000LL, 5.42, "USD") == "66.91 USD");
    CHECK(formatFiat(1000000000LL, 5.42, "USD") == "5.42 USD");
    CHECK(formatFiat(100000000LL, 5.42, "USD") == "0.54 USD");
    CHECK(formatFiat(0, 5.42, "USD") == "0.00 USD");
    CHECK(formatFiat(-1234500000LL, 5.42, "USD") == "-6.69 USD");
    CHECK(formatFiat(1000000000LL, 1.0, "EUR") == "1.00 EUR");
    CHECK(formatFiat(1000000000LL, 0.005, "IRR") == "0.01 IRR");
    CHECK(formatFiat(1500000000LL, 2.0, "USD") == "3.00 USD");
    // Rounding: 0.125 -> 0.13 (round-half-even of printf is fine here
    // as long as it is a sane two-decimal value).
    CHECK(formatFiat(125000000LL, 1.0, "USD") == "0.13 USD" ||
          formatFiat(125000000LL, 1.0, "USD") == "0.12 USD");
    // An unavailable rate shows as unavailable, never as zero.
    CHECK(formatFiat(1000000000LL, 0.0, "USD").empty());
    CHECK(formatFiat(1000000000LL, -5.42, "USD").empty());
    CHECK(formatFiat(1000000000LL, std::nan(""), "USD").empty());
    CHECK(formatFiat(1000000000LL, HUGE_VAL, "USD").empty());
    CHECK(formatFiat(1000000000LL, -HUGE_VAL, "USD").empty());
    CHECK(formatFiat(0, 0.0, "USD").empty());
    endSection("wallet: formatFiat");
}

// ------------------------------------------------------- address validation

// Builds a synthetic user-friendly address from flag/workchain/hash
// bytes (test-only encoder: flags, workchain, 32-byte hash, CRC-16).
uint16_t testCrc16(const std::vector<uint8_t> &data) {
    uint16_t crc = 0;
    for (uint8_t byte : data) {
        crc = static_cast<uint16_t>(crc ^ (byte << 8));
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000)
                      ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                      : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::string b64UrlEncode(const std::vector<uint8_t> &in) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < in.size(); i += 3) {
        const uint32_t v0 = in[i];
        const uint32_t v1 = i + 1 < in.size() ? in[i + 1] : 0;
        const uint32_t v2 = i + 2 < in.size() ? in[i + 2] : 0;
        const uint32_t triple = (v0 << 16) | (v1 << 8) | v2;
        out += kAlphabet[(triple >> 18) & 0x3F];
        out += kAlphabet[(triple >> 12) & 0x3F];
        out += kAlphabet[(triple >> 6) & 0x3F];
        out += kAlphabet[triple & 0x3F];
    }
    return out;
}

std::string friendlyAddress(
    uint8_t flags,
    uint8_t workchain,
    uint8_t hashByte = 0x01) {
    std::vector<uint8_t> raw = {flags, workchain};
    for (int i = 0; i < 32; ++i) {
        raw.push_back(hashByte);
    }
    const uint16_t crc = testCrc16(raw);
    raw.push_back(static_cast<uint8_t>((crc >> 8) & 0xFF));
    raw.push_back(static_cast<uint8_t>(crc & 0xFF));
    return b64UrlEncode(raw);
}

void testAddresses() {
    beginSection("wallet: TON address validation");
    const std::string zeros(64, '0');
    const std::string ones(64, 'f');
    const std::string mixed =
        "0123456789abcdeffedcba987654321013579bdf02468aceeca86420fdb97531";
    // Raw form.
    CHECK(isValidTonAddress("0:" + zeros));
    CHECK(isValidTonAddress("0:" + ones));
    CHECK(isValidTonAddress("0:" + mixed));
    CHECK(isValidTonAddress(
        "0:ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123"
        "456789"));  // upper-case hex
    CHECK(isValidTonAddress("-1:" + zeros));  // masterchain
    CHECK(!isValidTonAddress(""));
    CHECK(!isValidTonAddress("0:"));
    CHECK(!isValidTonAddress("0:" + std::string(63, '0')));
    CHECK(!isValidTonAddress("0:" + std::string(65, '0')));
    CHECK(!isValidTonAddress("0:" + std::string(63, '0') + "g"));
    CHECK(!isValidTonAddress("0:" + std::string(63, '0') + " "));
    CHECK(!isValidTonAddress("1:" + zeros));   // no workchain 1
    CHECK(!isValidTonAddress("5:" + zeros));
    CHECK(!isValidTonAddress("-2:" + zeros));
    CHECK(!isValidTonAddress("+0:" + zeros));
    CHECK(!isValidTonAddress("00:" + zeros));
    CHECK(!isValidTonAddress("0 :" + zeros));
    CHECK(!isValidTonAddress("0:" + zeros + ":extra"));
    CHECK(!isValidTonAddress(zeros));  // no workchain prefix
    CHECK(!isValidTonAddress("0:0x" + std::string(62, '0')));
    // User-friendly form (synthetic, built in-test).
    CHECK(isValidTonAddress(friendlyAddress(0x11, 0x00)));  // bounceable
    CHECK(isValidTonAddress(friendlyAddress(0x51, 0x00)));  // non-bounce
    CHECK(isValidTonAddress(friendlyAddress(0x91, 0x00)));  // testnet
    CHECK(isValidTonAddress(friendlyAddress(0xD1, 0xFF)));  // testnet, -1
    CHECK(isValidTonAddress(friendlyAddress(0x11, 0xFF, 0xAB)));
    CHECK(isValidTonAddress(friendlyAddress(0x51, 0x00, 0x00)));
    CHECK(isValidTonAddress(friendlyAddress(0x51, 0x00, 0xFF)));
    {
        // Bad CRC: flip the last character.
        std::string bad = friendlyAddress(0x11, 0x00);
        bad.back() = bad.back() == 'A' ? 'B' : 'A';
        CHECK(!isValidTonAddress(bad));
        // Bad flags.
        CHECK(!isValidTonAddress(friendlyAddress(0x00, 0x00)));
        CHECK(!isValidTonAddress(friendlyAddress(0x10, 0x00)));
        CHECK(!isValidTonAddress(friendlyAddress(0xFF, 0x00)));
        // Bad workchain byte.
        CHECK(!isValidTonAddress(friendlyAddress(0x11, 0x01)));
        CHECK(!isValidTonAddress(friendlyAddress(0x11, 0x7F)));
        // Wrong lengths.
        CHECK(!isValidTonAddress(friendlyAddress(0x11, 0x00).substr(0, 47)));
        CHECK(!isValidTonAddress(friendlyAddress(0x11, 0x00) + "A"));
        CHECK(!isValidTonAddress(""));
        // Characters outside the base64url alphabet.
        std::string badChar = friendlyAddress(0x11, 0x00);
        badChar[10] = '!';
        CHECK(!isValidTonAddress(badChar));
        // Standard-base64 '+'/'/' are accepted by the decoder too.
        std::string stdB64 = friendlyAddress(0x11, 0x00, 0xFB);
        bool hasUrlChar = false;
        for (char &c : stdB64) {
            if (c == '-') {
                c = '+';
                hasUrlChar = true;
            } else if (c == '_') {
                c = '/';
                hasUrlChar = true;
            }
        }
        CHECK(hasUrlChar);
        CHECK(isValidTonAddress(stdB64));
    }
    endSection("wallet: TON address validation");
}

// ------------------------------------------------------------ gasless + stub

void testGaslessAndSigner() {
    beginSection("wallet: gasless terms + StubSigner");
    CHECK(kMinTransferNano == 100000000LL);
    GaslessTerms terms;
    terms.relayer = "relayer.ton";
    terms.minimumNano = kMinTransferNano;
    terms.remainingFreeTransfers = 3;
    CHECK(terms.eligible(kMinTransferNano));
    CHECK(terms.eligible(1000000000LL));
    CHECK(terms.eligible(INT64_MAX));
    CHECK(!terms.eligible(kMinTransferNano - 1));
    CHECK(!terms.eligible(0));
    CHECK(!terms.eligible(-1));
    terms.remainingFreeTransfers = 0;
    CHECK(!terms.eligible(kMinTransferNano));
    CHECK(!terms.eligible(1000000000LL));
    terms.remainingFreeTransfers = 1;
    CHECK(terms.eligible(kMinTransferNano));
    terms.remainingFreeTransfers = -1;
    CHECK(!terms.eligible(kMinTransferNano));
    // Defaults: the minimum floor, no free transfers left.
    GaslessTerms fresh;
    CHECK(fresh.relayer.empty());
    CHECK(fresh.minimumNano == kMinTransferNano);
    CHECK(fresh.remainingFreeTransfers == 0);
    CHECK(!fresh.eligible(kMinTransferNano));
    // A higher configured minimum raises the floor.
    GaslessTerms high;
    high.minimumNano = 500000000LL;
    high.remainingFreeTransfers = 5;
    CHECK(!high.eligible(499999999LL));
    CHECK(high.eligible(500000000LL));
    // StubSigner always refuses and never produces a signature.
    StubSigner stub;
    std::string out = "previous";
    CHECK(stub.sign("dGVzdGJvYzY0", out) == SignResult::RefusedNoEngine);
    CHECK(out.empty());
    CHECK(stub.sign("", out) == SignResult::RefusedNoEngine);
    CHECK(out.empty());
    CHECK(!stub.reason().empty());
    CHECK(stub.reason().find("engine") != std::string::npos);
    // SignResult values are distinct.
    CHECK(SignResult::Ok != SignResult::RefusedNoEngine);
    CHECK(SignResult::RefusedNoEngine != SignResult::Locked);
    CHECK(SignResult::Locked != SignResult::Invalid);
    CHECK(SignResult::Invalid != SignResult::Ok);
    endSection("wallet: gasless terms + StubSigner");
}

// ------------------------------------------------------- state + mock + config

void testStateMockConfig() {
    beginSection("wallet: state defaults + mock state + config");
    // Defaults.
    WalletState fresh;
    CHECK(fresh.presence == Presence::Unknown);
    CHECK(fresh.mode == DeviceMode::Full);
    CHECK(fresh.address.empty());
    CHECK(fresh.balanceNano == 0);
    CHECK(fresh.currency == "USD");
    CHECK(fresh.fiatRate == 0.0);
    CHECK(fresh.history.empty());
    CHECK(fresh.collectibles.empty());
    CHECK(!fresh.hasCollectibles());
    // Presence / mode enumerators are distinct.
    CHECK(Presence::Unknown != Presence::Provisioning);
    CHECK(Presence::Provisioning != Presence::Missing);
    CHECK(Presence::Missing != Presence::Unavailable);
    CHECK(Presence::Unavailable != Presence::AddressUnreadable);
    CHECK(Presence::AddressUnreadable != Presence::Ready);
    CHECK(DeviceMode::Unknown != DeviceMode::Full);
    CHECK(DeviceMode::Full != DeviceMode::ReadOnlyRestorable);
    CHECK(DeviceMode::ReadOnlyRestorable !=
          DeviceMode::ReadOnlyNotRestorable);
    // Mock state: labelled synthetic data, usable by the UI worker.
    const WalletState mock = mockWalletState();
    CHECK(mock.presence == Presence::Ready);
    CHECK(mock.mode == DeviceMode::Full);
    CHECK(isValidTonAddress(mock.address));
    CHECK(mock.balanceNano == 12345000000LL);
    CHECK(formatTon(mock.balanceNano) == "12.345 TON");
    CHECK(mock.currency == "USD");
    CHECK(mock.fiatRate == 5.42);
    CHECK(formatFiat(mock.balanceNano, mock.fiatRate, mock.currency) ==
          "66.91 USD");
    CHECK(mock.history.size() == 3);
    CHECK(mock.history[0].incoming);
    CHECK(!mock.history[1].incoming);
    CHECK(mock.history[0].amountNano == 5000000000LL);
    CHECK(mock.history[1].amountNano == 1000000000LL);
    CHECK(mock.history[0].feeNano > 0);
    CHECK(mock.history[1].feeNano > 0);
    CHECK(!mock.history[0].id.empty());
    CHECK(mock.history[0].id != mock.history[1].id);
    CHECK(mock.history[1].id != mock.history[2].id);
    CHECK(!mock.history[0].date.empty());
    CHECK(!mock.history[0].address.empty());
    CHECK(isValidTonAddress(mock.history[0].address));
    CHECK(isValidTonAddress(mock.history[1].address));
    CHECK(mock.history[0].status == "Success");
    CHECK(mock.history[2].isCollectible);
    CHECK(!mock.history[0].isCollectible);
    CHECK(mock.history[2].giftName == "Mock Plush Pepe");
    CHECK(mock.history[0].giftName.empty());
    CHECK(mock.hasCollectibles());
    CHECK(mock.collectibles.size() == 2);
    CHECK(mock.collectibles[0].name == "Mock Plush Pepe");
    CHECK(mock.collectibles[0].kind == "TelegramGift");
    CHECK(!mock.collectibles[0].onSale);
    CHECK(mock.collectibles[1].onSale);
    CHECK(mock.collectibles[1].kind == "TelegramNumber");
    CHECK(isValidTonAddress(mock.collectibles[0].address));
    CHECK(isValidTonAddress(mock.collectibles[1].address));
    // Every mock history amount is at or above the minimum transfer.
    for (const TxItem &tx : mock.history) {
        CHECK(tx.amountNano >= kMinTransferNano);
    }
    // Client config defaults: public toncenter endpoint, sane timeouts,
    // no credentials anywhere.
    TonClientConfig config;
    CHECK(config.endpoint == "https://toncenter.com");
    CHECK(config.endpoint.rfind("https://", 0) == 0);
    CHECK(config.connectTimeoutMs == 10000);
    CHECK(config.requestTimeoutMs == 30000);
    CHECK(config.connectTimeoutMs > 0);
    CHECK(config.requestTimeoutMs >= config.connectTimeoutMs);
    TonClientConfig custom;
    custom.endpoint = "https://custom.example:8443";
    custom.connectTimeoutMs = 1000;
    custom.requestTimeoutMs = 5000;
    CHECK(custom.endpoint == "https://custom.example:8443");
    CHECK(custom.connectTimeoutMs == 1000);
    CHECK(custom.requestTimeoutMs == 5000);
    // TxItem / Collectible defaults.
    TxItem tx;
    CHECK(tx.id.empty());
    CHECK(!tx.incoming);
    CHECK(tx.amountNano == 0);
    CHECK(tx.feeNano == 0);
    CHECK(!tx.isCollectible);
    Collectible item;
    CHECK(item.name.empty());
    CHECK(!item.onSale);
    endSection("wallet: state defaults + mock state + config");
}

}  // namespace

int main() {
    testFormatTon();
    testFormatFiat();
    testAddresses();
    testGaslessAndSigner();
    testStateMockConfig();
    std::printf("test_wallet: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
