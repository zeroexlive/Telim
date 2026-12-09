// Telim gram tests: BOC parsing (broken-signature cases incl.
// external / state-init / internal, comment extraction incl. snake-case,
// NFT owner extraction), request construction + error parsing, rates
// per-gram, NFT parsing incl. paging + classification, stream endpoint /
// events / subscribe / ping, emulate trace incl. failure criteria.
//
// All test vectors are synthetic and generated in-test: small BOCs are
// built by the encoder below from the documented BOC framing, and JSON
// payloads are hand-written strings with synthetic addresses. No live
// mainnet fixture payloads are used (they contain real mainnet
// addresses); the only real-world data carried over is the two Fragment
// collection addresses, which are public collection identifiers read
// from the reference source, not user data.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_gram.cpp
//          src/wallet/boc.cpp src/wallet/toncenter.cpp -o /tmp/test_gram
//          && /tmp/test_gram

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "json.h"
#include "wallet/boc.h"
#include "wallet/toncenter.h"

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

using telim::Json;
using telim::wallet::BreakRotationSignature;
using telim::wallet::NftTransferNewOwner;
using telim::wallet::TextCommentFromBoc;

// ------------------------------------------------------------ base64 (test)

std::string b64Encode(const std::vector<uint8_t> &in) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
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

bool b64Decode(const std::string &in, std::vector<uint8_t> &out) {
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
        const int v0 = value(in[i]);
        const int v1 = value(in[i + 1]);
        if (v0 < 0 || v1 < 0) {
            return false;
        }
        if (in[i + 2] == '=' && in[i + 3] == '=') {
            out.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
        } else if (in[i + 3] == '=') {
            const int v2 = value(in[i + 2]);
            if (v2 < 0) {
                return false;
            }
            out.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
            out.push_back(
                static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
        } else {
            const int v2 = value(in[i + 2]);
            const int v3 = value(in[i + 3]);
            if (v2 < 0 || v3 < 0) {
                return false;
            }
            out.push_back(static_cast<uint8_t>((v0 << 2) | (v1 >> 4)));
            out.push_back(
                static_cast<uint8_t>(((v1 & 0x0F) << 4) | (v2 >> 2)));
            out.push_back(
                static_cast<uint8_t>(((v2 & 0x03) << 6) | v3));
        }
    }
    return true;
}

uint32_t crc32c(const std::vector<uint8_t> &data, size_t size) {
    uint32_t result = 0xFFFFFFFFU;
    for (size_t i = 0; i < size; ++i) {
        result ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            result = (result & 1) ? ((result >> 1) ^ 0x82F63B78U)
                                  : (result >> 1);
        }
    }
    return ~result;
}

std::vector<uint8_t> hexBytes(const std::string &hex) {
    std::vector<uint8_t> out;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) {
            break;
        }
        out.push_back(static_cast<uint8_t>((hi << 4) | lo));
    }
    return out;
}

// ------------------------------------------------------- BOC encoder (test)

// Test-only BOC encoder: builds a BOC from the documented framing
// (magic, flags with refSize 1, offsetSize 1, one root, cell data).
// This is a test fixture builder, NOT part of the module under test —
// the module itself has no builder.
struct CellSpec {
    std::vector<uint8_t> data;
    std::vector<uint32_t> refs;
    bool wholeBytes = true;
};

struct BuiltBoc {
    std::vector<uint8_t> bytes;
    std::vector<int> dataOffsets;  // byte offset of each cell's data
};

BuiltBoc buildBoc(
    const std::vector<CellSpec> &cells,
    int root = 0,
    bool withCrc = false) {
    size_t total = 0;
    for (const auto &cell : cells) {
        total += 2 + cell.data.size() + cell.refs.size();
    }
    BuiltBoc out;
    auto &b = out.bytes;
    b.push_back(0xB5);
    b.push_back(0xEE);
    b.push_back(0x9C);
    b.push_back(0x72);
    b.push_back(static_cast<uint8_t>(0x01 | (withCrc ? 0x40 : 0x00)));
    b.push_back(0x01);  // offsetSize
    b.push_back(static_cast<uint8_t>(cells.size()));
    b.push_back(0x01);  // roots
    b.push_back(0x00);  // absent
    b.push_back(static_cast<uint8_t>(total));
    b.push_back(static_cast<uint8_t>(root));
    for (const auto &cell : cells) {
        b.push_back(static_cast<uint8_t>(cell.refs.size()));
        const int dataSize = static_cast<int>(cell.data.size());
        b.push_back(static_cast<uint8_t>(
            cell.wholeBytes ? dataSize * 2 : dataSize * 2 - 1));
        out.dataOffsets.push_back(static_cast<int>(b.size()));
        b.insert(b.end(), cell.data.begin(), cell.data.end());
        for (uint32_t ref : cell.refs) {
            b.push_back(static_cast<uint8_t>(ref));
        }
    }
    if (withCrc) {
        const uint32_t crc = crc32c(b, b.size());
        for (int i = 0; i < 4; ++i) {
            b.push_back(static_cast<uint8_t>((crc >> (8 * i)) & 0xFF));
        }
    }
    return out;
}

std::string boc64(
    const std::vector<CellSpec> &cells,
    int root = 0,
    bool withCrc = false) {
    return b64Encode(buildBoc(cells, root, withCrc).bytes);
}

// MSB-first bit writer for transfer payloads.
struct BitWriter {
    std::vector<uint8_t> bytes;
    int bits = 0;
    void bit(int v) {
        if (bits % 8 == 0) {
            bytes.push_back(0);
        }
        if (v) {
            bytes.back() = static_cast<uint8_t>(
                bytes.back() | (1 << (7 - bits % 8)));
        }
        ++bits;
    }
    void write(uint64_t v, int n) {
        for (int i = n - 1; i >= 0; --i) {
            bit(static_cast<int>((v >> i) & 1));
        }
    }
    void writeBytes(const std::vector<uint8_t> &data) {
        for (uint8_t byte : data) {
            write(byte, 8);
        }
    }
    // Appends the completion tag (a 1 bit, then 0 bits to the byte
    // boundary) and returns the bytes. No tag is added when the payload
    // already ends on a byte boundary.
    std::vector<uint8_t> finish() {
        if (bits % 8 != 0) {
            bit(1);
            while (bits % 8 != 0) {
                bit(0);
            }
        }
        return bytes;
    }
};

