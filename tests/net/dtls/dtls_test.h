//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The DTLS tests' configs: tests/net/tls_testdata's identities (localhost,
// signed by "sgcl test CA") and roots
#include <tests/source_root.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/net.h>
#include <sgcl/net/tls.h>

#include <fstream>
#include <iterator>
#include <string>

namespace dtls_test {
    namespace tls = sgcl::net::tls;

    inline std::string testdata() {
        return (source_root() / "tests/net/tls_testdata").string() + "/";
    }

    inline std::string slurp(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    inline tls::identity identity(const std::string& leaf = "ecdsa") {
        return tls::identity(sgcl::string(slurp(testdata() + leaf + ".pem")), sgcl::string(slurp(testdata() + leaf + ".key")).as_span());
    }

    inline tls::config server(const std::string& leaf = "ecdsa") {
        tls::config c;
        c.identities = {identity(leaf)};
        return c;
    }

    inline tls::config client() {
        tls::config c;
        c.roots = sgcl::crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata() + "ca.pem")));
        c.server_name = sgcl::string("localhost");
        return c;
    }

    inline std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }
}
