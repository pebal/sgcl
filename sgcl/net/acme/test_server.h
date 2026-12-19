//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>

// An ACME server on the loopback for tests (what Pebble is to Let's
// Encrypt), written from RFC 8555: the directory, nonces, accounts (External
// Account Binding, key rollover, deactivation), orders of DNS names,
// wildcards and IP addresses, authorizations and the three challenges
// validated for real (http-01 and tls-alpn-01 at the ports the options
// name, every name at the loopback; dns-01 through a lookup the test gives),
// finalization of a CSR, certificates issued by a CA of its own (a root and
// an intermediate made at the start, alternate chains under further roots
// on request), revocation, renewal information (RFC 9773), and faults on
// demand: a problem the next requests are answered with.
namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct TestServerState;
    }

    class test_server {
    public:
        // What the server is and how it validates
        struct options {
            string address = string("127.0.0.1:0");          // where it listens (a port of the system's choice by default)
            bool tls = false;                                 // the API over https, its certificate from its own CA (roots())
            string validation_host = string("127.0.0.1");    // where every name is validated
            uint16_t http_port = 80;                          // http-01: http://name:http_port/.well-known/acme-challenge/
            uint16_t tls_port = 443;                          // tls-alpn-01: name:tls_port, ALPN acme-tls/1
            function<async::task<expected<vector<string>, io::error>>(const string&)> lookup_txt;   // dns-01: the TXT records of a name; empty: none
            bool skip_validation = false;                     // every challenge answered is valid at once
            bool reuse_authorizations = false;                // a valid authorization of the account reused by a new order
            duration certificate_lifetime = 90 * 24 * hour;
            duration processing_time = duration::zero();      // finalize answers processing (with Retry-After) this long
            string terms_of_service;                          // non-empty: in the directory, agreeing required
            bool require_external_account = false;
            vector<external_account> external_accounts;       // the bindings taken (key id and base64url HMAC key)
            int alternate_chains = 0;                         // more chains of each certificate, under roots of their own
            bool renewal_info = true;                         // renewalInfo (RFC 9773) in the directory
            ordered_map<string, string> profiles;             // the profiles offered (name, description)
        };

        // A server listening at once, with the default options
        SGCL_API test_server();

        SGCL_API explicit test_server(const options& o);

        // Not copied: the object is the server, which stops when it is
        // destroyed (or at close()); a move hands it on and leaves the
        // source moved-from: no URL, close() does nothing
        SGCL_API test_server(const test_server&) = delete;
        test_server& operator=(const test_server&) = delete;

        SGCL_API test_server(test_server&& o) noexcept;

        SGCL_API test_server& operator=(test_server&& o) noexcept;

        SGCL_API ~test_server();

        // The URL of the directory, the client's one argument
        SGCL_API string directory_url() const noexcept;

        // The roots of the CA (every chain's), for verifying what it issues
        // and, with options::tls, its own certificate
        SGCL_API crypto::x509::certificate_pool roots() const noexcept;

        // The next `count` signed requests to `resource` (new-account,
        // new-order, order, authz, chall, finalize, cert, revoke-cert,
        // key-change; empty: any) answered with the problem of `code`, a
        // Retry-After of `retry_after` with it when not zero
        SGCL_API void fail_next(errc code, int count = 1, const string& resource = {}, duration retry_after = duration::zero()) const;

        // The window renewalInfo suggests for every certificate from now on
        // (by default the last third of its life)
        SGCL_API void set_renewal_window(const time::datetime& start, const time::datetime& end) const;

        // Whether the CA revoked the certificate
        SGCL_API bool revoked(const crypto::x509::certificate& cert) const noexcept;

        // The orders made so far
        SGCL_API size_t orders() const noexcept;

        // The certificates issued so far
        SGCL_API size_t certificates() const noexcept;

        // Listening stopped, the connections closed
        SGCL_API void close() const;

    private:
        tracked_ptr<detail::TestServerState> _s;
    };

    namespace detail {

        struct TestServerState;   // src/net/acme/test_server_state.h (the library's alone)
    }
}

namespace sgcl::inline v1::net::acme::detail {
    // --- the handlers ------------------------------------------------------------

    SGCL_API async::task<> ts_new_account(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_account(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_new_order(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_order(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_authz(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_chall(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_finalize(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_cert(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_revoke(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API async::task<> ts_key_change(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API void ts_renewal_info(tracked_ptr<TestServerState> s, http::request req, http::response_writer w);

    SGCL_API void ts_directory(tracked_ptr<TestServerState> s, http::response_writer w);
}

namespace sgcl::inline v1::net::acme {
    inline test_server::test_server()
    : test_server(options()) {
    }

}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::acme::test_server) == 8);
    static_assert(alignof(sgcl::net::acme::test_server) == 8);
    static_assert(sizeof(sgcl::net::acme::test_server::options) == 192);
    static_assert(alignof(sgcl::net::acme::test_server::options) == 8);
}
#endif
// ABI layout end