void putBe32(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>(v & 0xFF));
}

// A synthetic signed rotation request cell: 64-byte signature, opcode,
// wallet id, expiration, sequence number, new public key.
std::vector<uint8_t> requestCellData(
    uint32_t opcode,
    uint8_t sigByte = 0xAA,
    int dataBytes = 112) {
    std::vector<uint8_t> data;
    for (int i = 0; i < 64; ++i) {
        data.push_back(sigByte);
    }
    putBe32(data, opcode);
    putBe32(data, 0x00000001);  // wallet id
    putBe32(data, 0x00000002);  // expiration
    putBe32(data, 0x00000003);  // sequence number
    for (int i = 0; i < 32; ++i) {
        data.push_back(0x11);  // new public key
    }
    data.resize(static_cast<size_t>(dataBytes), 0);
    return data;
}

std::vector<uint8_t> proofCellData() {
    return std::vector<uint8_t>(32, 0x22);
}

// Checks that breaking `original` changes only signature bytes
// starting at `signatureAt`, and changes at least half of them.
void checkBroken(const std::string &original, int signatureAt) {
    const std::string broken = BreakRotationSignature(original);
    CHECK(!broken.empty());
    if (broken.empty()) {
        return;
    }
    std::vector<uint8_t> was;
    std::vector<uint8_t> now;
    CHECK(b64Decode(original, was));
    CHECK(b64Decode(broken, now));
    CHECK(was.size() == now.size());
    if (was.size() != now.size()) {
        return;
    }
    int changed = 0;
    bool outside = false;
    for (size_t i = 0; i < was.size(); ++i) {
        if (was[i] == now[i]) {
            continue;
        }
        if (static_cast<int>(i) < signatureAt ||
            static_cast<int>(i) >= signatureAt + 64) {
            outside = true;
        }
        ++changed;
    }
    CHECK(!outside);
    CHECK(changed >= 32);
    CHECK(changed <= 64);
}

// ------------------------------------------------------------- BOC: rotation

void testBocRotation() {
    beginSection("boc: rotation signature breaking");
    // External rotation: request cell is the root.
    {
        const BuiltBoc built = buildBoc({
            {requestCellData(0xFBBA99C8), {1}},
            {proofCellData(), {}},
        });
        const std::string boc = b64Encode(built.bytes);
        checkBroken(boc, built.dataOffsets[0]);
        // Breaking twice gives different random signatures.
        CHECK(BreakRotationSignature(boc) != BreakRotationSignature(boc));
        // A broken rotation is no longer a rotation: breaking it again
        // still works on the shape (the opcode/layout are intact) but
        // the result differs from the input.
        const std::string once = BreakRotationSignature(boc);
        CHECK(!once.empty());
        CHECK(once != boc);
    }
    // Internal rotation (gas-paying relayer): same shape, other opcode.
    {
        const BuiltBoc built = buildBoc({
            {requestCellData(0xFBBA99C7), {1}},
            {proofCellData(), {}},
        });
        checkBroken(b64Encode(built.bytes), built.dataOffsets[0]);
    }
    // Rotation with a state init: the request cell is not the root — the
    // root is a state-init cell referencing it.
    {
        const BuiltBoc built = buildBoc({
            {{0x01, 0x02, 0x03, 0x04}, {1}},
            {requestCellData(0xFBBA99C8), {2}},
            {proofCellData(), {}},
        });
        checkBroken(b64Encode(built.bytes), built.dataOffsets[1]);
    }
    // With CRC: the checksum is recomputed, so the broken BOC still
    // parses (a comment read proves it) and the signature is broken.
    {
        const BuiltBoc built = buildBoc(
            {
                {requestCellData(0xFBBA99C8), {1}},
                {proofCellData(), {}},
            },
            0, true);
        const std::string boc = b64Encode(built.bytes);
        const std::string broken = BreakRotationSignature(boc);
        CHECK(!broken.empty());
        std::vector<uint8_t> bytes;
        CHECK(b64Decode(broken, bytes));
        CHECK(bytes.size() == built.bytes.size());
        if (bytes.size() == built.bytes.size() && bytes.size() >= 4) {
            uint32_t stored = 0;
            for (int i = 0; i < 4; ++i) {
                stored |= static_cast<uint32_t>(
                              bytes[bytes.size() - 4 +
                                    static_cast<size_t>(i)])
                          << (8 * i);
            }
            CHECK(stored == crc32c(bytes, bytes.size() - 4));
        }
    }
    // Refusals: anything that is not the single signed rotation request.
    const std::string external = boc64({
        {requestCellData(0xFBBA99C8), {1}},
        {proofCellData(), {}},
    });
    CHECK(BreakRotationSignature("").empty());
    CHECK(BreakRotationSignature("not base64 at all").empty());
    CHECK(BreakRotationSignature("AAAA").empty());  // bad magic
    {
        // Truncated BOC.
        std::vector<uint8_t> bytes;
        CHECK(b64Decode(external, bytes));
        bytes.pop_back();
        CHECK(BreakRotationSignature(b64Encode(bytes)).empty());
        // Oversized payload (> 64 KiB).
        CHECK(BreakRotationSignature(
                  b64Encode(std::vector<uint8_t>(65537, 0)))
                  .empty());
        // Bad magic.
        bytes = buildBoc({
            {requestCellData(0xFBBA99C8), {1}},
            {proofCellData(), {}},
        }).bytes;
        bytes[0] = 0x00;
        CHECK(BreakRotationSignature(b64Encode(bytes)).empty());
        // 65 cells exceeds the limit.
        std::vector<CellSpec> many(65, {{0x01}, {}});
        CHECK(BreakRotationSignature(boc64(many)).empty());
    }
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C9), {1}},
              {proofCellData(), {}},
          })).empty());  // wrong opcode
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C8, 0xAA, 111), {1}},
              {proofCellData(), {}},
          })).empty());  // wrong data size
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C8), {}},
              {proofCellData(), {}},
          })).empty());  // no reference
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C8), {1, 1}},
              {proofCellData(), {}},
          })).empty());  // two references
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C8), {1}, false},
              {proofCellData(), {}},
          })).empty());  // not whole bytes
    CHECK(BreakRotationSignature(boc64({
              {requestCellData(0xFBBA99C8), {2}},
              {requestCellData(0xFBBA99C8), {3}},
              {proofCellData(), {}},
              {proofCellData(), {}},
          })).empty());  // two request-shaped cells
    // A plain comment BOC is not a rotation.
    CHECK(BreakRotationSignature(boc64({
              {{0x00, 0x00, 0x00, 0x00, 'H', 'i'}, {}},
          })).empty());
    endSection("boc: rotation signature breaking");
}

