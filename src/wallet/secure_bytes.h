// Telim wallet — SecureBytes: a move-only byte buffer for key material.
//
// The buffer is wiped with OPENSSL_cleanse when it is destroyed, moved
// from, or explicitly wiped. Same pattern as the reference vault's
// SecureBytes (wallet.md §4, "Keys, vault, custody"): the wrapping key
// is wiped with OPENSSL_cleanse on clear/destroy/move. Fresh code.
//
// Rules for key material in this module:
//   * Seeds and private keys live only in SecureBytes, never in a plain
//     std::string or std::vector that could be copied or left behind.
//   * Never write key material to disk, never log or print it.
//   * A SecureBytes is move-only: keys cannot be copied by accident.

#pragma once

#include <openssl/crypto.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace telim::wallet {

class SecureBytes {
public:
    SecureBytes() = default;

    explicit SecureBytes(size_t size) : size_(size) {
        if (size_ > 0) {
            data_ = std::unique_ptr<uint8_t[]>(new uint8_t[size_]);
            std::memset(data_.get(), 0, size_);
        }
    }

    SecureBytes(const uint8_t *data, size_t size) : SecureBytes(size) {
        if (data != nullptr && size_ > 0) {
            std::memcpy(data_.get(), data, size_);
        }
    }

    ~SecureBytes() { wipe(); }

    // Move-only: key material must never be duplicated.
    SecureBytes(const SecureBytes &) = delete;
    SecureBytes &operator=(const SecureBytes &) = delete;

    SecureBytes(SecureBytes &&other) noexcept
        : data_(std::move(other.data_)), size_(other.size_) {
        other.size_ = 0;
    }

    SecureBytes &operator=(SecureBytes &&other) noexcept {
        if (this != &other) {
            wipe();
            data_ = std::move(other.data_);
            size_ = other.size_;
            other.size_ = 0;
        }
        return *this;
    }

    // Wipes the bytes in place. The allocation is kept (zeroed) so a
    // test hook can still observe the wiped buffer; size() is 0 and
    // the buffer is freed by the destructor. After wipe() the buffer
    // holds only zeros.
    void wipe() {
        if (data_ && size_ > 0) {
            OPENSSL_cleanse(data_.get(), size_);
        }
        size_ = 0;
    }

    [[nodiscard]] bool empty() const { return size_ == 0; }
    [[nodiscard]] size_t size() const { return size_; }
    [[nodiscard]] uint8_t *data() { return data_.get(); }
    [[nodiscard]] const uint8_t *data() const { return data_.get(); }
    [[nodiscard]] uint8_t &operator[](size_t i) { return data_[i]; }
    [[nodiscard]] uint8_t operator[](size_t i) const { return data_[i]; }

private:
    std::unique_ptr<uint8_t[]> data_;
    size_t size_ = 0;
};

}  // namespace telim::wallet
