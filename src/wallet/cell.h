// Telim wallet — TON cells: builder + standard-representation hash.
//
// Fresh code, written from the public TON specifications:
//   * cell layout and hash: docs.ton.org "Cells" page, the Tact book
//     "Cells, Builders, and Slices" standard-representation section,
//     and ton-core's src/boc/cell/wonderCalculator.ts +
//     src/boc/cell/serialization.ts. All three agree:
//       hash(c) = SHA-256(d1 || d2 || data || per-ref: depth BE16 || hash)
//       d1 = refs + 8*exotic + 32*level   (0 for ordinary level-0 cells)
//       d2 = floor(bits/8) + ceil(bits/8)
//       data = the cell bits with a completion tag (a 1 bit, then 0 bits
//       to the byte boundary) when the bit count is not a multiple of 8
//       depth = 0 with no refs, else 1 + max(ref depth)
//   * address layout: docs.ton.org "Internal messages" / address pages:
//     addr_std = tag `10` + anycast 0 + workchain int8 + hash 256;
//     friendly form = tag byte + workchain + hash + CRC-16, base64url,
//     CRC per ton-core's src/utils/crc16.ts (poly 0x1021, init 0).
//   * limits: at most 1023 bits and at most 4 references per cell.
//
// Only ordinary cells are built here (no exotic types, level 0). No
// tdesktop code is copied. Hashing uses OpenSSL EVP SHA-256.

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telim::wallet {

// A TON address: workchain id + 256-bit hash.
struct TonAddress {
    int8_t workchain = 0;
    std::array<uint8_t, 32> hash{};
};

// Parses a TON address in either form:
//   * raw: "<workchain>:<64 hex digits>", workchain -128..127
//     (e.g. "0:83df...");
//   * friendly: 48 base64url characters, tag byte 0x11/0x51/0x91/0xD1
//     (bounceable/non-bounceable, mainnet/testnet), workchain byte,
//     32-byte hash, 2-byte CRC-16 (big-endian, checked).
// Returns nullopt on any malformed input (bad shape, bad hex/base64,
// unknown tag, CRC mismatch).
[[nodiscard]] std::optional<TonAddress> ParseTonAddress(
    const std::string &text);

// An immutable TON cell: up to 1023 bits of data and up to 4 references
// to other cells. Ordinary cells only (exotic = false, level = 0).
// The standard-representation hash and the depth are computed once at
// construction and cached; copies share the cached values.
class Cell {
public:
    // A valid empty cell (0 bits, 0 refs, standard hash of [0x00, 0x00]).
    Cell();

    [[nodiscard]] int bitCount() const { return bits_; }
    [[nodiscard]] int refCount() const {
        return static_cast<int>(refs_.size());
    }
    [[nodiscard]] const Cell &ref(int i) const { return refs_[i]; }

    // Standard-representation hash (SHA-256), level 0.
    [[nodiscard]] const std::array<uint8_t, 32> &hash() const {
        return hash_;
    }
    // Depth: 0 with no refs, else 1 + max(ref depth).
    [[nodiscard]] int depth() const { return depth_; }

    // Data bytes with the completion tag appended when the bit count is
    // not a multiple of 8 (ceil(bits/8) bytes). Empty for a 0-bit cell.
    [[nodiscard]] std::vector<uint8_t> dataBytes() const;

    // Raw stored bytes (ceil(bits/8); unused low bits of the last byte
    // are zero). Use dataBytes() for the on-wire form.
    [[nodiscard]] const std::vector<uint8_t> &bytes() const {
        return bytes_;
    }

private:
    friend class CellBuilder;
    Cell(std::vector<uint8_t> bytes, int bits, std::vector<Cell> refs);

    std::vector<uint8_t> bytes_;
    int bits_ = 0;
    std::vector<Cell> refs_;
    std::array<uint8_t, 32> hash_{};
    int depth_ = 0;
};

// Mutable cell builder. Bits are written MSB-first, references are
// collected in order. Limits (1023 bits, 4 refs) are enforced: the
// first write that would overflow sets a sticky failure flag, later
// writes become no-ops, and build() returns nullopt. No exceptions.
class CellBuilder {
public:
    CellBuilder &bit(bool value);
    // Unsigned integer, MSB-first. bits must be 0..64.
    CellBuilder &uint(uint64_t value, int bits);
    // Signed integer, two's complement, MSB-first. bits must be 1..64.
    CellBuilder &intValue(int64_t value, int bits);
    CellBuilder &bytes(const uint8_t *data, size_t size);
    CellBuilder &bytes(const std::vector<uint8_t> &data);
    // bitCount bits MSB-first starting at bit fromBit of data.
    CellBuilder &bits(const uint8_t *data, int fromBit, int bitCount);
    CellBuilder &bits(const uint8_t *data, int bitCount) {
        return bits(data, 0, bitCount);
    }
    // Coins (VarUInteger 16): 4-bit byte length + big-endian bytes.
    // value must fit in 15 bytes (uint64 always does).
    CellBuilder &varUint16(uint64_t value);
    // addr_std: tag `10` + anycast 0 + workchain int8 + hash 256.
    CellBuilder &address(const TonAddress &addr);
    // addr_none: two zero bits.
    CellBuilder &addressNone();
    CellBuilder &ref(Cell cell);

    [[nodiscard]] int bitCount() const { return bits_; }
    [[nodiscard]] int refCount() const {
        return static_cast<int>(refs_.size());
    }
    [[nodiscard]] bool ok() const { return ok_; }

    // Finalises the cell. Nullopt when any limit was violated.
    [[nodiscard]] std::optional<Cell> build() const;

private:
    std::vector<uint8_t> bytes_;
    int bits_ = 0;
    std::vector<Cell> refs_;
    bool ok_ = true;
};

}  // namespace telim::wallet
