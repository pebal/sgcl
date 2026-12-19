//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>
#include <cstring>

// HMAC (FIPS 198-1, RFC 2104), Go's crypto/hmac: a tag over a message under
// a secret key, over any digest of the module — hmac<sha256>, hmac<sha3_256>
// — the digest a parameter of the template because it is known in the
// code, as Go's hmac.New(sha256.New, key) takes it.
//
// The key is not kept: what is kept is the digest's state after the key
// XOR ipad (where every message starts, and where reset() goes back) and
// after the key XOR opad, the two states the key's block leaves, plus the
// running inner state. They are the key's equivalent, so an hmac is a
// secret: it cannot be copied (clone() says so when a copy is meant), a
// move zeroes the object moved from, and the destructor zeroes all three
// states. Otherwise it is a hasher in the hash module's shape
// (hash::mixin::hasher): update() takes bytes and text, value() is the tag
// and the hmac goes on, copy_from() reads a stream into it.
namespace sgcl::inline v1::crypto {
    template<class H>
    requires detail::digest_type<H>
    class pbkdf2;

    template<class H>
    requires detail::digest_type<H>
    class hkdf;

    namespace detail {
        template<class H>
        struct HpkeKdfOf;
    }

    template<class H>
    requires detail::digest_type<H>
    class hmac : public hash::mixin::hasher<hmac<H>> {
        template<class D>
        requires detail::digest_type<D>
        friend class pbkdf2;

        template<class D>
        requires detail::digest_type<D>
        friend class hkdf;

        template<class D>
        friend struct detail::HpkeKdfOf;   // HPKE's LabeledExtract, a one-shot (_value<Clear>)

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hash::mixin::hasher<hmac<H>>::update;

        static constexpr size_t digest_size = H::digest_size;
        static constexpr size_t block_size = H::block_size;

        // A key of any length, as bytes or text: one longer than the
        // digest's block is hashed first, a shorter one padded with zeros
        // (RFC 2104 §2). An empty key is allowed, as the standard has it,
        // and is no secret
        SGCL_INLINE_HOT explicit hmac(span<const byte> key) noexcept {
            _init(key);
        }

        hmac(const hmac&) = delete;
        hmac& operator=(const hmac&) = delete;

        // The states taken over; the object moved from is zeroed and gives
        // no tag of any use until assigned again (its verify() is false)
        SGCL_INLINE_HOT hmac(hmac&& other) noexcept
        : _start(other._start), _inner(other._inner), _outer(other._outer), _keyed(other._keyed), _clears(other._clears) {
            other._wipe();
        }

        SGCL_INLINE_HOT hmac& operator=(hmac&& other) noexcept {
            if (this != &other) {
                _start = other._start;
                _inner = other._inner;
                _outer = other._outer;
                _keyed = other._keyed;
                _clears = other._clears;
                other._wipe();
            }
            return *this;
        }

        SGCL_INLINE_HOT ~hmac() {
            _wipe();
        }

        // A second hmac under the same key, at the same point of its
        // message: the copy a hasher makes by value, asked for by name here
        SGCL_INLINE_HOT hmac clone() const noexcept {
            return hmac(*this, Clone());
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _inner.update(data);
        }

        // The tag of the message so far; the hmac goes on
        SGCL_INLINE_HOT array<byte, digest_size> value() const noexcept {
            return _value<false>();
        }

        SGCL_INLINE_HOT array<byte, digest_size> digest() const noexcept {
            return value();
        }

        // As just made with the key: the message dropped
        SGCL_INLINE_HOT void reset() noexcept {
            _inner = _start;
        }

        // Whether tag is the tag of the message so far, compared in
        // constant time (constant_time::equal): what a received tag is
        // checked with, never ==. A tag of another length is false, and so
        // is every tag on an object moved from: its zeroed states give a
        // tag anyone can compute from the message alone.
        // [[nodiscard]]: a check whose result is dropped was never made
        [[nodiscard]] SGCL_INLINE_HOT bool verify(span<const byte> tag) const noexcept {
            if (!_keyed) {
                return false;
            }
            array<byte, digest_size> mine = value();
            bool ok = constant_time::equal(mine, tag);
            detail::secure_zero(mine.data(), mine.size());
            return ok;
        }

        // The tag of data under key in one call: the data first and the key
        // after it, as every keyed type of the hash module has it
        // (siphash::of(data, key)); the constructor takes the key alone
        SGCL_INLINE_HOT static array<byte, digest_size> of(span<const byte> data, span<const byte> key) noexcept {
            hmac mac(key);
            mac.update(data);
            return mac.template _value<_may_clear>();
        }

    private:
        struct Clone {};

