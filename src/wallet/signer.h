// Telim wallet — Ed25519 signing engine (key derivation, signing,
// wallet address derivation).
//
// Fresh implementation. Ed25519 comes from OpenSSL EVP; the TON
// mnemonic scheme comes from mnemonic.h; the wallet v4R2 address
// derivation is implemented here from the TON cell/StateInit spec.
// No tdesktop code is copied; the signing engine is the external
// closed library in the reference, so Telim writes this layer fresh.
//
// VERIFIED (2026-12-10, against primary sources):
//   * Ed25519: standard. Verified against the ton-crypto published
//     test vectors (mnemonic.spec.ts): the public key derived from
//     each vector's seed matches the vector's secretKey tail exactly.
//   * Wallet v4R2 address: data cell = seqno(32) + walletId(32) +
//     publicKey(256) + empty-dict bit; walletId default 0x29a9a317
//     (698983191, mainnet workchain 0 — docs.ton.org); code cell =
//     the @ton/ton WalletContractV4 code BOC (MIT, Whales Corp);
//     StateInit serialised per block.tlb (`split_depth` absent,
//     `special` absent, code + data refs, empty library dict);
//     cell hashes per ton-core's wonderCalculator/getRepr (ordinary
//     cells, level 0); friendly address = base64url(flags, workchain,
//     hash, CRC-16/XMODEM), 0x51 non-bounceable mainnet default.
//     Verified end-to-end against the tonutils-rs deterministic
//     fixture (public key 97f33453... -> code hash feb5ff68...,
//     data hash 0e79af07..., state-init hash 90a87db9...,
//     address UQCQqH256ZpSbHiVgQznxnScA0fc67PntxMZjQzAtFUsslON) —
//     every stage matched in an independent Python prototype before
//     this code was written.
//   Nothing in this file is UNVERIFIED.
//
// Security rules (same as mnemonic.h): key material lives only in
// SecureBytes and is wiped on destroy/move/wipe; nothing is written
// to disk; nothing is logged or printed. All operations are offline:
// no network, no broadcast. No real funds anywhere.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "wallet/mnemonic.h"
#include "wallet/secure_bytes.h"

namespace telim::wallet {

// An Ed25519 key pair. The private key is the 32-byte seed; it lives
// in a SecureBytes and is wiped when the pair is destroyed or moved
// from. The public key is not secret.
struct Ed25519KeyPair {
    SecureBytes privateKey;  // 32 bytes
    std::array<uint8_t, 32> publicKey{};
};

// Derives the Ed25519 key pair from a 32-byte seed (the first 32
// bytes of the TON mnemonic seed). Standard Ed25519 via OpenSSL EVP.
[[nodiscard]] bool deriveKeyPairFromSeed(
    const uint8_t *seed32,
    Ed25519KeyPair &out);

// Derives the key pair from a mnemonic phrase (and optional TON
// password): mnemonic -> seed -> key pair. The seed is wiped before
// this returns; only the key pair survives. Returns false when the
// phrase is empty.
[[nodiscard]] bool deriveKeyPairFromMnemonic(
    const std::vector<std::string> &words,
    const std::string &password,
    Ed25519KeyPair &out);

// Signs a message with a 32-byte Ed25519 private key. Returns the
// 64-byte signature, or an empty vector on failure. Ed25519 is
// deterministic: the same key + message always give the same
// signature.
[[nodiscard]] std::vector<uint8_t> signMessage(
    const uint8_t *privateKey32,
    const uint8_t *message,
    size_t messageSize);

// Verifies a 64-byte Ed25519 signature against a 32-byte public key.
[[nodiscard]] bool verifySignature(
    const uint8_t *publicKey32,
    const uint8_t *message,
    size_t messageSize,
    const uint8_t *signature64);

// A TON wallet address: the raw form (`0:<64-hex>`) and the
// user-friendly form (`UQ...`, non-bounceable mainnet by default).
struct WalletAddress {
    int workchain = 0;
    std::array<uint8_t, 32> hash{};
    std::string raw;       // e.g. "0:90a87db9..."
    std::string friendly;  // e.g. "UQCQqH256..."
};

// Default v4R2 wallet id for workchain 0 (698983191 = 0x29a9a317).
// The @ton/ton default is 698983191 + workchain.
inline constexpr uint32_t kWalletV4DefaultId = 698983191;

// Derives the v4R2 wallet address for a public key. walletId 0 means
// the default (698983191 + workchain). The friendly form is
// non-bounceable mainnet unless bounceable/testnet are requested.
[[nodiscard]] bool deriveWalletAddressV4R2(
    const uint8_t *publicKey32,
    int workchain,
    uint32_t walletId,
    bool bounceable,
    bool testnet,
    WalletAddress &out);

// Test-only hook: the SHA-256 hash of the embedded v4R2 code cell
// (parsed from its BOC). Empty on parse failure. The test asserts it
// equals feb5ff6820e2ff0d9483e7e0d62c817d846789fb4ae580c878866d959dabd5c0.
[[nodiscard]] std::array<uint8_t, 32> testV4CodeCellHash();

// Why key loading from a phrase refused.
enum class KeyLoadResult {
    Ok,
    InvalidPhrase,      // wrong count, non-wordlist word, bad seed check
    DemoPhraseRefused,  // the UI demo phrase — test words, never a seed
};

// Loaded signing keys for one phrase: the Ed25519 pair plus its v4R2
// address (workchain 0, default wallet id). Move-only; the private
// key is wiped by wipe() and by the destructor.
class SignerKeys {
public:
    SignerKeys() = default;
    ~SignerKeys();

    SignerKeys(const SignerKeys &) = delete;
    SignerKeys &operator=(const SignerKeys &) = delete;
    SignerKeys(SignerKeys &&other) noexcept;
    SignerKeys &operator=(SignerKeys &&other) noexcept;

    // True when keys are loaded and not wiped.
    [[nodiscard]] bool loaded() const { return loaded_; }

    // Wipes the private key now; loaded() becomes false and sign()
    // returns empty afterwards. Also called by the destructor.
    void wipe();

    [[nodiscard]] const std::array<uint8_t, 32> &publicKey() const {
        return keyPair_.publicKey;
    }
    [[nodiscard]] const WalletAddress &address() const { return address_; }

    // Signs a message with the loaded key. Empty when not loaded.
    [[nodiscard]] std::vector<uint8_t> sign(
        const uint8_t *message,
        size_t messageSize) const;

    // Test-only hook: pointer to the private-key buffer, for the
    // wipe check (snapshot it, wipe the keys, read the bytes).
    // nullptr before any load; after wipe() the same pointer is
    // returned and the buffer is all zeros (wipe keeps the zeroed
    // allocation so the test can observe it without a use-after-free).
    [[nodiscard]] const uint8_t *testPrivateKeyData() const {
        return keyPair_.privateKey.data();
    }

private:
    Ed25519KeyPair keyPair_;
    WalletAddress address_;
    bool loaded_ = false;

    friend KeyLoadResult loadSignerKeys(
        const std::vector<std::string> &words,
        const std::string &password,
        SignerKeys &out);
};

// Loads signing keys from a mnemonic phrase (and optional TON
// password). Refuses the demo phrase and any phrase that fails
// TON validation; on refusal `out` is left unloaded and no key
// material is retained.
[[nodiscard]] KeyLoadResult loadSignerKeys(
    const std::vector<std::string> &words,
    const std::string &password,
    SignerKeys &out);

}  // namespace telim::wallet
