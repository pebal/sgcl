//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/detail/md.h>
#include <sgcl/crypto/detail/md5.h>
#include <sgcl/core/array.h>
#include <sgcl/hash/family.h>
#include <sgcl/hash/mixin/hasher.h>

#include <cstddef>

// MD5 (RFC 1321), Go's crypto/md5: a digest of 16 bytes, broken for
// collisions since 2004 and NOT a hash for security — two inputs with one
// digest are made in seconds. It is here for what names it: S3's
// Content-MD5 and ETags, checksums against accidental change, CRAM-MD5,
// APOP and HTTP Digest of old servers, formats of the past.
//
// A hasher is the four chaining words, a block's buffer and the length,
// about 90 bytes, a plain value that a copy branches, in the shape of the
// hash module's hashers (hash::mixin::hasher). One path on every processor
// (detail/md5.h).
namespace sgcl::inline v1::crypto {
    class md5 : public hash::mixin::hasher<md5> {
        friend class hash::mixin::hasher<md5>;
        friend struct detail::HashAccess;

    public:
        using families = sgcl::families<hash::family::hasher>;
        using hasher::update;

        static constexpr size_t digest_size = 16;
        static constexpr size_t block_size = 64;

        SGCL_INLINE_HOT md5() noexcept {
            _state.init(detail::md5_iv);
        }

        SGCL_INLINE_HOT void update(span<const byte> data) noexcept {
            _state.update(detail::bytes(data.data()), data.size());
        }

        // The digest of everything so far; the hasher goes on
        SGCL_INLINE_HOT array<byte, 16> value() const noexcept {
            md5 h = *this;
            array<byte, 16> out;
            h._finish(detail::bytes(out.data()));
            return out;
        }

        SGCL_INLINE_HOT array<byte, 16> digest() const noexcept {
            return value();
        }

        SGCL_INLINE_HOT void reset() noexcept {
            _state.init(detail::md5_iv);
        }

    private:
        detail::MdStream<detail::Md5Traits> _state;

        SGCL_INLINE_HOT void _finish(unsigned char* out) noexcept {
            _state.finish(out);
        }
    };

    namespace detail {
        template<>
        inline constexpr bool crypto_digest<md5> = true;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::crypto::md5) == 96);
    static_assert(alignof(sgcl::crypto::md5) == 8);
}
#endif
// ABI layout end
