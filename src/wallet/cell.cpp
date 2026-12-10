// Telim wallet — TON cells. See cell.h for the spec sources.
//
// Cell hash: SHA-256 over the standard representation
//   d1 || d2 || data(with completion tag) || per-ref: depth BE16 || hash
// with d1 = refs (ordinary, level 0), d2 = floor(bits/8)+ceil(bits/8).
// Hashing uses OpenSSL EVP (no deprecated low-level SHA-256 calls).

#include "wallet/cell.h"

#include <openssl/evp.h>

#include <algorithm>

namespace telim::wallet {
namespace {

constexpr int kMaxBits = 1023;
constexpr int kMaxRefs = 4;

// SHA-256 via EVP. Returns false (empty digest) on internal failure;
// callers treat a zero digest as a failure only if EVP reports one.
std::array<uint8_t, 32> Sha256(const uint8_t *data, size_t size) {
    std::array<uint8_t, 32> out{};
    unsigned int len = 0;
    if (EVP_Digest(data, size, out.data(), &len, EVP_sha256(),
                    nullptr) != 1 ||
        len != out.size()) {
        out.fill(0);
    }
    return out;
}

int HexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int Base64UrlValue(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '-') return 62;
    if (c == '_') return 63;
    return -1;
}

// CRC-16, ton-core src/utils/crc16.ts: poly 0x1021, init 0, MSB-first,
// message augmented with two zero bytes. Returns the two checksum
// bytes big-endian.
uint16_t Crc16Ton(const uint8_t *data, size_t size) {
    uint32_t reg = 0;
    const size_t total = size + 2;
    for (size_t i = 0; i < total; ++i) {
        const uint8_t byte = i < size ? data[i] : 0;
        int mask = 0x80;
        while (mask > 0) {
            reg <<= 1;
            if (byte & mask) {
                reg += 1;
            }
            mask >>= 1;
            if (reg > 0xFFFF) {
                reg &= 0xFFFF;
                reg ^= 0x1021;
            }
        }
    }
    return static_cast<uint16_t>(reg);
}

std::optional<TonAddress> ParseRawAddress(const std::string &text) {
    const size_t colon = text.find(':');
    if (colon == std::string::npos || colon == 0 ||
        text.find(':', colon + 1) != std::string::npos) {
        return std::nullopt;
    }
    const std::string workchain = text.substr(0, colon);
    const std::string hex = text.substr(colon + 1);
    if (hex.size() != 64) {
        return std::nullopt;
    }
    int wc = 0;
    {
        // Strict integer: optional '-' followed by digits only (stoi
        // alone would accept whitespace and '+').
        size_t i = 0;
        bool negative = false;
        if (i < workchain.size() && workchain[i] == '-') {
            negative = true;
            ++i;
        }
        if (i == workchain.size()) {
            return std::nullopt;
        }
        int value = 0;
        for (; i < workchain.size(); ++i) {
            const char c = workchain[i];
            if (c < '0' || c > '9') {
                return std::nullopt;
            }
            value = value * 10 + (c - '0');
            if (value > 1000) {
                return std::nullopt;
            }
        }
        wc = negative ? -value : value;
    }
    if (wc < -128 || wc > 127) {
        return std::nullopt;
    }
    TonAddress out;
    out.workchain = static_cast<int8_t>(wc);
    for (size_t i = 0; i < 32; ++i) {
        const int hi = HexValue(hex[2 * i]);
        const int lo = HexValue(hex[2 * i + 1]);
        if (hi < 0 || lo < 0) {
            return std::nullopt;
        }
        out.hash[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return out;
}

std::optional<TonAddress> ParseFriendlyAddress(const std::string &text) {
    if (text.size() != 48) {
        return std::nullopt;
    }
    std::vector<uint8_t> raw;
    raw.reserve(36);
    for (size_t i = 0; i < text.size(); i += 4) {
        const int v0 = Base64UrlValue(text[i]);
        const int v1 = Base64UrlValue(text[i + 1]);
        const int v2 = Base64UrlValue(text[i + 2]);
        const int v3 = Base64UrlValue(text[i + 3]);
        if (v0 < 0 || v1 < 0 || v2 < 0 || v3 < 0) {
            return std::nullopt;
        }
        const uint32_t triple = (static_cast<uint32_t>(v0) << 18) |
                                (static_cast<uint32_t>(v1) << 12) |
                                (static_cast<uint32_t>(v2) << 6) |
                                static_cast<uint32_t>(v3);
        raw.push_back(static_cast<uint8_t>((triple >> 16) & 0xFF));
        raw.push_back(static_cast<uint8_t>((triple >> 8) & 0xFF));
        raw.push_back(static_cast<uint8_t>(triple & 0xFF));
    }
    if (raw.size() != 36) {
        return std::nullopt;
    }
    const uint8_t tag = raw[0];
    if ((tag & 0x3F) != 0x11) {
        return std::nullopt;
    }
    const uint16_t stored = static_cast<uint16_t>(
        (static_cast<uint16_t>(raw[34]) << 8) | raw[35]);
    if (Crc16Ton(raw.data(), 34) != stored) {
        return std::nullopt;
    }
    TonAddress out;
    out.workchain = static_cast<int8_t>(raw[1]);
    std::copy(raw.begin() + 2, raw.begin() + 34, out.hash.begin());
    return out;
}

}  // namespace

std::optional<TonAddress> ParseTonAddress(const std::string &text) {
    if (text.find(':') != std::string::npos) {
        return ParseRawAddress(text);
    }
    return ParseFriendlyAddress(text);
}

Cell::Cell()
    : Cell(std::vector<uint8_t>(), 0, std::vector<Cell>()) {}

Cell::Cell(std::vector<uint8_t> bytes, int bits, std::vector<Cell> refs)
    : bytes_(std::move(bytes)), bits_(bits), refs_(std::move(refs)) {
    int maxRefDepth = -1;
    for (const auto &ref : refs_) {
        maxRefDepth = std::max(maxRefDepth, ref.depth_);
    }
    depth_ = refs_.empty() ? 0 : maxRefDepth + 1;

    std::vector<uint8_t> repr;
    repr.reserve(2 + bytes_.size() + refs_.size() * 34);
    repr.push_back(static_cast<uint8_t>(refs_.size()));
    const int fullBytes = bits_ / 8;
    const int ceilBytes = (bits_ + 7) / 8;
    repr.push_back(static_cast<uint8_t>(fullBytes + ceilBytes));
    for (int i = 0; i < ceilBytes; ++i) {
        uint8_t b = bytes_[static_cast<size_t>(i)];
        if (i == ceilBytes - 1 && bits_ % 8 != 0) {
            b = static_cast<uint8_t>(
                b | (1u << (7 - (bits_ % 8))));
        }
        repr.push_back(b);
    }
    for (const auto &ref : refs_) {
        repr.push_back(static_cast<uint8_t>((ref.depth_ >> 8) & 0xFF));
        repr.push_back(static_cast<uint8_t>(ref.depth_ & 0xFF));
        repr.insert(repr.end(), ref.hash_.begin(), ref.hash_.end());
    }
    hash_ = Sha256(repr.data(), repr.size());
}

std::vector<uint8_t> Cell::dataBytes() const {
    std::vector<uint8_t> out = bytes_;
    if (bits_ % 8 != 0 && !out.empty()) {
        out.back() = static_cast<uint8_t>(
            out.back() | (1u << (7 - (bits_ % 8))));
    }
    return out;
}

CellBuilder &CellBuilder::bit(bool value) {
    if (!ok_) {
        return *this;
    }
    if (bits_ >= kMaxBits) {
        ok_ = false;
        return *this;
    }
    if (bits_ % 8 == 0) {
        bytes_.push_back(0);
    }
    if (value) {
        bytes_.back() = static_cast<uint8_t>(
            bytes_.back() | (1u << (7 - (bits_ % 8))));
    }
    ++bits_;
    return *this;
}

CellBuilder &CellBuilder::uint(uint64_t value, int bits) {
    if (!ok_) {
        return *this;
    }
    if (bits < 0 || bits > 64) {
        ok_ = false;
        return *this;
    }
    for (int i = bits - 1; i >= 0; --i) {
        bit(((value >> i) & 1) != 0);
        if (!ok_) {
            return *this;
        }
    }
    return *this;
}

CellBuilder &CellBuilder::intValue(int64_t value, int bits) {
    return uint(static_cast<uint64_t>(value), bits);
}

CellBuilder &CellBuilder::bytes(const uint8_t *data, size_t size) {
    if (!ok_) {
        return *this;
    }
    if (data == nullptr && size != 0) {
        ok_ = false;
        return *this;
    }
    for (size_t i = 0; i < size; ++i) {
        uint(data[i], 8);
        if (!ok_) {
            return *this;
        }
    }
    return *this;
}

CellBuilder &CellBuilder::bytes(const std::vector<uint8_t> &data) {
    return bytes(data.data(), data.size());
}

CellBuilder &CellBuilder::bits(const uint8_t *data, int fromBit,
                              int bitCount) {
    if (!ok_) {
        return *this;
    }
    if (data == nullptr && bitCount != 0) {
        ok_ = false;
        return *this;
    }
    if (fromBit < 0 || bitCount < 0) {
        ok_ = false;
        return *this;
    }
    for (int i = 0; i < bitCount; ++i) {
        const int p = fromBit + i;
        bit(((data[p / 8] >> (7 - (p % 8))) & 1) != 0);
        if (!ok_) {
            return *this;
        }
    }
    return *this;
}

CellBuilder &CellBuilder::varUint16(uint64_t value) {
    if (!ok_) {
        return *this;
    }
    int len = 0;
    uint64_t v = value;
    while (v != 0) {
        ++len;
        v >>= 8;
    }
    if (len > 15) {
        ok_ = false;
        return *this;
    }
    uint(static_cast<uint64_t>(len), 4);
    for (int i = len - 1; i >= 0; --i) {
        uint((value >> (8 * i)) & 0xFF, 8);
        if (!ok_) {
            return *this;
        }
    }
    return *this;
}

CellBuilder &CellBuilder::address(const TonAddress &addr) {
    bit(true);
    bit(false);  // tag `10` (addr_std)
    bit(false);  // anycast: none
    intValue(addr.workchain, 8);
    bytes(addr.hash.data(), addr.hash.size());
    return *this;
}

CellBuilder &CellBuilder::addressNone() {
    bit(false);
    bit(false);
    return *this;
}

CellBuilder &CellBuilder::ref(Cell cell) {
    if (!ok_) {
        return *this;
    }
    if (refs_.size() >= static_cast<size_t>(kMaxRefs)) {
        ok_ = false;
        return *this;
    }
    refs_.push_back(std::move(cell));
    return *this;
}

std::optional<Cell> CellBuilder::build() const {
    if (!ok_ || bits_ > kMaxBits ||
        refs_.size() > static_cast<size_t>(kMaxRefs)) {
        return std::nullopt;
    }
    return Cell(bytes_, bits_, refs_);
}

}  // namespace telim::wallet
