// Telim wallet — Ed25519 signing engine. See signer.h for the
// verified parameters and their primary sources.
//
// Implementation notes:
//   * Ed25519 and SHA-256 come from OpenSSL EVP (raw keys, one-shot
//     DigestSign/DigestVerify; SHA256() for cell hashing).
//   * The wallet address derivation needs TON cells: a minimal
//     bit-writer, a minimal BOC parser (just enough to read the
//     embedded v4R2 code cell), and the ton-core cell-hash algorithm
//     (ordinary cells, level 0). Written fresh from the TON cell
//     spec and ton-core's wonderCalculator/getRepr; verified against
//     the tonutils-rs fixture in an independent Python prototype
//     before this code was written (code/data/state-init hashes and
//     the friendly address all matched).
//   * No key material is ever logged or printed. Seeds live in
//     SecureBytes only while deriving, then are wiped.

#include "wallet/signer.h"

#include <openssl/evp.h>
#include <openssl/sha.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>

namespace telim::wallet {
namespace {

// ---------------------------------------------------------------------
// Ed25519 via OpenSSL EVP (raw keys).
// ---------------------------------------------------------------------

bool rawPrivateKeyToPublic(const uint8_t *seed32, uint8_t *pub32Out) {
    EVP_PKEY *pkey =
        EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr, seed32, 32);
    if (pkey == nullptr) return false;
    size_t len = 32;
    const bool ok =
        EVP_PKEY_get_raw_public_key(pkey, pub32Out, &len) == 1 && len == 32;
    EVP_PKEY_free(pkey);
    return ok;
}

// ---------------------------------------------------------------------
// Bit writer: stores bits MSB-first, like a TON cell builder.
// ---------------------------------------------------------------------

struct BitWriter {
    std::vector<uint8_t> bytes;
    size_t bits = 0;

    void storeBit(bool b) {
        if (bits % 8 == 0) bytes.push_back(0);
        if (b) bytes.back() |= static_cast<uint8_t>(1u << (7 - (bits % 8)));
        ++bits;
    }

    void storeUint(uint64_t value, int bitCount) {
        for (int i = bitCount - 1; i >= 0; --i) {
            storeBit(((value >> i) & 1u) != 0);
        }
    }

    void storeBytes(const uint8_t *data, size_t size) {
        for (size_t i = 0; i < size; ++i) storeUint(data[i], 8);
    }
};

// Padded data for a cell hash: the bits plus a 1 bit and zero bits to
// the next byte boundary (no tag when already byte-aligned).
std::vector<uint8_t> paddedData(const BitWriter &w) {
    std::vector<uint8_t> out = w.bytes;
    const size_t rem = w.bits % 8;
    if (rem != 0) {
        // The last byte already holds the data bits in its high bits;
        // set the completion tag in the next free bit.
        out.back() |= static_cast<uint8_t>(1u << (7 - rem));
    }
    return out;
}

// ---------------------------------------------------------------------
// Minimal TON cell + representation hash (ordinary cells, level 0).
// ---------------------------------------------------------------------

struct Cell {
    BitWriter bits;
    std::vector<Cell> refs;

    // SHA-256 of the representation:
    //   d1 = refs count, d2 = ceil(bits/8) + floor(bits/8),
    //   padded data, then per ref: child depth (BE16) + child hash.
    std::array<uint8_t, 32> hash() const {
        std::vector<uint8_t> repr;
        repr.push_back(static_cast<uint8_t>(refs.size()));
        const size_t nbits = bits.bits;
        repr.push_back(static_cast<uint8_t>((nbits + 7) / 8 + nbits / 8));
        const std::vector<uint8_t> data = paddedData(bits);
        repr.insert(repr.end(), data.begin(), data.end());
        for (const Cell &ref : refs) {
            const uint16_t depth = ref.depth();
            repr.push_back(static_cast<uint8_t>(depth >> 8));
            repr.push_back(static_cast<uint8_t>(depth & 0xff));
        }
        for (const Cell &ref : refs) {
            const std::array<uint8_t, 32> h = ref.hash();
            repr.insert(repr.end(), h.begin(), h.end());
        }
        std::array<uint8_t, 32> out{};
        SHA256(repr.data(), repr.size(), out.data());
        return out;
    }

