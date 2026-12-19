//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/nats/types.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>

#include <sgcl/net/nats/types.h>
#include <src/net/detail/payload.h>
#include <string_view>

#include <cstddef>

namespace sgcl::inline v1::net::nats {
    message::message(const string& subject, span<const byte> data) noexcept
    : subject(subject), data(net::detail::payload_of(data)) {
    }

    message::message(const string& subject, string_view data) noexcept
    : subject(subject), data(net::detail::payload_of(std::string_view(data))) {
    }

    auto message::text() const -> string {
        return net::detail::payload_text(data);
    }

    auto message::header(string_view name) const -> string {
        for (auto& [n, v] : headers) {
            if (n.size() == name.size()) {
                bool same = true;
                for (size_t i = 0; i < n.size() && same; ++i) {
                    char a = n.as_string_view()[i], b = name[i];
                    a = char(a + (unsigned(a - 'A') < 26u) * 32);
                    b = char(b + (unsigned(b - 'A') < 26u) * 32);
                    same = a == b;
                }
                if (same) {
                    return v;
                }
            }
        }
        return string();
    }
}
