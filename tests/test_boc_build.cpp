// Telim boc_build tests: cell hash vectors, address parsing, BOC
// serialisation, transfer / NFT / gift builders, and the signing seam.
//
// Vectors:
//   * Cell hashes are SHA-256 of the standard representation, computed
//     independently with Python hashlib from the spec formula
//     (d1/d2/data+tag/per-ref depth+hash); see cell.h for the sources.
//   * The friendly-address vectors are the zero address and a
//     workchain -1 address, encoded with ton-core's crc16 algorithm
//     (src/utils/crc16.ts) and the documented friendly layout. (The
//     often-quoted "EQAAA...ADAU" zero-address string fails the CRC
//     and is not used.)
//   * The BOC vector 'te6cckEBAQEABgAACAAAACoFpvBE' is a published
//     real-world BOC (tlb-runtime test corpus: { Foo, x: 42 }):
//     one cell, 32-bit value 42, CRC-32C present, no index.
// Everything else is built in-test and round-tripped through the
// existing parser (ParseBocTree / TextCommentFromBoc /
// NftTransferNewOwner). No network, no key material.
//
// Compile: g++ -std=c++17 -Wall -Wextra -I src tests/test_boc_build.cpp
//          src/wallet/cell.cpp src/wallet/boc_build.cpp
//          src/wallet/boc.cpp -lcrypto -o /tmp/test_boc_build
//          && /tmp/test_boc_build

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "wallet/boc.h"
#include "wallet/boc_build.h"
#include "wallet/cell.h"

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

using telim::wallet::Base64Decode;
using telim::wallet::BocTree;
using telim::wallet::Cell;
using telim::wallet::CellBuilder;
using telim::wallet::Crc32c;
using telim::wallet::ParseBocTree;
using telim::wallet::ParseTonAddress;
using telim::wallet::buildCommentBody;
using telim::wallet::buildGiftTransferBoc;
using telim::wallet::buildNftTransferBoc;
using telim::wallet::buildNftTransferBody;
using telim::wallet::buildUnsignedTransferBoc;
using telim::wallet::embedSignature;
using telim::wallet::NftTransferNewOwner;
using telim::wallet::serializeBoc;
using telim::wallet::serializeBocBase64;
using telim::wallet::signablePayload;
using telim::wallet::TextCommentFromBoc;
using telim::wallet::TonAddress;

std::string hexOf(const std::vector<uint8_t> &bytes) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    for (uint8_t b : bytes) {
        out += kHex[b >> 4];
        out += kHex[b & 0xF];
    }
    return out;
}

std::string hexOf(const std::array<uint8_t, 32> &hash) {
    return hexOf(
        std::vector<uint8_t>(hash.begin(), hash.end()));
}

// MSB-first bit reader over a byte buffer with a bit count.
struct TestBitReader {
    const std::vector<uint8_t> &data;
    int bits = 0;
    int pos = 0;
    uint64_t read(int count) {
        uint64_t out = 0;
        for (int i = 0; i < count; ++i) {
            const int p = pos++;
            out = (out << 1) |
                  ((data[static_cast<size_t>(p / 8)] >> (7 - (p % 8))) &
                   1);
        }
        return out;
    }
    void skip(int count) { pos += count; }
    std::vector<uint8_t> readBytes(int count) {
        std::vector<uint8_t> out;
        for (int i = 0; i < count; ++i) {
            out.push_back(static_cast<uint8_t>(read(8)));
        }
        return out;
    }
};

std::string hexRepeat(const char *byteHex, int count) {
    std::string out;
    for (int i = 0; i < count; ++i) {
        out += byteHex;
    }
    return out;
}

// Rebuilds every cell of a parsed tree with CellBuilder only (an
// independent path from boc_build.cpp's RebuildTree), bottom-up.
std::vector<Cell> rebuildForTest(const BocTree &tree) {
    std::vector<std::optional<Cell>> built(tree.cells.size());
    for (int i = static_cast<int>(tree.cells.size()) - 1; i >= 0; --i) {
        CellBuilder b;
        const auto &src = tree.cells[static_cast<size_t>(i)];
        b.bits(src.data.data(), src.bits);
        for (int r : src.refs) {
            b.ref(*built[static_cast<size_t>(r)]);
        }
        built[static_cast<size_t>(i)] = b.build();
    }
    std::vector<Cell> out;
    for (auto &cell : built) {
        out.push_back(std::move(*cell));
    }
    return out;
}

