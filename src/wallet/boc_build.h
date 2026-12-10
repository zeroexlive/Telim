// Telim wallet — send-side BOC builder: transfer / NFT / gift messages.
//
// Fresh code, written from the public TON specifications. No tdesktop
// code is copied. Nothing here broadcasts anything: these functions
// only build unsigned message BOCs. Signing (Worker B) and sending via
// TDLib sendTonWalletTransaction (Worker C) are separate steps.
//
// Contract and layouts, verified against primary public sources
// (2026-12-10):
//   * Wallet contract v4R2 — ton-blockchain/wallet-contract,
//     wallet-v4-code.fc (commit 4111fd9): external message = signature
//     512 + wallet_id 32 + valid_until 32 + seqno 32 + op 8, then per
//     message: send mode 8 + message ref. Simple send is op 0.
//     Default wallet_id 698983191 and code hash
//     feb5ff6820e2ff0d9483e7e0d62c817d846789fb4ae580c878866d959dabd5c0
//     per the docs.ton.org Wallet V4 page.
//   * Internal message — docs.ton.org "Internal messages" /
//     "Sending messages": int_msg_info$0 (tag 0, ihr_disabled 1,
//     bounce, bounced 0, src addr_none), dest addr_std, value
//     CurrencyCollection (grams VarUInteger 16 + empty extra dict),
//     ihr_fee/fwd_fee VarUInteger 16 (zero), created_lt 64 zero,
//     created_at 32 zero, init absent (0), body inline (0) or ref (1).
//   * Comment body — opcode 0 (32 bits) + UTF-8 text, snake-chained
//     through single refs for long text (same shape the existing
//     TextCommentFromBoc reads).
//   * NFT transfer — opcode 0x5FCC3D14 (TEP-62): query_id 64 +
//     new_owner MsgAddress + response_destination MsgAddress +
//     custom_payload Maybe ^Cell (absent) + forward_amount Coins +
//     forward_payload Either Cell ^Cell.
//   * BOC serialisation — ton-core src/boc/cell/serialization.ts:
//     no depth bytes in cell data for ordinary cells (depths appear
//     only when a cell stores its hashes, which these never do);
//     header magic, flags (has_idx, has_crc32c), ref-size and
//     offset-size bytes, single root (id 0), index of cumulative cell
//     offsets, cell data, CRC-32C little-endian. The docs.ton.org BOC
//     worked example shows per-cell depth bytes; that does not match
//     ton-core's serialiser and is not emitted here.
//
// Signing seam — VERIFIED, not guessed:
//   signablePayload returns the SHA-256 hash of the unsigned body cell:
//   the root cell with its leading 512-bit signature field removed,
//   keeping the remaining bits and all references. Source: the v4R2
//   contract checks check_signature(slice_hash(in_msg), signature,
//   public_key) where in_msg is the slice after the 512-bit signature
//   was loaded (wallet-v4-code.fc line 143), and ton-core's wallet
//   flow signs the hash of the finalised signing message and prepends
//   the 64-byte Ed25519 signature to it. embedSignature patches the
//   512-bit field with a 64-byte signature and re-serialises the same
//   cell tree, so the payload hash is unchanged by embedding.
//
// Failure model: builders return an empty string / nullopt on invalid
// input (bad address, negative amount, amount below the 0.1 TON wallet
// minimum for plain transfers, oversize payload). No exceptions.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "wallet/cell.h"