// -------------------------------------------------------------- BOC: comment

std::string commentBoc(const std::string &text) {
    std::vector<uint8_t> data = {0x00, 0x00, 0x00, 0x00};
    data.insert(data.end(), text.begin(), text.end());
    return boc64({{data, {}}});
}

void testBocComment() {
    beginSection("boc: text comment extraction");
    // The test encoder reproduces the documented snake shape exactly:
    // root cell "abc" (opcode 0 + 3 bytes) referencing "def".
    {
        const BuiltBoc built = buildBoc({
            {{0x00, 0x00, 0x00, 0x00, 'a', 'b', 'c'}, {1}},
            {{'d', 'e', 'f'}, {}},
        });
        const std::vector<uint8_t> expected = hexBytes(
            "b5ee9c72" "01" "01" "02" "01" "00" "0f"
            "00"
            "010e" "00000000" "616263" "01"
            "0006" "646566");
        CHECK(built.bytes == expected);
        const auto comment = TextCommentFromBoc(b64Encode(built.bytes));
        CHECK(comment.has_value());
        CHECK(comment.value_or("") == "abcdef");
    }
    const auto hello = TextCommentFromBoc(commentBoc("Hello TON"));
    CHECK(hello.has_value());
    CHECK(hello.value_or("") == "Hello TON");
    // Three-cell snake.
    {
        const std::string boc = boc64({
            {{0x00, 0x00, 0x00, 0x00, 'H', 'e', 'l', 'l', 'o', ',', ' '},
             {1}},
            {{'T', 'O', 'N', ' '}, {2}},
            {{'w', 'o', 'r', 'l', 'd', '!'}, {}},
        });
        const auto comment = TextCommentFromBoc(boc);
        CHECK(comment.has_value());
        CHECK(comment.value_or("") == "Hello, TON world!");
    }
    // Empty comment is still a comment.
    {
        const auto comment = TextCommentFromBoc(commentBoc(""));
        CHECK(comment.has_value());
        CHECK(comment.value_or("x").empty());
    }
    // Unicode round-trips (UTF-8 bytes, explicit escapes).
    {
        const std::string text =
            "Privet \xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 "
            "\xF0\x9F\x91\x8B";
        const auto comment = TextCommentFromBoc(commentBoc(text));
        CHECK(comment.has_value());
        CHECK(comment.value_or("") == text);
    }
    // Rejections.
    CHECK(!TextCommentFromBoc("").has_value());
    CHECK(!TextCommentFromBoc("not base64").has_value());
    CHECK(!TextCommentFromBoc(commentBoc("\xFF\xFE")).has_value());
    {
        // Non-zero opcode.
        std::vector<uint8_t> data = {0x00, 0x00, 0x00, 0x01, 'H', 'i'};
        CHECK(!TextCommentFromBoc(boc64({{data, {}}})).has_value());
        // Root cell too short for an opcode.
        CHECK(!TextCommentFromBoc(boc64({{{0x00, 0x00}, {}}})).has_value());
        // Root with two references.
        CHECK(!TextCommentFromBoc(boc64({
                  {{0x00, 0x00, 0x00, 0x00, 'a', 'b'}, {1, 2}},
                  {{'c'}, {}},
                  {{'d'}, {}},
              })).has_value());
        // Root not whole bytes.
        CHECK(!TextCommentFromBoc(boc64({
                  {{0x00, 0x00, 0x00, 0x00, 'H', 'i'}, {}, false},
              })).has_value());
        // Reference cycle.
        CHECK(!TextCommentFromBoc(boc64({
                  {{0x00, 0x00, 0x00, 0x00, 'a'}, {1}},
                  {{'b'}, {0}},
              })).has_value());
        // Reference past the cells.
        CHECK(!TextCommentFromBoc(boc64({
                  {{0x00, 0x00, 0x00, 0x00, 'a'}, {7}},
              })).has_value());
        // Root past the cells.
        CHECK(!TextCommentFromBoc(
                  boc64({{{0x00, 0x00, 0x00, 0x00, 'a'}, {}}}, 3))
                  .has_value());
        // Second cell in the chain not whole bytes.
        CHECK(!TextCommentFromBoc(boc64({
                  {{0x00, 0x00, 0x00, 0x00, 'a'}, {1}},
                  {{'b'}, {}, false},
              })).has_value());
        // Overlong UTF-8 (0xC0 0x80 is NUL overlong) is rejected.
        CHECK(!TextCommentFromBoc(commentBoc("\xC0\x80")).has_value());
        // A lone surrogate encoded in UTF-8 (0xED 0xA0 0x80) rejected.
        CHECK(!TextCommentFromBoc(commentBoc("\xED\xA0\x80")).has_value());
    }
    endSection("boc: text comment extraction");
}

// ------------------------------------------------------------ BOC: NFT owner

std::string nftTransferBoc(
    uint32_t opcode,
    int workchain,
    const std::string &ownerHex,
    bool anycast = false,
    int hashBits = 256) {
    BitWriter w;
    w.write(opcode, 32);
    w.write(0x0102030405060708ULL, 64);
    w.write(0b10, 2);
    w.write(anycast ? 1 : 0, 1);
    w.write(static_cast<uint64_t>(static_cast<uint8_t>(
                static_cast<int8_t>(workchain))),
            8);
    const std::vector<uint8_t> hash = hexBytes(ownerHex);
    for (int i = 0; i < hashBits / 8; ++i) {
        w.write(hash[static_cast<size_t>(i)], 8);
    }
    for (int i = 0; i < hashBits % 8; ++i) {
        w.bit((hash[static_cast<size_t>(hashBits / 8)] >> (7 - i)) & 1);
    }
    // The payload is 363 bits (362 when truncated), i.e. not a whole
    // number of bytes: the cell carries a completion tag.
    const int totalBits = 32 + 64 + 2 + 1 + 8 + hashBits;
    return boc64({{w.finish(), {}, totalBits % 8 == 0}});
}

