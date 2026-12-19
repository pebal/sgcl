//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/detail/sevenzip_aes.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::detail {
    constinit std::atomic<long> sevenzip_aes::cbc_live{0};

    namespace sevenzip_aes {
#if defined(SGCL_COMPRESS_7ZAES_FUZZ)
        // the fuzzer's library (tests/compress/fuzz/sevenzip_aes_fuzz.cpp)
        SGCL_API constinit const uint32_t MaxRounds = 10;
        SGCL_API constinit const uint32_t WriteRounds = 6;
        SGCL_API constinit const uint64_t MaxTotalRounds = uint64_t(1) << 12;
#else
        SGCL_API constinit const uint32_t MaxRounds = 24;
        SGCL_API constinit const uint32_t WriteRounds = 19;
        SGCL_API constinit const uint64_t MaxTotalRounds = uint64_t(1) << 26;
#endif

        bool parse(span<const uint8_t> p, Props& out) noexcept {
            out = Props();
            if (p.empty()) {
                return false;
            }
            uint8_t b0 = p[0];
            out.k = b0 & 0x3F;
            if ((b0 & 0xC0) == 0) {
                return p.size() == 1;
            }
            if (p.size() < 2) {
                return false;
            }
            uint8_t b1 = p[1];
            size_t salt = ((b0 >> 7) & 1) + (b1 >> 4);
            size_t iv = ((b0 >> 6) & 1) + (b1 & 0x0F);
            if (p.size() != 2 + salt + iv) {
                return false;
            }
            out.salt_size = salt;
            sgcl::detail::copy_bytes(out.salt, p.data() + 2, salt);
            sgcl::detail::copy_bytes(out.iv, p.data() + 2 + salt, iv);
            return true;
        }

        std::vector<uint8_t> props(uint32_t k, const uint8_t* salt, const uint8_t* iv) noexcept {
            std::vector<uint8_t> p;
            p.push_back(uint8_t(k | 0x80 | 0x40));
            p.push_back(uint8_t((15 << 4) | 15));
            p.insert(p.end(), salt, salt + 16);
            p.insert(p.end(), iv, iv + 16);
            return p;
        }

        Password::Password(std::string_view utf8) noexcept {
            // The room for the whole password at once: a UTF-8 byte is
            // at most two bytes of UTF-16 (four bytes of UTF-8 are a
            // surrogate pair, four), so the vector never grows, and no
            // block holding a part of the password is let go unwiped
            // (_unit wipes one if it ever had to grow)
            _bytes.reserve(2 * utf8.size());
            // UTF-8 to UTF-16LE; bytes that are not UTF-8 go in as they are (as 7-Zip's locale would)
            for (size_t i = 0; i < utf8.size();) {
                uint8_t c = uint8_t(utf8[i]);
                uint32_t cp = c;
                size_t len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
                if (len > 1 && i + len <= utf8.size()) {
                    cp = c & (0x7F >> len);
                    for (size_t k = 1; k < len; ++k) {
                        cp = (cp << 6) | (uint8_t(utf8[i + k]) & 0x3F);
                    }
                } else {
                    len = 1;
                }
                if (cp >= 0x10000) {
                    cp -= 0x10000;
                    _unit(0xD800 + (cp >> 10));
                    _unit(0xDC00 + (cp & 0x3FF));
                } else {
                    _unit(cp);
                }
                i += len;
            }
            _set = true;
        }

        void Password::_unit(uint32_t u) noexcept {
            if (_bytes.size() + 2 > _bytes.capacity()) {
                // a growth the reserve above rules out, done by hand
                // so that the old block is wiped before it is freed
                std::vector<uint8_t> wider;
                wider.reserve(2 * _bytes.capacity() + 2);
                wider.assign(_bytes.begin(), _bytes.end());
                _wipe();
                _bytes.swap(wider);
            }
            _bytes.push_back(uint8_t(u));
            _bytes.push_back(uint8_t(u >> 8));
        }

        crypto::secret<32> derive(const Password& password, const Props& p) noexcept {
            auto key = crypto::detail::SecretAccess::make<32>();
            unsigned char* out = crypto::detail::SecretAccess::data(key);
            const auto& pw = password.bytes();
            if (p.k == NoHash) {
                std::memset(out, 0, 32);
                size_t n = std::min<size_t>(p.salt_size, 32);
                sgcl::detail::copy_bytes(out, p.salt, n);
                sgcl::detail::copy_bytes(out + n, pw.data(), std::min(pw.size(), 32 - n));
                return key;
            }
            // one round's bytes in one buffer: the salt, the password, the counter
            std::vector<uint8_t> round(p.salt_size + pw.size() + 8);
            sgcl::detail::copy_bytes(round.data(), p.salt, p.salt_size);
            sgcl::detail::copy_bytes(round.data() + p.salt_size, pw.data(), pw.size());
            uint8_t* counter = round.data() + p.salt_size + pw.size();
            crypto::sha256 h;
            span<const byte> view(reinterpret_cast<const byte*>(round.data()), round.size());
            for (uint64_t i = 0, n = uint64_t(1) << p.k; i < n; ++i) {
                for (int b = 0; b < 8; ++b) {
                    counter[b] = uint8_t(i >> (8 * b));
                }
                h.update(view);
            }
            auto d = h.value();
            std::memcpy(out, d.data(), 32);
            crypto::detail::secure_zero(&h, sizeof(h));   // its last block holds the password
            crypto::detail::secure_zero(round.data(), round.size());
            crypto::detail::secure_zero(d.data(), d.size());
            return key;
        }

        bool Keys::holds_secret() const noexcept {
            std::lock_guard<std::mutex> lock(_mutex);
            return !_password.empty() || !_made.empty();
        }

        auto Keys::_find(const Props& p) const noexcept -> const Made* {
            for (auto& e : _made) {
                if (e.k == p.k && e.salt_size == p.salt_size && std::memcmp(e.salt, p.salt, p.salt_size) == 0) {
                    return &e;
                }
            }
            return nullptr;
        }
    }
}

namespace sgcl::inline v1::compress::detail {
    namespace sevenzip_aes {
        auto Keys::get(const Props& p, crypto::secret<32>& out) noexcept -> Got {
            const uint64_t rounds = p.k == NoHash ? 0 : uint64_t(1) << p.k;
            Password password;   // the copy derived from, zeroed when it goes
            {
                std::lock_guard<std::mutex> lock(_mutex);
                if (_cleared) {
                    return Got::cleared;
                }
                if (const Made* e = _find(p)) {
                    out = e->key.clone();
                    return Got::key;
                }
                if (rounds > _budget - std::min(_budget, _spent)) {
                    return Got::over_budget;
                }
                _spent += rounds;
                password.assign(_password);
            }
            crypto::secret<32> key = derive(password, p);
            std::lock_guard<std::mutex> lock(_mutex);
            if (_cleared) {
                return Got::cleared;   // the key made zeroed as it goes
            }
            if (const Made* e = _find(p)) {
                out = e->key.clone();
                return Got::key;
            }
            _made.push_back(Made{p.k, {}, p.salt_size, std::move(key)});
            sgcl::detail::copy_bytes(_made.back().salt, p.salt, p.salt_size);
            out = _made.back().key.clone();
            return Got::key;
        }

        void Keys::clear() noexcept {
            std::lock_guard<std::mutex> lock(_mutex);
            _cleared = true;
            _password = Password();   // its bytes wiped
            _made.clear();            // each key zeroed by its secret's destructor
        }
    }
}