void testCellHash() {
    beginSection("cell: hash vectors");
    // Empty cell: repr = d1 00, d2 00.
    Cell empty;
    CHECK(empty.bitCount() == 0);
    CHECK(empty.refCount() == 0);
    CHECK(empty.depth() == 0);
    CHECK(hexOf(empty.hash()) ==
          "96a296d224f285c67bee93c30f8a309157f0daa35dc5b87e410b78630a"
          "09cfc7");
    CHECK(empty.dataBytes().empty());
    // Cell with 2 bits "01": d1 00, d2 01, data 0x60 (tag after bits).
    CellBuilder twoBits;
    twoBits.bit(false).bit(true);
    const auto two = twoBits.build();
    CHECK(two.has_value());
    if (two) {
        CHECK(two->bitCount() == 2);
        CHECK(two->dataBytes() ==
              std::vector<uint8_t>{0x60});
        CHECK(hexOf(two->hash()) ==
              "099083b6a05f453c20851a61b264b6405e30d5c9830133849ed66d"
              "e1893e4554");
    }
    // Cell with uint32 123: d1 00, d2 08, data 00 00 00 7b.
    CellBuilder v123;
    v123.uint(123, 32);
    const auto c123 = v123.build();
    CHECK(c123.has_value());
    if (c123) {
        CHECK(hexOf(c123->hash()) ==
              "644e68a539c5107401d194bc82169cbf0ad1635796891551e07507"
              "05ab2d74ae");
    }
    // Parent of a leaf: depth 1, hash covers the ref's depth+hash.
    CellBuilder parent;
    parent.uint(0xFF, 8);
    if (c123) {
        parent.ref(*c123);
    }
    const auto par = parent.build();
    CHECK(par.has_value());
    if (par) {
        CHECK(par->depth() == 1);
        CHECK(par->refCount() == 1);
        CHECK(par->ref(0).hash() == c123->hash());
    }
    endSection("cell: hash vectors");
}

void testCellBuilderLimits() {
    beginSection("cell: builder limits");
    CellBuilder tooManyBits;
    for (int i = 0; i < 1024; ++i) {
        tooManyBits.bit(false);
    }
    CHECK(!tooManyBits.ok());
    CHECK(!tooManyBits.build().has_value());
    CellBuilder exact;
    for (int i = 0; i < 1023; ++i) {
        exact.bit(true);
    }
    CHECK(exact.ok());
    CHECK(exact.build().has_value());
    CellBuilder tooManyRefs;
    for (int i = 0; i < 5; ++i) {
        tooManyRefs.ref(Cell());
    }
    CHECK(!tooManyRefs.ok());
    CHECK(!tooManyRefs.build().has_value());
    CellBuilder badUint;
    badUint.uint(0, 65);
    CHECK(!badUint.ok());
    // varUint16: 0 -> 4 zero bits (+ tag bit) = one byte 0x08.
    CellBuilder coins0;
    coins0.varUint16(0);
    const auto c0 = coins0.build();
    CHECK(c0.has_value());
    if (c0) {
        CHECK(c0->bitCount() == 4);
        CHECK(c0->dataBytes() == std::vector<uint8_t>{0x08});
    }
    CellBuilder coins300;
    coins300.varUint16(300);
    const auto c300 = coins300.build();
    CHECK(c300.has_value());
    if (c300) {
        CHECK(c300->bitCount() == 20);
        // len 2 (0010), then 0x01, 0x2c; last byte has the tag bit.
        CHECK((c300->dataBytes() ==
              std::vector<uint8_t>{0x20, 0x12, 0xC8}));
    }
    endSection("cell: builder limits");
}

