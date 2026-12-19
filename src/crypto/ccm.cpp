//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/ccm.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/ccm.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::crypto {
    void aes_ccm::Mac::feed(const unsigned char* p, size_t n) noexcept {
        if (used != 0) {
            const size_t take = n < 16 - used ? n : 16 - used;
            sgcl::detail::copy_bytes(block + used, p, take);
            used += take;
            p += take;
            n -= take;
            if (used < 16) {
                return;
            }
            detail::aes_cbc_mac(key, chain, block, 1);
            used = 0;
        }
        if (n >= 16) {
            detail::aes_cbc_mac(key, chain, p, n / 16);
            p += n / 16 * 16;
            n %= 16;
        }
        if (n != 0) {
            sgcl::detail::copy_bytes(block, p, n);
            used = n;
        }
    }

    void aes_ccm::_start(Mac& mac, const unsigned char* nonce, size_t nonce_size, uint64_t n, const unsigned char* aad, size_t aad_size, unsigned char* a0) const noexcept {
        const size_t q = 15 - nonce_size;
        unsigned char b0[16];
        b0[0] = (unsigned char)((aad_size != 0 ? 0x40 : 0) | ((_tag - 2) / 2) << 3 | (q - 1));
        sgcl::detail::copy_bytes(b0 + 1, nonce, nonce_size);
        for (size_t i = 0; i < q; ++i) {
            b0[15 - i] = (unsigned char)(i < 8 ? n >> (8 * i) : 0);
        }
        mac.feed(b0, 16);
        if (aad_size != 0) {
            unsigned char prefix[10];
            size_t k;
            const uint64_t a = aad_size;
            if (a < 0xff00) {
                prefix[0] = (unsigned char)(a >> 8);
                prefix[1] = (unsigned char)a;
                k = 2;
            } else if (a <= 0xffffffffull) {
                prefix[0] = 0xff;
                prefix[1] = 0xfe;
                detail::store_be32(prefix + 2, uint32_t(a));
                k = 6;
            } else {
                prefix[0] = 0xff;
                prefix[1] = 0xff;
                detail::store_be64(prefix + 2, a);
                k = 10;
            }
            mac.feed(prefix, k);
            mac.feed(aad, aad_size);
            mac.pad();
        }
        a0[0] = (unsigned char)(q - 1);
        sgcl::detail::copy_bytes(a0 + 1, nonce, nonce_size);
        sgcl::detail::fill_bytes_read_back(a0 + 1 + nonce_size, 0, q);
    }

    bool aes_ccm::_open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size, unsigned char* out) const noexcept {
        // the tag first, out of the way of an open in place
        unsigned char given[16];
        sgcl::detail::copy_bytes(given, tag, _tag);
        Mac mac{_key};
        unsigned char a0[16], mine[16];
        _start(mac, nonce, nonce_size, n, aad, aad_size, a0);
        _crypt<false>(mac, a0, in, n, out, mine);
        const bool ok = constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(mine), _tag),
                                             span<const byte>(reinterpret_cast<const byte*>(given), _tag));
        detail::secure_zero(mine, sizeof mine);
        if (!ok && n != 0) {
            detail::secure_zero(out, n);
        }
        return ok;
    }
}

namespace sgcl::inline v1::crypto {
    void aes_ccm::Mac::pad() noexcept {
        if (used != 0) {
            sgcl::detail::fill_bytes_read_back(block + used, 0, 16 - used);
            detail::aes_cbc_mac(key, chain, block, 1);
            used = 0;
        }
    }
}

namespace sgcl::inline v1::crypto {
    aes_ccm::Mac::~Mac() {
        detail::secure_zero(chain, sizeof chain);
        detail::secure_zero(block, sizeof block);
    }
}
