//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// AES-SIV (RFC 5297), written from the RFC: S2V over AES-CMAC (RFC 4493),
// the cipher AES-CTR with a 128-bit counter
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/siv.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/detail/aes_modes.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/secure_zero.h>

#include <cstring>
#include <string>

// The two passes over the data start on a 64-byte boundary, whatever the
// code linked before them: their speed followed their place in the program
// (families-crypto moved the AEAD forms out of this file into mixin::aead and
// seal of 4 KiB went from ~2950 to ~3270 ns, M2, both functions' machine code
// unchanged; aligned, ~2970 in that layout too), as lz4's decoder
// (src/compress/detail/lz4_block.cpp)
#if defined(__clang__) || defined(__GNUC__)
#define SGCL_SIV_ALIGN __attribute__((aligned(64)))
#else
#define SGCL_SIV_ALIGN
#endif

namespace sgcl::inline v1::crypto {
    namespace {
        constexpr const char* Name = "sgcl::crypto::aes_siv";

        bool key_fits(size_t n) noexcept {
            return n == 32 || n == 48 || n == 64;
        }

        std::string size_message(size_t n) {
            return std::string(Name) + ": a key of " + std::to_string(n) + " bytes, not 32, 48 or 64";
        }

        // dbl (RFC 5297 §2.3): a left shift of the 128-bit big-endian number,
        // 0x87 into the last byte when the top bit leaves, through a mask
        void dbl(unsigned char* b) noexcept {
            const unsigned char mask = (unsigned char)(0 - (b[0] >> 7));
            for (int i = 0; i < 15; ++i) {
                b[i] = (unsigned char)(b[i] << 1 | b[i + 1] >> 7);
            }
            b[15] = (unsigned char)((b[15] << 1) ^ (0x87 & mask));
        }

        // AES-CMAC streamed (RFC 4493 §2.4): the last 1..16 bytes wait in
        // the buffer until more come or the tag is asked
        struct Cmac {
            const detail::AesEncryptKey& key;
            const unsigned char* k1;
            const unsigned char* k2;
            unsigned char chain[16] = {};
            unsigned char buffer[16] = {};
            size_t used = 0;

            void update(const unsigned char* p, size_t n) noexcept {
                if (n == 0) {
                    return;
                }
                if (used + n <= 16) {
                    sgcl::detail::copy_bytes(buffer + used, p, n);
                    used += n;
                    return;
                }
                if (used != 0) {
                    const size_t take = 16 - used;
                    sgcl::detail::copy_bytes(buffer + used, p, take);
                    p += take;
                    n -= take;
                    detail::aes_cbc_mac(key, chain, buffer, 1);
                }
                const size_t blocks = (n - 1) / 16;
                if (blocks != 0) {
                    detail::aes_cbc_mac(key, chain, p, blocks);
                    p += 16 * blocks;
                    n -= 16 * blocks;
                }
                sgcl::detail::copy_bytes(buffer, p, n);
                used = n;
            }

            void final(unsigned char* out) noexcept {
                const bool full = used == 16;
                unsigned char last[16];
                for (size_t i = 0; i < 16; ++i) {
                    const unsigned char pad = i < used ? buffer[i] : i == used ? 0x80 : 0;
                    last[i] = (unsigned char)(pad ^ (full ? k1[i] : k2[i]));
                }
                detail::aes_cbc_mac(key, chain, last, 1);
                std::memcpy(out, chain, 16);
                detail::secure_zero(last, sizeof last);
            }

            ~Cmac() {
                detail::secure_zero(chain, sizeof chain);
                detail::secure_zero(buffer, sizeof buffer);
            }
        };
    }

    aes_siv::aes_siv(span<const byte> key) {
        if (!key_fits(key.size())) {
            throw invalid_argument(size_message(key.size()));
        }
        const unsigned char* k = detail::bytes(key.data());
        const size_t half = key.size() / 2;
        detail::aes_setup(_mac, k, half);
        detail::aes_setup(_ctr, k + half, half);
        unsigned char l[16] = {};
        detail::aes_encrypt_block(_mac, l, l);
        std::memcpy(_k1, l, 16);
        dbl(_k1);
        std::memcpy(_k2, _k1, 16);
        dbl(_k2);
        detail::secure_zero(l, sizeof l);
        _key_size = key.size();
    }

    expected<aes_siv, error> aes_siv::from_key(span<const byte> key) noexcept {
        if (!key_fits(key.size())) {
            return unexpected(error(errc::invalid_key, 0, string(size_message(key.size()))));
        }
        return aes_siv(key);
    }

    aes_siv::aes_siv(aes_siv&& other) noexcept
    : _mac(other._mac)
    , _ctr(other._ctr)
    , _key_size(other._key_size) {
        std::memcpy(_k1, other._k1, 16);
        std::memcpy(_k2, other._k2, 16);
        other._wipe();
    }

    aes_siv& aes_siv::operator=(aes_siv&& other) noexcept {
        if (this != &other) {
            _wipe();
            _mac = other._mac;
            _ctr = other._ctr;
            std::memcpy(_k1, other._k1, 16);
            std::memcpy(_k2, other._k2, 16);
            _key_size = other._key_size;
            other._wipe();
        }
        return *this;
    }

