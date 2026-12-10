// Telim wallet — BOC (bag of cells) parsing. See boc.h.
//
// Limits and layout follow the review note (gram.md §3.1) and the
// reference parser's documented internals:
//   * magic 0xB5EE9C72, at most 64 cells, at most 64 KiB total;
//   * a cell is two descriptor bytes, its data, then one index per
//     reference; the first descriptor counts the references, the second
//     gives the data length and whether the last byte carries a
//     completion tag instead of eight data bits;
//   * bit-level reading is MSB-first and fails cleanly on overrun;
//   * opcodes: external message 0xFBBA99C8, internal message 0xFBBA99C7,
//     NFT transfer 0x5FCC3D14; standard address tag is binary 10.

#include "wallet/boc.h"

#include <chrono>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace telim::wallet {

// Shared helpers, declared in boc.h and also used by the BOC
// builder (boc_build.cpp): strict standard padded base64 and
// CRC-32C. They live outside the anonymous namespace below so
// the builder can link against them.

// Strict standard padded base64. Returns false on any malformed input
// (wrong length, characters outside the alphabet, misplaced padding).
bool Base64Decode(const std::string &in, std::vector<uint8_t> &out) {
    if (in.empty() || in.size() % 4 != 0) {
        return false;
    }
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    for (size_t i = 0; i < in.size(); i += 4) {
        const char c0 = in[i];
        const char c1 = in[i + 1];
        const char c2 = in[i + 2];
        const char c3 = in[i + 3];
        const int v0 = value(c0);
        const int v1 = value(c1);
        if (v0 < 0 || v1 < 0) {
            return false;
        }
        if (c2 == '=' && c3 == '=') {
            if (i + 4 != in.size() || (v1 & 0x0F) != 0) {
                return false;
            }
            out.push_back(
                static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
        } else if (c3 == '=') {
            const int v2 = value(c2);
            if (i + 4 != in.size() || v2 < 0 || (v2 & 0x03) != 0) {
                return false;
            }
            out.push_back(
                static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
            out.push_back(
                static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        } else {
            const int v2 = value(c2);
            const int v3 = value(c3);
            if (v2 < 0 || v3 < 0) {
                return false;
            }
            out.push_back(
                static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
            out.push_back(
                static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
            out.push_back(
                static_cast<uint8_t>(((v2 & 0x03) << 6) | v3));
        }
    }
    return true;
}

std::string Base64Encode(const std::vector<uint8_t> &in) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    for (size_t i = 0; i < in.size(); i += 3) {
        const size_t rest = in.size() - i;
        const uint32_t v0 = in[i];
        const uint32_t v1 = rest > 1 ? in[i + 1] : 0;
        const uint32_t v2 = rest > 2 ? in[i + 2] : 0;
        const uint32_t triple = (v0 << 16) | (v1 << 8) | v2;
        out += kAlphabet[(triple >> 18) & 0x3F];
        out += kAlphabet[(triple >> 12) & 0x3F];
        out += rest > 1 ? kAlphabet[(triple >> 6) & 0x3F] : '=';
        out += rest > 2 ? kAlphabet[triple & 0x3F] : '=';
    }
    return out;
}

// CRC-32C (Castagnoli), reflected polynomial 0x82F63B78. The BOC
// checksum, when present, is stored little-endian.
uint32_t Crc32c(const std::vector<uint8_t> &data, int size) {
    uint32_t result = 0xFFFFFFFFU;
    for (int i = 0; i < size; ++i) {
        result ^= data[static_cast<size_t>(i)];
        for (int bit = 0; bit < 8; ++bit) {
            result = (result & 1) ? ((result >> 1) ^ 0x82F63B78U)
                                  : (result >> 1);
        }
    }
    return ~result;
}

namespace {

constexpr uint32_t kBocMagic = 0xB5EE9C72;
constexpr int kSignatureBytes = 64;
// The signed rotation request: the signature, then the opcode, the wallet
// id, the expiration and the sequence number, then the new public key,
// with that key's ownership proof in the single reference.
constexpr int kRequestBytes = kSignatureBytes + 4 + 4 + 4 + 4 + 32;
constexpr int kRequestRefs = 1;
constexpr uint32_t kExternalOpcode = 0xFBBA99C8;
constexpr uint32_t kInternalOpcode = 0xFBBA99C7;
constexpr int kMaxCells = 64;
constexpr int kMaxBytes = 64 * 1024;
constexpr uint32_t kNftTransferOpcode = 0x5FCC3D14;
constexpr int kNftTransferOwnerBits = 32 + 64 + 2 + 1 + 8 + 256;
constexpr uint64_t kStdAddressTag = 0b10;

struct Cell {
    int dataFrom = 0;
    int dataSize = 0;
    int refsFrom = 0;
    int refs = 0;
    bool wholeBytes = false;
};

struct ParsedBoc {
    std::vector<uint8_t> data;
    std::vector<Cell> cells;
    int refSize = 0;
    int root = 0;
    bool hasCrc = false;
};

std::optional<uint64_t> ReadNumber(
    const std::vector<uint8_t> &data,
    int &offset,
    int size) {
    if (size < 1 || size > 8 || offset < 0 ||
        static_cast<int>(data.size()) - offset < size) {
        return std::nullopt;
    }
    uint64_t result = 0;
    for (int i = 0; i < size; ++i) {
        result = (result << 8) |
                 data[static_cast<size_t>(offset + i)];
    }
    offset += size;
    return result;
}

uint32_t ReadOpcode(const std::vector<uint8_t> &data, int offset) {
    uint32_t result = 0;
    for (int i = 0; i < 4; ++i) {
        result = (result << 8) |
                 data[static_cast<size_t>(offset + i)];
    }
    return result;
}

// Reads 1-64 bits MSB-first; nullopt on overrun.
class BitReader {
public:
    BitReader(const std::vector<uint8_t> &data, int from, int size)
        : data_(data), from_(from), size_(size) {}

    std::optional<uint64_t> read(int count) {
        if (count < 1 || count > 64 || size_ - position_ < count) {
            return std::nullopt;
        }
        uint64_t result = 0;
        for (int i = 0; i < count; ++i, ++position_) {
            const uint8_t byte =
                data_[static_cast<size_t>(from_ + position_ / 8)];
            result = (result << 1) |
                     ((byte >> (7 - (position_ % 8))) & 1);
        }
        return result;
    }

private:
    const std::vector<uint8_t> &data_;
    const int from_ = 0;
    const int size_ = 0;
    int position_ = 0;
};

// Every cell is two descriptor bytes, its data, then one index per
// reference. The first descriptor counts the references, the second gives
// the data length and whether the last byte carries a completion tag
// instead of eight data bits.
std::optional<std::vector<Cell>> ParseCells(
    const std::vector<uint8_t> &data,
    int from,
    int till,
    int count,
    int refSize) {
    std::vector<Cell> result;
    result.reserve(static_cast<size_t>(count));
    int offset = from;
    for (int i = 0; i < count; ++i) {
        if (till - offset < 2) {
            return std::nullopt;
        }
        const uint8_t first = data[static_cast<size_t>(offset)];
        const uint8_t second = data[static_cast<size_t>(offset + 1)];
        offset += 2;
        const int refs = first & 0x07;
        const int dataSize = (second >> 1) + (second & 0x01);
        if ((first & 0xF8) != 0 || refs > 4 ||
            till - offset < dataSize) {
            return std::nullopt;
        }
        result.push_back(Cell{
            .dataFrom = offset,
            .dataSize = dataSize,
            .refsFrom = offset + dataSize,
            .refs = refs,
            .wholeBytes = ((second & 0x01) == 0),
        });
        offset += dataSize;
        if (till - offset < refs * refSize) {
            return std::nullopt;
        }
        offset += refs * refSize;
    }
    return offset == till ? std::make_optional(std::move(result))
                          : std::optional<std::vector<Cell>>();
}

std::optional<ParsedBoc> ParseBoc(const std::string &bocBase64) {
    std::vector<uint8_t> data;
    if (!Base64Decode(bocBase64, data) || data.empty() ||
        static_cast<int>(data.size()) > kMaxBytes) {
        return std::nullopt;
    }
    int offset = 0;
    const auto magic = ReadNumber(data, offset, 4);
    const auto flags = ReadNumber(data, offset, 1);
    if (!magic || *magic != kBocMagic || !flags) {
        return std::nullopt;
    }
    const bool hasIndex = ((*flags & 0x80) != 0);
    const bool hasCrc = ((*flags & 0x40) != 0);
    const bool hasCacheBits = ((*flags & 0x20) != 0);
    const int refSize = static_cast<int>(*flags & 0x07);
    if (hasCacheBits || refSize < 1 || refSize > 4) {
        return std::nullopt;
    }
    const auto offsetSize = ReadNumber(data, offset, 1);
    if (!offsetSize || *offsetSize < 1 || *offsetSize > 8) {
        return std::nullopt;
    }
    const auto cells = ReadNumber(data, offset, refSize);
    const auto roots = ReadNumber(data, offset, refSize);
    const auto absent = ReadNumber(data, offset, refSize);
    const auto size = ReadNumber(data, offset, static_cast<int>(*offsetSize));
    if (!cells || !roots || !absent || !size || *absent != 0 ||
        *roots != 1 || *cells < 1 || *cells > kMaxCells ||
        *size > static_cast<uint64_t>(kMaxBytes)) {
        return std::nullopt;
    }
    const auto root = ReadNumber(data, offset, refSize);
    if (!root) {
        return std::nullopt;
    }
    const int listed = hasIndex
        ? static_cast<int>(*cells) * static_cast<int>(*offsetSize)
        : 0;
    if (static_cast<int>(data.size()) - offset < listed) {
        return std::nullopt;
    }
    offset += listed;
    const int tail = hasCrc ? 4 : 0;
    if (static_cast<int>(data.size()) - offset !=
        static_cast<int>(*size) + tail) {
        return std::nullopt;
    }
    auto parsed = ParseCells(
        data, offset, offset + static_cast<int>(*size),
        static_cast<int>(*cells), refSize);
    if (!parsed) {
        return std::nullopt;
    }
    return ParsedBoc{
        .data = std::move(data),
        .cells = std::move(*parsed),
        .refSize = refSize,
        .root = static_cast<int>(*root),
        .hasCrc = hasCrc,
    };
}

// The usable bit count of a cell: whole bytes, or the data bits before
// the completion tag in the last byte. Nullopt when the tag is missing.
std::optional<int> CellBits(
    const std::vector<uint8_t> &data,
    const Cell &cell) {
    if (cell.wholeBytes) {
        return cell.dataSize * 8;
    }
    const uint8_t last =
        data[static_cast<size_t>(cell.dataFrom + cell.dataSize - 1)];
    if (!(last & 0x7F)) {
        return std::nullopt;
    }
    int trailingZeros = 0;
    while (((last >> trailingZeros) & 1) == 0) {
        ++trailingZeros;
    }
    return cell.dataSize * 8 - 1 - trailingZeros;
}

// Strict validity: root in range, checksum matches when present, every
// cell has a usable bit count, and every reference points at a later cell
// (cells are topologically ordered).
bool StrictlyValid(const ParsedBoc &parsed) {
    const auto &data = parsed.data;
    const int count = static_cast<int>(parsed.cells.size());
    if (parsed.root < 0 || parsed.root >= count) {
        return false;
    }
    if (parsed.hasCrc) {
        const int till = static_cast<int>(data.size()) - 4;
        uint32_t stored = 0;
        for (int i = 0; i < 4; ++i) {
            stored |= static_cast<uint32_t>(
                          data[static_cast<size_t>(till + i)])
                      << (8 * i);
        }
        if (stored != Crc32c(data, till)) {
            return false;
        }
    }
    for (int i = 0; i < count; ++i) {
        const auto &cell = parsed.cells[static_cast<size_t>(i)];
        if (!CellBits(data, cell)) {
            return false;
        }
        int offset = cell.refsFrom;
        for (int j = 0; j < cell.refs; ++j) {
            const auto ref = ReadNumber(data, offset, parsed.refSize);
            if (!ref || *ref <= static_cast<uint64_t>(i) ||
                *ref >= static_cast<uint64_t>(count)) {
                return false;
            }
        }
    }
    return true;
}

// The one cell shaped like a signed rotation request. A message carrying
// any other number of them is not the message this was asked to disarm.
int FindRequest(
    const std::vector<uint8_t> &data,
    const std::vector<Cell> &cells) {
    int result = -1;
    for (int i = 0, count = static_cast<int>(cells.size()); i != count; ++i) {
        const auto &cell = cells[static_cast<size_t>(i)];
        if (!cell.wholeBytes || cell.refs != kRequestRefs ||
            cell.dataSize != kRequestBytes) {
            continue;
        }
        const uint32_t opcode = ReadOpcode(data, cell.dataFrom + kSignatureBytes);
        if (opcode != kExternalOpcode && opcode != kInternalOpcode) {
            continue;
        }
        if (result >= 0) {
            return -1;
        }
        result = i;
    }
    return result;
}

// Strict UTF-8 validation (rejects overlong forms, surrogates and values
// above U+10FFFF). A comment that fails validation is not a comment.
bool ValidUtf8(const std::vector<uint8_t> &bytes) {
    size_t i = 0;
    while (i < bytes.size()) {
        const uint8_t c = bytes[i];
        if (c < 0x80) {
            ++i;
            continue;
        }
        uint32_t cp = 0;
        int extra = 0;
        if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            extra = 1;
            if (cp < 2) {
                return false;  // overlong
            }
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            extra = 3;
            if (cp > 4) {
                return false;  // above U+10FFFF
            }
        } else {
            return false;
        }
        if (i + static_cast<size_t>(extra) >= bytes.size()) {
            return false;
        }
        for (int j = 1; j <= extra; ++j) {
            const uint8_t cc = bytes[i + static_cast<size_t>(j)];
            if ((cc & 0xC0) != 0x80) {
                return false;
            }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (extra == 2 && cp < 0x800) {
            return false;  // overlong
        }
        if (extra == 3 && cp < 0x10000) {
            return false;  // overlong
        }
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            return false;  // surrogate
        }
        if (cp > 0x10FFFF) {
            return false;
        }
        i += static_cast<size_t>(extra) + 1;
    }
    return true;
}

}  // namespace

// Parses a BOC into its cell tree for the builder's signing seam.
// Strictly validated (see StrictlyValid); the tree owns each cell's
// raw data bytes, usable bit count and reference indices.
std::optional<BocTree> ParseBocTree(const std::string &bocBase64) {
    const auto parsed = ParseBoc(bocBase64);
    if (!parsed || !StrictlyValid(*parsed)) {
        return std::nullopt;
    }
    BocTree out;
    out.root = parsed->root;
    out.cells.reserve(parsed->cells.size());
    for (const auto &cell : parsed->cells) {
        const auto bits = CellBits(parsed->data, cell);
        if (!bits) {
            return std::nullopt;
        }
        BocCell bocCell;
        bocCell.bits = *bits;
        bocCell.data.assign(
            parsed->data.begin() + cell.dataFrom,
            parsed->data.begin() + cell.dataFrom + cell.dataSize);
        for (int i = 0; i < cell.refs; ++i) {
            int offset = cell.refsFrom + i * parsed->refSize;
            const auto ref =
                ReadNumber(parsed->data, offset, parsed->refSize);
            if (!ref ||
                *ref >= static_cast<uint64_t>(parsed->cells.size())) {
                return std::nullopt;
            }
            bocCell.refs.push_back(static_cast<int>(*ref));
        }
        out.cells.push_back(std::move(bocCell));
    }
    return out;
}

std::string BreakRotationSignature(const std::string &bocBase64) {
    auto parsed = ParseBoc(bocBase64);
    if (!parsed) {
        return std::string();
    }
    auto &data = parsed->data;
    const int index = FindRequest(data, parsed->cells);
    if (index < 0) {
        return std::string();
    }
    // Random replacement bytes: the broken message must never be a
    // rotation anybody could broadcast, so the signature is destroyed,
    // not merely zeroed (a zero signature is still a definite value).
    const auto seed = static_cast<uint64_t>(
        std::random_device{}()) ^
        static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
    std::mt19937_64 rng(seed);
    uint8_t *at = data.data() +
        parsed->cells[static_cast<size_t>(index)].dataFrom;
    for (int i = 0; i < kSignatureBytes; ++i) {
        at[i] = static_cast<uint8_t>(rng() & 0xFF);
    }
    if (parsed->hasCrc) {
        const int till = static_cast<int>(data.size()) - 4;
        const uint32_t crc = Crc32c(data, till);
        for (int i = 0; i < 4; ++i) {
            data[static_cast<size_t>(till + i)] =
                static_cast<uint8_t>((crc >> (8 * i)) & 0xFF);
        }
    }
    return Base64Encode(data);
}

std::optional<std::string> TextCommentFromBoc(const std::string &bocBase64) {
    const auto parsed = ParseBoc(bocBase64);
    if (!parsed) {
        return std::nullopt;
    }
    const auto &data = parsed->data;
    const auto &cells = parsed->cells;
    const int count = static_cast<int>(cells.size());
    std::vector<bool> visited(static_cast<size_t>(count), false);
    std::vector<uint8_t> bytes;
    int index = parsed->root;
    for (int step = 0; step != kMaxCells; ++step) {
        if (index < 0 || index >= count || visited[static_cast<size_t>(index)]) {
            return std::nullopt;
        }
        visited[static_cast<size_t>(index)] = true;
        const auto &cell = cells[static_cast<size_t>(index)];
        if (!cell.wholeBytes || cell.refs > 1) {
            return std::nullopt;
        }
        int from = cell.dataFrom;
        int size = cell.dataSize;
        if (!step) {
            if (size < 4 || ReadOpcode(data, from) != 0) {
                return std::nullopt;
            }
            from += 4;
            size -= 4;
        }
        bytes.insert(
            bytes.end(),
            data.begin() + from,
            data.begin() + from + size);
        if (!cell.refs) {
            if (!ValidUtf8(bytes)) {
                return std::nullopt;
            }
            return std::string(bytes.begin(), bytes.end());
        }
        int offset = cell.refsFrom;
        const auto next = ReadNumber(data, offset, parsed->refSize);
        if (!next || *next >= static_cast<uint64_t>(count)) {
            return std::nullopt;
        }
        index = static_cast<int>(*next);
    }
    return std::nullopt;
}

std::optional<std::string> NftTransferNewOwner(const std::string &bocBase64) {
    const auto parsed = ParseBoc(bocBase64);
    if (!parsed || !StrictlyValid(*parsed)) {
        return std::nullopt;
    }
    const auto &root = parsed->cells[static_cast<size_t>(parsed->root)];
    const auto bits = CellBits(parsed->data, root);
    if (!bits || *bits < kNftTransferOwnerBits) {
        return std::nullopt;
    }
    BitReader reader(parsed->data, root.dataFrom, *bits);
    if (reader.read(32) != kNftTransferOpcode ||
        !reader.read(64).has_value() ||
        reader.read(2) != kStdAddressTag ||
        reader.read(1) != uint64_t(0)) {
        return std::nullopt;
    }
    const auto workchain = reader.read(8);
    if (!workchain) {
        return std::nullopt;
    }
    std::string hash;
    for (int i = 0; i < 4; ++i) {
        const auto part = reader.read(64);
        if (!part) {
            return std::nullopt;
        }
        char buf[17];
        std::snprintf(buf, sizeof buf, "%016llx",
                      static_cast<unsigned long long>(*part));
        hash += buf;
    }
    return std::to_string(static_cast<int>(static_cast<int8_t>(*workchain))) +
           ':' + hash;
}

}  // namespace telim::wallet
