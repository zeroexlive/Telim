// Telim wallet — send-side BOC builder. See boc_build.h for the
// verified spec sources and the signing rule.

#include "wallet/boc_build.h"

#include <algorithm>
#include <functional>
#include <map>

#include "wallet/boc.h"
#include "wallet/wallet.h"

namespace telim::wallet {
namespace {

constexpr int kMaxCells = 64;
constexpr int kMaxBytes = 64 * 1024;
constexpr uint32_t kBocMagic = 0xB5EE9C72;
constexpr uint32_t kNftTransferOpcode = 0x5FCC3D14;
constexpr int kCommentFirstChunk = 123;  // (1023 - 32) / 8
constexpr int kCommentNextChunk = 127;   // 1023 / 8
constexpr uint8_t kSendMode = 3;  // pay gas separately + ignore errors

void PutBe(std::vector<uint8_t> &out, uint64_t value, int bytes) {
    for (int i = bytes - 1; i >= 0; --i) {
        out.push_back(
            static_cast<uint8_t>((value >> (8 * i)) & 0xFF));
    }
}

int ByteLen(uint64_t value) {
    int n = 0;
    do {
        ++n;
        value >>= 8;
    } while (value != 0);
    return n;
}

// Internal message cell: int_msg_info$0 + dest + value + zero fees +
// zero lt/at + no init + body inline when it fits, else as a ref.
std::optional<Cell> BuildInternalMessage(const TonAddress &dest,
                                         int64_t amount_nano,
                                         bool bounce,
                                         const Cell &body) {
    if (amount_nano < 0) {
        return std::nullopt;
    }
    CellBuilder b;
    b.bit(false);        // int_msg_info$0 tag
    b.bit(true);         // ihr_disabled
    b.bit(bounce);       // bounce
    b.bit(false);        // bounced
    b.addressNone();     // src
    b.address(dest);     // dest (addr_std)
    b.varUint16(static_cast<uint64_t>(amount_nano));  // grams
    b.bit(false);        // extra currencies: empty dict
    b.varUint16(0);      // ihr_fee / extra_flags
    b.varUint16(0);      // fwd_fee
    b.uint(0, 64);       // created_lt
    b.uint(0, 32);       // created_at
    b.bit(false);        // init: absent
    if (b.bitCount() + 1 + body.bitCount() <= 1023) {
        b.bit(false);  // body: inline
        b.bits(body.bytes().data(), body.bitCount());
        // An inline cell is the remainder of the slice, so the body's
        // references become this cell's references, in order.
        for (int i = 0; i < body.refCount(); ++i) {
            b.ref(body.ref(i));
        }
    } else {
        b.bit(true);  // body: ref
        b.ref(body);
    }
    return b.build();
}

// External message cell: 512-bit signature placeholder + wallet_id +
// valid_until + seqno + op 0, then per message: send mode 8 + ref.
std::optional<Cell> BuildExternalMessage(
    int32_t wallet_id, int32_t valid_until, int32_t seqno,
    const std::vector<Cell> &messages) {
    if (messages.empty() || messages.size() > 4) {
        return std::nullopt;
    }
    CellBuilder b;
    const uint8_t zeroSig[64] = {};
    b.bytes(zeroSig, sizeof zeroSig);
    b.uint(static_cast<uint32_t>(wallet_id), 32);
    b.uint(static_cast<uint32_t>(valid_until), 32);
    b.uint(static_cast<uint32_t>(seqno), 32);
    b.uint(0, 8);  // op: simple send
    for (const auto &message : messages) {
        b.uint(kSendMode, 8);
        b.ref(message);
    }
    return b.build();
}

// Rebuilds the parsed tree as Cell objects, bottom-up (cells are
// topologically ordered, so refs point at later indices). When
// stripRootBits > 0 the first stripRootBits bits of the root cell are
// dropped (signablePayload). When patchRoot is set, the root cell's
// first 512 bits are replaced by its bytes (embedSignature).
std::optional<std::vector<Cell>> RebuildTree(
    const BocTree &tree, int stripRootBits,
    const std::vector<uint8_t> *patchRoot) {
    const int count = static_cast<int>(tree.cells.size());
    std::vector<std::optional<Cell>> built(static_cast<size_t>(count));
    for (int i = count - 1; i >= 0; --i) {
        const BocCell &src = tree.cells[static_cast<size_t>(i)];
        CellBuilder b;
        int from = 0;
        int bits = src.bits;
        if (i == tree.root) {
            if (stripRootBits > 0) {
                if (bits < stripRootBits) {
                    return std::nullopt;
                }
                from = stripRootBits;
                bits -= stripRootBits;
            } else if (patchRoot != nullptr) {
                if (bits < 512 || patchRoot->size() != 64) {
                    return std::nullopt;
                }
                b.bits(patchRoot->data(), 512);
                from = 512;
                bits -= 512;
            }
        }
        b.bits(src.data.data(), from, bits);
        for (int refIndex : src.refs) {
            if (refIndex < 0 || refIndex >= count ||
                !built[static_cast<size_t>(refIndex)]) {
                return std::nullopt;
            }
            b.ref(*built[static_cast<size_t>(refIndex)]);
        }
        built[static_cast<size_t>(i)] = b.build();
        if (!built[static_cast<size_t>(i)]) {
            return std::nullopt;
        }
    }
    std::vector<Cell> out;
    out.reserve(static_cast<size_t>(count));
    for (auto &cell : built) {
        out.push_back(std::move(*cell));
    }
    return out;
}

}  // namespace

std::optional<std::vector<uint8_t>> serializeBoc(const Cell &root) {
    // Post-order DFS (dedup by hash), then reverse: the root comes
    // first and every reference points at a later cell, as the parser
    // requires.
    std::vector<const Cell *> post;
    std::map<std::array<uint8_t, 32>, bool> seen;
    const std::function<bool(const Cell &)> visit =
        [&](const Cell &cell) -> bool {
        if (seen.count(cell.hash()) != 0) {
            return true;
        }
        seen[cell.hash()] = true;
        for (int i = 0; i < cell.refCount(); ++i) {
            if (!visit(cell.ref(i))) {
                return false;
            }
        }
        post.push_back(&cell);
        return true;
    };
    if (!visit(root)) {
        return std::nullopt;
    }
    std::vector<const Cell *> order(post.rbegin(), post.rend());
    const int cellsNum = static_cast<int>(order.size());
    if (cellsNum < 1 || cellsNum > kMaxCells) {
        return std::nullopt;
    }
    std::map<std::array<uint8_t, 32>, int> index;
    for (int i = 0; i < cellsNum; ++i) {
        index[order[static_cast<size_t>(i)]->hash()] = i;
    }
    const int refSize = std::max(1, ByteLen(static_cast<uint64_t>(cellsNum)));
    if (refSize > 4) {
        return std::nullopt;
    }
    std::vector<int> cellSize(static_cast<size_t>(cellsNum));
    uint64_t totalCellSize = 0;
    for (int i = 0; i < cellsNum; ++i) {
        const Cell &cell = *order[static_cast<size_t>(i)];
        cellSize[static_cast<size_t>(i)] =
            2 + (cell.bitCount() + 7) / 8 + cell.refCount() * refSize;
        totalCellSize += static_cast<uint64_t>(
            cellSize[static_cast<size_t>(i)]);
    }
    const int offBytes = std::max(1, ByteLen(totalCellSize));
    if (offBytes > 8) {
        return std::nullopt;
    }
    std::vector<uint64_t> offsets(static_cast<size_t>(cellsNum));
    uint64_t running = 0;
    for (int i = 0; i < cellsNum; ++i) {
        offsets[static_cast<size_t>(i)] = running;
        running += static_cast<uint64_t>(cellSize[static_cast<size_t>(i)]);
    }

    std::vector<uint8_t> out;
    PutBe(out, kBocMagic, 4);
    out.push_back(static_cast<uint8_t>(0x80 | 0x40 | refSize));
    out.push_back(static_cast<uint8_t>(offBytes));
    PutBe(out, static_cast<uint64_t>(cellsNum), refSize);
    PutBe(out, 1, refSize);  // roots
    PutBe(out, 0, refSize);  // absent
    PutBe(out, totalCellSize, offBytes);
    PutBe(out, 0, refSize);  // root id
    for (int i = 0; i < cellsNum; ++i) {
        PutBe(out, offsets[static_cast<size_t>(i)], offBytes);
    }
    for (int i = 0; i < cellsNum; ++i) {
        const Cell &cell = *order[static_cast<size_t>(i)];
        out.push_back(static_cast<uint8_t>(cell.refCount()));  // d1
        const int full = cell.bitCount() / 8;
        const int ceilBytes = (cell.bitCount() + 7) / 8;
        out.push_back(static_cast<uint8_t>(full + ceilBytes));  // d2
        const std::vector<uint8_t> data = cell.dataBytes();
        out.insert(out.end(), data.begin(), data.end());
        for (int r = 0; r < cell.refCount(); ++r) {
            PutBe(out,
                  static_cast<uint64_t>(
                      index[cell.ref(r).hash()]),
                  refSize);
        }
    }
    const uint32_t crc = Crc32c(out, static_cast<int>(out.size()));
    for (int i = 0; i < 4; ++i) {
        out.push_back(static_cast<uint8_t>((crc >> (8 * i)) & 0xFF));
    }
    if (out.size() > static_cast<size_t>(kMaxBytes)) {
        return std::nullopt;
    }
    return out;
}

std::string serializeBocBase64(const Cell &root) {
    const auto bytes = serializeBoc(root);
    if (!bytes) {
        return std::string();
    }
    return Base64Encode(*bytes);
}

std::optional<Cell> buildCommentBody(const std::string &text) {
    if (text.empty()) {
        CellBuilder b;
        b.uint(0, 32);
        return b.build();
    }
    std::vector<std::pair<size_t, size_t>> chunks;
    const size_t first =
        std::min(static_cast<size_t>(kCommentFirstChunk), text.size());
    chunks.emplace_back(0, first);
    size_t off = first;
    while (off < text.size()) {
        const size_t len = std::min(
            static_cast<size_t>(kCommentNextChunk), text.size() - off);
        chunks.emplace_back(off, len);
        off += len;
    }
    if (chunks.size() > static_cast<size_t>(kMaxCells)) {
        return std::nullopt;
    }
    std::optional<Cell> next;
    for (size_t i = chunks.size(); i-- > 0;) {
        CellBuilder b;
        if (i == 0) {
            b.uint(0, 32);  // comment opcode
        }
        b.bytes(
            reinterpret_cast<const uint8_t *>(text.data()) +
                chunks[i].first,
            chunks[i].second);
        if (next) {
            b.ref(*next);
        }
        next = b.build();
        if (!next) {
            return std::nullopt;
        }
    }
    return next;
}

std::string buildUnsignedTransferBoc(const TransferParams &params) {
    if (params.amount_nano < kMinTransferNano) {
        return std::string();
    }
    const auto dest = ParseTonAddress(params.destination);
    if (!dest) {
        return std::string();
    }
    const auto body = buildCommentBody(params.comment);
    if (!body) {
        return std::string();
    }
    const auto internal = BuildInternalMessage(
        *dest, params.amount_nano, params.bounce, *body);
    if (!internal) {
        return std::string();
    }
    const auto external = BuildExternalMessage(
        params.wallet_id, params.valid_until, params.seqno, {*internal});
    if (!external) {
        return std::string();
    }
    return serializeBocBase64(*external);
}

std::optional<Cell> buildNftTransferBody(
    const NftTransferBodyParams &params) {
    const auto owner = ParseTonAddress(params.new_owner);
    if (!owner) {
        return std::nullopt;
    }
    std::optional<TonAddress> response;
    if (!params.response_address.empty()) {
        response = ParseTonAddress(params.response_address);
        if (!response) {
            return std::nullopt;
        }
    }
    if (params.forward_amount_nano < 0) {
        return std::nullopt;
    }
    CellBuilder b;
    b.uint(kNftTransferOpcode, 32);
    b.uint(params.query_id, 64);
    b.address(*owner);
    if (response) {
        b.address(*response);
    } else {
        b.addressNone();
    }
    b.bit(false);  // custom_payload: absent
    b.varUint16(static_cast<uint64_t>(params.forward_amount_nano));
    if (params.forward_comment.empty()) {
        b.bit(false);  // forward_payload: empty inline cell
    } else {
        const auto comment = buildCommentBody(params.forward_comment);
        if (!comment) {
            return std::nullopt;
        }
        b.bit(true);  // forward_payload: ref
        b.ref(*comment);
    }
    return b.build();
}

std::string buildNftTransferBoc(const NftTransferParams &params) {
    const auto nft = ParseTonAddress(params.nft_address);
    if (!nft) {
        return std::string();
    }
    const auto body = buildNftTransferBody(params.body);
    if (!body) {
        return std::string();
    }
    const auto internal = BuildInternalMessage(
        *nft, params.amount_nano, params.bounce, *body);
    if (!internal) {
        return std::string();
    }
    const auto external = BuildExternalMessage(
        params.wallet_id, params.valid_until, params.seqno, {*internal});
    if (!external) {
        return std::string();
    }
    return serializeBocBase64(*external);
}

std::string buildGiftTransferBoc(const GiftTransferParams &params) {
    NftTransferParams nft;
    nft.nft_address = params.gift_address;
    nft.amount_nano = params.amount_nano;
    nft.body.new_owner = params.new_owner;
    nft.body.response_address = std::string();
    nft.body.forward_amount_nano = params.forward_amount_nano;
    nft.body.forward_comment = params.message;
    nft.body.query_id = 0;
    nft.seqno = params.seqno;
    nft.valid_until = params.valid_until;
    nft.wallet_id = params.wallet_id;
    nft.bounce = params.bounce;
    return buildNftTransferBoc(nft);
}

std::vector<uint8_t> signablePayload(const std::string &bocBase64) {
    const auto tree = ParseBocTree(bocBase64);
    if (!tree || tree->cells.empty()) {
        return std::vector<uint8_t>();
    }
    // The signed data is the hash of the unsigned body cell: the root
    // with its leading 512-bit signature field removed (verified rule,
    // see boc_build.h).
    const auto cells = RebuildTree(*tree, 512, nullptr);
    if (!cells) {
        return std::vector<uint8_t>();
    }
    const Cell &body = (*cells)[static_cast<size_t>(tree->root)];
    return std::vector<uint8_t>(body.hash().begin(), body.hash().end());
}

std::string embedSignature(
    const std::string &bocBase64,
    const std::vector<uint8_t> &signature64) {
    if (signature64.size() != 64) {
        return std::string();
    }
    const auto tree = ParseBocTree(bocBase64);
    if (!tree || tree->cells.empty()) {
        return std::string();
    }
    const auto cells = RebuildTree(*tree, 0, &signature64);
    if (!cells) {
        return std::string();
    }
    return serializeBocBase64(
        (*cells)[static_cast<size_t>(tree->root)]);
}

}  // namespace telim::wallet
