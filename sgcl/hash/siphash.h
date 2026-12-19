//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/sip_hash.h>
#include <sgcl/core/family.h>
#include <sgcl/hash/detail/bytes.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstdint>

// SipHash-2-4 (Aumasson and Bernstein, "SipHash: a fast short-input PRF",
// 2012): a keyed hash with an argument behind it. With a secret key of 128
// bits, its values are as good as random to whoever does not have the key,
// even one who picks the inputs and sees the outputs — the one hash of the
// module for keys from an adversary (Python, Rust and Perl hash their
// tables' strings with it). It pays for that: several times the cost
// of maphash on a short key, and more on a long one. The key is
// mandatory; a program makes it once from a source of randomness and keeps
// it secret.
//
// The key is a hashing key against chosen collisions (a table's flooding),
// not a secret of the kind crypto keeps: it is held as two plain words, the
// caller's array is left as it is, and nothing zeroes either when the
// hasher goes, which a destructor on this hot path would cost (DESIGN 1021
// point 5). Authentication of a message, where the key is a secret, is
// crypto's: hmac.
//
// The state is four words, the key (for reset) and the bytes of a word not
// yet complete. A message goes in as little-endian words, each through two
// rounds (the "2"); the last word carries the length modulo 256 in its top
// byte; four rounds (the "4") finish. The value is the 64-bit result; its
// digest is, as every digest of the module, big-endian — the reference
// implementation writes the same number little-endian.
namespace sgcl::inline v1::hash {
    namespace detail {
        // the primitive lies in core, below time, which keys by it too
        // (sgcl/core/detail/sip_hash.h)
        using sgcl::detail::Sip;
        using sgcl::detail::sip_tail;
        using sgcl::detail::siphash;
    }

    class siphash : public mixin::hasher<siphash> {
        friend class mixin::hasher<siphash>;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 8;
        static constexpr size_t block_size = 8;

        // The key, 16 bytes, read as two little-endian words as the
        // reference implementation reads it
        SGCL_INLINE_HOT explicit siphash(const array<byte, 16>& key) noexcept
        : _k0(detail::load_le64(detail::bytes(key.data())))
        , _k1(detail::load_le64(detail::bytes(key.data() + 8)))
        , _state(_k0, _k1) {
        }

        void update(span<const byte> data) noexcept {
            const unsigned char* p = detail::bytes(data.data());
            size_t n = data.size();
            _length += n;
            if (_filled > 0) {   // complete the word begun earlier
                while (n > 0 && _filled < 8) {
                    _tail |= uint64_t(*p++) << (8 * _filled++);
                    --n;
                }
                if (_filled < 8) {
                    return;
                }
                _state.word(_tail);   // _tail and _filled are set below, from what is left
            }
            const size_t whole = n & ~size_t(7);
            for (size_t i = 0; i < whole; i += 8) {
                _state.word(detail::load_le64(p + i));
            }
            _tail = detail::sip_tail(p + whole, n - whole);
            _filled = unsigned(n - whole);
        }

        SGCL_INLINE_HOT uint64_t value() const noexcept {
            detail::Sip s = _state;
            return s.finish(_length << 56 | _tail);
        }

        SGCL_INLINE_HOT array<byte, 8> digest() const noexcept {
            return detail::big_endian<8>(value());
        }

        // As new, with the same key
        SGCL_INLINE_HOT void reset() noexcept {
            _state = detail::Sip(_k0, _k1);
            _length = 0;
            _tail = 0;
            _filled = 0;
        }

    private:
        uint64_t _k0;
        uint64_t _k1;
        detail::Sip _state;
        uint64_t _length = 0;   // bytes taken in; its low byte goes into the last word
        uint64_t _tail = 0;     // the bytes of the word not yet complete
        unsigned _filled = 0;   // how many

        // the one-shot form of() calls: `siphash::of(data, key)`
        SGCL_INLINE_HOT static uint64_t _of(span<const byte> data, const array<byte, 16>& key) noexcept {
            return detail::siphash(detail::bytes(data.data()), data.size(), detail::load_le64(detail::bytes(key.data())),
                                   detail::load_le64(detail::bytes(key.data() + 8)));
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::hash::siphash) == 72);
    static_assert(alignof(sgcl::hash::siphash) == 8);
}
#endif
// ABI layout end
