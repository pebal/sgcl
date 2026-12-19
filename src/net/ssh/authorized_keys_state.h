//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/ssh/authorized_keys.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <sgcl/net/ssh/authorized_keys.h>
#include <sgcl/net/ssh/keys.h>
#include <ctime>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::ssh {
    namespace detail {
        struct AuthorizedKeysState {
            vector<authorized_keys::entry> entries;
            // the lines whose options sshd's parser refuses, by their index in
            // entries, ascending (DESIGN 1485): find() gives such a line,
            // allows() lets no one in by it
            vector<size_t> refused;
        };

        // A place a forwarding may go, from a line's permitopen="host:port"
        // or permitlisten="[host:]port" (package 1490)
        struct ForwardPermit {
            string_slice host;      // as written, its brackets off, a piece of the option's value; permitopen's "*" any host, permitlisten's a pattern of * and ?
            bool any_host = false;  // permitlisten's without a host: every host
            uint32_t port = 0;      // 0: "*", any port
        };

        // What a line's options hold a login to, read in the line's order
        // (sshd's, run as the oracle: restrict,pty gives a terminal,
        // pty,restrict none)
        struct LineLimits {
            uint8_t permits = PermitAll;   // the certificate's bits (keys.h): restrict clears the four, no-* one, the widening flags set it again
            bool forced = false;           // command="…" (an empty one too)
            string command;
            vector<ForwardPermit> open;     // permitopen's; empty: none given
            vector<ForwardPermit> listen;   // permitlisten's; empty: none given
            vector<pair<string, string>> environment;   // the first of each name, in the line's order
        };

        // Whether sshd(8)'s parser reads the line's options (a name it
        // knows, a flag with no value, a value it reads, the options it
        // counts once): what allows() refuses a line for, run over a line
        // the program made (an option's "=" read from its name: a flag's
        // empty value is no value, a valued option's empty value an empty one)
        SGCL_API bool line_reads(const authorized_keys::entry& e) noexcept;

        // The limits of a line that reads (line_reads)
        SGCL_API LineLimits line_limits(const authorized_keys::entry& e);

        // Whether a direct-tcpip to the host and port is among permitopen's
        // places: the host as written ("*" any), the port equal ("*" any)
        SGCL_API bool open_permitted(const vector<ForwardPermit>& places, std::string_view host, uint32_t port) noexcept;

        // Whether a tcpip-forward at the host and port is among
        // permitlisten's places: no host any host, else the place's host a
        // pattern of * and ?, its case kept, matched against the requested
        // host lowercased (ASCII), as sshd does; the port equal (port 0 only
        // by "*"). A requested host over 255 bytes is tried against no
        // pattern: only a place without a host or the host "*" lets it
        // through (no host name is longer; a pattern's work stays bounded)
        SGCL_API bool listen_permitted(const vector<ForwardPermit>& places, std::string_view host, uint32_t port) noexcept;
    }
}