void testAddressParse() {
    beginSection("address: parse");
    const std::string ab32 = hexRepeat("ab", 32);
    const auto raw = ParseTonAddress("0:" + ab32);
    CHECK(raw.has_value());
    if (raw) {
        CHECK(raw->workchain == 0);
        CHECK(hexOf(std::vector<uint8_t>(raw->hash.begin(),
                                         raw->hash.end())) == ab32);
    }
    const auto rawNeg = ParseTonAddress("-1:" + ab32);
    CHECK(rawNeg.has_value());
    if (rawNeg) {
        CHECK(rawNeg->workchain == -1);
    }
    // Friendly vectors (ton-core crc16 + documented layout).
    const auto zero =
        ParseTonAddress("EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c");
    CHECK(zero.has_value());
    if (zero) {
        CHECK(zero->workchain == 0);
        CHECK(hexOf(std::vector<uint8_t>(zero->hash.begin(),
                                         zero->hash.end())) ==
              hexRepeat("00", 32));
    }
    const auto zeroNb =
        ParseTonAddress("UQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAJKZ");
    CHECK(zeroNb.has_value());
    if (zeroNb) {
        CHECK(zeroNb->workchain == 0);
    }
    const auto neg =
        ParseTonAddress("Ef-rq6urq6urq6urq6urq6urq6urq6urq6urq6urq6urqzps");
    CHECK(neg.has_value());
    if (neg) {
        CHECK(neg->workchain == -1);
        CHECK(hexOf(std::vector<uint8_t>(neg->hash.begin(),
                                         neg->hash.end())) == ab32);
    }
    // Rejections: bad CRC, bad tag, bad alphabet, bad raw forms.
    CHECK(!ParseTonAddress(
        "EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9d")
               .has_value());
    CHECK(!ParseTonAddress(
        "AQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c")
               .has_value());
    CHECK(!ParseTonAddress(
        "EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM+c")
               .has_value());
    CHECK(!ParseTonAddress("0:" + hexRepeat("zz", 32)).has_value());
    CHECK(!ParseTonAddress("0:ab").has_value());
    CHECK(!ParseTonAddress("256:" + ab32).has_value());
    CHECK(!ParseTonAddress("0 :" + ab32).has_value());
    CHECK(!ParseTonAddress("").has_value());
    CHECK(!ParseTonAddress("EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9")
               .has_value());
    endSection("address: parse");
}

void testPublishedBocVector() {
    beginSection("boc: published vector");
    // { Foo, x: 42 }: one cell, 32-bit value 42, CRC present, no index.
    const std::string boc = "te6cckEBAQEABgAACAAAACoFpvBE";
    std::vector<uint8_t> raw;
    CHECK(Base64Decode(boc, raw));
    CHECK(raw.size() == 21);
    // Stored CRC (little-endian) matches CRC-32C of the rest.
    const uint32_t stored =
        static_cast<uint32_t>(raw[17]) |
        (static_cast<uint32_t>(raw[18]) << 8) |
        (static_cast<uint32_t>(raw[19]) << 16) |
        (static_cast<uint32_t>(raw[20]) << 24);
    CHECK(stored == Crc32c(raw, 17));
    CHECK(stored == 0x44F0A605u);
    const auto tree = ParseBocTree(boc);
    CHECK(tree.has_value());
    if (tree) {
        CHECK(tree->cells.size() == 1);
        CHECK(tree->root == 0);
        CHECK(tree->cells[0].bits == 32);
        CHECK(tree->cells[0].refs.empty());
        CHECK((tree->cells[0].data ==
              std::vector<uint8_t>{0x00, 0x00, 0x00, 0x2A}));
    }
    // Re-serialise the parsed cell: same cell, new (indexed) framing.
    if (tree) {
        const auto rebuilt = rebuildForTest(*tree);
        const std::string again =
            serializeBocBase64(rebuilt[0]);
        CHECK(!again.empty());
        const auto tree2 = ParseBocTree(again);
        CHECK(tree2.has_value());
        if (tree2) {
            CHECK(tree2->cells.size() == 1);
            CHECK((tree2->cells[0].data ==
                  std::vector<uint8_t>{0x00, 0x00, 0x00, 0x2A}));
        }
    }
    endSection("boc: published vector");
}

