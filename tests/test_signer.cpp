// Telim wallet signing-engine tests: mnemonic wordlist + derivation,
// Ed25519 key derivation / sign / verify, v4R2 wallet addresses,
// demo-phrase refusal, and secure wipe. Pure logic only — no network,
// no broadcast, no real funds.
//
// Published vectors only (ton-crypto mnemonic.spec.ts, MIT, Whales
// Corp; the tonutils-rs v4r2-default fixture). The demo phrase is the
// first 24 BIP-39 words — test data, never a real seed.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_signer.cpp
//          src/wallet/mnemonic.cpp src/wallet/signer.cpp
//          src/wallet/wallet.cpp -lcrypto -o /tmp/test_signer
//          && /tmp/test_signer

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "wallet/mnemonic.h"
#include "wallet/mnemonic_wordlist.h"
#include "wallet/secure_bytes.h"
#include "wallet/signer.h"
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

using telim::wallet::KeyLoadResult;
using telim::wallet::SecureBytes;
using telim::wallet::SignerKeys;
using telim::wallet::WalletAddress;
using telim::wallet::deriveKeyPairFromMnemonic;
using telim::wallet::deriveKeyPairFromSeed;
using telim::wallet::deriveWalletAddressV4R2;
using telim::wallet::detectPhraseMatch;
using telim::wallet::isDemoPhrase;
using telim::wallet::isValidTonAddress;
using telim::wallet::isWordlistWord;
using telim::wallet::kTonMnemonicWordCount;
using telim::wallet::kTonMnemonicWordlistSize;
using telim::wallet::kTonSeedSize;
using telim::wallet::loadSignerKeys;
using telim::wallet::looksLikePhrase;
using telim::wallet::mnemonicToSeed;
using telim::wallet::signMessage;
using telim::wallet::splitPhraseWords;
using telim::wallet::testV4CodeCellHash;
using telim::wallet::validateMnemonic;
using telim::wallet::verifySignature;

bool hexToBytes(const std::string &hex, uint8_t *out, size_t size) {
    if (hex.size() != size * 2) return false;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < size; ++i) {
        const int hi = nibble(hex[2 * i]);
        const int lo = nibble(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}

std::string hexEncode(const uint8_t *data, size_t size) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < size; ++i) {
        out += kHex[data[i] >> 4];
        out += kHex[data[i] & 0xf];
    }
    return out;
}

// ton-crypto mnemonic.spec.ts test vectors: mnemonic -> 64-byte
// secretKey hex (seed[0:32] = Ed25519 seed, secretKey[32:64] =
// public key). The friendly address is the v4R2 address for the
// vector's public key, computed with the independently verified
// derivation (anchored on the tonutils-rs v4r2-default fixture).
struct Vector {
    const char *words[kTonMnemonicWordCount];
    const char *seed32Hex;
    const char *pubkeyHex;
    const char *rawAddress;
    const char *friendlyAddress;
};

