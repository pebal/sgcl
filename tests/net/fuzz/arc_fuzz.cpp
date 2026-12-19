//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ARC (RFC 8617) on any bytes; the first byte picks what the rest is, the
// second is flags:
//   0  a message: its ARC fields gathered by instance (each i= read), every
//      ARC-Seal's tags parsed (one that parses has a signature), every
//      ARC-Authentication-Results' payload parsed
//   1  a message sealed by net::arc with an Ed25519 key (the chain's
//      status from the flags): a message without a From field, with a
//      broken chain or 50 sets is malformed_message; a sealed one gathers
//      to one set more, complete, and its new seal parses and verifies
//      under the key over arc_seal_hash (no DNS); the verifier's one pass
//      over the sets (arc_seal_hashes) gives each seal of a chain whose
//      sets are all complete what arc_seal_hash gives it
// The message is a malloc'd block of exactly the input's bytes: a read
// past the end is ASan's to see. Built with libFuzzer
// (tests/fuzz/run.sh tests/net/fuzz/arc_fuzz.cpp) or replayed by the
// library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core/box.h>
#include <sgcl/net/smtp.h>
#include <src/net/arc_state.h>
#include <src/net/detail/mail_auth.h>
#include <tests/fuzz/input.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace ad = sgcl::net::arc::detail;
    namespace dk = sgcl::net::dkim::detail;
    namespace nd = sgcl::net::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const crypto::ed25519::private_key& key() {
        static const std::string seed(32, '\x2b');
        static const crypto::ed25519::private_key k = *crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), seed.size()));
        return k;
    }

    const net::dkim::signer& signer() {
        static const crypto::secret_bytes pem = key().to_pem().into_bytes();
        static const box<net::dkim::signer> s(std::in_place, string("example.org"), string("arc"), pem.as_span());
        return *s;
    }

    void read_message(std::string_view text) {
        sgcl_fuzz::exact in(text);
        auto split = nd::mail_split(in.view());
        vector<ad::ArcSet> sets;
        std::string why;
        if (!ad::arc_gather(split.fields, sets, why)) {
            check(!why.empty());
            return;
        }
        for (size_t i = 1; i < sets.size(); ++i) {
            if (sets[i].as != SIZE_MAX) {
                auto seal = ad::arc_parse_seal(ad::arc_value(split.fields[sets[i].as]));
                check(seal.ok ? !seal.b.empty() && seal.why.empty() : !seal.why.empty());
            }
            if (sets[i].aar != SIZE_MAX) {
                std::string_view v = ad::arc_value(split.fields[sets[i].aar]);
                (void)net::smtp::authentication_results::parse(v.substr(v.find(';') + 1));   // read where it lies (DESIGN 975)
            }
        }
    }

    void seal(std::string_view text, uint8_t flags) {
        sgcl_fuzz::exact in(text);
        net::smtp::authentication_results results;
        results.authserv_id = "mx.example.org";
        results.results.push_back({"dkim", flags & 1 ? "pass" : "fail", "", {}});
        net::arc::seal_options o;
        o.oversign = (flags & 2) != 0;
        o.header = flags & 4 ? net::dkim::canonicalization::simple : net::dkim::canonicalization::relaxed;
        o.time = time::datetime::from_unix(1800000000, time::zone::utc());
        auto chain = flags & 8 ? net::arc::status::fail : flags & 16 ? net::arc::status::none : net::arc::status::pass;
        auto sealed = ad::arc_seal(in.view(), signer(), results, chain, o);
        if (!sealed) {
            check(sealed.error().code() == net::errc::malformed_message);
            return;
        }
        dk::DkimText t(sealed->as_string_view());
        auto split = nd::mail_split(t.view);
        vector<ad::ArcSet> sets;
        std::string why;
        check(ad::arc_gather(split.fields, sets, why));
        const size_t n = sets.size() - 1;
        check(n >= 1 && sets[n].aar != SIZE_MAX && sets[n].ams != SIZE_MAX && sets[n].as != SIZE_MAX);
        auto s = ad::arc_parse_seal(ad::arc_value(split.fields[sets[n].as]));
        check(s.ok && s.cv == (n == 1 ? net::arc::status::none : chain));
        auto hh = ad::arc_seal_hash(split.fields, sets, n, split.fields[sets[n].as].raw);
        check(key().public_key().verify(span<const byte>(hh.data(), hh.size()), span<const byte>(s.b.data(), s.b.size())));
        bool complete = true;
        for (size_t i = 1; i <= n; ++i) {
            complete = complete && sets[i].aar != SIZE_MAX && sets[i].ams != SIZE_MAX && sets[i].as != SIZE_MAX;
        }
        if (complete) {
            auto all = ad::arc_seal_hashes(split.fields, sets, n);
            check(all.size() == n + 1);
            for (size_t i = 1; i <= n; ++i) {
                auto one = ad::arc_seal_hash(split.fields, sets, i, split.fields[sets[i].as].raw);
                check(std::equal(one.data(), one.data() + one.size(), all[i].data()));
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 2), size - 2);
    switch (data[0] % 2) {
        case 0: read_message(text); break;
        case 1: seal(text, data[1]); break;
    }
    return 0;
}
