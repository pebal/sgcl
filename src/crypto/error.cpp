//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/crypto/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/core/detail/text_checks.h>   // escape_controls (RULES 4 "Errors")

#include <string>
#include <system_error>

namespace sgcl::inline v1::crypto {
    namespace detail {
        auto CryptoCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::authentication: return "message authentication failed";
                case errc::invalid_key: return "invalid key";
                case errc::invalid_signature: return "invalid signature";
                case errc::malformed: return "malformed data";
                case errc::unsupported: return "unsupported algorithm or parameter";
                case errc::verification: return "verification failed";
                case errc::expired: return "expired";
                case errc::not_yet_valid: return "not yet valid";
                case errc::not_found: return "not found";
                case errc::unavailable: return "the system's keyring is unavailable";
                case errc::closed: return "the key was closed";
            }
            return "unknown crypto error";
        }
    }

    auto error::message() const noexcept -> string {
        std::string m;
        if (_offset != 0) {
            m = "offset ";
            m += std::to_string(_offset);
            m += ": ";
        }
        if (!_detail.empty()) {
            sgcl::detail::append_escaped_controls(m, _detail.as_string_view());
        } else {
            m += crypto_category().message(static_cast<int>(_code));
        }
        return string(m);
    }
}

namespace sgcl::inline v1::crypto {
    const std::error_category& crypto_category() noexcept {
        static const detail::CryptoCategory instance;
        return instance;
    }
}
