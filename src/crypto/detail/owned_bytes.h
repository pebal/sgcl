//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/slice.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secure_zero.h>

#include <atomic>
#include <cstddef>

namespace sgcl::inline v1::crypto::detail {
    // The bytes of a span copied once into a buffer of their own, as a
    // slice that holds it: the span form of a function whose body parses
    // its input with asn1::parse, whose elements are views into the bytes
    // and so need an owner (DESIGN 826). The family form of the same
    // function hands over the caller's own slice and copies nothing.
    inline slice<const byte> owned_bytes(span<const byte> s) {
        vector<byte> v(s.data(), s.data() + s.size());
        return slice<const byte>(v);
    }

    // Bytes a parse views that may hold a secret, in managed memory the
    // holder zeroes itself when the scope that made it ends (RULES 3.17), on
    // every way out, before the collector takes the block back; what was
    // read from them is copied out before then, and nothing that outlives
    // the scope points into them. Two uses: a copy of bytes for
    // asn1::parse, whose elements are slices of their input and so need an
    // owner, which a secret_bytes or a span is not (a decrypted
    // PrivateKeyInfo or SafeContents, the whole of a PKCS #12 file given as
    // a span, DESIGN 826); and, empty, the buffer the definite form of a BER
    // input is written into (encoding::detail::Asn1Walk::parse with out,
    // DESIGN 843), which the elements of the parse view. `probe`, when a
    // test sets it, is shown every buffer as it goes, zeroed (an empty one
    // too), on the thread that lets it go: an atomic read and written
    // relaxed (DESIGN 1126). On the stack only
    struct ZeroedBytes {
        SGCL_API static constinit std::atomic<void (*)(const void* block, size_t n) noexcept> probe;

        vector<byte> bytes;

        ZeroedBytes() noexcept = default;

        explicit ZeroedBytes(span<const byte> s)
        : bytes(s.data(), s.data() + s.size()) {
        }

        ZeroedBytes(const ZeroedBytes&) = delete;
        ZeroedBytes& operator=(const ZeroedBytes&) = delete;

        ~ZeroedBytes() {
            secure_zero(bytes.data(), bytes.size());
            if (const auto shown = probe.load(std::memory_order_relaxed)) {
                shown(bytes.data(), bytes.size());
            }
        }

        slice<const byte> as_slice() const {
            return slice<const byte>(bytes);
        }
    };
}
