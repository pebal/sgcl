//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/tls/detail/messages.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/net/tls/detail/messages.h>
#include <src/net/tls/detail/types.h>

#include <cstddef>

namespace sgcl::inline v1::net::tls::detail {
    auto PreSharedKeys::identity(size_t i) const noexcept -> PskIdentity {
        Reader r(identities);
        PskIdentity id;
        for (size_t k = 0; k <= i; ++k) {
            (void)r.vec16(id.identity, 1, 0xFFFF);
            (void)r.u32(id.obfuscated_age);
        }
        return id;
    }

    void write_new_session_ticket(Builder& w, const NewSessionTicket& t) noexcept {
        auto m = w.message(HandshakeType::new_session_ticket);
        w.u32(t.lifetime);
        w.u32(t.age_add);
        {
            auto n = w.block8();
            w.bytes(t.nonce);
        }
        {
            auto k = w.block16();
            w.bytes(t.ticket);
        }
        auto x = w.block16(0xFFFE);
        write_raw(w, t.extensions);
    }
}
