//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/cbc.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/cbc.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/words.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secure_zero.h>
#include <src/crypto/detail/aes_cbc.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

namespace sgcl::inline v1::crypto {
    aes_cbc::aes_cbc(span<const byte> key, span<const byte> iv) {
        if (!detail::is_aes_key_size(key.size())) {
            throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_cbc", key.size()));
        }
        _check_iv(iv);
        detail::aes_setup(_key, detail::bytes(key.data()), key.size());
        detail::aes_setup_decrypt(_dec, _key);
        std::memcpy(_chain, iv.data(), 16);
        _key_size = key.size();
    }

    auto aes_cbc::encrypt(span<const byte> plaintext) -> vector<byte> {
        _check();
        const size_t n = plaintext.size();
        const size_t whole = n / 16 * 16;
        vector<byte> out(whole + 16);
        unsigned char* dst = detail::bytes(out.data());
        detail::aes_cbc_encrypt(_key, _chain, detail::bytes(plaintext.data()), dst, whole / 16);
        unsigned char last[16];
        const size_t rest = n - whole;
        if (rest != 0) {
            sgcl::detail::copy_bytes(last, plaintext.data() + whole, rest);
        }
        sgcl::detail::fill_bytes_read_back(last + rest, (unsigned char)(16 - rest), 16 - rest);
        detail::aes_cbc_encrypt(_key, _chain, last, dst + whole, 1);
        detail::secure_zero(last, sizeof last);
        return out;
    }

    auto aes_cbc::decrypt(span<const byte> ciphertext) -> expected<vector<byte>, error> {
        _check();
        const size_t n = ciphertext.size();
        if (n == 0 || n % 16 != 0) {
            return unexpected(error(errc::malformed, "sgcl::crypto::aes_cbc: a ciphertext of no whole blocks"));
        }
        vector<byte> out(n);
        unsigned char* dst = detail::bytes(out.data());
        detail::aes_cbc_decrypt(_key, _dec, _chain, detail::bytes(ciphertext.data()), dst, n / 16);
        // the padding: 1 to 16, and the last `pad` bytes all equal to it
        const unsigned char* last = dst + n - 16;
        const uint32_t pad = last[15];
        uint32_t bad = constant_time_is_zero(pad) | (uint32_t(16 - pad) >> 31);
        for (uint32_t i = 0; i < 16; ++i) {
            // byte 15 - i belongs to the padding when i < pad
            uint32_t in_pad = uint32_t(i - pad) >> 31;
            bad |= in_pad & (constant_time_is_zero(uint32_t(last[15 - i] ^ pad)) ^ 1u);
        }
        if (bad != 0) {
            detail::secure_zero(dst, n);
            return unexpected(error(errc::authentication, "sgcl::crypto::aes_cbc: the padding is not PKCS #7's"));
        }
        out.resize(n - pad);
        return out;
    }

    void aes_cbc::_check_blocks(span<byte> out, span<const byte> in, const char* what) const {
        _check();
        if (in.size() % 16 != 0) {
            throw invalid_argument(std::string("sgcl::crypto::aes_cbc::") + what + ": an input of no whole blocks");
        }
        if (out.size() < in.size()) {
            throw length_error(std::string("sgcl::crypto::aes_cbc::") + what + ": the output is shorter than the input");
        }
        if (detail::inexact_overlap(out.data(), in.size(), in.data(), in.size())) {
            throw invalid_argument(std::string("sgcl::crypto::aes_cbc::") + what + ": the output overlaps the input other than exactly");
        }
    }
}

namespace sgcl::inline v1::crypto {
    void aes_cbc::encrypt_blocks(span<byte> out, span<const byte> in) {
        _check_blocks(out, in, "encrypt_blocks");
        detail::aes_cbc_encrypt(_key, _chain, detail::bytes(in.data()), detail::bytes(out.data()), in.size() / 16);
    }

    void aes_cbc::decrypt_blocks(span<byte> out, span<const byte> in) {
        _check_blocks(out, in, "decrypt_blocks");
        detail::aes_cbc_decrypt(_key, _dec, _chain, detail::bytes(in.data()), detail::bytes(out.data()), in.size() / 16);
    }

    void aes_cbc::_check_iv(span<const byte> iv) {
        if (iv.size() != iv_size) {
            throw invalid_argument("sgcl::crypto::aes_cbc: an IV of " + std::to_string(iv.size()) + " bytes, not 16");
        }
    }
}

namespace sgcl::inline v1::crypto {
    void aes_cbc::_copy(const aes_cbc& o) noexcept {
        _key = o._key;
        _dec = o._dec;
        std::memcpy(_chain, o._chain, sizeof _chain);
        _key_size = o._key_size;
    }
}