void testBocNftOwner() {
    beginSection("boc: NFT transfer new owner");
    const std::string ownerHex =
        "0123456789abcdeffedcba987654321013579bdf02468aceeca86420fdb97531";
    const std::string owner = "0:" + ownerHex;
    const auto good = NftTransferNewOwner(
        nftTransferBoc(0x5FCC3D14, 0, ownerHex));
    CHECK(good.has_value());
    CHECK(good.value_or("") == owner);
    const auto master = NftTransferNewOwner(
        nftTransferBoc(0x5FCC3D14, -1, ownerHex));
    CHECK(master.has_value());
    CHECK(master.value_or("") == "-1:" + ownerHex);
    // All-zero and all-one hashes round-trip.
    CHECK(NftTransferNewOwner(nftTransferBoc(
              0x5FCC3D14, 0, std::string(64, '0')))
              .value_or("") ==
          "0:" + std::string(64, '0'));
    CHECK(NftTransferNewOwner(nftTransferBoc(
              0x5FCC3D14, 0, std::string(64, 'f')))
              .value_or("") ==
          "0:" + std::string(64, 'f'));
    // Rejections.
    CHECK(!NftTransferNewOwner("").has_value());
    CHECK(!NftTransferNewOwner("not base64").has_value());
    CHECK(!NftTransferNewOwner(
               nftTransferBoc(0x0F8A7EA5, 0, ownerHex))
               .has_value());  // jetton transfer, not NFT
    CHECK(!NftTransferNewOwner(
               nftTransferBoc(0x5FCC3D14, 0, ownerHex, false, 255))
               .has_value());  // owner cut one bit short
    CHECK(!NftTransferNewOwner(
               nftTransferBoc(0x5FCC3D14, 0, ownerHex, true))
               .has_value());  // anycast address
    CHECK(!NftTransferNewOwner(commentBoc("Hello")).has_value());
    CHECK(!NftTransferNewOwner(boc64({
              {requestCellData(0xFBBA99C8), {1}},
              {proofCellData(), {}},
          })).has_value());  // rotation, not a transfer
    {
        // Wrong checksum.
        // Build a real transfer with CRC, then corrupt the checksum.
        BitWriter w;
        w.write(0x5FCC3D14, 32);
        w.write(0x0102030405060708ULL, 64);
        w.write(0b10, 2);
        w.write(0, 1);
        w.write(0, 8);
        w.writeBytes(hexBytes(ownerHex));
        const BuiltBoc crcBuilt =
            buildBoc({{w.finish(), {}, false}}, 0, true);
        std::vector<uint8_t> bad = crcBuilt.bytes;
        bad.back() = static_cast<uint8_t>(bad.back() ^ 0x01);
        CHECK(!NftTransferNewOwner(b64Encode(bad)).has_value());
        // Root past the cells.
        const BuiltBoc rootBuilt = buildBoc({{w.finish(), {}, false}}, 2);
        CHECK(!NftTransferNewOwner(b64Encode(rootBuilt.bytes))
                   .has_value());
        // Cell referencing itself (strictly invalid: refs must point
        // forward).
        CHECK(!NftTransferNewOwner(
                   boc64({{w.finish(), {0}, false}})).has_value());
        // Reference cycle.
        CHECK(!NftTransferNewOwner(boc64({
                  {{0x00}, {1}},
                  {{0x00}, {0}},
              })).has_value());
        // Cell without its completion tag: keep only the three data
        // bits in the last byte, so its low 7 bits are zero and the
        // bit count is undefined.
        std::vector<uint8_t> noTag = w.finish();
        noTag.back() = static_cast<uint8_t>(noTag.back() & 0xE0);
        CHECK(!NftTransferNewOwner(boc64({{noTag, {}, false}})).has_value());
        // Cell with an overlong completion tag (0x80 last byte).
        std::vector<uint8_t> overlong = w.finish();
        overlong.back() = 0x80;
        CHECK(!NftTransferNewOwner(boc64({{overlong, {}, false}})).has_value());
    }
    endSection("boc: NFT transfer new owner");
}

// ------------------------------------------------------- request + error

void testRequestAndError() {
    beginSection("toncenter: request plumbing + error parsing");
    using telim::wallet::AddressInformationRequest;
    using telim::wallet::HttpRequest;
    using telim::wallet::ParseApiError;
    using telim::wallet::PercentEncoded;
    // Percent-encoding.
    CHECK(PercentEncoded("") == "");
    CHECK(PercentEncoded("abcXYZ019-_.~") == "abcXYZ019-_.~");
    CHECK(PercentEncoded("hello world") == "hello%20world");
    CHECK(PercentEncoded("0:ABCDEF") == "0%3AABCDEF");
    CHECK(PercentEncoded("a+b/c?d=e&f") == "a%2Bb%2Fc%3Fd%3De%26f");
    CHECK(PercentEncoded("100%") == "100%25");
    CHECK(PercentEncoded("\xC3\xBC") == "%C3%BC");  // UTF-8 bytes
    CHECK(PercentEncoded("\x01\x7F") == "%01%7F");
    // Error parsing.
    {
        const auto err = ParseApiError(R"({"error":"oops"})");
        CHECK(err.has_value());
        CHECK(err->message == "oops");
        CHECK(err->code == 0);
    }
    {
        const auto err =
            ParseApiError(R"({"ok":false,"error":"bad","code":400})");
        CHECK(err.has_value());
        CHECK(err->message == "bad");
        CHECK(err->code == 400);
    }
    CHECK(!ParseApiError(R"({"ok":true,"result":{}})").has_value());
    CHECK(!ParseApiError("not json").has_value());
    CHECK(!ParseApiError("[]").has_value());
    CHECK(!ParseApiError(R"({"error":123})").has_value());
    CHECK(!ParseApiError("").has_value());
    // An empty error string is still an error object.
    CHECK(ParseApiError(R"({"error":""})").has_value());
    // Address information request.
    {
        const HttpRequest req =
            AddressInformationRequest("0:abcdef0123456789");
        CHECK(!req.post);
        CHECK(req.endpoint == "/api/v2/getAddressInformation");
        CHECK(req.query == "address=0%3Aabcdef0123456789");
        CHECK(req.payload.empty());
    }
    {
        const HttpRequest req = AddressInformationRequest(
            "EQC_abc-DEF 123");
        CHECK(req.query == "address=EQC_abc-DEF%20123");
    }
    endSection("toncenter: request plumbing + error parsing");
}

// ------------------------------------------------------------------ account