    uint16_t depth() const {
        uint16_t maxChild = 0;
        for (const Cell &ref : refs) {
            maxChild = std::max(maxChild, ref.depth());
        }
        return refs.empty() ? 0 : static_cast<uint16_t>(maxChild + 1);
    }
};

// ---------------------------------------------------------------------
// Base64 (standard, padded) decode — for the embedded code BOC.
// ---------------------------------------------------------------------

bool base64Decode(const std::string &in, std::vector<uint8_t> &out) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    if (in.size() % 4 != 0) return false;
    out.clear();
    for (size_t i = 0; i < in.size(); i += 4) {
        if (in[i + 2] == '=' || in[i + 3] == '=') {
            // Padding: only the last group may be padded.
            if (i + 4 != in.size()) return false;
            const int a = value(in[i]);
            const int b = value(in[i + 1]);
            if (a < 0 || b < 0) return false;
            if (in[i + 2] == '=' && in[i + 3] == '=') {
                out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
            } else if (in[i + 3] == '=') {
                const int c = value(in[i + 2]);
                if (c < 0) return false;
                out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
                out.push_back(
                    static_cast<uint8_t>(((b & 0xf) << 4) | (c >> 2)));
            } else {
                return false;
            }
            continue;
        }
        const int a = value(in[i]);
        const int b = value(in[i + 1]);
        const int c = value(in[i + 2]);
        const int d = value(in[i + 3]);
        if (a < 0 || b < 0 || c < 0 || d < 0) return false;
        out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
        out.push_back(static_cast<uint8_t>(((b & 0xf) << 4) | (c >> 2)));
        out.push_back(static_cast<uint8_t>(((c & 0x3) << 6) | d));
    }
    return true;
}

// ---------------------------------------------------------------------
// Minimal BOC parser — just enough to read the embedded v4R2 code
// cell. Refuses indexed-with-CRC, cached-bits and hashed/exotic
// cells: the embedded BOC has none of those.
// ---------------------------------------------------------------------

struct BocCell {
    std::vector<uint8_t> data;
    size_t bits = 0;
    std::vector<size_t> refs;
};