        H _start;   // the digest after the key XOR ipad: where a message starts
        H _inner;   // _start and the message so far
        H _outer;   // the digest after the key XOR opad
        bool _keyed = false;   // false after a move: the states are zeros, no key's
        bool _clears = false;  // the stack cleared under the compressions (_clear_stack), asked once a key

        SGCL_INLINE_HOT hmac(const hmac& other, Clone) noexcept
        : _start(other._start), _inner(other._inner), _outer(other._outer), _keyed(other._keyed), _clears(other._clears) {
        }

        void _init(span<const byte> key) noexcept {
            unsigned char k[block_size] = {};
            if (key.size() > block_size) {
                H h;
                h.update(key);
                detail::HashAccess::finish(h, k);
                detail::secure_zero_object(h);
            } else if (key.size() != 0) {
                sgcl::detail::copy_bytes(k, key.data(), key.size());
            }
            unsigned char pad[block_size];
            for (size_t i = 0; i < block_size; ++i) {
                pad[i] = k[i] ^ 0x36;
            }
            _start = H();
            _start.update(span<const byte>(reinterpret_cast<const byte*>(pad), block_size));
            for (size_t i = 0; i < block_size; ++i) {
                pad[i] = k[i] ^ 0x5c;
            }
            _outer = H();
            _outer.update(span<const byte>(reinterpret_cast<const byte*>(pad), block_size));
            _inner = _start;
            _keyed = true;
            _clears = _clears_on_this_road();
            detail::secure_zero(k, sizeof k);
            detail::secure_zero(pad, sizeof pad);
            _clear_stack();   // the key's blocks, in this frame, whose callees compressed them
        }

        // The stack under the caller zeroed where the digest's compression
        // keeps its message schedule in memory: a compression leaves the
        // last of it in its frame, below the caller's, and a schedule gives
        // its block back (FIPS 180-4 §6: any sixteen consecutive words give
        // the sixteen before them). Called after the key's blocks (the
        // constructor: the key XOR a pad) and at the end of a one-shot (of,
        // hkdf, pbkdf2: the message's last block and the outer block, the
        // inner digest, which gives the tag to whoever knows the key, a
        // public salt for HKDF's extract); never per message of an hmac
        // that goes on, never per PBKDF2 iteration or HKDF block. Only on
        // the fallback roads (DESIGN 588): where the target fixes a main
        // road, no code at all
        SGCL_INLINE_HOT void _clear_stack() const noexcept {
            if constexpr (detail::HashAccess::stack_cleared_fixed<H>() != 0) {
                if (_clears) {
                    detail::secure_zero_stack<detail::compression_stack>();
                }
            }
        }

        // DESIGN 588: true on the fallback roads whose compression keeps the
        // schedule in memory, false on the main roads; a constant where the
        // target fixes the road, else the processor asked here, once a key,
        // so that no clear site calls out (detail/sha256.h)
        SGCL_INLINE_HOT static bool _clears_on_this_road() noexcept {
            constexpr int fixed = detail::HashAccess::stack_cleared_fixed<H>();
            if constexpr (fixed >= 0) {
                return fixed == 1;
            } else {
                return detail::HashAccess::stack_cleared<H>();
            }
        }

        // Whether any road of this target clears (_clear_stack): false where
        // the target fixes a main road, and then no one-shot passes a flag
        static constexpr bool _may_clear = detail::HashAccess::stack_cleared_fixed<H>() != 0;

        // The tag; with Clear, the stack under the compressions zeroed
        // after them, in this frame, whose callees they are (a one-shot's
        // last tag)
        template<bool Clear>
        array<byte, digest_size> _value() const noexcept {
            array<byte, digest_size> out;
            H inner = _inner;
            H outer = _outer;
            _tag(inner, outer, detail::bytes(out.data()));
            detail::secure_zero_object(inner);
            detail::secure_zero_object(outer);
            if constexpr (Clear) {
                _clear_stack();
            }
            return out;
        }

        // The tag from an inner state and a copy of the outer one, both
        // used up in place: H(key ^ opad || H(key ^ ipad || message))
        SGCL_INLINE_HOT static void _tag(H& inner, H& outer, unsigned char* out) noexcept {
            unsigned char d[digest_size];
            detail::HashAccess::finish(inner, d);
            outer.update(span<const byte>(reinterpret_cast<const byte*>(d), digest_size));
            detail::HashAccess::finish(outer, out);
            detail::secure_zero(d, sizeof d);
        }

        // The whole object zeroed, the padding after _keyed too: the three
        // states, and _keyed false
        SGCL_INLINE_HOT void _wipe() noexcept {
            detail::secure_zero(static_cast<void*>(this), sizeof(*this));
        }
    };

    using hmac_sha256 = hmac<sha256>;
    using hmac_sha512 = hmac<sha512>;
}