void testAccount() {
    beginSection("toncenter: account funds");
    using telim::wallet::ParseAddressFunds;
    const std::string okStr =
        R"({"ok":true,"result":{"balance":"123456789012345","last_transaction_id":{"lt":"987654321","hash":"00"}}})";
    const auto funds = ParseAddressFunds(okStr);
    CHECK(funds.has_value());
    CHECK(funds->balanceNano == 123456789012345LL);
    CHECK(!funds->neverUsed);
    const auto neverUsed = ParseAddressFunds(
        R"({"ok":true,"result":{"balance":"0","last_transaction_id":{"lt":"0","hash":"00"}}})");
    CHECK(neverUsed.has_value());
    CHECK(neverUsed->balanceNano == 0);
    CHECK(neverUsed->neverUsed);
    // Balance as a JSON number.
    const auto numeric = ParseAddressFunds(
        R"({"ok":true,"result":{"balance":42,"last_transaction_id":{"lt":7,"hash":"00"}}})");
    CHECK(numeric.has_value());
    CHECK(numeric->balanceNano == 42);
    CHECK(!numeric->neverUsed);
    // Missing lt counts as used, not never-used.
    const auto noLt = ParseAddressFunds(
        R"({"ok":true,"result":{"balance":"5"}})");
    CHECK(noLt.has_value());
    CHECK(!noLt->neverUsed);
    // Rejections.
    CHECK(!ParseAddressFunds("").has_value());
    CHECK(!ParseAddressFunds("not json").has_value());
    CHECK(!ParseAddressFunds(R"({"ok":false,"result":{}})").has_value());
    CHECK(!ParseAddressFunds(R"({"result":{"balance":"5"}})").has_value());
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"result":{"last_transaction_id":{"lt":"1"}}})")
               .has_value());  // no balance
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"result":{"balance":"-5","last_transaction_id":{"lt":"1"}}})")
               .has_value());  // negative
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"result":{"balance":"12x","last_transaction_id":{"lt":"1"}}})")
               .has_value());  // trailing junk
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"result":{"balance":1.5,"last_transaction_id":{"lt":"1"}}})")
               .has_value());  // fractional
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"result":{"balance":"9999999999999999999999","last_transaction_id":{"lt":"1"}}})")
               .has_value());  // overflow
    CHECK(!ParseAddressFunds(
               R"({"ok":true,"error":"bad"})")
               .has_value());
    CHECK(!ParseAddressFunds(R"({"ok":true,"result":[]})").has_value());
    endSection("toncenter: account funds");
}

// -------------------------------------------------------------------- rates

void testRates() {
    beginSection("toncenter: currency rates");
    using telim::wallet::ComputePerGram;
    using telim::wallet::CurrencyRateEntry;
    using telim::wallet::CurrencyRates;
    using telim::wallet::MakeCurrencyRates;
    const auto rates = MakeCurrencyRates({
        {"USD", 1.0},
        {"eur", 0.9},
        {"IRR", 42000.0},
        {"BAD", 0.0},
        {"NEG", -3.0},
        {"NAN", std::nan("")},
        {"INF", HUGE_VAL},
    });
    CHECK(rates.has_value());
    CHECK(rates->values.size() == 3);
    CHECK(rates->values.count("USD") == 1);
    CHECK(rates->values.count("EUR") == 1);  // upper-cased
    CHECK(rates->values.count("IRR") == 1);
    CHECK(rates->values.count("BAD") == 0);
    const auto eur = ComputePerGram(*rates, "eur", 5.42);
    CHECK(eur.has_value());
    CHECK(std::fabs(*eur - 4.878) < 1e-9);
    const auto usd = ComputePerGram(*rates, "USD", 5.42);
    CHECK(usd.has_value());
    CHECK(std::fabs(*usd - 5.42) < 1e-9);
    CHECK(!ComputePerGram(*rates, "GBP", 5.42).has_value());
    CHECK(!ComputePerGram(*rates, "USD", 0).has_value());
    CHECK(!ComputePerGram(*rates, "USD", -1).has_value());
    CHECK(!ComputePerGram(*rates, "USD", std::nan("")).has_value());
    CHECK(!ComputePerGram(*rates, "USD", HUGE_VAL).has_value());
    CHECK(!MakeCurrencyRates({}).has_value());
    CHECK(!MakeCurrencyRates({{"X", 0.0}, {"Y", -1.0}}).has_value());
    const auto single = MakeCurrencyRates({{"usd", 2.5}});
    CHECK(single.has_value());
    CHECK(single->values.count("USD") == 1);
    // Duplicate codes: first wins in the map (emplace).
    const auto dup = MakeCurrencyRates({{"USD", 1.0}, {"usd", 2.0}});
    CHECK(dup.has_value());
    CHECK(dup->values.size() == 1);
    CHECK(dup->values.at("USD") == 1.0);
    endSection("toncenter: currency rates");
}

// ---------------------------------------------------------------------- NFT

const char *kNumberCollection =
    "0:0e41dc1dc3c9067ed24248580e12b3359818d83dee0304fabcf80845eafafdb2";
const char *kUsernameCollection =
    "0:80d78a35f955a14b679faa887ff4cd5bfc0f43b4a4eea2a7e6927f3701b273c2";

std::string nftJson(const std::string &items) {
    return "{\"ok\":true,\"nft_items\":[" + items + "]}";
}

std::string nftItemJson(
    const std::string &address,
    const std::string &collection,
    const std::string &uri,
    bool onSale = false,
    const std::string &index = "7") {
    return "{\"address\":\"" + address +
           "\",\"index\":\"" + index +
           "\",\"collection_address\":\"" + collection +
           "\",\"real_owner\":\"0:1111111111111111111111111111111111111111"
           "111111111111111111111111\""
           ",\"content\":{\"uri\":\"" + uri +
           "\",\"domain\":\"example\"},\"on_sale\":" +
           (onSale ? "true" : "false") + "}";
}