void testBocSerializer() {
    beginSection("boc: serializer round-trip");
    CellBuilder leaf;
    leaf.uint(0x11223344, 32);
    const auto leafCell = leaf.build();
    CHECK(leafCell.has_value());
    CellBuilder mid;
    mid.uint(7, 8);
    if (leafCell) {
        mid.ref(*leafCell);
    }
    const auto midCell = mid.build();
    CHECK(midCell.has_value());
    CellBuilder root;
    root.uint(0xAB, 8);
    if (leafCell) {
        root.ref(*leafCell);
    }
    if (midCell) {
        root.ref(*midCell);
    }
    const auto rootCell = root.build();
    CHECK(rootCell.has_value());
    if (!rootCell) {
        endSection("boc: serializer round-trip");
        return;
    }
    const auto bytes = serializeBoc(*rootCell);
    CHECK(bytes.has_value());
    if (!bytes) {
        endSection("boc: serializer round-trip");
        return;
    }
    // Header: magic, flags 0xC1 (index + CRC, refSize 1), off 1,
    // 3 cells, 1 root, 0 absent, total size, root 0, index, data, CRC.
    CHECK(bytes->size() >= 11);
    CHECK((*bytes)[0] == 0xB5 && (*bytes)[1] == 0xEE &&
          (*bytes)[2] == 0x9C && (*bytes)[3] == 0x72);
    CHECK((*bytes)[4] == 0xC1);
    CHECK((*bytes)[5] == 0x01);
    CHECK((*bytes)[6] == 0x03);  // cells
    CHECK((*bytes)[7] == 0x01);  // roots
    CHECK((*bytes)[8] == 0x00);  // absent
    // Cell sizes: root 2+1+2=5, mid 2+1+1=4, leaf 2+4+0=6; total 15.
    // Post-order DFS is [leaf, mid, root]; reversed: root, mid, leaf.
    CHECK((*bytes)[9] == 15);
    CHECK((*bytes)[10] == 0x00);  // root id
    // Index: cumulative offsets 0, 5, 9.
    CHECK((*bytes)[11] == 0 && (*bytes)[12] == 5 &&
          (*bytes)[13] == 9);
    // CRC over everything but the last 4 bytes, stored little-endian.
    const size_t till = bytes->size() - 4;
    const uint32_t stored =
        static_cast<uint32_t>((*bytes)[till]) |
        (static_cast<uint32_t>((*bytes)[till + 1]) << 8) |
        (static_cast<uint32_t>((*bytes)[till + 2]) << 16) |
        (static_cast<uint32_t>((*bytes)[till + 3]) << 24);
    CHECK(stored == Crc32c(*bytes, static_cast<int>(till)));
    // Round-trip through the existing parser.
    const std::string encoded = serializeBocBase64(*rootCell);
    const auto tree = ParseBocTree(encoded);
    CHECK(tree.has_value());
    if (tree) {
        CHECK(tree->cells.size() == 3);
        CHECK(tree->root == 0);
        CHECK(tree->cells[0].bits == 8);
        CHECK(tree->cells[0].refs.size() == 2);
        CHECK(tree->cells[0].data == std::vector<uint8_t>{0xAB});
        CHECK(tree->cells[1].bits == 8);
        CHECK(tree->cells[1].refs.size() == 1);
        CHECK(tree->cells[1].data == std::vector<uint8_t>{0x07});
        CHECK(tree->cells[2].bits == 32);
        CHECK(tree->cells[2].refs.empty());
        CHECK((tree->cells[2].data ==
              std::vector<uint8_t>{0x11, 0x22, 0x33, 0x44}));
    }
    endSection("boc: serializer round-trip");
}