const Vector kVectors[] = {
    {{"hospital", "stove", "relief", "fringe", "tongue", "always",
      "charge", "angry", "urge", "sentence", "again", "match", "nerve",
      "inquiry", "senior", "coconut", "label", "tumble", "carry",
      "category", "beauty", "bean", "road", "solution"},
     "9d659a6c2234db7f6e4f977e6e8653b9f5946d557163f31034011375d8f3f97d",
     "f6c450a16bb1c514e22f1977e390a3025599aa1e7b00068a6aacf2119484c1bd",
     "0:1867eadc85b6872b8214902bdcca5dd5f2ca5c0273bc20144236f4b76ab7be09",
     "UQAYZ-rchbaHK4IUkCvcyl3V8spcAnO8IBRCNvS3are-CbyQ"},
    {{"dose", "ice", "enrich", "trigger", "test", "dove", "century",
      "still", "betray", "gas", "diet", "dune", "use", "other", "base",
      "gym", "mad", "law", "immense", "village", "world", "example",
      "praise", "game"},
     "119dcf2840a3d56521d260b2f125eedc0d4f3795b9e627269a4b5a6dca8257bd",
     "c04ad1885c127fe863abb00752fa844e6439bb04f264d70de7cea580b32637ab",
     "0:f0cc9cd9b07dab208f52bf892b006221227d76a448428f82d870a6bc8dd5d377",
     "UQDwzJzZsH2rII9Sv4krAGIhIn12pEhCj4LYcKa8jdXTdwhQ"},
    {{"hobby", "coil", "wisdom", "mechanic", "fossil", "pretty",
      "enough", "attract", "since", "choice", "exhaust", "hazard",
      "kit", "oven", "damp", "flip", "hawk", "tribe", "spice", "glare",
      "step", "hammer", "apple", "number"},
     "764c63ecdc92b331caf3c5a81c483da8444d4ac87d87af9e3cd36ae207d94e51",
     "99ac861b19db16bc0f01adfc6897f4760dfc44f9415284c78689d4fcc28b94f7",
     "0:14c5183128cfabbc4bbc607c99b3fdfbbfabc940f09c180958f99b6896b18b48",
     "UQAUxRgxKM-rvEu8YHyZs_37v6vJQPCcGAlY-ZtolrGLSEQv"},
    {{"now", "wide", "tag", "purity", "diamond", "coin", "unit", "rack",
      "device", "replace", "cheap", "deposit", "mention", "fence",
      "elite", "elder", "city", "measure", "reward", "lion", "chef",
      "promote", "depart", "connect"},
     "2a8a63e0467f1f4148e0be0cc13e922d726f0b1c29272d6743eb83cf5549128f",
     "313abf58635fd310310d1debd54f4fe1fd63631ced044ba0af96b67b85eed31b",
     "0:66ed09bbb4238f22751a2a4a3ed9b1d81bba3a404e1aaebc7594d3d81ebb21c6",
     "UQBm7Qm7tCOPInUaKko-2bHYG7o6QE4arrx1lNPYHrshxqfi"},
    {{"clinic", "toward", "wedding", "category", "tip", "spin",
      "purity", "absent", "army", "gun", "brain", "happy", "move",
      "company", "that", "cheap", "tank", "way", "shoe", "awkward",
      "pole", "protect", "wear", "crystal"},
     "e5e78a8e1e509da180bc5aeb8af1a37d4311c5110402842925760a4035119362",
     "b1f8a0b9b4c2353ddfad8937ed396fb7670e88e8b72128b15006839a2a86be47",
     "0:cc06493d4b2fd56c889b76e89a8358ed6d73d4997bfc0d4745bc57ea4aefb6ab",
     "UQDMBkk9Sy_VbIibduiag1jtbXPUmXv8DUdFvFfqSu-2q69O"},
};

std::vector<std::string> vectorWords(const Vector &v) {
    return std::vector<std::string>(v.words, v.words + kTonMnemonicWordCount);
}

// The tonutils-rs v4r2-default fixture public key and its expected
// address (the anchor for the whole address derivation).
const char *kFixturePubkey =
    "97f33453272c2d998585c19687aa9d0981c83be4c7e1fda2d35f1b058a93b8ae";
const char *kFixtureRaw =
    "0:90a87db9e99a526c7895810ce7c6749c0347dcebb3e7b713198d0cc0b4552cb2";
const char *kFixtureFriendly =
    "UQCQqH256ZpSbHiVgQznxnScA0fc67PntxMZjQzAtFUsslON";
const char *kFixtureFriendlyBounceable =
    "EQCQqH256ZpSbHiVgQznxnScA0fc67PntxMZjQzAtFUssg5I";
const char *kV4CodeHash =
    "feb5ff6820e2ff0d9483e7e0d62c817d846789fb4ae580c878866d959dabd5c0";

// ------------------------------------------------------------- wordlist
void testWordlist() {
    beginSection("wordlist");
    CHECK(kTonMnemonicWordlistSize == 2048);
    CHECK(std::string(telim::wallet::kTonMnemonicWordlist[0]) == "abandon");
    CHECK(std::string(telim::wallet::kTonMnemonicWordlist[2047]) == "zoo");
    // Sorted, unique, all lowercase alpha.
    for (size_t i = 1; i < kTonMnemonicWordlistSize; ++i) {
        CHECK(std::strcmp(telim::wallet::kTonMnemonicWordlist[i - 1],
                          telim::wallet::kTonMnemonicWordlist[i]) < 0);
    }
    CHECK(isWordlistWord("abandon"));
    CHECK(isWordlistWord("zoo"));
    CHECK(isWordlistWord("Abandon"));  // case-insensitive
    CHECK(isWordlistWord("HOSPITAL"));
    CHECK(!isWordlistWord(""));
    CHECK(!isWordlistWord("notaword"));
    CHECK(!isWordlistWord("abandons"));
    endSection("wordlist");
}