void testNft() {
    beginSection("toncenter: NFT items + classification");
    using telim::wallet::CanonicalRawAddress;
    using telim::wallet::ClassifyNftKind;
    using telim::wallet::NftItem;
    using telim::wallet::NftItemByAddressRequest;
    using telim::wallet::NftKind;
    using telim::wallet::ParseNftItems;
    // Canonical addresses.
    CHECK(CanonicalRawAddress(
              "0:ABCDEF0123456789ABCDEF0123456789ABCDEF0123456789ABCDEF0123"
              "456789") ==
          "0:abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123"
          "456789");
    CHECK(CanonicalRawAddress("-1:" + std::string(64, 'a')) ==
          "-1:" + std::string(64, 'a'));
    CHECK(CanonicalRawAddress("").empty());
    CHECK(CanonicalRawAddress("no-colon").empty());
    CHECK(CanonicalRawAddress("0:").empty());
    CHECK(CanonicalRawAddress("0:" + std::string(63, 'a')).empty());
    CHECK(CanonicalRawAddress("0:" + std::string(65, 'a')).empty());
    CHECK(CanonicalRawAddress("0:" + std::string(63, 'a') + "g").empty());
    CHECK(CanonicalRawAddress("x:" + std::string(64, 'a')).empty());
    CHECK(CanonicalRawAddress("0.5:" + std::string(64, 'a')).empty());
    CHECK(CanonicalRawAddress(":" + std::string(64, 'a')).empty());
    // Request construction: address upper-cased, percent-encoded.
    {
        const auto req = NftItemByAddressRequest(
            "0:abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123"
            "456789");
        CHECK(!req.post);
        CHECK(req.endpoint == "/api/v3/nft/items");
        CHECK(req.query ==
              "address=0%3AABCDEF0123456789ABCDEF0123456789ABCDEF0123456789"
              "ABCDEF0123456789");
        CHECK(req.payload.empty());
    }
    // Paging: hasNext = count >= limit.
    const std::string twoItems = nftJson(
        nftItemJson("0:" + std::string(64, 'a'), "0:" + std::string(64, 'b'),
                    "https://example.com/a.json") +
        "," +
        nftItemJson("0:" + std::string(64, 'c'), "0:" + std::string(64, 'd'),
                    "https://example.com/b.json", true, "8"));
    const auto page10 = ParseNftItems(twoItems, 10);
    CHECK(page10.has_value());
    CHECK(page10->list.size() == 2);
    CHECK(!page10->hasNext);
    CHECK(page10->list[0].address == "0:" + std::string(64, 'a'));
    CHECK(page10->list[0].collection == "0:" + std::string(64, 'b'));
    CHECK(page10->list[0].realOwner ==
          "0:111111111111111111111111111111111111111111111111111111111111"
          "1111");
    CHECK(page10->list[0].contentUri == "https://example.com/a.json");
    CHECK(page10->list[0].domain == "example");
    CHECK(page10->list[0].index == "7");
    CHECK(!page10->list[0].onSale);
    CHECK(page10->list[1].onSale);
    CHECK(page10->list[1].index == "8");
    CHECK(page10->list[0].kind == NftKind::Generic);
    const auto page2 = ParseNftItems(twoItems, 2);
    CHECK(page2.has_value());
    CHECK(page2->hasNext);
    const auto page1 = ParseNftItems(twoItems, 1);
    CHECK(page1.has_value());
    CHECK(page1->hasNext);
    const auto empty = ParseNftItems(nftJson(""), 5);
    CHECK(empty.has_value());
    CHECK(empty->list.empty());
    CHECK(!empty->hasNext);
    // Whole-page failure on any unparseable item.
    CHECK(!ParseNftItems(
               nftJson(nftItemJson("0:" + std::string(64, 'a'),
                                   "0:" + std::string(64, 'b'),
                                   "https://example.com/a.json") +
                       ",{\"address\":\"bad\"}"),
               10)
               .has_value());
    CHECK(!ParseNftItems(nftJson("42"), 10).has_value());
    CHECK(!ParseNftItems(nftJson(""), 0).has_value());  // bad limit
    CHECK(!ParseNftItems(nftJson(""), -3).has_value());
    CHECK(!ParseNftItems(R"({"error":"boom"})", 10).has_value());
    CHECK(!ParseNftItems("not json", 10).has_value());
    CHECK(!ParseNftItems(R"({"nft_items":{}})", 10).has_value());
    CHECK(!ParseNftItems(R"({"ok":true})", 10).has_value());
    CHECK(!ParseNftItems(R"([1,2])", 10).has_value());
    // Classification is gated by the Fragment collection table.
    {
        NftItem number;
        number.collection = kNumberCollection;
        number.contentUri =
            "https://nft.fragment.com/number/+15550100.json";
        number.name = "+1 555 0100";
        ClassifyNftKind(number);
        CHECK(number.kind == NftKind::TelegramNumber);
        // '+' is not a slug character, so the URI slug is rejected and
        // the key falls back to the name (digits, spaces dropped).
        CHECK(number.key == "15550100");
    }
    {
        NftItem username;
        username.collection = kUsernameCollection;
        username.contentUri =
            "https://nft.fragment.com/username/durov.json";
        ClassifyNftKind(username);
        CHECK(username.kind == NftKind::TelegramUsername);
        CHECK(username.key == "durov");
    }
    {
        // Upper-case collection addresses match too (case-insensitive).
        NftItem username;
        username.collection =
            "0:80D78A35F955A14B679FAA887FF4CD5BFC0F43B4A4EEA2A7E6927F3701"
            "B273C2";
        username.name = "@alice";
        ClassifyNftKind(username);
        CHECK(username.kind == NftKind::TelegramUsername);
        CHECK(username.key == "alice");  // '@' stripped by KeyFromName
    }
    {
        // Media slug fallback: the key comes from an image URL.
        NftItem username;
        username.collection = kUsernameCollection;
        username.contentUri = "https://example.com/other.json";
        username.image = telim::wallet::NftWebDocument{
            .url = "https://nft.fragment.com/username/bob.webp",
            .accessHash = 0,
            .mimeType = "image/webp",
        };
        ClassifyNftKind(username);
        CHECK(username.kind == NftKind::TelegramUsername);
        CHECK(username.key == "bob");
    }
    {
        // A one-hex-digit-off collection is a different collection.
        NftItem other;
        other.collection =
            "0:80d78a35f955a14b679faa887ff4cd5bfc0f43b4a4eea2a7e6927f3701"
            "b273c3";
        other.contentUri =
            "https://nft.fragment.com/username/durov.json";
        ClassifyNftKind(other);
        CHECK(other.kind == NftKind::Generic);
        CHECK(other.key.empty());
    }
    {
        // Unknown collection stays Generic; a gift kind is never
        // sniffed from content.
        NftItem gift;
        gift.collection = "0:" + std::string(64, 'e');
        gift.contentUri = "https://nft.fragment.com/number/x.json";
        ClassifyNftKind(gift);
        CHECK(gift.kind == NftKind::Generic);
        CHECK(gift.key.empty());
    }
    {
        // Number without a '+' name has no key, but keeps its kind.
        NftItem number;
        number.collection = kNumberCollection;
        number.contentUri = "https://example.com/n.json";
        number.name = "5550100";
        ClassifyNftKind(number);
        CHECK(number.kind == NftKind::TelegramNumber);
        CHECK(number.key.empty());
    }
    {
        // Content slug with a dot is allowed for the URI slug.
        NftItem username;
        username.collection = kUsernameCollection;
        username.contentUri =
            "https://nft.fragment.com/username/a.b.json";
        ClassifyNftKind(username);
        CHECK(username.key == "a.b");
    }
    endSection("toncenter: NFT items + classification");
}