void testBocLimits() {
    beginSection("boc: limits + malformed");
    // A 65-cell chain exceeds the parser's 64-cell limit.
    std::optional<Cell> chain;
    for (int i = 0; i < 65; ++i) {
        CellBuilder b;
        b.uint(static_cast<uint64_t>(i), 8);
        if (chain) {
            b.ref(*chain);
        }
        chain = b.build();
        CHECK(chain.has_value());
        if (!chain) {
            break;
        }
    }
    if (chain) {
        CHECK(!serializeBoc(*chain).has_value());
        CHECK(serializeBocBase64(*chain).empty());
    }
    // Malformed BOCs are rejected by the parser.
    CHECK(!ParseBocTree("").has_value());
    CHECK(!ParseBocTree("!!!!").has_value());
    CHECK(!ParseBocTree("te6cckEBAQEABgAACAAAACoFpvBE=")
               .has_value());  // bad length
    std::string badMagic = "te6cckEBAQEABgAACAAAACoFpvBE";
    badMagic[0] = 'A';  // breaks the magic
    CHECK(!ParseBocTree(badMagic).has_value());
    std::string badCrc = "te6cckEBAQEABgAACAAAACoFpvBE";
    badCrc[badCrc.size() - 1] = 'A';  // breaks the CRC
    CHECK(!ParseBocTree(badCrc).has_value());
    std::string truncated = "te6cckEBAQEABgAACAAAACoFpvBE";
    truncated.resize(truncated.size() - 4);
    CHECK(!ParseBocTree(truncated).has_value());
    endSection("boc: limits + malformed");
}

void testCommentBody() {
    beginSection("comment: body round-trip");
    const auto hello = buildCommentBody("hello");
    CHECK(hello.has_value());
    if (hello) {
        CHECK(hello->bitCount() == 32 + 5 * 8);
        CHECK(TextCommentFromBoc(serializeBocBase64(*hello)) ==
              std::optional<std::string>("hello"));
    }
    const auto emptyBody = buildCommentBody("");
    CHECK(emptyBody.has_value());
    if (emptyBody) {
        CHECK(emptyBody->bitCount() == 32);
        CHECK(TextCommentFromBoc(serializeBocBase64(*emptyBody)) ==
              std::optional<std::string>(""));
    }
    // 200 bytes: first cell 123 + continuation 77 -> snake chain.
    const std::string longText(200, 'x');
    const auto longBody = buildCommentBody(longText);
    CHECK(longBody.has_value());
    if (longBody) {
        CHECK(longBody->refCount() == 1);
        CHECK(TextCommentFromBoc(serializeBocBase64(*longBody)) ==
              std::optional<std::string>(longText));
    }
    // 9000 bytes need 72 cells -> rejected.
    CHECK(!buildCommentBody(std::string(9000, 'y')).has_value());
    endSection("comment: body round-trip");
}

