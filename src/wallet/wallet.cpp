// Telim wallet — wallet session model + signing interface. See wallet.h.

#include "wallet/wallet.h"

#include <cmath>
#include <cstdio>

namespace telim::wallet {
namespace {

// CRC-16/XMODEM (poly 0x1021, init 0x0000, no reflection, no xor-out),
// the checksum of a TON user-friendly address, computed over the first
// 34 decoded bytes and stored big-endian in the last two.
uint16_t TonCrc16(const uint8_t *data, size_t size) {
    uint16_t crc = 0;
    for (size_t i = 0; i < size; ++i) {
        crc ^= static_cast<uint16_t>(data[i]) << 8;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? static_cast<uint16_t>((crc << 1) ^ 0x1021)
                                 : static_cast<uint16_t>(crc << 1);
        }
    }
    return crc;
}

bool Base64UrlDecode(const std::string &in, std::vector<uint8_t> &out) {
    if (in.size() % 4 != 0) {
        return false;
    }
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };
    out.clear();
    for (size_t i = 0; i < in.size(); i += 4) {
        int v[4];
        for (int j = 0; j < 4; ++j) {
            v[j] = value(in[i + static_cast<size_t>(j)]);
            if (v[j] < 0) {
                return false;
            }
        }
        out.push_back(
            static_cast<uint8_t>((v[0] << 2) | (v[1] >> 4)));
        out.push_back(
            static_cast<uint8_t>(((v[1] & 0x0F) << 4) | (v[2] >> 2)));
        out.push_back(
            static_cast<uint8_t>(((v[2] & 0x03) << 6) | v[3]));
    }
    return true;
}

bool IsHexChar(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

}  // namespace

std::string formatTon(int64_t nano) {
    const bool negative = nano < 0;
    // Magnitude without overflow on INT64_MIN.
    const uint64_t magnitude =
        negative ? static_cast<uint64_t>(-(nano + 1)) + 1
                 : static_cast<uint64_t>(nano);
    const uint64_t whole = magnitude / 1000000000ULL;
    const uint64_t frac = magnitude % 1000000000ULL;
    std::string out = negative ? "-" : "";
    out += std::to_string(whole);
    if (frac != 0) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%09llu",
                      static_cast<unsigned long long>(frac));
        std::string fraction = buf;
        while (!fraction.empty() && fraction.back() == '0') {
            fraction.pop_back();
        }
        out += '.';
        out += fraction;
    }
    out += " TON";
    return out;
}

std::string formatFiat(int64_t nano, double rate, const std::string &code) {
    if (!std::isfinite(rate) || rate <= 0.) {
        return std::string();
    }
    const double value =
        static_cast<double>(nano) / 1000000000.0 * rate;
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.2f", value);
    return std::string(buf) + ' ' + code;
}

bool isValidTonAddress(const std::string &address) {
    // Raw form: workchain:64-hex.
    const size_t colon = address.find(':');
    if (colon != std::string::npos && address.find(':', colon + 1) ==
                                          std::string::npos) {
        const std::string workchain = address.substr(0, colon);
        const std::string hash = address.substr(colon + 1);
        if ((workchain == "-1" || workchain == "0") &&
            hash.size() == 64) {
            for (char c : hash) {
                if (!IsHexChar(c)) {
                    return false;
                }
            }
            return true;
        }
        return false;
    }
    if (colon != std::string::npos) {
        return false;
    }
    // User-friendly form: 48 base64url characters decoding to 36 bytes:
    // flags, workchain, 32-byte hash, 2-byte CRC-16.
    if (address.size() != 48) {
        return false;
    }
    std::vector<uint8_t> decoded;
    if (!Base64UrlDecode(address, decoded) || decoded.size() != 36) {
        return false;
    }
    const uint8_t flags = decoded[0];
    const uint8_t workchain = decoded[1];
    if (flags != 0x11 && flags != 0x51 && flags != 0x91 &&
        flags != 0xD1) {
        return false;
    }
    if (workchain != 0x00 && workchain != 0xFF) {
        return false;
    }
    const uint16_t stored =
        static_cast<uint16_t>((decoded[34] << 8) | decoded[35]);
    return TonCrc16(decoded.data(), 34) == stored;
}

SignResult StubSigner::sign(const std::string &, std::string &outSigned) {
    outSigned.clear();
    return SignResult::RefusedNoEngine;
}

std::string StubSigner::reason() const {
    return "no signing engine configured "
           "(external wallet engine not linked)";
}

bool GaslessTerms::eligible(int64_t amountNano) const {
    return amountNano >= minimumNano && remainingFreeTransfers > 0;
}

WalletState mockWalletState() {
    WalletState state;
    state.presence = Presence::Ready;
    state.mode = DeviceMode::Full;
    // Synthetic addresses only: 64-hex with a small trailing digit.
    state.address =
        "0:0000000000000000000000000000000000000000000000000000000000000001";
    state.balanceNano = 12345000000LL;  // 12.345 TON
    state.currency = "USD";
    state.fiatRate = 5.42;
    state.history = {
        TxItem{
            .id = "mock-tx-1",
            .incoming = true,
            .amountNano = 5000000000LL,
            .feeNano = 12000000LL,
            .date = "2026-12-09 10:15",
            .comment = "Mock incoming transfer",
            .address =
                "0:000000000000000000000000000000000000000000000000000000"
                "0000000002",
            .status = "Success",
            .isCollectible = false,
            .giftName = "",
        },
        TxItem{
            .id = "mock-tx-2",
            .incoming = false,
            .amountNano = 1000000000LL,
            .feeNano = 8000000LL,
            .date = "2026-12-08 18:40",
            .comment = "Mock coffee payment",
            .address =
                "0:000000000000000000000000000000000000000000000000000000"
                "0000000003",
            .status = "Success",
            .isCollectible = false,
            .giftName = "",
        },
        TxItem{
            .id = "mock-tx-3",
            .incoming = true,
            .amountNano = 250000000LL,
            .feeNano = 5000000LL,
            .date = "2026-12-07 09:02",
            .comment = "",
            .address =
                "0:000000000000000000000000000000000000000000000000000000"
                "0000000004",
            .status = "Success",
            .isCollectible = true,
            .giftName = "Mock Plush Pepe",
        },
    };
    state.collectibles = {
        Collectible{
            .name = "Mock Plush Pepe",
            .kind = "TelegramGift",
            .address =
                "0:000000000000000000000000000000000000000000000000000000"
                "00000000aa",
            .onSale = false,
        },
        Collectible{
            .name = "Mock +1 555 0100",
            .kind = "TelegramNumber",
            .address =
                "0:000000000000000000000000000000000000000000000000000000"
                "00000000bb",
            .onSale = true,
        },
    };
    return state;
}

}  // namespace telim::wallet
