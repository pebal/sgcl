//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/sockaddr.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <src/net/detail/sockaddr.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    bool unix_sockaddr(const string& path, SockAddr& out) noexcept {
        out = SockAddr();
        auto* s = reinterpret_cast<sockaddr_un*>(&out.storage);
        std::string_view p(path.data(), path.size());
        if (p.empty() || p.size() >= sizeof(s->sun_path) || p.find('\0') != std::string_view::npos) {
            return false;
        }
        s->sun_family = AF_UNIX;
        sgcl::detail::copy_bytes(s->sun_path, p.data(), p.size());
#ifdef __APPLE__
        s->sun_len = uint8_t(offsetof(sockaddr_un, sun_path) + p.size() + 1);
#endif
        out.size = socklen_t(offsetof(sockaddr_un, sun_path) + p.size() + 1);
        return true;
    }
}