std::optional<std::vector<BocCell>> parseBoc(
    const std::vector<uint8_t> &raw, size_t &rootIndex) {
    if (raw.size() < 8) return std::nullopt;
    if (!(raw[0] == 0xb5 && raw[1] == 0xee && raw[2] == 0x9c &&
          raw[3] == 0x72)) {
        return std::nullopt;  // only the plain BOC magic is supported
    }
    const uint8_t flagsByte = raw[4];
    const bool hasIdx = (flagsByte & 0x80) != 0;
    const bool hasCrc = (flagsByte & 0x40) != 0;
    const bool hasCacheBits = (flagsByte & 0x20) != 0;
    if (hasCrc || hasCacheBits) return std::nullopt;
    const size_t size = flagsByte & 0x07;
    const size_t offBytes = raw[5];
    if (size == 0 || size > 4 || offBytes == 0 || offBytes > 8) {
        return std::nullopt;
    }
    size_t pos = 6;
    auto readUint = [&](size_t bytes, uint64_t &value) -> bool {
        if (pos + bytes > raw.size()) return false;
        value = 0;
        for (size_t i = 0; i < bytes; ++i) {
            value = (value << 8) | raw[pos + i];
        }
        pos += bytes;
        return true;
    };
    uint64_t cells = 0, roots = 0, absent = 0, totalCellSize = 0;
    if (!readUint(size, cells) || !readUint(size, roots) ||
        !readUint(size, absent) || !readUint(offBytes, totalCellSize)) {
        return std::nullopt;
    }
    if (roots != 1 || absent != 0) return std::nullopt;
    uint64_t rootId = 0;
    if (!readUint(size, rootId)) return std::nullopt;
    if (hasIdx) {
        if (pos + cells * offBytes > raw.size()) return std::nullopt;
        pos += cells * offBytes;
    }
    if (pos + totalCellSize > raw.size()) return std::nullopt;
    const uint8_t *cellData = raw.data() + pos;
    std::vector<BocCell> parsed;
    parsed.reserve(static_cast<size_t>(cells));
    size_t cellPos = 0;
    for (uint64_t i = 0; i < cells; ++i) {
        if (cellPos + 2 > totalCellSize) return std::nullopt;
        const uint8_t d1 = cellData[cellPos];
        const uint8_t d2 = cellData[cellPos + 1];
        cellPos += 2;
        const size_t refsCount = d1 % 8;
        const bool exotic = (d1 & 8) != 0;
        const bool hasHashes = (d1 & 16) != 0;
        if (exotic || hasHashes) return std::nullopt;
        const size_t dataBytes = (d2 + 1) / 2;
        if (cellPos + dataBytes > totalCellSize) return std::nullopt;
        BocCell cell;
        cell.data.assign(cellData + cellPos, cellData + cellPos + dataBytes);
        cellPos += dataBytes;
        if (d2 % 2 == 1) {
            // Padded: the completion tag is the lowest set bit of the
            // last data byte.
            const uint8_t last = cell.data.back();
            if (last == 0) return std::nullopt;
            int trailingZeros = 0;
            while (((last >> trailingZeros) & 1u) == 0) ++trailingZeros;
            cell.bits = (dataBytes - 1) * 8 + (7 - trailingZeros);
        } else {
            cell.bits = d2 * 4;
        }
        for (size_t r = 0; r < refsCount; ++r) {
            if (cellPos + size > totalCellSize) return std::nullopt;
            uint64_t ref = 0;
            for (size_t b = 0; b < size; ++b) {
                ref = (ref << 8) | cellData[cellPos + b];
            }
            cellPos += size;
            if (ref >= cells) return std::nullopt;
            cell.refs.push_back(static_cast<size_t>(ref));
        }
        parsed.push_back(std::move(cell));
    }
    if (cellPos != totalCellSize) return std::nullopt;
    rootIndex = static_cast<size_t>(rootId);
    return parsed;
}

// Builds the Cell tree for a parsed BOC cell index, hashing children
// first. BOC cells are stored parents-before-children, so hashing in
// reverse index order resolves every reference.
std::optional<std::array<uint8_t, 32>> hashParsedBoc(
    const std::vector<BocCell> &parsed, size_t rootIndex) {
    const size_t n = parsed.size();
    if (rootIndex >= n) return std::nullopt;
    std::vector<std::optional<std::array<uint8_t, 32>>> hashes(n);
    std::vector<uint16_t> depths(n, 0);
    std::vector<Cell> cells(n);
    for (size_t i = n; i-- > 0;) {
        Cell &cell = cells[i];
        const BocCell &src = parsed[i];
        for (size_t b = 0; b < src.bits; ++b) {
            const uint8_t byte = src.data[b / 8];
            cell.bits.storeBit(((byte >> (7 - (b % 8))) & 1u) != 0);
        }
        for (size_t ref : src.refs) {
            if (ref >= n || !hashes[ref].has_value()) return std::nullopt;
            cell.refs.push_back(cells[ref]);
        }
        hashes[i] = cell.hash();
        depths[i] = cell.depth();
    }
    return hashes[rootIndex];
}

// ---------------------------------------------------------------------
// v4R2 code cell (base64 BOC), from @ton/ton's WalletContractV4
// (MIT, Whales Corp). The code is a compiled contract, not source:
// it is data the address derivation hashes.
// ---------------------------------------------------------------------

