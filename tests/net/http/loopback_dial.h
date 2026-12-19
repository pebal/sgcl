//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The http client's dial of a test that keeps a name in its URLs while its
// servers listen on 127.0.0.1 (DESIGN 1482, tests/net/loopback_target.h): a
// host the test names apart from another (a cookie's host, a redirect to
// another host, the name a certificate is checked against) is a name, and
// the connection goes to the address the listener holds. The client's
// `dial` gives the transport and the client lays TLS over it for https://
// with the URL's host as the server name (Go's DialContext), so nothing but
// the address dialled changes: the URL, the Host field, the cookies, the
// credentials' and the certificate's checks see the name.
#pragma once

#include <sgcl/net/http/client.h>
#include <sgcl/net/socket.h>

#include <string>
#include <string_view>

namespace sgcl_test {
    // A dial that reaches 127.0.0.1 at the URL's port, whatever host the URL
    // names: `c.dial = sgcl_test::dial_loopback_v4();`
    inline sgcl::net::http::dial_function dial_loopback_v4() {
        return [](const sgcl::net::url& u, sgcl::async::stop_token stop) -> sgcl::async::task<sgcl::expected<sgcl::net::connection, sgcl::io::error>> {
            co_return co_await sgcl::net::tcp::async_connect(sgcl::string("127.0.0.1:" + std::to_string(u.effective_port())), stop);
        };
    }

    // "<scheme>://<name>:<port><path>": a URL by a name, for a client whose
    // dial is dial_loopback_v4() (a client without it dials the name)
    inline sgcl::string named_url(std::string_view scheme, std::string_view name, int port, std::string_view path = {}) {
        return sgcl::string(std::string(scheme) + "://" + std::string(name) + ":" + std::to_string(port) + std::string(path));
    }
}