// --------------------------------------------------- phrase split/match
void testPhraseSplit() {
    beginSection("phrase split/match");
    const std::vector<std::string> words =
        splitPhraseWords("  Hospital\nSTOVE\t relief  fringe ");
    CHECK(words.size() == 4);
    if (words.size() == 4) {
        CHECK(words[0] == "hospital");
        CHECK(words[1] == "stove");
        CHECK(words[2] == "relief");
        CHECK(words[3] == "fringe");
    }
    CHECK(splitPhraseWords("").empty());
    CHECK(splitPhraseWords("   \n\t ").empty());
    CHECK(looksLikePhrase(
        "hospital stove relief fringe tongue always charge angry urge "
        "sentence again match nerve inquiry senior coconut label tumble "
        "carry category beauty bean road solution"));
    CHECK(!looksLikePhrase("hospital stove relief"));  // too few
    CHECK(!looksLikePhrase(
        "hospital stove relief fringe tongue always charge angry urge "
        "sentence again match nerve inquiry senior coconut label tumble "
        "carry category beauty bean road notaword"));
    const std::vector<std::string> expected = {"hospital", "stove", "relief"};
    const std::vector<std::string> entered = {"hospital", "WRONG", "relief",
                                              "extra"};
    const std::vector<bool> match = detectPhraseMatch(expected, entered);
    CHECK(match.size() == 4);
    if (match.size() == 4) {
        CHECK(match[0]);
        CHECK(!match[1]);
        CHECK(match[2]);
        CHECK(!match[3]);  // past the end of the expected phrase
    }
    endSection("phrase split/match");
}

// ------------------------------------------------------------ demo phrase
void testDemoPhrase() {
    beginSection("demo phrase");
    std::vector<std::string> demo;
    for (size_t i = 0; i < kTonMnemonicWordCount; ++i) {
        demo.push_back(telim::wallet::kTonMnemonicWordlist[i]);
    }
    CHECK(isDemoPhrase(demo));
    CHECK(!isDemoPhrase(vectorWords(kVectors[0])));
    CHECK(!validateMnemonic(demo));  // fails the basic-seed check too
    SignerKeys keys;
    CHECK(loadSignerKeys(demo, "", keys) == KeyLoadResult::DemoPhraseRefused);
    CHECK(!keys.loaded());
    const uint8_t msg[] = {'x'};
    CHECK(keys.sign(msg, sizeof msg).empty());
    endSection("demo phrase");
}

// ------------------------------------------------- published seed vectors
void testSeedVectors() {
    beginSection("seed vectors (ton-crypto)");
    for (const Vector &v : kVectors) {
        const std::vector<std::string> words = vectorWords(v);
        CHECK(validateMnemonic(words));
        SecureBytes seed;
        CHECK(mnemonicToSeed(words, "", seed));
        CHECK(seed.size() == kTonSeedSize);
        if (seed.size() == kTonSeedSize) {
            CHECK(hexEncode(seed.data(), 32) == v.seed32Hex);
        }
        // Wrong password: the passworded entropy fails the seed check.
        CHECK(!validateMnemonic(words, "password"));
        // Key pair from the seed matches the vector's public key.
        telim::wallet::Ed25519KeyPair pair;
        uint8_t seed32[32];
        CHECK(hexToBytes(v.seed32Hex, seed32, 32));
        CHECK(deriveKeyPairFromSeed(seed32, pair));
        CHECK(hexEncode(pair.publicKey.data(), 32) == v.pubkeyHex);
        telim::wallet::Ed25519KeyPair pair2;
        CHECK(deriveKeyPairFromMnemonic(words, "", pair2));
        CHECK(hexEncode(pair2.publicKey.data(), 32) == v.pubkeyHex);
        // Full load: keys + v4R2 address.
        SignerKeys keys;
        CHECK(loadSignerKeys(words, "", keys) == KeyLoadResult::Ok);
        CHECK(keys.loaded());
        CHECK(keys.address().raw == v.rawAddress);
        CHECK(keys.address().friendly == v.friendlyAddress);
        CHECK(isValidTonAddress(keys.address().friendly));
    }
    endSection("seed vectors (ton-crypto)");
}

