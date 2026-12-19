// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): W7 (package 1437), the unit that holds the body of
// Conn::_start_out (src/net/ssh/detail/conn.cpp at 307442f92, reduced): a write the transport refuses at once ends the
// connection inline (_out_done -> fail_with, which takes every channel's lock). Its summary for the driver names the
// member it reaches, so a unit that calls post() without this body (src/locks.cxx) is decided across units. Beside
// it the shape of conn.cpp's _post_eof: the EOF posted under the channel's lock, decided in this unit (the path of
// four functions, the refused write's branch among them). Each line with an "expect:" comment says what the lint must
// find on it; a line without one must give nothing.
#include "../sgcl/fixture/locks.hxx"

namespace sgcl::fixture_w7 {
    bool Conn::_start_out() {
        if (refuse < 0) {  // the transport refused the write at once: the connection ends here
            _out_done(refuse);
            return true;
        }
        return refuse == 0;
    }

    void post_eof(Conn* conn, Channel* c) {
        {
            std::lock_guard<std::mutex> g(c->m);
            if (c->close_out || c->closing) {
                return;
            }
            conn->post(c->remote_id);  // expect: W7: post -> _flush_now -> _start_out -> _out_done -> fail_with
        }
        conn->post(0);  // expect: none: the channel's lock let go of at its scope's end
    }
}
