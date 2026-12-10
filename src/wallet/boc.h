// Telim wallet — BOC (bag of cells) parsing.
//
// Fresh implementation of the behaviour described in the tdesktop review
// note (gram.md §3.1), written from the note plus the reference parser's
// documented layout. No tdesktop code is copied.
//
// The parser is intentionally minimal: it is NOT a general TON cell/BOC
// library. There is no cell builder, no serialiser, no hashing and no
// signature verification here. It exists to do exactly three things:
//   * break the signature of a key-rotation message before a fee quote,
//   * extract a zero-opcode text comment from a message BOC,
//   * read the new owner out of an NFT-transfer message BOC.
// Building BOCs for sends lives in the external signing engine, which is
// out of scope for this module.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telim::wallet {

// Shared helpers, also used by the BOC builder (boc_build.cpp):
// strict standard padded base64, and CRC-32C (Castagnoli, reflected
// polynomial 0x82F63B78; the BOC checksum is stored little-endian).
[[nodiscard]] bool Base64Decode(const std::string &in,
                                std::vector<uint8_t> &out);
[[nodiscard]] std::string Base64Encode(
    const std::vector<uint8_t> &in);
[[nodiscard]] uint32_t Crc32c(const std::vector<uint8_t> &data,
                              int size);

// One parsed BOC cell: raw data bytes (ceil(bits/8), including the
// completion-tag byte when the bit count is not a multiple of 8),
// the usable bit count, and the indices of its references into
// BocTree::cells.
struct BocCell {
    std::vector<uint8_t> data;
    int bits = 0;
    std::vector<int> refs;
};

// A strictly validated BOC as a cell tree: cells in topological
// order (root first, every reference points at a later cell).
struct BocTree {
    std::vector<BocCell> cells;
    int root = 0;
};

// Parses a standard padded base64 BOC into its cell tree. Nullopt on
// any malformed input (bad base64, bad magic, bad flags, >64 cells,
// >64 KiB, bad CRC when present, bad root, non-topological refs,
// unusable bit counts). The builder uses this to implement the
// signing seam without duplicating the parser.
[[nodiscard]] std::optional<BocTree> ParseBocTree(
    const std::string &bocBase64);

// Replaces the 64-byte request signature of a Wallet rev00 key-rotation
// message with random bytes and keeps every other bit. The emulator is
// asked to skip signature checks, so the fee it reports stays the fee of
// the real rotation, while the message that leaves the device is one the
// contract can never execute: a fee quote must never be a rotation
// anybody could broadcast.
//
// Both argument and result are standard padded base64, the form the
// engine serialises a BOC in. An empty result means the message was not
// the single signed rotation request this expects (exactly one cell
// shaped like a 64-byte signature + external/internal opcode + wallet id
// + expiration + sequence number + new public key, with the key's
// ownership proof in its single reference), and the caller must then
// send nothing at all.
[[nodiscard]] std::string BreakRotationSignature(
    const std::string &bocBase64);

// A zero-opcode text comment, for display only. Returns nullopt when the
// BOC carries no such comment (wrong opcode, non-UTF-8 payload, a
// multi-reference or cyclic cell chain, or a malformed BOC).
[[nodiscard]] std::optional<std::string> TextCommentFromBoc(
    const std::string &bocBase64);

// The new-owner address of an NFT-transfer message BOC (opcode
// 0x5FCC3D14, owner field laid out as 32 + 64 + 2 + 1 + 8 + 256 bits),
// as a canonical raw address `workchain:64-hex`. Returns nullopt when
// the BOC is not such a transfer (wrong opcode, truncated owner, anycast
// address, bad checksum, or a malformed/strictly-invalid BOC).
[[nodiscard]] std::optional<std::string> NftTransferNewOwner(
    const std::string &bocBase64);

}  // namespace telim::wallet