// ------------------------------------------------------ address derivation
void testAddressDerivation() {
    beginSection("address derivation (v4R2 fixture)");
    // The embedded code cell hash is the published V4R2 code hash.
    CHECK(hexEncode(testV4CodeCellHash().data(), 32) == kV4CodeHash);
    uint8_t pubkey[32];
    CHECK(hexToBytes(kFixturePubkey, pubkey, 32));
    WalletAddress address;
    CHECK(deriveWalletAddressV4R2(pubkey, 0, 0, false, false, address));
    CHECK(address.raw == kFixtureRaw);
    CHECK(address.friendly == kFixtureFriendly);
    CHECK(isValidTonAddress(address.friendly));
    // Bounceable form.
    WalletAddress bounceable;
    CHECK(deriveWalletAddressV4R2(pubkey, 0, 0, true, false, bounceable));
    CHECK(bounceable.raw == kFixtureRaw);
    CHECK(bounceable.friendly == kFixtureFriendlyBounceable);
    CHECK(isValidTonAddress(bounceable.friendly));
    // Testnet form is a different friendly string, same raw hash.
    WalletAddress testnet;
    CHECK(deriveWalletAddressV4R2(pubkey, 0, 0, false, true, testnet));
    CHECK(testnet.raw == kFixtureRaw);
    CHECK(testnet.friendly != kFixtureFriendly);
    CHECK(isValidTonAddress(testnet.friendly));
    // Invalid inputs.
    WalletAddress bad;
    CHECK(!deriveWalletAddressV4R2(nullptr, 0, 0, false, false, bad));
    CHECK(!deriveWalletAddressV4R2(pubkey, 1, 0, false, false, bad));
    endSection("address derivation (v4R2 fixture)");
}

// --------------------------------------------------- Ed25519 sign/verify
void testSignVerify() {
    beginSection("Ed25519 sign/verify");
    SignerKeys keys;
    CHECK(loadSignerKeys(vectorWords(kVectors[0]), "", keys) ==
          KeyLoadResult::Ok);
    const std::string message = "telim wallet signing test";
    const std::vector<uint8_t> sig = keys.sign(
        reinterpret_cast<const uint8_t *>(message.data()), message.size());
    CHECK(sig.size() == 64);
    CHECK(verifySignature(keys.publicKey().data(),
                          reinterpret_cast<const uint8_t *>(message.data()),
                          message.size(), sig.data()));
    // Deterministic: same key + message gives the same signature.
    const std::vector<uint8_t> sig2 = keys.sign(
        reinterpret_cast<const uint8_t *>(message.data()), message.size());
    CHECK(sig == sig2);
    // Wrong message fails.
    const std::string other = "telim wallet signing test!";
    CHECK(!verifySignature(keys.publicKey().data(),
                           reinterpret_cast<const uint8_t *>(other.data()),
                           other.size(), sig.data()));
    // Tampered signature fails.
    std::vector<uint8_t> tampered = sig;
    tampered[0] ^= 1;
    CHECK(!verifySignature(keys.publicKey().data(),
                           reinterpret_cast<const uint8_t *>(message.data()),
                           message.size(), tampered.data()));
    // Wrong public key fails.
    SignerKeys otherKeys;
    CHECK(loadSignerKeys(vectorWords(kVectors[1]), "", otherKeys) ==
          KeyLoadResult::Ok);
    CHECK(!verifySignature(otherKeys.publicKey().data(),
                           reinterpret_cast<const uint8_t *>(message.data()),
                           message.size(), sig.data()));
    // Empty message signs and verifies.
    const std::vector<uint8_t> emptySig = keys.sign(nullptr, 0);
    CHECK(emptySig.size() == 64);
    CHECK(verifySignature(keys.publicKey().data(), nullptr, 0,
                          emptySig.data()));
    // Direct free functions, and null guards.
    uint8_t seed32[32];
    CHECK(hexToBytes(kVectors[0].seed32Hex, seed32, 32));
    const std::vector<uint8_t> direct = signMessage(
        seed32, reinterpret_cast<const uint8_t *>(message.data()),
        message.size());
    CHECK(direct == sig);
    CHECK(signMessage(nullptr, reinterpret_cast<const uint8_t *>("x"), 1)
              .empty());
    CHECK(!verifySignature(nullptr,
                           reinterpret_cast<const uint8_t *>("x"), 1,
                           sig.data()));
    endSection("Ed25519 sign/verify");
}

