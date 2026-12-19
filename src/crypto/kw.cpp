//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/kw.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/kw.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sgcl::inline v1::crypto {
    namespace detail {
        void kw_wrap(const AesEncryptKey& k, uint64_t& a, unsigned char* r, size_t n) noexcept {
            unsigned char b[16];
            for (uint64_t j = 0; j < 6; ++j) {
                for (size_t i = 0; i < n; ++i) {
                    store_be64(b, a);
                    std::memcpy(b + 8, r + 8 * i, 8);
                    aes_encrypt_block(k, b, b);
                    a = load_be64(b) ^ (n * j + i + 1);
                    std::memcpy(r + 8 * i, b + 8, 8);
                }
            }
            secure_zero(b, sizeof b);
        }

        void kw_unwrap(const AesEncryptKey& k, const AesDecryptKey& d, uint64_t& a, unsigned char* r, size_t n) noexcept {
            unsigned char b[16];
            for (uint64_t j = 6; j-- > 0;) {
                for (size_t i = n; i-- > 0;) {
                    store_be64(b, a ^ (n * j + i + 1));
                    std::memcpy(b + 8, r + 8 * i, 8);
                    aes_decrypt_block(k, d, b, b);
                    a = load_be64(b);
                    std::memcpy(r + 8 * i, b + 8, 8);
                }
            }
            secure_zero(b, sizeof b);
        }
    }

    auto aes_kw::wrap(span<const byte> key) const -> vector<byte> {
        _check();
        if (key.size() < 16 || key.size() % 8 != 0) {
            throw invalid_argument("sgcl::crypto::aes_kw::wrap: a key of other than 8 n bytes, n >= 2 (wrap_padded takes any)");
        }
        vector<byte> out(key.size() + 8);
        unsigned char* p = detail::bytes(out.data());
        sgcl::detail::copy_bytes(p + 8, key.data(), key.size());
        uint64_t a = detail::kw_iv;
        detail::kw_wrap(_enc, a, p + 8, key.size() / 8);
        detail::store_be64(p, a);
        return out;
    }

    auto aes_kw::unwrap(span<const byte> wrapped) const -> expected<secret_bytes, error> {
        _check();
        const size_t m = wrapped.size();
        if (m < 24 || m % 8 != 0) {
            return unexpected(error(errc::malformed, "sgcl::crypto::aes_kw::unwrap: a length of other than 8 n bytes, n >= 3"));
        }
        secret_bytes out(m - 8);
        unsigned char* r = detail::bytes(out.as_span().data());
        sgcl::detail::copy_bytes(r, wrapped.data() + 8, m - 8);
        uint64_t a = detail::load_be64(detail::bytes(wrapped.data()));
        detail::kw_unwrap(_enc, _dec, a, r, (m - 8) / 8);
        if (!detail::kw_is_zero(a ^ detail::kw_iv)) {
            return _refused();
        }
        return out;
    }

    auto aes_kw::wrap_padded(span<const byte> key) const -> vector<byte> {
        _check();
        const size_t n = key.size();
        if (n == 0 || uint64_t(n) > 0xffffffffull) {
            throw invalid_argument("sgcl::crypto::aes_kw::wrap_padded: a key of no bytes or of 2^32 or more");
        }
        const size_t padded = (n + 7) / 8 * 8;
        vector<byte> out(padded + 8);
        unsigned char* p = detail::bytes(out.data());   // zeros: vector(count) zeroes its elements
        sgcl::detail::copy_bytes(p + 8, key.data(), n);
        uint64_t a = uint64_t(detail::kwp_iv) << 32 | uint64_t(n);
        if (padded == 8) {
            // one half: the register and it, one AES block (§4.1)
            detail::store_be64(p, a);
            detail::aes_encrypt_block(_enc, p, p);
            return out;
        }
        detail::kw_wrap(_enc, a, p + 8, padded / 8);
        detail::store_be64(p, a);
        return out;
    }

    auto aes_kw::unwrap_padded(span<const byte> wrapped) const -> expected<secret_bytes, error> {
        _check();
        const size_t m = wrapped.size();
        if (m < 16 || m % 8 != 0) {
            return unexpected(error(errc::malformed, "sgcl::crypto::aes_kw::unwrap_padded: a length of other than 8 n bytes, n >= 2"));
        }
        const size_t padded = m - 8;
        secret_bytes full(padded);
        unsigned char* r = detail::bytes(full.as_span().data());
        uint64_t a;
        if (m == 16) {
            unsigned char b[16];
            detail::aes_decrypt_block(_enc, _dec, detail::bytes(wrapped.data()), b);
            a = detail::load_be64(b);
            std::memcpy(r, b + 8, 8);
            detail::secure_zero(b, sizeof b);
        } else {
            sgcl::detail::copy_bytes(r, wrapped.data() + 8, padded);
            a = detail::load_be64(detail::bytes(wrapped.data()));
            detail::kw_unwrap(_enc, _dec, a, r, padded / 8);
        }
        // the constant, 8 (n - 1) < MLI <= 8 n, and the bytes past MLI
        // zero: every check made, the results ORed, no branch on them
        // (the values are below 2^33: a difference's sign bit is the
        // comparison)
        const uint64_t mli = a & 0xffffffffull;
        uint64_t bad = detail::kw_is_zero((a >> 32) ^ detail::kwp_iv) ^ 1;
        bad |= (uint64_t(padded) - mli) >> 63;         // MLI > 8 n
        bad |= (mli - (uint64_t(padded) - 7)) >> 63;   // MLI <= 8 (n - 1)
        uint64_t tail = 0;
        for (size_t i = padded - 8; i < padded; ++i) {
            // byte i is padding when i >= MLI
            uint64_t is_pad = ((mli - uint64_t(i) - 1) >> 63);
            tail |= (0 - is_pad) & r[i];
        }
        bad |= detail::kw_is_zero(tail) ^ 1;
        if (bad != 0) {
            return _refused();
        }
        full.resize(size_t(mli));
        return full;
    }
}
