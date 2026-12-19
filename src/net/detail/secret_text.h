//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the two ways the clients of net
// get a secret from where a program gave it into the wiping storage of
// crypto::secret_text without a string of it on the way (RULES 3.17, DESIGN
// 761 Q9 and 770): a line of SASL joined from its pieces, and the password
// of a URL's userinfo percent-decoded.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/url.h>   // detail::url_unescape

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::detail {
    // The pieces, in order, as one secret: sized once and written straight
    // into the secret's storage (a PLAIN or XOAUTH2 initial response, the
    // "user:password" of a Basic credential)
    inline crypto::secret_text secret_concat(std::initializer_list<std::string_view> parts) noexcept {
        size_t n = 0;
        for (std::string_view p : parts) {
            n += p.size();
        }
        crypto::secret_bytes out(n);
        byte* at = out.as_span().data();
        for (std::string_view p : parts) {
            sgcl::detail::copy_bytes(at, p.data(), p.size());
            at += p.size();
        }
        return crypto::secret_text(std::move(out));
    }

    // The password of a URL's userinfo, escaped as the URL writes it, as a
    // secret: the URL is the program's value and keeps it as text (DESIGN
    // 761 Q9); the decoding's own string is zeroed before this returns, so
    // no decoded copy of it is left outside the secret
    inline crypto::secret_text url_password_secret(std::string_view escaped) noexcept {
        std::string plain = url_unescape(escaped);   // reserves its size once: no copy left behind by a growth
        crypto::secret_text out{std::string_view(plain)};
        crypto::detail::secure_zero(plain.data(), plain.size());
        return out;
    }
}
