//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/server_state.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/imap/types.h>
#include <src/net/imap/detail/server_state.h>
#include <src/net/imap/detail/server_state_state.h>

#include <mutex>

namespace sgcl::inline v1::net::imap::detail {
    constinit thread_local bool hub_change = false;

    void Hub::added_written(const stored_message& s, vector<function<void()>>& wakes) {
        if (s.uid_validity && s.uid_validity != uid_validity) {
            return;
        }
        added(s, wakes);
    }

    ChangeGuard::ChangeGuard(ServerImpl& srv, const string& user, const string& name, bool under, bool mark)
    : _srv(srv) {
        _id = srv.change_begin(user, name, under, _marked, !mark);
        if (!mark) {
            _marked.clear();
        }
        for (const auto& h : _marked) {
            std::lock_guard<std::mutex> g(h->m);
            ++h->changing;
        }
    }

    ChangeGuard::~ChangeGuard() {
        for (const auto& h : _marked) {
            std::lock_guard<std::mutex> g(h->m);
            --h->changing;
        }
        _srv.change_end(_id, _done);
    }

    WriteGuard::WriteGuard(ServerImpl& srv, const string& user, const string& name)
    : _srv(srv)
    , ticket(srv.write_begin(user, name)) {
    }

    WriteGuard::~WriteGuard() {
        _srv.write_end(ticket);
    }
}
