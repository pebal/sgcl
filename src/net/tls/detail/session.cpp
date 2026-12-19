//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/session.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <src/net/tls/detail/session.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::tls::detail {
    string session_key(const string& server_name, uint16_t port, const vector<string>& alpn, std::string_view trust) noexcept {
        std::string k;
        sgcl::detail::append_key_part(k, server_name.as_string_view());
        sgcl::detail::append_key_part(k, std::to_string(port));
        sgcl::detail::append_key_part(k, std::to_string(alpn.size()));
        for (const string& p : alpn) {
            sgcl::detail::append_key_part(k, p.as_string_view());
        }
        sgcl::detail::append_key_part(k, trust);
        return string(std::string_view(k));
    }
}