// ------------------------------------------------------------------- stream

void testStream() {
    beginSection("toncenter: stream endpoint + events");
    using telim::wallet::ParseStreamEndpoint;
    using telim::wallet::ParseStreamEvent;
    using telim::wallet::StreamEndpointLabel;
    using telim::wallet::StreamEventKind;
    using telim::wallet::StreamPingMessage;
    using telim::wallet::StreamSubscribeMessage;
    {
        const auto ep = ParseStreamEndpoint(
            "wss://stream.toncenter.com/stream");
        CHECK(ep.has_value());
        CHECK(ep->host == "stream.toncenter.com");
        CHECK(ep->port == 443);
        CHECK(ep->requestTarget == "/stream");
        CHECK(StreamEndpointLabel(*ep) == "stream.toncenter.com:443");
    }
    {
        const auto ep = ParseStreamEndpoint(
            "wss://stream.toncenter.com:8443/stream?token=abc&x=1");
        CHECK(ep.has_value());
        CHECK(ep->port == 8443);
        CHECK(ep->requestTarget == "/stream?token=abc&x=1");
    }
    {
        const auto ep =
            ParseStreamEndpoint("https://toncenter.com/api/v2/runGetMethod");
        CHECK(ep.has_value());
        CHECK(ep->port == 443);
        CHECK(ep->requestTarget == "/api/v2/runGetMethod");
    }
    {
        const auto ep = ParseStreamEndpoint("wss://example.com");
        CHECK(ep.has_value());
        CHECK(ep->requestTarget == "/");
    }
    {
        const auto ep = ParseStreamEndpoint("wss://example.com?x=1");
        CHECK(ep.has_value());
        CHECK(ep->requestTarget == "/?x=1");
    }
    CHECK(!ParseStreamEndpoint("ws://example.com/stream").has_value());
    CHECK(!ParseStreamEndpoint("http://example.com/stream").has_value());
    CHECK(!ParseStreamEndpoint("wss://user@example.com/").has_value());
    CHECK(!ParseStreamEndpoint("wss://user:pass@example.com/").has_value());
    CHECK(!ParseStreamEndpoint("wss:///stream").has_value());
    CHECK(!ParseStreamEndpoint("wss://example.com:0/").has_value());
    CHECK(!ParseStreamEndpoint("wss://example.com:70000/").has_value());
    CHECK(!ParseStreamEndpoint("wss://example.com:abc/").has_value());
    CHECK(!ParseStreamEndpoint("wss://example.com:/").has_value());
    CHECK(!ParseStreamEndpoint("").has_value());
    CHECK(!ParseStreamEndpoint("wss://exa mple.com/").has_value());
    CHECK(!ParseStreamEndpoint("wss://example.com:80:90/").has_value());
    // Events.
    {
        const auto event = ParseStreamEvent(
            R"({"type":"account_state_change","account":"0:aaaa","state":{"balance":"123","extra":1}})");
        CHECK(event.kind == StreamEventKind::AccountState);
        CHECK(event.accounts.size() == 1);
        CHECK(event.accounts[0] == "0:aaaa");
    }
    {
        // The same account named twice is deduplicated; raw and
        // user-friendly forms are kept as distinct entries.
        const auto event = ParseStreamEvent(
            R"({"type":"account_state_change","account":"0:aaaa","state":{"balance":"1"}})");
        CHECK(event.accounts.size() == 1);
        const auto both = ParseStreamEvent(
            R"({"type":"transactions","trace_external_hash_norm":"hash","transactions":[{"account":"0:aaaa"},{"account":"EQC_aaaa"},{"account":"0:aaaa"}]})");
        CHECK(both.kind == StreamEventKind::Transactions);
        CHECK(both.accounts.size() == 2);
        CHECK(both.accounts[0] == "0:aaaa");
        CHECK(both.accounts[1] == "EQC_aaaa");
    }
    {
        const auto event = ParseStreamEvent(
            R"({"type":"trace_invalidated","trace_external_hash_norm":"hash"})");
        CHECK(event.kind == StreamEventKind::TraceInvalidated);
        CHECK(event.accounts.empty());
    }
    CHECK(ParseStreamEvent(
              R"({"type":"account_state_change","account":"0:aaaa","state":{}})")
              .kind == StreamEventKind::Unknown);  // no balance
    CHECK(ParseStreamEvent(
              R"({"type":"account_state_change","state":{"balance":"1"}})")
              .kind == StreamEventKind::Unknown);  // no account
    CHECK(ParseStreamEvent(
              R"({"type":"transactions","transactions":[]})")
              .kind == StreamEventKind::Unknown);  // no trace hash
    CHECK(ParseStreamEvent(
              R"({"type":"transactions","trace_external_hash_norm":"h","transactions":{}})")
              .kind == StreamEventKind::Unknown);  // not an array
    CHECK(ParseStreamEvent(
              R"({"type":"trace_invalidated"})")
              .kind == StreamEventKind::Unknown);  // no trace hash
    CHECK(ParseStreamEvent(R"({"type":"other"})").kind ==
          StreamEventKind::Unknown);
    CHECK(ParseStreamEvent(R"({})").kind == StreamEventKind::Unknown);
    CHECK(ParseStreamEvent("not json").kind == StreamEventKind::Unknown);
    CHECK(ParseStreamEvent("").kind == StreamEventKind::Unknown);
    // Subscribe / ping frames round-trip through the JSON parser.
    {
        const Json *doc = nullptr;
        Json parsed;
        CHECK(telim::jsonParse(
            StreamSubscribeMessage("0:aaaa", 7), parsed));
        doc = &parsed;
        CHECK(doc->find("operation")->asString() == "subscribe");
        CHECK(doc->find("id")->asString() == "sub-7");
        CHECK(doc->find("min_finality")->asString() == "pending");
        const Json *types = doc->find("types");
        CHECK(types && types->type == Json::Type::Array);
        CHECK(types->arr.size() == 2);
        CHECK(types->arr[0].asString() == "account_state_change");
        CHECK(types->arr[1].asString() == "transactions");
        const Json *addresses = doc->find("addresses");
        CHECK(addresses && addresses->type == Json::Type::Array);
        CHECK(addresses->arr.size() == 1);
        CHECK(addresses->arr[0].asString() == "0:aaaa");
    }
    {
        Json parsed;
        CHECK(telim::jsonParse(StreamPingMessage(3), parsed));
        CHECK(parsed.find("operation")->asString() == "ping");
        CHECK(parsed.find("id")->asString() == "ping-3");
    }
    {
        Json parsed;
        CHECK(telim::jsonParse(StreamSubscribeMessage("x", 0), parsed));
        CHECK(parsed.find("id")->asString() == "sub-0");
    }
    endSection("toncenter: stream endpoint + events");
}

