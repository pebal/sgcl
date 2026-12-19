//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the declarations of sgcl/net/tls/error.h
// the library alone uses (DESIGN 571 addenda)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/error.h>
#include <sgcl/io/error.h>

#include <sgcl/net/tls/error.h>
#include <src/net/tls/detail/types.h>
#include <string>

#include <system_error>

namespace sgcl::inline v1::net::tls {
    namespace detail {
        SGCL_API const char* alert_text(int a) noexcept;

        SGCL_API const char* reason_text(int r) noexcept;

        class TlsCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "tls";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }
    namespace detail {
        inline io::error local_error(AlertDescription d, const string& op, const string& what) noexcept {
            return io::error(error_code(int(d), category()), op, what);
        }

        inline io::error remote_error(AlertDescription d, const string& op, const string& what) noexcept {
            return io::error(error_code(256 + int(d), category()), op, what);
        }

        // An alert of the server before its hello (in the clear; a server
        // without TLS 1.3 among the senders)
        inline io::error before_hello_error(AlertDescription d, const string& op, const string& what) noexcept {
            return io::error(error_code(1024 + int(d), category()), op, what);
        }

        inline io::error certificate_error(crypto::x509::reason r, const string& op, const string& what) noexcept {
            return io::error(error_code(512 + int(r), category()), op, what);
        }
    }
}