    aes_siv::~aes_siv() {
        _wipe();
    }

    aes_siv aes_siv::clone() const {
        _check();
        aes_siv c;
        c._mac = _mac;
        c._ctr = _ctr;
        std::memcpy(c._k1, _k1, 16);
        std::memcpy(c._k2, _k2, 16);
        c._key_size = _key_size;
        return c;
    }

    void aes_siv::_check() const {
        if (_key_size == 0) {
            detail::moved_from(Name);
        }
    }

    void aes_siv::_wipe() noexcept {
        if (_key_size != 0) {
            detail::aes_key_wipe(_mac);
            detail::aes_key_wipe(_ctr);
        }
        detail::secure_zero(_k1, sizeof _k1);
        detail::secure_zero(_k2, sizeof _k2);
        _key_size = 0;
    }

    SGCL_SIV_ALIGN void aes_siv::_s2v(const unsigned char* aad, size_t aad_size, const unsigned char* nonce, size_t nonce_size, const unsigned char* plain, size_t n, unsigned char* v) const noexcept {
        // D = CMAC(<zero>); for each component but the last D = dbl(D) xor CMAC(Si)
        unsigned char d[16] = {};
        {
            Cmac m{_mac, _k1, _k2};
            m.update(d, 16);
            m.final(d);
        }
        auto fold = [&](const unsigned char* p, size_t size) {
            Cmac m{_mac, _k1, _k2};
            m.update(p, size);
            unsigned char t[16];
            m.final(t);
            dbl(d);
            for (int i = 0; i < 16; ++i) {
                d[i] ^= t[i];
            }
            detail::secure_zero(t, sizeof t);
        };
        fold(aad, aad_size);
        if (nonce_size != 0) {
            fold(nonce, nonce_size);
        }
        // the last: xorend when it holds a block, else dbl(D) xor pad(Sn)
        Cmac m{_mac, _k1, _k2};
        unsigned char t[16];
        if (n >= 16) {
            m.update(plain, n - 16);
            for (int i = 0; i < 16; ++i) {
                t[i] = (unsigned char)(plain[n - 16 + size_t(i)] ^ d[i]);
            }
            m.update(t, 16);
        } else {
            dbl(d);
            for (size_t i = 0; i < 16; ++i) {
                const unsigned char pad = i < n ? plain[i] : i == n ? 0x80 : 0;
                t[i] = (unsigned char)(pad ^ d[i]);
            }
            m.update(t, 16);
        }
        m.final(v);
        detail::secure_zero(t, sizeof t);
        detail::secure_zero(d, sizeof d);
    }

    SGCL_SIV_ALIGN void aes_siv::_cipher(const unsigned char* v, const unsigned char* in, size_t n, unsigned char* out) const noexcept {
        unsigned char q[16];
        std::memcpy(q, v, 16);
        q[8] &= 0x7f;
        q[12] &= 0x7f;
        detail::Counter c{detail::load_be64(q), detail::load_be64(q + 8)};
        const size_t blocks = n / 16;
        if (blocks != 0) {
            detail::aes_ctr_blocks<false>(_ctr, c, in, out, blocks);
        }
        const size_t rest = n - 16 * blocks;
        if (rest != 0) {
            unsigned char block[16] = {};
            sgcl::detail::copy_bytes(block, in + 16 * blocks, rest);
            detail::aes_ctr_blocks<false>(_ctr, c, block, block, 1);
            sgcl::detail::copy_bytes(out + 16 * blocks, block, rest);
            detail::secure_zero(block, sizeof block);
        }
        detail::secure_zero(q, sizeof q);
    }

    void aes_siv::_seal(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* aad, size_t aad_size,
                        unsigned char* out) const noexcept {
        unsigned char v[16];
        _s2v(aad, aad_size, nonce, nonce_size, in, n, v);
        if (n != 0 && in == out) {
            sgcl::detail::move_bytes(out + 16, out, n);   // in place: the plaintext moves past the SIV first
            in = out + 16;
        }
        _cipher(v, in, n, out + 16);
        std::memcpy(out, v, 16);
        detail::secure_zero(v, sizeof v);
    }

    bool aes_siv::_open(const unsigned char* nonce, size_t nonce_size, const unsigned char* in, size_t n, const unsigned char* tag, const unsigned char* aad, size_t aad_size,
                        unsigned char* out) const noexcept {
        unsigned char v[16], mine[16];
        std::memcpy(v, tag, 16);
        // in place (out == the sealed data, in 16 bytes on): the counter's blocks read 16 bytes ahead of where they are written
        _cipher(v, in, n, out);
        _s2v(aad, aad_size, nonce, nonce_size, out, n, mine);
        const bool ok = detail::equal_bytes(v, mine, 16);
        if (!ok) {
            detail::secure_zero(out, n);
        }
        detail::secure_zero(v, sizeof v);
        detail::secure_zero(mine, sizeof mine);
        return ok;
    }
}