const char *kWalletV4CodeBocBase64 =
    "te6ccgECFAEAAtQAART/APSkE/S88sgLAQIBIAIDAgFIBAUE+PKDCNcYINMf0x/"
    "THwL4I7vyZO1E0NMf0x/T//QE0VFDuvKhUVG68qIF+QFUEGT5EPKj+AAkpMjLH1"
    "JAyx9SMMv/UhD0AMntVPgPAdMHIcAAn2xRkyDXSpbTB9QC+wDoMOAhwAHjACHAAu"
    "MAAcADkTDjDQOkyMsfEssfy/8QERITAubQAdDTAyFxsJJfBOAi10nBIJJfBOAC0x"
    "8hghBwbHVnvSKCEGRzdHK9sJJfBeAD+kAwIPpEAcjKB8v/ydDtRNCBAUDXIfQEMF"
    "yBAQj0Cm+hMbOSXwfgBdM/yCWCEHBsdWe6kjgw4w0DghBkc3RyupJfBuMNBgcCA"
    "SAICQB4AfoA9AQw+CdvIjBQCqEhvvLgUIIQcGx1Z4MesXCAGFAEywUmzxZY+gIZ9"
    "ADLaRfLH1Jgyz8gyYBA+wAGAIpQBIEBCPRZMO1E0IEBQNcgyAHPFvQAye1UAXKw"
    "jiOCEGRzdHKDHrFwgBhQBcsFUAPPFiP6AhPLassfyz/JgED7AJJfA+ICASAKCwBZ"
    "vSQrb2omhAgKBrkPoCGEcNQICEekk30pkQzmkD6f+YN4EoAbeBAUiYcVnzGEAgF"
    "YDA0AEbjJftRNDXCx+AA9sp37UTQgQFA1yH0BDACyMoHy//J0AGBAQj0Cm+hMYA"
    "IBIA4PABmtznaiaEAga5Drhf/AABmvHfaiaEAQa5DrhY/AAG7SB/oA1NQi+QAFy"
    "MoHFcv/ydB3dIAYyMsFywIizxZQBfoCFMtrEszMyXP7AMhAFIEBCPRR8qcCAHCB"
    "AQjXGPoA0z/IVCBHgQEI9FHyp4IQbm90ZXB0gBjIywXLAlAGzxZQBPoCFMtqEss"
    "fyz/Jc/sAAgBsgQEI1xj6ANM/MFIkgQEI9Fnyp4IQZHN0cnB0gBjIywXLAlAFz"
    "xZQA/oCE8tqyx8Syz/Jc/sAAAr0AMntVA==";

std::optional<std::array<uint8_t, 32>> v4CodeCellHash() {
    std::vector<uint8_t> raw;
    if (!base64Decode(kWalletV4CodeBocBase64, raw)) return std::nullopt;
    size_t rootIndex = 0;
    const std::optional<std::vector<BocCell>> parsed = parseBoc(raw, rootIndex);
    if (!parsed.has_value()) return std::nullopt;
    return hashParsedBoc(*parsed, rootIndex);
}

// ---------------------------------------------------------------------
// CRC-16/XMODEM (poly 0x1021, init 0x0000) and base64url encoding for
// the user-friendly address form.
// ---------------------------------------------------------------------

uint16_t tonCrc16(const uint8_t *data, size_t size) {
    uint16_t crc = 0;
    for (size_t i = 0; i < size; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000)
                      ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                      : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

std::string base64UrlEncode(const uint8_t *data, size_t size) {
    static const char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    for (size_t i = 0; i < size; i += 3) {
        const size_t rem = size - i;
        const uint32_t a = data[i];
        const uint32_t b = rem > 1 ? data[i + 1] : 0;
        const uint32_t c = rem > 2 ? data[i + 2] : 0;
        const uint32_t triple = (a << 16) | (b << 8) | c;
        out += kAlphabet[(triple >> 18) & 0x3f];
        out += kAlphabet[(triple >> 12) & 0x3f];
        if (rem > 1) out += kAlphabet[(triple >> 6) & 0x3f];
        if (rem > 2) out += kAlphabet[triple & 0x3f];
    }
    return out;
}

std::string hexEncode(const uint8_t *data, size_t size) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        out += kHex[data[i] >> 4];
        out += kHex[data[i] & 0xf];
    }
    return out;
}

}  // namespace

bool deriveKeyPairFromSeed(const uint8_t *seed32, Ed25519KeyPair &out) {
    if (seed32 == nullptr) return false;
    uint8_t pub[32];
    if (!rawPrivateKeyToPublic(seed32, pub)) return false;
    out.privateKey = SecureBytes(seed32, 32);
    std::memcpy(out.publicKey.data(), pub, 32);
    OPENSSL_cleanse(pub, sizeof pub);
    return true;
}

