//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/ctr.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/ctr.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/keys.h>
#include <sgcl/crypto/detail/words.h>

#include <cstddef>
#include <cstring>
#include <string>

namespace sgcl::inline v1::crypto {
    aes_ctr::aes_ctr(span<const byte> key, span<const byte> iv) {
        if (!detail::is_aes_key_size(key.size())) {
            throw invalid_argument(detail::key_size_message("sgcl::crypto::aes_ctr", key.size()));
        }
        if (iv.size() != iv_size) {
            throw invalid_argument("sgcl::crypto::aes_ctr: an initial counter of " + std::to_string(iv.size()) + " bytes, not 16");
        }
        detail::aes_setup(_key, detail::bytes(key.data()), key.size());
        _iv = {detail::load_be64(detail::bytes(iv.data())), detail::load_be64(detail::bytes(iv.data()) + 8)};
        _counter = _iv;
        _key_size = key.size();
    }

    void aes_ctr::xor_key_stream(span<byte> out, span<const byte> in) {
        _check();
        const size_t n = in.size();
        if (out.size() < n) {
            throw length_error("sgcl::crypto::aes_ctr::xor_key_stream: the output is shorter than the input");
        }
        if (detail::inexact_overlap(out.data(), n, in.data(), n)) {
            throw invalid_argument("sgcl::crypto::aes_ctr::xor_key_stream: the output overlaps the input other than exactly");
        }
        const unsigned char* src = detail::bytes(in.data());
        unsigned char* dst = detail::bytes(out.data());
        size_t left = n;
        while (left > 0 && _used < 16) {
            *dst++ = (unsigned char)(*src++ ^ _stream[_used++]);
            --left;
        }
        const size_t blocks = left / 16;
        detail::aes_ctr_blocks<false>(_key, _counter, src, dst, blocks);
        src += blocks * 16;
        dst += blocks * 16;
        left -= blocks * 16;
        if (left > 0) {
            std::memset(_stream, 0, sizeof _stream);
            detail::aes_ctr_blocks<false>(_key, _counter, _stream, _stream, 1);
            _used = 0;
            while (left > 0) {
                *dst++ = (unsigned char)(*src++ ^ _stream[_used++]);
                --left;
            }
        }
    }
}

namespace sgcl::inline v1::crypto {
    void aes_ctr::_copy(const aes_ctr& o) noexcept {
        _key = o._key;
        _iv = o._iv;
        _counter = o._counter;
        std::memcpy(_stream, o._stream, sizeof _stream);
        _used = o._used;
        _key_size = o._key_size;
    }
}