// ------------------------------------------------------------------ emulate

std::string emulateJson(
    const std::string &fee,
    bool aborted,
    int computeExit,
    int actionResult,
    bool computeSuccess = true,
    bool actionSuccess = true) {
    return std::string(
               R"({"trace":{"tx_hash":"HASH1"},"transactions":{"HASH1":{"account":"0:aaaa","total_fees":")") +
           fee +
           R"(","description":{"aborted":)" +
           (aborted ? "true" : "false") +
           R"(,"compute_ph":{"success":)" +
           (computeSuccess ? "true" : "false") +
           R"(,"exit_code":)" + std::to_string(computeExit) +
           R"(},"action":{"success":)" +
           (actionSuccess ? "true" : "false") +
           R"(,"result_code":)" + std::to_string(actionResult) + "}}}}}";
}

void testEmulate() {
    beginSection("toncenter: trace emulation");
    using telim::wallet::EmulateTraceRequest;
    using telim::wallet::ParseEmulatedTrace;
    // Request construction.
    {
        const auto req = EmulateTraceRequest("dGVzdGJvYzY0");
        CHECK(req.post);
        CHECK(req.endpoint == "/api/emulate/v1/emulateTrace");
        CHECK(req.query.empty());
        Json body;
        CHECK(telim::jsonParse(req.payload, body));
        CHECK(body.find("boc")->asString() == "dGVzdGJvYzY0");
        CHECK(body.find("ignore_chksig")->asBool(false));
        CHECK(!body.find("include_code_data")->asBool(true));
        CHECK(!body.find("include_address_book")->asBool(true));
        CHECK(!body.find("include_metadata")->asBool(true));
        CHECK(body.find("with_actions")->asBool(false));
        CHECK(body.find("mc_block_seqno")->isNull());
    }
    // Success criteria: root not aborted, compute exit 0 or 1, action 0.
    const auto ok = ParseEmulatedTrace(emulateJson("123456", false, 0, 0));
    CHECK(ok.has_value());
    CHECK(ok->feeNano == 123456);
    CHECK(ok->account == "0:aaaa");
    const auto exit1 = ParseEmulatedTrace(emulateJson("7", false, 1, 0));
    CHECK(exit1.has_value());
    CHECK(exit1->feeNano == 7);
    const auto zeroFee =
        ParseEmulatedTrace(emulateJson("0", false, 0, 0));
    CHECK(zeroFee.has_value());
    CHECK(zeroFee->feeNano == 0);
    // Failure criteria, one at a time.
    CHECK(!ParseEmulatedTrace(emulateJson("1", true, 0, 0)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("1", false, 2, 0)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("1", false, -1, 0)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("1", false, 0, 1)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("1", false, 0, 0, false, true))
               .has_value());  // compute success flag false
    CHECK(!ParseEmulatedTrace(emulateJson("1", false, 0, 0, true, false))
               .has_value());  // action success flag false
    CHECK(!ParseEmulatedTrace(emulateJson("-5", false, 0, 0)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("12x", false, 0, 0)).has_value());
    CHECK(!ParseEmulatedTrace(emulateJson("", false, 0, 0)).has_value());
    CHECK(!ParseEmulatedTrace("").has_value());
    CHECK(!ParseEmulatedTrace("not json").has_value());
    CHECK(!ParseEmulatedTrace(R"({"trace":{}})").has_value());
    CHECK(!ParseEmulatedTrace(
               R"({"trace":{"tx_hash":""},"transactions":{}})")
               .has_value());  // empty tx_hash
    CHECK(!ParseEmulatedTrace(
               R"({"trace":{"tx_hash":"HASH1"},"transactions":{"OTHER":{"account":"0:aaaa","total_fees":"1","description":{"aborted":false,"compute_ph":{"success":true,"exit_code":0},"action":{"success":true,"result_code":0}}}}})")
               .has_value());  // root hash not in transactions
    CHECK(!ParseEmulatedTrace(
               R"({"trace":{"tx_hash":"HASH1"},"transactions":{"HASH1":{"account":"","total_fees":"1","description":{"aborted":false,"compute_ph":{"success":true,"exit_code":0},"action":{"success":true,"result_code":0}}}}})")
               .has_value());  // empty account
    CHECK(!ParseEmulatedTrace(
               R"({"trace":{"tx_hash":"HASH1"},"transactions":{"HASH1":{"account":"0:aaaa","total_fees":"1"}}}})")
               .has_value());  // no description
    CHECK(!ParseEmulatedTrace(
               R"({"trace":{"tx_hash":"HASH1"},"transactions":{"HASH1":{"account":"0:aaaa","total_fees":"1","description":{"compute_ph":{"success":true,"exit_code":0},"action":{"success":true,"result_code":0}}}}})")
               .has_value());  // no aborted flag
    endSection("toncenter: trace emulation");
}

}  // namespace

int main() {
    testBocRotation();
    testBocComment();
    testBocNftOwner();
    testRequestAndError();
    testAccount();
    testRates();
    testNft();
    testStream();
    testEmulate();
    std::printf("test_gram: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
