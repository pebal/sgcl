//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's UPDATE client's reading of answers (src/net/detail/dns_update.h)
// and TSIG (src/net/detail/tsig.h), and the TSIG key's text forms, on any
// bytes. The first byte picks: odd, the rest is an answer to a fixed signed
// update (id 0x1234, a fixed key and request MAC); even, the rest is a key's
// text. What must hold:
//
// - an answer is taken (done) only with the update's id, QR and opcode 5;
//   for a signed update, a successful outcome only when the answer's TSIG
//   verifies under the key over the request's MAC (tsig_check ok) — an
//   unsigned or forged answer is waited past, never the outcome (RFC 8945
//   §5.4) — and its TSIG error is none;
// - a key that reads writes back (to_string) to one that reads to the same
//   name, algorithm and secret (the MACs of one message equal), the
//   secret's base64 in the written clause decoding by encoding's codec to
//   the key's bytes; every line and last word of a key's text decodes
//   through net's constant-time road as through the codec (DESIGN 1582).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/dns_update_client_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns.h>
#include <sgcl/time/datetime.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dns_update.h>
#include <src/net/detail/tsig.h>
#include <sgcl/encoding/base64.h>
#include <tests/net/fuzz/secret_text_same.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    const tracked_ptr<nd::TsigKeyState>& key() {
        static root_ptr<nd::TsigKeyState>* k = [] {
            tracked_ptr<nd::TsigKeyState> s = make_tracked<nd::TsigKeyState>();
            nd::dns_name_from_text("fuzz-key.", s->name);
            s->name_text = "fuzz-key.";
            s->algorithm = net::dns::tsig_algorithm::hmac_sha256;
            s->secret.assign(32, 0x42);
            return new root_ptr<nd::TsigKeyState>(s);
        }();
        return k->ptr();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    if (data[0] & 1) {
        uint8_t request_mac[32];
        std::memset(request_mac, 0x11, sizeof request_mac);
        const uint8_t* m = data + 1;
        const size_t n = size - 1;
        nd::UpdateReply r = nd::update_read(m, n, 0x1234, key(), request_mac, sizeof request_mac);
        if (r.done) {
            check(n >= 12 && m[0] == 0x12 && m[1] == 0x34 && (m[2] & 0x80) && ((m[2] >> 3) & 0xF) == 5);
            if (!r.truncated && r.outcome) {
                nd::TsigRecord t;
                check(nd::tsig_check(m, n, *key(), request_mac, sizeof request_mac, sgcl::time::detail::now_nanos() / 1000000000, t) == nd::TsigCheck::ok);
                check(t.error == 0 && (m[3] & 0xF) == 0);
            }
        }
        // unsigned: an answer with the id read for its rcode alone
        nd::UpdateReply u = nd::update_read(m, n, 0x1234, tracked_ptr<nd::TsigKeyState>(), nullptr, 0);
        if (u.done && !u.truncated) {
            check(bool(u.outcome) == ((m[3] & 0xF) == 0));
        }
        return 0;
    }
    // the key text read where libFuzzer's buffer holds it, exactly its size: no managed copy (RULES 7)
    sgcl_fuzz_secret_text::base64_lines(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));
    auto k = net::dns::tsig_key::parse(std::string_view(reinterpret_cast<const char*>(data + 1), size - 1));
    if (!k) {
        return 0;
    }
    const auto clause = k->to_string();
    auto back = net::dns::tsig_key::parse(clause.as_string_view());
    check(bool(back));
    const auto& a = *nd::DnsAccess::key_state(*k);
    const auto& b = *nd::DnsAccess::key_state(*back);
    check(a.name == b.name && a.algorithm == b.algorithm && a.secret == b.secret);
    const std::string_view c = clause.as_string_view();
    const size_t from = c.find("secret \"") + 8, to = c.find('"', from);
    auto want = sgcl::encoding::base64::standard.decode(c.substr(from, to - from));
    check(want.has_value() && want->size() == a.secret.size() && std::equal(want->begin(), want->end(), reinterpret_cast<const sgcl::byte*>(a.secret.data())));
    return 0;
}
