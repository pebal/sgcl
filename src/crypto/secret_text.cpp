//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text form of a secret, crypto::secret_text (sgcl/crypto/secret.h,
// DESIGN 761): the bodies that are not hot, and [REDACTED], the text form
// of every secret (DESIGN 625)
#include <sgcl/core/aliases.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/txt/format.h>

namespace sgcl::inline v1::crypto {
    secret_text::secret_text(const secret_text& other) noexcept
    : _bytes(other._bytes.clone()) {
    }

    secret_text& secret_text::operator=(const secret_text& other) noexcept {
        if (this != &other) {
            _bytes = other._bytes.clone();   // the old bytes zeroed by the move-assignment's release
        }
        return *this;
    }

    secret_text secret_text::clone() const noexcept {
        return secret_text(*this);
    }

    // A move from an empty one: the block (or the inline bytes) zeroed and
    // the block freed, nothing kept
    void secret_text::clear() noexcept {
        _bytes = secret_bytes();
    }

    bool operator==(const secret_text& a, const secret_text& b) noexcept {
        return a._bytes == b._bytes;
    }

    bool secret_text::equals(string_view text) const noexcept {
        const span<const byte> other(reinterpret_cast<const byte*>(text.data()), text.size());
        return _bytes.size() == text.size() && constant_time::equal(_bytes.as_span(), other);
    }

    namespace detail {
        void write_redacted(txt::format_sink& out) noexcept {
            out.put("[REDACTED]", 10);
        }
    }
}
