//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the guards the mail clients
// and servers (imap, pop3, smtp) hold over their SCRAM exchange (RULES
// 3.17, DESIGN 770, 975)
#include <sgcl/core/aliases.h>
#include <sgcl/net/sasl.h>

namespace sgcl::inline v1::net::detail {
    // The exchange's prepared password zeroed on every way the client's
    // SCRAM path ends: once final() has run, nothing is left; before it (a
    // write or a read that fails, the connection's end, the server's
    // refusal) this is the zeroing that does not wait for the sweep. Held in
    // the client's frame after the exchange it guards, so it ends first; in
    // a frame the collector sweeps, scram_end leaves a state dying in the
    // same sweep to its own destructor (RULES 3.8)
    struct ScramEnded {
        const sasl::scram_client* c;

        ~ScramEnded() {
            if (c) {
                sasl::detail::scram_end(*c);
            }
        }
    };

    // The server's side: the user's keys, which the state holds from
    // first() to final(), dropped on every way the exchange ends before
    // final() (the client's "*", a message that does not decode, the
    // connection's end), not left to the sweep. In a coroutine's frame, held
    // after the exchange it guards
    struct ScramServerEnded {
        const sasl::scram_server& s;

        ~ScramServerEnded() {
            sasl::detail::scram_end(s);
        }
    };

    // A server's exchange held in an optional (pop3's session, smtp's
    // machine) ended and let go: its keys dropped now
    inline void end_scram(optional<sasl::scram_server>& s) noexcept {
        if (s) {
            sasl::detail::scram_end(*s);
            s.reset();
        }
    }
}
