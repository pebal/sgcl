//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/scrypt.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/scrypt.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/sha256.h>
#include <src/crypto/detail/scrypt.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    auto scrypt::derive(span<const byte> password, span<const byte> salt, size_t n, const options& o) -> secret_bytes {
        _check(n, o);
        secret_bytes out(n);
        _derive(out.as_span(), password, salt, o);
        return out;
    }

    void scrypt::derive_to(span<byte> out, span<const byte> password, span<const byte> salt,
                          const options& o) {
        _check(out.size(), o);
        if (detail::overlap(out.data(), out.size(), salt.data(), salt.size())) {
            throw invalid_argument("sgcl::crypto::scrypt: the output overlaps the salt");
        }
        _derive(out, password, salt, o);
    }

    void scrypt::_check(size_t n, const options& o) {
        const uint64_t N = o.cost, r = o.block_size, p = o.parallelism;
        if (N < 2 || (N & (N - 1)) != 0) {
            throw invalid_argument("sgcl::crypto::scrypt: a cost that is not a power of two above 1");
        }
        if (r == 0 || p == 0 || r * p >= (uint64_t(1) << 30)) {
            throw invalid_argument("sgcl::crypto::scrypt: r and p of 0, or r p past 2^30");
        }
        // 128 r (p + N + 2) bytes, the p blocks, the N of scratch and two
        // of work in one allocation, within the address space: the sum
        // bounded whole (N and p each within it let the sum wrap, and
        // the memory came out undersized and was written past)
        if (N + p + 2 > (uint64_t(SIZE_MAX) / 128) / r) {
            throw invalid_argument("sgcl::crypto::scrypt: more memory than the address space");
        }
        if (uint64_t(n) > 0xffffffffull * 32) {
            throw invalid_argument("sgcl::crypto::scrypt: more than 2^32 - 1 blocks of output");
        }
    }

    void scrypt::_derive(span<byte> out, span<const byte> password, span<const byte> salt,
                        const options& o) noexcept {
        const size_t r = o.block_size, p = o.parallelism, block = 128 * r;
        // the p blocks, then N blocks of scratch and two of work
        detail::ScryptMemory memory((p * block + size_t(o.cost) * block + 2 * block) / 4);
        byte* b = reinterpret_cast<byte*>(memory.words);
        uint32_t* v = memory.words + p * block / 4;
        uint32_t* xy = v + size_t(o.cost) * block / 4;
        hmac<sha256> mac(password);
        _pbkdf2(mac, span<byte>(b, p * block), salt);
        for (size_t i = 0; i < p; ++i) {
            detail::scrypt_ro_mix(detail::bytes(b + i * block), uint32_t(r), o.cost, v, xy);
        }
        _pbkdf2(mac, out, span<const byte>(b, p * block));
    }

    void scrypt::_pbkdf2(const hmac<sha256>& mac, span<byte> out, span<const byte> salt) noexcept {
        for (size_t done = 0, i = 1; done < out.size(); ++i) {
            hmac<sha256> m = mac.clone();
            m.update(salt);
            unsigned char index[4];
            detail::store_be32(index, uint32_t(i));
            m.update(span<const byte>(reinterpret_cast<const byte*>(index), 4));
            auto t = m.value();
            size_t take = std::min<size_t>(32, out.size() - done);
            sgcl::detail::copy_bytes(out.data() + done, t.data(), take);
            detail::secure_zero(t.data(), t.size());
            done += take;
        }
    }
}
