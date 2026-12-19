//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::sasl's SCRAM on any bytes (libFuzzer's own buffer, its end the
// input's): the first byte picks the hash and the -PLUS binding, the rest
// is two parts at the first NUL. What must hold:
//   - the readers of the messages (attribute, unb64, saslprep,
//     unescape_name) on the input's own bytes never read past them, and a
//     name escaped reads back to itself;
//   - a server fed the two parts as the client's messages never lets a
//     proof in it did not make (no password is known to the input), and
//     every refusal is sasl_failed; a client fed them as the server's never
//     takes a signature (no server key is known to it);
//   - a client and a server with the two parts as the user and the
//     password succeed exactly when SASLprep takes both, the server's user
//     the client's;
//   - credentials text read (RFC 5803) writes back to text that reads to
//     the same credentials.
// Iteration counts past 10000 in a server-first part are passed over (the
// harness's time, not a fault). Built with libFuzzer (tests/fuzz/run.sh
// tests/net/fuzz/sasl_scram_fuzz.cpp) or replayed by the library's own
// driver (tests/fuzz/driver.cpp).
#include <sgcl/net/sasl.h>

#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace sasl = sgcl::net::sasl;
    namespace sd = sgcl::net::sasl::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool few_iterations(std::string_view msg) {
        auto i = sd::attribute(msg, 'i');
        return !i || (i->size() <= 5 && std::atoi(std::string(*i).c_str()) <= 10000);
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const sasl::scram_hash h = (data[0] & 1) ? sasl::scram_hash::sha256 : sasl::scram_hash::sha1;
    const bool plus = (data[0] & 2) != 0;
    std::string_view rest(reinterpret_cast<const char*>(data + 1), size - 1);
    size_t nul = rest.find('\0');
    std::string_view a = nul == std::string_view::npos ? rest : rest.substr(0, nul);
    std::string_view b = nul == std::string_view::npos ? std::string_view() : rest.substr(nul + 1);
    // the readers on the input's own bytes
    for (char name : {'r', 's', 'i', 'c', 'p', 'v', 'e', 'n', 'a', 'm'}) {
        if (auto v = sd::attribute(a, name)) {
            check(v->data() >= a.data() && v->data() + v->size() <= a.data() + a.size());
        }
    }
    (void)sd::unb64(a);
    auto prepped = sd::saslprep(a);
    if (auto u = sd::unescape_name(a)) {
        auto again = sd::unescape_name(sd::escape_name(*u));
        check(again && *again == *u);
    }
    // a server fed the parts: never lets the input in
    auto creds = sasl::scram_credentials::derive(string("pencil"), h, vector<byte>(4, byte(7)), 2);
    sasl::scram_server::options so;
    if (plus) {
        so.tls_exporter = vector<byte>(32, byte(1));
        so.plus_offered = true;
    }
    so.nonce = "srvnonce";
    sasl::scram_server srv(h, [creds](const string& user) -> optional<sasl::scram_credentials> {
        if (user == "user") {
            return creds;
        }
        return nullopt;
    }, so);
    auto sf = srv.first(a);
    if (sf) {
        auto fin = srv.final(b);
        check(!fin && !srv.authenticated());
        check(fin.error().code() == net::errc::sasl_failed);
    } else {
        check(sf.error().code() == net::errc::sasl_failed);
    }
    // a client fed the parts as the server's
    if (few_iterations(a)) {
        sasl::scram_client::options co;
        co.nonce = "clinonce";
        if (plus) {
            co.binding = sasl::channel_binding::tls_exporter;
            co.binding_data = vector<byte>(32, byte(1));
        }
        sasl::scram_client cli(h, string("user"), string("pencil"), co);
        (void)cli.first();
        auto cf = cli.final(a);
        if (cf) {
            auto v = cli.verify(b);
            check(!v && !cli.verified());
        } else {
            check(cf.error().code() == net::errc::sasl_failed);
        }
    }
    // a whole exchange of the parts as the user and the password
    {
        const bool ok_names = sd::saslprep(a).has_value() && sd::saslprep(b).has_value() && !sd::saslprep(a)->empty();
        optional<sasl::scram_credentials> theirs;
        if (sd::saslprep(b)) {
            theirs = sasl::scram_credentials::derive(b, h, vector<byte>(3, byte(9)), 1);
        }
        sasl::scram_server s2(h, [theirs](const string&) {
            return theirs;
        });
        sasl::scram_client c2(h, string(a), string(b));
        auto m1 = s2.first(c2.first());
        bool done = false;
        if (m1) {
            auto m2 = c2.final(*m1);
            if (m2) {
                auto m3 = s2.final(m2->as_string_view());   // the client-final, a crypto::secret_text (DESIGN 1006)
                if (m3) {
                    done = bool(c2.verify(*m3));
                }
            }
        }
        check(done == ok_names);
        if (done) {
            check(s2.authenticated() && c2.verified());
        }
    }
    // credentials text both ways
    auto p = sasl::scram_credentials::parse(a);
    if (p) {
        auto again = sasl::scram_credentials::parse(p->to_string().as_string_view());   // a secret_text: read where it lies
        check(again && again->to_string() == p->to_string());
        check(again->stored_key == p->stored_key && again->server_key == p->server_key && again->salt == p->salt && again->iterations == p->iterations);
    }
    (void)prepped;
    return 0;
}
