//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/detail/blake3.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/sha256.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// BLAKE3 (its specification, 2021): a hash, a MAC (keyed_hash) and a key
// derivation function (derive_key) in one, with an output of any length
// read from any position, over a binary tree of 1 KiB chunks, whose
// independent chunks the processor's vector units hash four at a time.
// Neither Go's standard library nor golang.org/x/crypto has it; the C
// library of its authors is the reference the tests hold it to.
//
// A hasher in the shape of the hash module's (hash::mixin::hasher): the
// key words, the chunk being filled, the stack of chaining values of the
// subtrees to its left, about 1.9 KB, a copy a branch. A keyed state and a
// derive_key state hold the key's equivalent and are zeroed by the
// destructor; a plain one is left as sha256 leaves its state.
namespace sgcl::inline v1::crypto {
    class blake3 : public hash::mixin::hasher<blake3> {
        friend class hash::mixin::hasher<blake3>;
        friend struct detail::HashAccess;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;
        using hasher::of;

        static constexpr size_t digest_size = 32;
        static constexpr size_t block_size = 64;
        static constexpr size_t key_size = 32;

        // The hash mode
        SGCL_INLINE_HOT blake3() noexcept {
            _state.init(detail::sha256_iv, 0, false);
        }

        // The keyed_hash mode: a MAC under a key of 32 bytes; another length
        // is std::invalid_argument
        SGCL_API explicit blake3(span<const byte> key);

        blake3(const blake3&) noexcept = default;
        blake3& operator=(const blake3&) noexcept = default;

        SGCL_INLINE_HOT ~blake3() {
            if (_state.wipe) {
                detail::secure_zero_object(_state);
            }
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _state.update(detail::bytes(data.data()), data.size());
        }

        // The first 32 bytes of the output; the hasher goes on
        SGCL_INLINE_HOT array<byte, 32> value() const noexcept {
            array<byte, 32> out;
            _state.output(detail::bytes(out.data()), 32, 0);
            return out;
        }

        SGCL_INLINE_HOT array<byte, 32> digest() const noexcept {
            return value();
        }

        // out.size() bytes of the output from byte `position` on: the
        // extendable output, any length, read from anywhere; the hasher
        // goes on. The first 32 bytes from position 0 are value()
        SGCL_INLINE_HOT void value_to(span<byte> out, uint64_t position = 0) const noexcept {
            _state.output(detail::bytes(out.data()), out.size(), position);
        }

        // As just made: the input dropped, the key and the mode kept
        SGCL_INLINE_HOT void reset() noexcept {
            _state.reset();
        }

        // Whether tag is the 32-byte output, compared in constant time; a
        // tag of any other length is false, as hmac's, cmac's, blake2's and
        // KMAC's are: a received tag passed as given never chooses its own
        // strength (DESIGN 1484)
        [[nodiscard]] SGCL_API bool verify(span<const byte> tag) const noexcept;

        // Whether tag is the first `length` bytes of the output, for a
        // protocol that fixes another length: false when tag.size() is not
        // length; std::invalid_argument for a length outside 1..64
        [[nodiscard]] SGCL_API bool verify(span<const byte> tag, size_t length) const;

        // The keyed_hash of data under a key of 32 bytes in one call, the
        // data first, as hmac::of(data, key)
        SGCL_API static array<byte, 32> of(span<const byte> data, span<const byte> key);

        // The derive_key mode in one call: n bytes of key (32 by default)
        // from key material, under a context string — hard-coded, unique to
        // the application and the purpose ("example.com 2026-10-05 session
        // tokens v1"), never itself a secret or a variable. A secret_bytes
        SGCL_INLINE_HOT static secret_bytes derive_key(span<const byte> context, span<const byte> key_material,
                                                       size_t n = 32) noexcept {
            blake3 h = for_derive_key(context);
            h.update(key_material);
            secret_bytes out(n);
            h.value_to(out);
            return out;
        }

        // The derive_key mode for key material in pieces: a hasher whose
        // key is the context's, every update key material
        SGCL_API static blake3 for_derive_key(span<const byte> context) noexcept;

    private:
        struct Mode {};

        detail::Blake3State _state;

        explicit blake3(Mode) noexcept {
        }

        SGCL_INLINE_HOT void _init_keyed(span<const byte> key) noexcept {
            uint32_t words[8];
            for (int i = 0; i < 8; ++i) {
                words[i] = detail::load_le32(detail::bytes(key.data()) + 4 * i);
            }
            _state.init(words, detail::blake3_keyed_hash, true);
            detail::secure_zero(words, sizeof words);
        }

        SGCL_INLINE_HOT void _finish(unsigned char* out) noexcept {
            _state.output(out, 32, 0);
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::blake3) == 1904);
    static_assert(alignof(sgcl::crypto::blake3) == 8);
}
#endif
// ABI layout end