namespace telim::wallet {

// Serialises a cell tree as a standard BOC: single root, with index
// and CRC-32C. Nullopt when the tree exceeds the parser limits
// (64 cells / 64 KiB total).
[[nodiscard]] std::optional<std::vector<uint8_t>> serializeBoc(
    const Cell &root);
// serializeBoc as standard padded base64. Empty string on failure.
[[nodiscard]] std::string serializeBocBase64(const Cell &root);

// A text-comment body cell (opcode 0 + UTF-8 text), snake-chained
// through single refs when the text does not fit one cell. The first
// cell holds the opcode + up to 123 text bytes; continuation cells
// hold up to 127 bytes each. Nullopt when the chain would exceed 64
// cells. TextCommentFromBoc recovers the text from the serialised
// single-root BOC of the returned cell.
[[nodiscard]] std::optional<Cell> buildCommentBody(
    const std::string &text);

// Parameters for a plain TON transfer (v4R2 simple send, op 0).
struct TransferParams {
    // Destination address: raw "workchain:64-hex" or friendly base64url.
    std::string destination;
    // Amount in nano-TON. Must be >= kMinTransferNano (0.1 TON).
    int64_t amount_nano = 0;
    // UTF-8 comment text. Empty builds an opcode-0-only body.
    std::string comment;
    int32_t seqno = 0;
    // Unix time after which the contract rejects the message.
    // Callers must pass a future timestamp.
    int32_t valid_until = 0;
    // v4R2 default wallet_id.
    int32_t wallet_id = 698983191;
    bool bounce = true;
};

// Builds the UNSIGNED external transfer message BOC (standard padded
// base64): root = signature placeholder (512 zero bits) + wallet_id +
// valid_until + seqno + op 0 + send mode 3, with one reference to the
// internal message. Empty string on invalid input. The result is ready
// for signablePayload() + embedSignature(); it must never be broadcast
// unsigned.
[[nodiscard]] std::string buildUnsignedTransferBoc(
    const TransferParams &params);

// Body of an NFT transfer (TEP-62), as a single cell.
struct NftTransferBodyParams {
    // New owner: raw "workchain:64-hex" or friendly base64url.
    std::string new_owner;
    // Where excess gas returns; empty means addr_none.
    std::string response_address;
    // Nano-TON forwarded to the new owner with the transfer.
    int64_t forward_amount_nano = 0;
    // Optional text delivered in forward_payload (as a comment cell
    // ref); empty means an empty inline forward payload.
    std::string forward_comment;
    uint64_t query_id = 0;
};

// Builds the NFT-transfer body cell. NftTransferNewOwner recovers the
// new owner from the serialised single-root BOC of the returned cell.
[[nodiscard]] std::optional<Cell> buildNftTransferBody(
    const NftTransferBodyParams &params);

// Parameters for a complete NFT transfer: an external message whose
// internal message goes to the NFT item contract.
struct NftTransferParams {
    // The NFT item contract address (raw or friendly).
    std::string nft_address;
    // Total nano-TON attached to the internal message (must cover the
    // forward amount plus the item contract's gas).
    int64_t amount_nano = 0;
    NftTransferBodyParams body;
    int32_t seqno = 0;
    int32_t valid_until = 0;
    int32_t wallet_id = 698983191;
    bool bounce = true;
};

// Builds the UNSIGNED external message BOC for an NFT transfer
// (same shape as buildUnsignedTransferBoc, internal message to the
// NFT item). Empty string on invalid input.
[[nodiscard]] std::string buildNftTransferBoc(
    const NftTransferParams &params);

// Parameters for a gift transfer. Telegram gifts are NFTs on TON, so
// a gift transfer is an NFT transfer of the gift item, with the gift
// text delivered in forward_payload.
struct GiftTransferParams {
    // The gift NFT item contract address (raw or friendly).
    std::string gift_address;
    // Recipient of the gift (raw or friendly).
    std::string new_owner;
    // Total nano-TON attached to the internal message.
    int64_t amount_nano = 0;
    // Nano-TON forwarded to the recipient with the gift.
    int64_t forward_amount_nano = 0;
    // Gift text, delivered in forward_payload.
    std::string message;
    int32_t seqno = 0;
    int32_t valid_until = 0;
    int32_t wallet_id = 698983191;
    bool bounce = true;
};

// Builds the UNSIGNED external message BOC for a gift transfer.
// Empty string on invalid input.
[[nodiscard]] std::string buildGiftTransferBoc(
    const GiftTransferParams &params);

// --- Signing seam (Workers B and C code against these; keep stable) ---

// The EXACT bytes the wallet signs for an unsigned transfer BOC: the
// SHA-256 hash (32 bytes) of the unsigned body cell — the root cell
// with its leading 512-bit signature field removed. See the header
// comment above for the verified rule. Empty on malformed input
// (bad base64/BOC, root shorter than 512 bits).
[[nodiscard]] std::vector<uint8_t> signablePayload(
    const std::string &bocBase64);

// Patches the 512-bit signature field of an unsigned transfer BOC
// with a 64-byte Ed25519 signature and returns the signed BOC
// (standard padded base64, with index + CRC-32C). The cell tree is
// re-serialised, so the layout may differ from the input while the
// cells stay identical. Empty on malformed input or when the
// signature is not exactly 64 bytes.
[[nodiscard]] std::string embedSignature(
    const std::string &bocBase64,
    const std::vector<uint8_t> &signature64);

}  // namespace telim::wallet
