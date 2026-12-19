//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of S3 share: a server of the module on the loopback (over
// memory or a directory, by HTTP or HTTPS), a client of it, files of the
// test's own.
#pragma once

#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <unistd.h>

namespace s3_test {
    using namespace sgcl;
    namespace s3 = sgcl::net::s3;
    namespace http = sgcl::net::http;

    inline std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    inline std::string str(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    inline std::string run(const std::string& cmd) {
        return test_helpers::output_of(cmd);
    }

    // A directory of the test's own under the system's temporary one
    inline std::filesystem::path temp_dir(const std::string& name) {
        auto p = sgcl_test::temp_root() / ("sgcl-s3-" + name + "-" + std::to_string(::getpid()));
        std::filesystem::remove_all(p);
        std::filesystem::create_directories(p);
        return p;
    }

    // Deterministic bytes of a size: a pattern of the index
    inline std::string bytes_of(size_t n, unsigned seed = 1) {
        std::string s(n, '\0');
        uint32_t x = seed * 2654435761u + 1;
        for (size_t i = 0; i < n; ++i) {
            x = x * 1664525u + 1013904223u;
            s[i] = char(x >> 24);
        }
        return s;
    }

    inline span<const byte> as_bytes(const std::string& s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // A server of the module and a client of it: keys "demo" (admin) and
    // "reader" (read of every bucket); the options' further fields set by
    // the test before start()
    struct Fixture {
        s3::server_options so;
        optional<s3::storage> storage;
        optional<s3::server> server;
        http::server front;
        optional<http::test_server> ts;
        bool tls = false;
        bool http2 = false;   // the test server and its client over HTTP/2 (h2c without tls)

        Fixture() {
            so.keys.push_back(s3::key{"demo", "demo-secret", {}, true});
            so.keys.push_back(s3::key{"reader", "reader-secret", {{"*", s3::access::read}}, false});
        }

        void start(optional<s3::storage> st = nullopt) {
            storage = st ? *st : s3::storage::memory();
            server.emplace(*storage, so);
            front.max_body_bytes = 0;
            front.route("/", server->handler());
            http::test_server::options o;
            o.tls = tls;
            o.http2 = http2;
            ts.emplace(front, o);
        }

        sgcl::string url() const {
            return ts->url();
        }

        s3::client client(const char* access = "demo", const char* secret = "demo-secret") const {
            s3::options o;
            o.credentials.access_key = access;
            o.credentials.secret_key = crypto::secret_text(std::string_view(secret));
            o.http = ts->client();
            o.retries = 0;
            return s3::client(ts->url(), o);
        }

        ~Fixture() {
            if (server) {
                server->close();
            }
        }
    };
}
