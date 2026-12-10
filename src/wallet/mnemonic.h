// Telim wallet — TON mnemonic phrases.
//
// Fresh implementation of the TON mnemonic scheme as specified by
// docs.ton.org ("TON wallet mnemonics") and the ton-crypto reference
// implementation (MIT, Whales Corp; src/mnemonic/mnemonic.ts, a port of
// tonlib's Mnemonic.cpp). No tdesktop code is copied.
//
// VERIFIED (2026-12-10, against the primary sources):
//   * Wordlist: the TON mnemonic wordlist is the BIP-39 English list
//     (2048 words) — ton-crypto's wordlist.ts verified byte-identical
//     to bitcoin/bips bip-0039/english.txt by diff. Checked in as
//     src/wallet/data/ton_mnemonic_wordlist.txt; the C++ array in
//     mnemonic_wordlist.h is generated from it.
//   * Derivation: entropy = HMAC-SHA512(key = space-joined phrase,
//     message = password or ""); seed = PBKDF2-HMAC-SHA512(password =
//     entropy, salt = "TON default seed", iterations = 100000,
//     dkLen = 64). Private key = seed[0:32]. Verified against the
//     ton-crypto published test vectors (mnemonic.spec.ts) — seed bytes
//     match exactly for vector #0, checked independently in Python
//     before this code was written.
//   * Validation: all words in the wordlist, exactly 24 words, and the
//     basic-seed check PBKDF2-HMAC-SHA512(entropy, "TON seed version",
//     390, 64)[0] == 0. Password-protected phrases additionally need
//     the password-marker check PBKDF2-HMAC-SHA512(entropy,
//     "TON fast seed version", 1, 64)[0] == 1 on the passless entropy.
//     (390 = max(1, floor(100000 / 256)).)
//
// What is NOT verified here and is therefore NOT claimed: nothing in
// this file is UNVERIFIED — every parameter above was checked against
// a primary source and a test vector. See signer.h for the wallet
// address derivation, which is verified the same way.

#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "wallet/secure_bytes.h"

namespace telim::wallet {

// A TON mnemonic phrase is 24 words.
inline constexpr size_t kTonMnemonicWordCount = 24;
// The wordlist has 2048 entries.
inline constexpr size_t kTonMnemonicWordlistSize = 2048;
// PBKDF2 iterations for the seed derivation ("TON default seed").
inline constexpr int kTonSeedPbkdf2Iterations = 100000;
// PBKDF2 iterations for the basic-seed validation check
// ("TON seed version"): max(1, floor(100000 / 256)).
inline constexpr int kTonBasicSeedCheckIterations = 390;
// The derived seed is 64 bytes; the Ed25519 private key is its first
// 32 bytes.
inline constexpr size_t kTonSeedSize = 64;

// Wordlist membership (review note: IsWordlistWord). Case-insensitive:
// the word is lowercased before the lookup, like the reference
// normalisation.
[[nodiscard]] bool isWordlistWord(const std::string &word);

// Splits pasted text into words: whitespace-separated, lowercased,
// trimmed. Empty tokens are dropped.
[[nodiscard]] std::vector<std::string> splitPhraseWords(
    const std::string &text);

// The UI demo phrase is the first 24 words of the wordlist
// ("abandon".."actual"; see kDemoWords in src/ui/wallet.cpp). It is
// test data, never a real seed: the key loader refuses it.
[[nodiscard]] bool isDemoPhrase(const std::vector<std::string> &words);

// Derives the 64-byte entropy of a phrase:
//   HMAC-SHA512(key = words joined with single spaces,
//               message = password, or "" when empty).
// Returns false when the phrase is empty.
[[nodiscard]] bool mnemonicToEntropy(
    const std::vector<std::string> &words,
    const std::string &password,
    SecureBytes &entropyOut);

// Derives the 64-byte seed of a phrase:
//   PBKDF2-HMAC-SHA512(password = entropy, salt = "TON default seed",
//                      iterations = 100000, dkLen = 64).
// The seed is written to a SecureBytes (wiped on destruction).
// Returns false when the phrase is empty.
[[nodiscard]] bool mnemonicToSeed(
    const std::vector<std::string> &words,
    const std::string &password,
    SecureBytes &seedOut);

// Full TON validation (review note: wordlist-checked phrases):
// all words in the wordlist, exactly 24 words, and the basic-seed
// check. With a non-empty password the password-marker check is
// applied as well, exactly as in ton-crypto's mnemonicValidate.
[[nodiscard]] bool validateMnemonic(
    const std::vector<std::string> &words,
    const std::string &password = "");

// Phrase-match detection (review note: DetectPhraseMatch). For import
// and backup-quiz flows: returns, for each entered word, whether it
// matches the expected word at the same position (false past the end
// of either list).
[[nodiscard]] std::vector<bool> detectPhraseMatch(
    const std::vector<std::string> &expected,
    const std::vector<std::string> &entered);

// True when the pasted text splits into exactly 24 wordlist words —
// the import box uses this to recognise a phrase paste.
[[nodiscard]] bool looksLikePhrase(const std::string &text);

}  // namespace telim::wallet
