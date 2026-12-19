//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/acme/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/acme/error.h>

#include <string>
#include <system_error>

namespace sgcl::inline v1::net::acme {
    const std::error_category& category() noexcept {
        static const detail::AcmeCategory instance;
        return instance;
    }
}

namespace sgcl::inline v1::net::acme {
    namespace detail {
        auto AcmeCategory::message(int c) const noexcept -> std::string {
            for (auto& t : problem_types) {
                if (int(t.code) == c) {
                    return std::string("acme: ") + t.text;
                }
            }
            switch (errc(c)) {
                case errc::unknown_problem: return "acme: a problem of an unknown type";
                case errc::malformed_response: return "acme: malformed response";
                case errc::unsupported: return "acme: not offered by the CA";
                case errc::order_invalid: return "acme: the order is invalid";
                case errc::authorization_invalid: return "acme: the authorization is invalid";
                case errc::no_challenge: return "acme: no challenge of a supported type";
                case errc::host_not_allowed: return "acme: the host is not allowed";
                default: break;
            }
            return "acme: unknown error";
        }
    }
}