bool deriveKeyPairFromMnemonic(const std::vector<std::string> &words,
                               const std::string &password,
                               Ed25519KeyPair &out) {
    SecureBytes seed;
    if (!mnemonicToSeed(words, password, seed)) return false;
    if (seed.size() != kTonSeedSize) return false;
    // The Ed25519 private key is the first 32 seed bytes.
    const bool ok = deriveKeyPairFromSeed(seed.data(), out);
    return ok;
}

std::vector<uint8_t> signMessage(const uint8_t *privateKey32,
                                 const uint8_t *message,
                                 size_t messageSize) {
    if (privateKey32 == nullptr) return {};
    EVP_PKEY *pkey = EVP_PKEY_new_raw_private_key(EVP_PKEY_ED25519, nullptr,
                                                  privateKey32, 32);
    if (pkey == nullptr) return {};
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    std::vector<uint8_t> sig(64);
    size_t sigLen = 64;
    bool ok = false;
    if (ctx != nullptr &&
        EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, pkey) == 1 &&
        EVP_DigestSign(ctx, sig.data(), &sigLen, message, messageSize) == 1 &&
        sigLen == 64) {
        ok = true;
    }
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    if (!ok) {
        OPENSSL_cleanse(sig.data(), sig.size());
        return {};
    }
    return sig;
}

bool verifySignature(const uint8_t *publicKey32,
                     const uint8_t *message,
                     size_t messageSize,
                     const uint8_t *signature64) {
    if (publicKey32 == nullptr || signature64 == nullptr) return false;
    EVP_PKEY *pkey = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr,
                                                 publicKey32, 32);
    if (pkey == nullptr) return false;
    EVP_MD_CTX *ctx = EVP_MD_CTX_new();
    bool ok = false;
    if (ctx != nullptr &&
        EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, pkey) == 1 &&
        EVP_DigestVerify(ctx, signature64, 64, message, messageSize) == 1) {
        ok = true;
    }
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(pkey);
    return ok;
}

std::array<uint8_t, 32> testV4CodeCellHash() {
    const std::optional<std::array<uint8_t, 32>> hash = v4CodeCellHash();
    if (!hash.has_value()) return std::array<uint8_t, 32>{};
    return *hash;
}