void testTransferBuild() {
    beginSection("transfer: build + parse");
    telim::wallet::TransferParams params;
    params.destination = "0:" + hexRepeat("ab", 32);
    params.amount_nano = 1000000000LL;  // 1 TON
    params.comment = "hello";
    params.seqno = 7;
    params.valid_until = 1800000000;
    params.wallet_id = 698983191;
    params.bounce = true;
    const std::string boc = buildUnsignedTransferBoc(params);
    CHECK(!boc.empty());
    if (boc.empty()) {
        endSection("transfer: build + parse");
        return;
    }
    const auto tree = ParseBocTree(boc);
    CHECK(tree.has_value());
    if (!tree) {
        endSection("transfer: build + parse");
        return;
    }
    CHECK(tree->cells.size() == 2);
    CHECK(tree->root == 0);
    // Root: 512 sig + 32 + 32 + 32 + 8 + 8 mode = 624 bits, 1 ref.
    CHECK(tree->cells[0].bits == 624);
    CHECK(tree->cells[0].refs.size() == 1);
    // Signature placeholder is zeroed.
    CHECK(std::vector<uint8_t>(tree->cells[0].data.begin(),
                               tree->cells[0].data.begin() + 64) ==
          std::vector<uint8_t>(64, 0));
    TestBitReader rootReader{tree->cells[0].data,
                             tree->cells[0].bits};
    rootReader.skip(512);  // signature placeholder
    CHECK(rootReader.read(32) == 698983191u);
    CHECK(rootReader.read(32) == 1800000000u);
    CHECK(rootReader.read(32) == 7u);
    CHECK(rootReader.read(8) == 0u);  // op: simple send
    CHECK(rootReader.read(8) == 3u);  // send mode
    // Internal: 416 bits prefix + 72-bit inline comment body = 488.
    CHECK(tree->cells[1].bits == 488);
    CHECK(tree->cells[1].refs.empty());
    TestBitReader msgReader{tree->cells[1].data,
                            tree->cells[1].bits};
    CHECK(msgReader.read(1) == 0u);   // tag
    CHECK(msgReader.read(1) == 1u);   // ihr_disabled
    CHECK(msgReader.read(1) == 1u);   // bounce
    CHECK(msgReader.read(1) == 0u);   // bounced
    CHECK(msgReader.read(2) == 0u);   // src addr_none
    CHECK(msgReader.read(2) == 2u);   // dest tag `10`
    CHECK(msgReader.read(1) == 0u);   // anycast
    CHECK(msgReader.read(8) == 0u);   // workchain
    CHECK(hexOf(msgReader.readBytes(32)) == hexRepeat("ab", 32));
    CHECK(msgReader.read(4) == 4u);   // coins: 4 bytes
    CHECK(hexOf(msgReader.readBytes(4)) == "3b9aca00");  // 1 TON
    CHECK(msgReader.read(1) == 0u);   // extra dict empty
    CHECK(msgReader.read(4) == 0u);   // ihr_fee
    CHECK(msgReader.read(4) == 0u);   // fwd_fee
    CHECK(msgReader.read(64) == 0u);  // created_lt
    CHECK(msgReader.read(32) == 0u);  // created_at
    CHECK(msgReader.read(1) == 0u);   // init absent
    CHECK(msgReader.read(1) == 0u);   // body inline
    CHECK(msgReader.read(32) == 0u);  // comment opcode
    CHECK(hexOf(msgReader.readBytes(5)) == "68656c6c6f");  // hello
    // Rejections.
    telim::wallet::TransferParams tooSmall = params;
    tooSmall.amount_nano = 50000000LL;  // 0.05 TON < 0.1 minimum
    CHECK(buildUnsignedTransferBoc(tooSmall).empty());
    telim::wallet::TransferParams zero = params;
    zero.amount_nano = 0;
    CHECK(buildUnsignedTransferBoc(zero).empty());
    telim::wallet::TransferParams badDest = params;
    badDest.destination = "not-an-address";
    CHECK(buildUnsignedTransferBoc(badDest).empty());
    telim::wallet::TransferParams negative = params;
    negative.amount_nano = -1;
    CHECK(buildUnsignedTransferBoc(negative).empty());
    // Friendly destination works too.
    telim::wallet::TransferParams friendly = params;
    friendly.destination =
        "EQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAM9c";
    CHECK(!buildUnsignedTransferBoc(friendly).empty());
    // Long comment goes in a ref instead of inline.
    telim::wallet::TransferParams longComment = params;
    longComment.comment = std::string(200, 'z');
    const std::string longBoc = buildUnsignedTransferBoc(longComment);
    CHECK(!longBoc.empty());
    const auto longTree = ParseBocTree(longBoc);
    CHECK(longTree.has_value());
    if (longTree) {
        CHECK(longTree->cells.size() == 4);  // root+internal+2 body
        CHECK(longTree->cells[1].refs.size() == 1);
    }
    endSection("transfer: build + parse");
}

