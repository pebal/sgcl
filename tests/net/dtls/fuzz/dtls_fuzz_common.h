//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The DTLS harnesses' settings (the TLS harnesses' fixed identities and
// keys, tests/net/fuzz/tls_fuzz_settings.h) in DTLS mode, and the cookie jar
// of the tests' (its cookie: a tag and the info)
#include <tests/net/fuzz/tls_fuzz_settings.h>
#include <src/net/tls/detail/dtls.h>
#include <src/net/tls/detail/dtls_record.h>

#include <algorithm>
#include <cstdint>
#include <vector>

namespace dtls_fuzz {
    namespace td = sgcl::net::tls::detail;

    inline void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Jar {
        static size_t make(void*, const uint8_t* info, size_t n, uint8_t* out) {
            out[0] = 0xC0;
            out[1] = 0x0C;
            std::copy(info, info + n, out + 2);
            return n + 2;
        }

        static td::CookieCheck check(void*, const uint8_t* c, size_t n, uint8_t* info, size_t& size) {
            if (n < 2 || c[0] != 0xC0 || c[1] != 0x0C || n - 2 > 64) {
                return td::CookieCheck::invalid;   // answered: 1.2 a fresh HelloVerifyRequest, 1.3 illegal_parameter
            }
            size = n - 2;
            std::copy(c + 2, c + n, info);
            return td::CookieCheck::taken;
        }
    };

    inline td::ServerSettings server(uint8_t mode) {
        td::ServerSettings s = tls_fuzz::server_settings(mode);
        s.dtls = true;
        s.cookies.make = &Jar::make;
        s.cookies.check = &Jar::check;
        s.srtp_profiles = {0x0001, 0x0007};
        return s;
    }

    inline td::ClientSettings client(bool tls12) {
        td::ClientSettings s;
        s.dtls = true;
        s.compatibility_mode = false;
        s.insecure_skip_verify = true;
        s.server_name = sgcl::string("example.test");
        s.tls12 = tls12;
        s.ciphers = {0x1301, 0x1302, 0x1303, 0xC02B, 0xCCA9, 0xC02C, 0xC02F};
        s.srtp_profiles = {0x0007, 0x0001};
        return s;
    }

    // The input cut into datagrams: each a 2-byte length and its bytes
    inline std::vector<std::vector<uint8_t>> datagrams(const uint8_t* p, size_t n) {
        std::vector<std::vector<uint8_t>> out;
        size_t at = 0;
        while (n - at >= 2 && out.size() < 64) {
            const size_t len = std::min<size_t>(size_t(p[at]) << 8 | p[at + 1], n - at - 2);
            out.emplace_back(p + at + 2, p + at + 2 + len);
            at += 2 + len;
        }
        return out;
    }

    // What every datagram an engine writes must be: within the MTU, records that frame to its end
    inline void check_out(const td::DtlsEngine& e, size_t mtu) {
        for (const auto& d : e.out) {
            check(d.size() <= mtu);
            size_t at = 0;
            td::DtlsRecord r;
            while (td::dtls_next_record(d.data(), d.size(), at, 0, r)) {
            }
            check(at == d.size());
        }
    }
}
