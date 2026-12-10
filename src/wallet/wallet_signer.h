// Telim wallet — WalletSigner: the ISigner adapter for the signing
// engine (wallet.h seam).
//
// Thin adapter only: it owns loaded SignerKeys, asks the BOC builder
// (Worker A: src/wallet/boc_build.h) for the signable payload of a
// BOC and for the signed BOC with the signature embedded, and signs
// the payload with the loaded keys.
//
// NOT wired into the telim target in this worktree: boc_build.h does
// not exist here yet. CMake wires wallet_signer.cpp in automatically
// once src/wallet/boc_build.h exists (conditional in CMakeLists.txt),
// so the merged build proves the seam. Do not stub the seam.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "wallet/signer.h"
#include "wallet/wallet.h"

namespace telim::wallet {

// An ISigner backed by loaded SignerKeys. Refuses (RefusedNoEngine)
// when no keys are loaded — including when the phrase was the demo
// phrase, which loadSignerKeys refuses before any key exists.
class WalletSigner : public ISigner {
public:
    explicit WalletSigner(SignerKeys keys) : keys_(std::move(keys)) {}

    [[nodiscard]] bool loaded() const { return keys_.loaded(); }
    [[nodiscard]] const WalletAddress &address() const {
        return keys_.address();
    }

    SignResult sign(const std::string &bocBase64,
                    std::string &outSigned) override;

private:
    SignerKeys keys_;
};

}  // namespace telim::wallet
