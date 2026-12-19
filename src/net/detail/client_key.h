//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    // A name kept as itself in a client's key, at most this many bytes
    inline constexpr size_t ClientKeyText = 64;

    // The key of a client's row in a server's table of shares (DESIGN 1248,
    // round 1: the MQTT broker's clients, the WebDAV server's dead
    // properties): `kind`, the server's short tag of what the name is
    // ("u:" a user, "a:" an address, "p:" a principal), and the name as it
    // came, kept as itself up to ClientKeyText bytes; a longer one as '#'
    // and the hex of its SHA-256 (65 bytes), so a row's key costs at most
    // kind + 65 bytes whatever the length of the name a peer chose. The two
    // forms never meet (a name kept as itself is at most 64 bytes); two long
    // names share a key only if their SHA-256s collide
    SGCL_API std::string client_key(std::string_view kind, std::string_view name);
}