bool deriveWalletAddressV4R2(const uint8_t *publicKey32,
                             int workchain,
                             uint32_t walletId,
                             bool bounceable,
                             bool testnet,
                             WalletAddress &out) {
    if (publicKey32 == nullptr) return false;
    if (workchain != 0 && workchain != -1) return false;
    if (walletId == 0) {
        walletId = kWalletV4DefaultId + static_cast<uint32_t>(workchain);
    }
    const std::optional<std::array<uint8_t, 32>> codeHash = v4CodeCellHash();
    if (!codeHash.has_value()) return false;

    // Data cell: seqno(32) + walletId(32) + publicKey(256) + empty-dict bit.
    Cell data;
    data.bits.storeUint(0, 32);
    data.bits.storeUint(walletId, 32);
    data.bits.storeBytes(publicKey32, 32);
    data.bits.storeBit(false);
    const std::array<uint8_t, 32> dataHash = data.hash();

    // StateInit cell (block.tlb): split_depth absent (0), special
    // absent (0), code ref (1), data ref (1), empty library dict (0).
    // The code cell is rebuilt from its BOC so the state init can
    // reference it; its hash is the verified code hash.
    std::vector<uint8_t> raw;
    if (!base64Decode(kWalletV4CodeBocBase64, raw)) return false;
    size_t rootIndex = 0;
    const std::optional<std::vector<BocCell>> parsed = parseBoc(raw, rootIndex);
    if (!parsed.has_value()) return false;
    // Rebuild the code cell tree for the state-init reference.
    std::vector<Cell> codeCells(parsed->size());
    for (size_t i = parsed->size(); i-- > 0;) {
        Cell &cell = codeCells[i];
        const BocCell &src = (*parsed)[i];
        for (size_t b = 0; b < src.bits; ++b) {
            const uint8_t byte = src.data[b / 8];
            cell.bits.storeBit(((byte >> (7 - (b % 8))) & 1u) != 0);
        }
        for (size_t ref : src.refs) cell.refs.push_back(codeCells[ref]);
    }
    Cell &code = codeCells[rootIndex];
    if (code.hash() != *codeHash) return false;  // internal consistency

    Cell stateInit;
    stateInit.bits.storeBit(false);  // split_depth absent
    stateInit.bits.storeBit(false);  // special absent
    stateInit.bits.storeBit(true);   // code ref present
    stateInit.bits.storeBit(true);   // data ref present
    stateInit.bits.storeBit(false);  // empty library dict
    stateInit.refs.push_back(code);
    stateInit.refs.push_back(data);
    const std::array<uint8_t, 32> stateHash = stateInit.hash();

    out.workchain = workchain;
    out.hash = stateHash;
    out.raw = std::to_string(workchain) + ":" + hexEncode(stateHash.data(), 32);

    // User-friendly form: flags, workchain byte, hash, CRC-16/XMODEM.
    uint8_t flags = bounceable ? 0x11 : 0x51;
    if (testnet) flags = static_cast<uint8_t>(flags | 0x80);
    std::vector<uint8_t> friendly;
    friendly.push_back(flags);
    friendly.push_back(static_cast<uint8_t>(workchain & 0xff));
    friendly.insert(friendly.end(), stateHash.begin(), stateHash.end());
    const uint16_t crc = tonCrc16(friendly.data(), friendly.size());
    friendly.push_back(static_cast<uint8_t>(crc >> 8));
    friendly.push_back(static_cast<uint8_t>(crc & 0xff));
    out.friendly = base64UrlEncode(friendly.data(), friendly.size());
    (void)dataHash;  // the data hash is covered by the state-init hash
    return true;
}

SignerKeys::~SignerKeys() { wipe(); }

SignerKeys::SignerKeys(SignerKeys &&other) noexcept
    : keyPair_(std::move(other.keyPair_)),
      address_(std::move(other.address_)),
      loaded_(other.loaded_) {
    other.loaded_ = false;
}

SignerKeys &SignerKeys::operator=(SignerKeys &&other) noexcept {
    if (this != &other) {
        wipe();
        keyPair_ = std::move(other.keyPair_);
        address_ = std::move(other.address_);
        loaded_ = other.loaded_;
        other.loaded_ = false;
    }
    return *this;
}

void SignerKeys::wipe() {
    keyPair_.privateKey.wipe();
    keyPair_.publicKey.fill(0);
    address_ = WalletAddress{};
    loaded_ = false;
}

std::vector<uint8_t> SignerKeys::sign(const uint8_t *message,
                                      size_t messageSize) const {
    if (!loaded_ || keyPair_.privateKey.size() != 32) return {};
    return signMessage(keyPair_.privateKey.data(), message, messageSize);
}

KeyLoadResult loadSignerKeys(const std::vector<std::string> &words,
                             const std::string &password,
                             SignerKeys &out) {
    out.wipe();
    if (words.empty()) return KeyLoadResult::InvalidPhrase;
    // The demo phrase is refused by name, before validation: it is
    // test data, never a seed — even though it would also fail the
    // basic-seed check.
    if (isDemoPhrase(words)) return KeyLoadResult::DemoPhraseRefused;
    if (!validateMnemonic(words, password)) {
        return KeyLoadResult::InvalidPhrase;
    }
    Ed25519KeyPair pair;
    if (!deriveKeyPairFromMnemonic(words, password, pair)) {
        return KeyLoadResult::InvalidPhrase;
    }
    WalletAddress address;
    if (!deriveWalletAddressV4R2(pair.publicKey.data(), 0, 0, false, false,
                                  address)) {
        return KeyLoadResult::InvalidPhrase;
    }
    out.keyPair_ = std::move(pair);
    out.address_ = std::move(address);
    out.loaded_ = true;
    return KeyLoadResult::Ok;
}

}  // namespace telim::wallet