// ------------------------------------------------- wrong-phrase rejection
void testWrongPhrase() {
    beginSection("wrong-phrase rejection");
    std::vector<std::string> words = vectorWords(kVectors[0]);
    // Too few words.
    std::vector<std::string> shortPhrase(words.begin(), words.begin() + 23);
    CHECK(!validateMnemonic(shortPhrase));
    SignerKeys keys;
    CHECK(loadSignerKeys(shortPhrase, "", keys) ==
          KeyLoadResult::InvalidPhrase);
    CHECK(!keys.loaded());
    // Non-wordlist word.
    std::vector<std::string> badWord = words;
    badWord[5] = "notaword";
    CHECK(!validateMnemonic(badWord));
    CHECK(loadSignerKeys(badWord, "", keys) == KeyLoadResult::InvalidPhrase);
    // Swapped words: still wordlist words, but the seed check fails.
    std::vector<std::string> swapped = words;
    std::swap(swapped[0], swapped[1]);
    CHECK(!validateMnemonic(swapped));
    CHECK(loadSignerKeys(swapped, "", keys) == KeyLoadResult::InvalidPhrase);
    // Empty phrase.
    CHECK(!validateMnemonic({}));
    CHECK(loadSignerKeys({}, "", keys) == KeyLoadResult::InvalidPhrase);
    // Empty seed derivation.
    SecureBytes seed;
    CHECK(!mnemonicToSeed({}, "", seed));
    CHECK(seed.empty());
    endSection("wrong-phrase rejection");
}

// ------------------------------------------------------------ secure wipe
void testWipe() {
    beginSection("secure wipe");
    // SecureBytes: move leaves the source empty; wipe zeroes the buffer.
    const uint8_t material[4] = {0x11, 0x22, 0x33, 0x44};
    SecureBytes a(material, 4);
    CHECK(a.size() == 4);
    CHECK(a.data() != nullptr);
    const uint8_t *buffer = a.data();
    SecureBytes b(std::move(a));
    CHECK(a.empty());
    CHECK(a.data() == nullptr);
    CHECK(b.size() == 4);
    CHECK(b.data() == buffer);
    CHECK(b[0] == 0x11 && b[3] == 0x44);
    b.wipe();
    CHECK(b.empty());
    CHECK(b.data() == buffer);  // allocation kept, zeroed
    CHECK(buffer[0] == 0 && buffer[1] == 0 && buffer[2] == 0 &&
          buffer[3] == 0);
    // SignerKeys: after wipe the private-key buffer is all zeros,
    // the keys are unloaded, and sign() returns nothing.
    SignerKeys keys;
    CHECK(loadSignerKeys(vectorWords(kVectors[0]), "", keys) ==
          KeyLoadResult::Ok);
    const uint8_t *keyBuffer = keys.testPrivateKeyData();
    CHECK(keyBuffer != nullptr);
    bool anyNonZero = false;
    for (int i = 0; i < 32; ++i) anyNonZero |= keyBuffer[i] != 0;
    CHECK(anyNonZero);
    const std::string message = "wipe check";
    CHECK(!keys.sign(reinterpret_cast<const uint8_t *>(message.data()),
                     message.size())
               .empty());
    keys.wipe();
    CHECK(!keys.loaded());
    CHECK(keys.testPrivateKeyData() == keyBuffer);
    bool allZero = true;
    for (int i = 0; i < 32; ++i) allZero &= keyBuffer[i] == 0;
    CHECK(allZero);
    CHECK(keys.sign(reinterpret_cast<const uint8_t *>(message.data()),
                    message.size())
              .empty());
    // The destructor wipes too: load in a scope, snapshot the buffer,
    // leave the scope, and the buffer (still owned by the freed
    // SecureBytes) is only observed through the wipe path above —
    // the destructor calls the same wipe(), so this is covered by
    // the wipe() check, not re-observed here.
    endSection("secure wipe");
}

}  // namespace

int main() {
    testWordlist();
    testPhraseSplit();
    testDemoPhrase();
    testSeedVectors();
    testAddressDerivation();
    testSignVerify();
    testWrongPhrase();
    testWipe();
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
