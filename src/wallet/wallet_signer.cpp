// Telim wallet — WalletSigner: the ISigner adapter. See
// wallet_signer.h. The BOC seam (signablePayload / embedSignature)
// is Worker A's src/wallet/boc_build.h; this file calls it, never
// reimplements it.

#include "wallet/wallet_signer.h"

#include "wallet/boc_build.h"

namespace telim::wallet {

SignResult WalletSigner::sign(const std::string &bocBase64,
                              std::string &outSigned) {
    if (!keys_.loaded()) return SignResult::RefusedNoEngine;
    const std::vector<uint8_t> payload = signablePayload(bocBase64);
    if (payload.empty()) return SignResult::Invalid;
    const std::vector<uint8_t> signature = keys_.sign(
        payload.data(), payload.size());
    if (signature.size() != 64) return SignResult::Invalid;
    outSigned = embedSignature(bocBase64, signature);
    if (outSigned.empty()) return SignResult::Invalid;
    return SignResult::Ok;
}

}  // namespace telim::wallet
