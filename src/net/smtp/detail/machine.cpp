//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/smtp/detail/machine.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/string.h>
#include <sgcl/net/smtp/envelope.h>
#include <src/net/smtp/detail/machine.h>

namespace sgcl::inline v1::net::smtp::detail {
    void ServerMachine::message_done(const smtp::reply& r) {
        if (r.code == 0) {
            _reply("250 2.0.0 OK: message accepted");
        } else {
            _reply(_reply_text(r));
        }
        _end_transaction();
    }

    void ServerMachine::tls_started() {
        env.tls = true;
        _scram.reset();
        env.helo = string();
        env.user = string();
        cfg.tls_offered = false;
        _greeted = false;
        _end_transaction();
    }
}