void testNftBuild() {
    beginSection("nft: build + parse");
    telim::wallet::NftTransferBodyParams bodyParams;
    bodyParams.new_owner = "0:" + hexRepeat("ab", 32);
    bodyParams.response_address = std::string();
    bodyParams.forward_amount_nano = 0;
    bodyParams.forward_comment = std::string();
    bodyParams.query_id = 0;
    const auto body = buildNftTransferBody(bodyParams);
    CHECK(body.has_value());
    if (body) {
        // 32 + 64 + 267 + 2 + 1 + 4 + 1 = 371 bits.
        CHECK(body->bitCount() == 371);
        CHECK(body->refCount() == 0);
        CHECK(NftTransferNewOwner(serializeBocBase64(*body)) ==
              std::optional<std::string>("0:" + hexRepeat("ab", 32)));
    }
    // With response address + forward comment.
    telim::wallet::NftTransferBodyParams rich = bodyParams;
    rich.response_address = "0:" + hexRepeat("cd", 32);
    rich.forward_amount_nano = 1000000LL;
    rich.forward_comment = "gift!";
    rich.query_id = 42;
    const auto richBody = buildNftTransferBody(rich);
    CHECK(richBody.has_value());
    if (richBody) {
        // 32 + 64 + 267 + 267 + 1 + (4 + 3*8) + 1 = 660 bits.
        CHECK(richBody->bitCount() == 660);
        CHECK(richBody->refCount() == 1);
        CHECK(NftTransferNewOwner(serializeBocBase64(*richBody)) ==
              std::optional<std::string>("0:" + hexRepeat("ab", 32)));
        // The forward payload ref is a comment cell.
        const auto tree = ParseBocTree(serializeBocBase64(*richBody));
        CHECK(tree.has_value());
        if (tree) {
            CHECK(tree->cells.size() == 2);
            const auto fwd = rebuildForTest(*tree);
            CHECK(TextCommentFromBoc(
                      serializeBocBase64(fwd[tree->cells[0].refs[0]])) ==
                  std::optional<std::string>("gift!"));
        }
    }
    // Bad owner / negative forward amount are rejected.
    telim::wallet::NftTransferBodyParams bad = bodyParams;
    bad.new_owner = "nonsense";
    CHECK(!buildNftTransferBody(bad).has_value());
    bad = bodyParams;
    bad.forward_amount_nano = -5;
    CHECK(!buildNftTransferBody(bad).has_value());
    // Full external message for an NFT transfer.
    telim::wallet::NftTransferParams params;
    params.nft_address = "0:" + hexRepeat("11", 32);
    params.amount_nano = 50000000LL;  // 0.05 TON attached
    params.body = bodyParams;
    params.seqno = 3;
    params.valid_until = 1800000000;
    params.wallet_id = 698983191;
    params.bounce = true;
    const std::string boc = buildNftTransferBoc(params);
    CHECK(!boc.empty());
    const auto tree = ParseBocTree(boc);
    CHECK(tree.has_value());
    if (tree) {
        CHECK(tree->cells.size() == 2);
        CHECK(tree->cells[0].bits == 624);
        CHECK(tree->cells[1].bits == 787);  // 383+32+1+371
    }
    endSection("nft: build + parse");
}

void testGiftBuild() {
    beginSection("gift: build + parse");
    telim::wallet::GiftTransferParams params;
    params.gift_address = "0:" + hexRepeat("22", 32);
    params.new_owner = "0:" + hexRepeat("ab", 32);
    params.amount_nano = 50000000LL;
    params.forward_amount_nano = 1000000LL;
    params.message = "Happy birthday!";
    params.seqno = 9;
    params.valid_until = 1800000000;
    params.wallet_id = 698983191;
    params.bounce = true;
    const std::string boc = buildGiftTransferBoc(params);
    CHECK(!boc.empty());
    const auto tree = ParseBocTree(boc);
    CHECK(tree.has_value());
    if (!tree) {
        endSection("gift: build + parse");
        return;
    }
    // Root + internal + comment cell. The internal cell carries the
    // NFT body inline (811 bits) and the body's forward-payload ref.
    CHECK(tree->cells.size() == 3);
    CHECK(tree->cells[0].bits == 624);
    CHECK(tree->cells[1].bits == 811);
    CHECK(tree->cells[1].refs.size() == 1);
    const auto cells = rebuildForTest(*tree);
    // The internal cell's body is the NFT transfer: owner recovers.
    // Rebuild the body cell from the internal cell's inline bits
    // (body starts at bit 416 and is 395 bits) plus its ref.
    const BocTree &t = *tree;
    CellBuilder bodyBuilder;
    bodyBuilder.bits(t.cells[1].data.data(), 416,
                     t.cells[1].bits - 416);
    bodyBuilder.ref(cells[2]);
    const auto bodyCell = bodyBuilder.build();
    CHECK(bodyCell.has_value());
    if (bodyCell) {
        CHECK(bodyCell->bitCount() == 395);
        CHECK(NftTransferNewOwner(serializeBocBase64(*bodyCell)) ==
              std::optional<std::string>("0:" + hexRepeat("ab", 32)));
    }
    // The forward payload ref is the gift message comment cell.
    CHECK(TextCommentFromBoc(serializeBocBase64(cells[2])) ==
          std::optional<std::string>("Happy birthday!"));
    endSection("gift: build + parse");
}

