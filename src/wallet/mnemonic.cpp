// Telim wallet — TON mnemonic phrases. See mnemonic.h for the
// verified derivation parameters and their primary sources.
//
// Implementation notes:
//   * HMAC-SHA512 and PBKDF2-HMAC-SHA512 come from OpenSSL (EVP). The
//     phrase is the HMAC *key* and the password is the HMAC *message* —
//     that order is what tonlib/ton-crypto do, and the published test
//     vectors confirm it (swapping them gives a different seed).
//   * No key material is ever logged or printed. Entropy and seed live
//     in SecureBytes and are wiped on destruction.

#include "wallet/mnemonic.h"

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "wallet/mnemonic_wordlist.h"

namespace telim::wallet {
namespace {

bool isBasicSeed(const SecureBytes &entropy) {
    // PBKDF2-HMAC-SHA512(entropy, "TON seed version", 390, 64)[0] == 0.
    uint8_t out[64];
    const char *salt = "TON seed version";
    if (PKCS5_PBKDF2_HMAC(
            reinterpret_cast<const char *>(entropy.data()),
            static_cast<int>(entropy.size()),
            reinterpret_cast<const unsigned char *>(salt),
            static_cast<int>(std::strlen(salt)),
            kTonBasicSeedCheckIterations, EVP_sha512(), 64, out) != 1) {
        return false;
    }
    const bool ok = out[0] == 0;
    OPENSSL_cleanse(out, sizeof out);
    return ok;
}

bool isPasswordSeed(const SecureBytes &entropy) {
    // PBKDF2-HMAC-SHA512(entropy, "TON fast seed version", 1, 64)[0] == 1.
    uint8_t out[64];
    const char *salt = "TON fast seed version";
    if (PKCS5_PBKDF2_HMAC(
            reinterpret_cast<const char *>(entropy.data()),
            static_cast<int>(entropy.size()),
            reinterpret_cast<const unsigned char *>(salt),
            static_cast<int>(std::strlen(salt)), 1, EVP_sha512(), 64,
            out) != 1) {
        return false;
    }
    const bool ok = out[0] == 1;
    OPENSSL_cleanse(out, sizeof out);
    return ok;
}

std::string lowerAscii(std::string s) {
    for (char &c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

}  // namespace

bool isWordlistWord(const std::string &word) {
    const std::string lower = lowerAscii(word);
    if (lower.empty()) return false;
    // The wordlist is sorted: binary search on the array.
    size_t lo = 0, hi = kTonMnemonicWordlistSize;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        const int cmp = std::strcmp(lower.c_str(), kTonMnemonicWordlist[mid]);
        if (cmp == 0) return true;
        if (cmp < 0) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return false;
}

std::vector<std::string> splitPhraseWords(const std::string &text) {
    std::vector<std::string> words;
    std::string current;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) {
                words.push_back(lowerAscii(current));
                current.clear();
            }
        } else {
            current += c;
        }
    }
    if (!current.empty()) words.push_back(lowerAscii(current));
    return words;
}

bool isDemoPhrase(const std::vector<std::string> &words) {
    if (words.size() != kTonMnemonicWordCount) return false;
    for (size_t i = 0; i < kTonMnemonicWordCount; ++i) {
        if (words[i] != kTonMnemonicWordlist[i]) return false;
    }
    return true;
}

bool mnemonicToEntropy(const std::vector<std::string> &words,
                       const std::string &password,
                       SecureBytes &entropyOut) {
    if (words.empty()) return false;
    std::string phrase;
    for (size_t i = 0; i < words.size(); ++i) {
        if (i > 0) phrase += ' ';
        phrase += lowerAscii(words[i]);
    }
    // HMAC-SHA512(key = phrase, message = password or "").
    unsigned int len = 0;
    uint8_t out[64];
    const unsigned char *hmac = HMAC(
        EVP_sha512(), phrase.data(), static_cast<int>(phrase.size()),
        reinterpret_cast<const unsigned char *>(password.data()),
        password.size(), out, &len);
    if (hmac == nullptr || len != 64) {
        OPENSSL_cleanse(out, sizeof out);
        return false;
    }
    entropyOut = SecureBytes(out, 64);
    OPENSSL_cleanse(out, sizeof out);
    return true;
}

bool mnemonicToSeed(const std::vector<std::string> &words,
                    const std::string &password,
                    SecureBytes &seedOut) {
    SecureBytes entropy;
    if (!mnemonicToEntropy(words, password, entropy)) return false;
    // PBKDF2-HMAC-SHA512(entropy, "TON default seed", 100000, 64).
    SecureBytes seed(kTonSeedSize);
    const char *salt = "TON default seed";
    if (PKCS5_PBKDF2_HMAC(
            reinterpret_cast<const char *>(entropy.data()),
            static_cast<int>(entropy.size()),
            reinterpret_cast<const unsigned char *>(salt),
            static_cast<int>(std::strlen(salt)),
            kTonSeedPbkdf2Iterations, EVP_sha512(),
            static_cast<int>(kTonSeedSize), seed.data()) != 1) {
        return false;
    }
    seedOut = std::move(seed);
    return true;
}

bool validateMnemonic(const std::vector<std::string> &words,
                      const std::string &password) {
    if (words.size() != kTonMnemonicWordCount) return false;
    for (const std::string &word : words) {
        if (!isWordlistWord(word)) return false;
    }
    if (!password.empty()) {
        // Password-protected phrases must need a password: the passless
        // entropy is a password seed and not a basic seed.
        SecureBytes passless;
        if (!mnemonicToEntropy(words, "", passless)) return false;
        if (!isPasswordSeed(passless) || isBasicSeed(passless)) {
            return false;
        }
    }
    SecureBytes entropy;
    if (!mnemonicToEntropy(words, password, entropy)) return false;
    return isBasicSeed(entropy);
}

std::vector<bool> detectPhraseMatch(
    const std::vector<std::string> &expected,
    const std::vector<std::string> &entered) {
    std::vector<bool> matches;
    matches.reserve(entered.size());
    for (size_t i = 0; i < entered.size(); ++i) {
        matches.push_back(i < expected.size() &&
                          lowerAscii(entered[i]) == lowerAscii(expected[i]));
    }
    return matches;
}

bool looksLikePhrase(const std::string &text) {
    const std::vector<std::string> words = splitPhraseWords(text);
    if (words.size() != kTonMnemonicWordCount) return false;
    for (const std::string &word : words) {
        if (!isWordlistWord(word)) return false;
    }
    return true;
}

}  // namespace telim::wallet