void testSigningSeam() {
    beginSection("signing: payload + embed");
    telim::wallet::TransferParams params;
    params.destination = "0:" + hexRepeat("ab", 32);
    params.amount_nano = 1000000000LL;
    params.comment = "hello";
    params.seqno = 7;
    params.valid_until = 1800000000;
    params.wallet_id = 698983191;
    params.bounce = true;
    const std::string unsignedBoc = buildUnsignedTransferBoc(params);
    CHECK(!unsignedBoc.empty());
    if (unsignedBoc.empty()) {
        endSection("signing: payload + embed");
        return;
    }
    const std::vector<uint8_t> payload = signablePayload(unsignedBoc);
    CHECK(payload.size() == 32);
    // Independent check: rebuild the body cell from the parsed tree
    // (root minus its first 512 bits) and compare hashes.
    const auto tree = ParseBocTree(unsignedBoc);
    CHECK(tree.has_value());
    if (tree) {
        const auto cells = rebuildForTest(*tree);
        const auto &rootCell = cells[tree->root];
        CellBuilder bodyBuilder;
        bodyBuilder.bits(rootCell.bytes().data(), 512,
                         rootCell.bitCount() - 512);
        for (int r : tree->cells[tree->root].refs) {
            bodyBuilder.ref(cells[static_cast<size_t>(r)]);
        }
        const auto bodyCell = bodyBuilder.build();
        CHECK(bodyCell.has_value());
        if (bodyCell) {
            CHECK(std::vector<uint8_t>(bodyCell->hash().begin(),
                                       bodyCell->hash().end()) ==
                  payload);
        }
    }
    // Embed a 64-byte signature: payload stable, bytes present.
    const std::vector<uint8_t> sig(64, 0xAA);
    const std::string signedBoc = embedSignature(unsignedBoc, sig);
    CHECK(!signedBoc.empty());
    CHECK(signablePayload(signedBoc) == payload);
    const auto signedTree = ParseBocTree(signedBoc);
    CHECK(signedTree.has_value());
    if (signedTree) {
        CHECK(signedTree->cells.size() == 2);
        CHECK(std::vector<uint8_t>(
                  signedTree->cells[0].data.begin(),
                  signedTree->cells[0].data.begin() + 64) == sig);
    }
    // Rejections: wrong signature size, malformed BOC, short root.
    CHECK(embedSignature(unsignedBoc, std::vector<uint8_t>(63, 0))
              .empty());
    CHECK(embedSignature(unsignedBoc, std::vector<uint8_t>(65, 0))
              .empty());
    CHECK(embedSignature("garbage!", sig).empty());
    CHECK(signablePayload("garbage!").empty());
    CHECK(signablePayload("te6cckEBAQEABgAACAAAACoFpvBE").empty());
    endSection("signing: payload + embed");
}

}  // namespace

int main() {
    testCellHash();
    testCellBuilderLimits();
    testAddressParse();
    testPublishedBocVector();
    testBocSerializer();
    testBocLimits();
    testCommentBody();
    testTransferBuild();
    testNftBuild();
    testGiftBuild();
    testSigningSeam();
    std::printf("test_boc_build: %d checks, %d failures\n", checks,
                failures);
    return failures ? 1 : 0;
}
