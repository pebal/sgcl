//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's DNSSEC pieces and the validator's edges, on a world signed here
// by a test-only signer (Ed25519, the signed data of RFC 4034 §3.1.8.1
// written apart from the library's) and handed to the validator through its
// fetch function: key tags and DS digests against BIND's dnssec-keygen and
// dnssec-dsfromkey, the root's anchors against unbound-anchor; the verdicts
// of answers that must not pass (an unsigned RRset beside signed ones, an
// answer for another name, a revoked key, expired and future signatures);
// unknown algorithms, NSEC3 iterations past 50, negative trust anchors, an
// anchor as a DNSKEY; the cache, its expiry and its size; concurrent
// validations joining one fetch; a fetch that validates through the same
// validator (no lock across a fetch); the budgets (a thousand RRSIGs over
// colliding key tags: work bounded; a chain of aliases past 16; a deep
// name on a 128 KB stack); the EDE codes and the TTL cap.
#include <tests/types.h>
#include <tests/common/linearity.h>
#include <tests/common/memory_meter.h>
#include <tests/common/small_stack.h>
#include <tests/net/bind_named.h>
#include <tests/net/dnssec_signer.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/crypto.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net/net.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dnssec.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <time.h>
#include <vector>

namespace {
    using sgcl::net::dns;
    namespace nd = sgcl::net::detail;
    using Bytes = std::vector<uint8_t>;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    using namespace dnssec_signer;

    uint32_t now32() {
        return uint32_t(sgcl::time::detail::now_nanos() / 1000000000);
    }

    // The world the validator fetches from: the root and example., each one key (257) signing everything
    struct World {
        Key root, ex;
        std::map<std::pair<std::string, uint16_t>, Bytes> answers;
        std::atomic<int> fetches{0};
        std::atomic<int> failing{-1};    // a type whose fetches fail (an upstream down)
        uint32_t inception = 0, expiration = 0;
        int slow_ms = 0;                 // a fetch that takes this long (the joins of concurrent validations)

        World() {
            inception = now32() - 3600;
            expiration = now32() + 86400;
            const nd::DnsName dot = N("."), example = N("example.");
            answers[{".", 48}] = message(dot, 48, 0, signed_set(root, dot, {rr(dot, 48, root.rdata, 3600)}, inception, expiration));
            answers[{"example.", 43}] = message(example, 43, 0, signed_set(root, dot, {rr(example, 43, ds_of(example, ex))}, inception, expiration));
            answers[{"example.", 48}] = message(example, 48, 0, signed_set(ex, example, {rr(example, 48, ex.rdata, 3600)}, inception, expiration));
            // example.'s denials: its SOA, an NSEC at the apex (to www.example.) and one at www (to the apex)
            soa = signed_set(ex, example, {rr(example, 6, Bytes(22, 0))}, inception, expiration);
            auto nsec = [&](const nd::DnsName& owner, const nd::DnsName& next, Bytes bitmap) {
                Bytes rd(next.bytes, next.bytes + next.size);
                rd.insert(rd.end(), bitmap.begin(), bitmap.end());
                return signed_set(ex, example, {rr(owner, 47, rd)}, inception, expiration);
            };
            // apex: SOA NS DNSKEY RRSIG NSEC (types 2, 6, 46, 47, 48); www: A TXT RRSIG NSEC (1, 16, 46, 47)
            apex_nsec = nsec(example, N("www.example."), Bytes{0, 7, 0x22, 0, 0, 0, 0, 0x03, 0x80});
            www_nsec = nsec(N("www.example."), example, Bytes{0, 6, 0x40, 0x00, 0x80, 0, 0, 0x03});
        }

        std::vector<Rr> soa, apex_nsec, www_nsec;
        std::string cut;                 // an unsigned delegation below example. ("child.example."), or none

        // The NSEC at the cut: NS RRSIG NSEC, no DS (a delegation without DS)
        std::vector<Rr> cut_nsec() {
            const nd::DnsName c = N(cut), www = N("www.example.");
            Bytes rd(www.bytes, www.bytes + www.size);
            rd.insert(rd.end(), {0, 6, 0x20, 0, 0, 0, 0, 0x03});
            return signed_set(ex, N("example."), {rr(c, 47, rd)}, inception, expiration);
        }

        // A DS question below example.: www exists without DS (NODATA), the cut a delegation without DS
        // (NODATA, its NSEC), anything else does not exist
        Bytes ds_denial(const std::string& name) {
            const nd::DnsName q = N(name);
            std::vector<Rr> auth = soa;
            if (!cut.empty() && name == cut) {
                for (auto& r : cut_nsec()) {
                    auth.push_back(r);
                }
                return message(q, 43, 0, {}, auth);
            }
            if (!cut.empty() && name.size() > cut.size() && name.compare(name.size() - cut.size() - 1, cut.size() + 1, "." + cut) == 0) {
                return message(q, 43, 2, {}, {});   // below the cut: the child's (unsigned) server, a failure here
            }
            const bool www = name == "www.example.";
            for (auto& r : www ? www_nsec : apex_nsec) {
                auth.push_back(r);
            }
            return message(q, 43, www ? 0 : 3, {}, auth);
        }

        // fetch_function's body: the answer kept for (name, type), a failure, or the server's NXDOMAIN-less empty answer
        async::task<expected<vector<byte>, io::error>> get(string name, dns::type t) {
            fetches.fetch_add(1);
            if (slow_ms) {
                co_await async::sleep(slow_ms * millisecond);
            }
            if (int(t) == failing.load()) {
                co_return unexpected(io::error(error_code(ETIMEDOUT, std::system_category()), "fetch", name));
            }
            std::string n(name.as_string_view());
            if (t == dns::type::ds && n != "example." && n.size() > 8 && n.compare(n.size() - 9, 9, ".example.") == 0) {
                Bytes d = ds_denial(n);
                co_return vector<byte>(reinterpret_cast<const byte*>(d.data()), reinterpret_cast<const byte*>(d.data() + d.size()));
            }
            auto it = answers.find({n, uint16_t(t)});
            if (it == answers.end()) {
                co_return unexpected(io::error(error_code(EHOSTUNREACH, std::system_category()), "fetch", name));
            }
            co_return vector<byte>(reinterpret_cast<const byte*>(it->second.data()), reinterpret_cast<const byte*>(it->second.data() + it->second.size()));
        }

        dns::validator validator(size_t cache = 4096, bool anchor_as_key = false) {
            dns::validator::options o;
            const nd::DnsName dot = N(".");
            if (anchor_as_key) {
                o.trust_anchors = {nd::dns_record_of(dot, 48, 3600, root.rdata.data(), root.rdata.size())};
            } else {
                Bytes ds = ds_of(dot, root);
                o.trust_anchors = {nd::dns_record_of(dot, 43, 3600, ds.data(), ds.size())};
            }
            World* self = this;
            o.fetch = [self](const string& name, dns::type t) {
                return self->get(name, t);
            };
            o.cache_size = cache;
            return dns::validator(o);
        }
    };

    dns::validator::result check(const dns::validator& v, const Bytes& m) {
        return v.validate(span<const byte>(reinterpret_cast<const byte*>(m.data()), m.size()));
    }

    // A positive answer of example.: www A, signed
    Bytes www_answer(World& w, uint32_t inception, uint32_t expiration, uint32_t ttl = 300) {
        const nd::DnsName www = N("www.example."), example = N("example.");
        return message(www, 1, 0, signed_set(w.ex, example, {rr(www, 1, a(1), ttl)}, inception, expiration));
    }
}

// RFC 4034 Appendix B's key tag and §5.1.4's DS digest of keys BIND's
// dnssec-keygen made (the tag in the file's name), the digests equal to
// dnssec-dsfromkey's; the records read back
TEST(Dnssec, KeyTagsAndDigestsAgainstBind) {
    if (!bind_test::have("dnssec-keygen") || !bind_test::have("dnssec-dsfromkey")) {
        GTEST_SKIP() << "no BIND tools";
    }
    sgcl_test::TempDir dir("dnssec-keys");
    for (const char* alg : {"RSASHA256", "RSASHA512", "ECDSAP256SHA256", "ECDSAP384SHA384", "ED25519"}) {
        const std::string base = bind_test::run("cd '" + dir.path().string() + "' && dnssec-keygen -q -a " + alg + " -f KSK -n ZONE example.org");
        std::string file = base.substr(0, base.find('\n'));
        std::ifstream in(dir.path() / (file + ".key"));
        std::string line, key;
        while (std::getline(in, line)) {
            if (!line.empty() && line[0] != ';') {
                key = line;
            }
        }
        auto r = dns::record::parse(sgcl::string(key));
        ASSERT_TRUE(r) << key;
        auto k = dns::dnskey::of(*r);
        ASSERT_TRUE(k) << key;
        const int tag = std::atoi(file.substr(file.rfind('+') + 1).c_str());
        EXPECT_EQ(k->key_tag(), tag) << alg;
        EXPECT_EQ(k->flags, 257);
        // the record back from the value
        EXPECT_EQ(dns::dnskey::of(k->to_record("example.org.", 3600)), k);
        for (auto [flag, digest] : {std::pair<const char*, uint8_t>("-2", 2), std::pair<const char*, uint8_t>("-a SHA-384", 4)}) {
            const std::string theirs = bind_test::run("cd '" + dir.path().string() + "' && dnssec-dsfromkey " + flag + " " + file + ".key");
            auto ds = dns::ds::of(*dns::record::parse(sgcl::string(theirs.substr(0, theirs.find('\n')))));
            ASSERT_TRUE(ds) << theirs;
            EXPECT_EQ(dns::ds::of("example.org.", *k, digest), *ds) << alg << " " << flag;
            EXPECT_EQ(dns::ds::of(ds->to_record("example.org.", 60)), ds);
        }
    }
    // the contract: digest 1 never made, an owner that does not read
    dns::dnskey k;
    k.public_key = vector<byte>(32);
    EXPECT_THROW((void)dns::ds::of("example.", k, 1), std::invalid_argument);
    EXPECT_THROW((void)dns::ds::of("a..b", k, 2), std::invalid_argument);
    EXPECT_FALSE(dns::dnskey::of(dns::record{"x.", dns::type::a, 1, "192.0.2.1"}));
    EXPECT_FALSE(dns::ds::of(dns::record{"x.", dns::type::ds, 1, "not a ds"}));
}

// The root's two anchors equal what unbound-anchor -l prints (IANA's)
TEST(Dnssec, RootAnchors) {
    if (!bind_test::have("unbound-anchor")) {
        GTEST_SKIP() << "no unbound-anchor";
    }
    const std::string out = bind_test::run("unbound-anchor -l");
    nd::DnssecValidatorState st;
    nd::dnssec_root_anchors(st);
    ASSERT_EQ(st.anchors.size(), 1u);
    ASSERT_EQ(st.anchors[0].ds.size(), 2u);
    for (auto& [rdata, type] : st.anchors[0].ds) {
        auto rec = nd::dns_record_of(N("."), 43, 0, rdata.data(), rdata.size());
        std::string data = str(rec.data);
        std::transform(data.begin(), data.end(), data.begin(), ::toupper);
        EXPECT_NE(out.find(". IN DS " + data), std::string::npos) << data << "\n" << out;
    }
}

TEST(Dnssec, SecureAnswerAndTtlCap) {
    World w;
    auto v = w.validator();
    // the cap: the RRSIG's original TTL (300) or the time to its expiry, the lesser
    auto r = check(v, www_answer(w, w.inception, now32() + 100));
    EXPECT_EQ(r.security, dns::security::secure) << str(r.reason);
    EXPECT_GE(r.ttl_cap, 90u);   // 100 seconds to expiry, less the seconds the test took
    EXPECT_LE(r.ttl_cap, 100u);
    r = check(v, www_answer(w, w.inception, w.expiration, 120));
    EXPECT_EQ(r.security, dns::security::secure);
    EXPECT_EQ(r.ttl_cap, 120u);
    EXPECT_EQ(r.ede, 0);
    // an anchor given as the DNSKEY itself
    auto k = w.validator(4096, true);
    EXPECT_EQ(check(k, www_answer(w, w.inception, w.expiration)).security, dns::security::secure);
}

// What must never be called secure: an unsigned RRset beside a signed one, an
// answer for another name than the question's, a key that revoked itself,
// signatures past their window, a signature of the wrong zone
TEST(Dnssec, NeverSecureWhatIsNotSigned) {
    World w;
    auto v = w.validator();
    const nd::DnsName www = N("www.example."), example = N("example."), other = N("other.example.");
    auto set = signed_set(w.ex, example, {rr(www, 1, a(1))}, w.inception, w.expiration);
    set.push_back(rr(www, 16, Bytes{5, 'h', 'e', 'l', 'l', 'o'}));   // TXT, unsigned
    auto r = check(v, message(www, 1, 0, set));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    EXPECT_EQ(r.ede, 6);    // DNSSEC Bogus: an RRset of the answer section off the question's chain (a TXT for an A)
    // the same TXT as the answer to its own question, unsigned in the signed zone: RRSIGs Missing
    r = check(v, message(www, 16, 0, {rr(www, 16, Bytes{5, 'h', 'e', 'l', 'l', 'o'})}));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    EXPECT_EQ(r.ede, 10);
    // an extra unsigned A at another name in the answer section
    auto set2 = signed_set(w.ex, example, {rr(www, 1, a(1))}, w.inception, w.expiration);
    set2.push_back(rr(other, 1, a(2)));
    EXPECT_EQ(check(v, message(www, 1, 0, set2)).security, dns::security::bogus);
    // the records of another name alone: the question unanswered, nothing denied
    EXPECT_EQ(check(v, message(www, 1, 0, signed_set(w.ex, example, {rr(other, 1, a(2))}, w.inception, w.expiration))).security, dns::security::bogus);
    // expired, not yet valid
    r = check(v, www_answer(w, w.inception - 100, now32() - 10));
    EXPECT_EQ(r.security, dns::security::bogus);
    EXPECT_EQ(r.ede, 7);
    r = check(v, www_answer(w, now32() + 1000, w.expiration));
    EXPECT_EQ(r.security, dns::security::bogus);
    EXPECT_EQ(r.ede, 8);
    // signed by a key the zone does not have (another key, its tag): DNSKEY Missing
    Key stranger;
    r = check(v, message(www, 1, 0, signed_set(stranger, example, {rr(www, 1, a(1))}, w.inception, w.expiration)));
    EXPECT_EQ(r.security, dns::security::bogus);
    EXPECT_EQ(r.ede, 9);
    // a signature of the parent's zone over the child's data
    r = check(v, message(www, 1, 0, signed_set(w.root, N("."), {rr(www, 1, a(1))}, w.inception, w.expiration)));
    EXPECT_EQ(r.security, dns::security::bogus);
    // a changed record under a good signature
    auto changed = signed_set(w.ex, example, {rr(www, 1, a(1))}, w.inception, w.expiration);
    changed[0].rdata = a(66);
    r = check(v, message(www, 1, 0, changed));
    EXPECT_EQ(r.security, dns::security::bogus);
    EXPECT_EQ(r.ede, 6);
    // a revoked key (flags 257 + 128) as the zone's only key: nothing it signs is trusted
    World revoked;
    Key rk(257 | 128);
    revoked.ex = std::move(rk);
    revoked.answers[{"example.", 43}] = message(example, 43, 0, signed_set(revoked.root, N("."), {rr(example, 43, ds_of(example, revoked.ex))}, revoked.inception, revoked.expiration));
    revoked.answers[{"example.", 48}] = message(example, 48, 0, signed_set(revoked.ex, example, {rr(example, 48, revoked.ex.rdata, 3600)}, revoked.inception, revoked.expiration));
    auto rv = revoked.validator();
    EXPECT_EQ(check(rv, www_answer(revoked, revoked.inception, revoked.expiration)).security, dns::security::bogus);
}

// A DS of an algorithm none supported (253, PRIVATEDNS): the child insecure;
// a DS of a supported and an unsupported algorithm: the supported one used
TEST(Dnssec, UnsupportedAlgorithms) {
    World w;
    const nd::DnsName example = N("example."), dot = N(".");
    Bytes unknown_ds = ds_of(example, w.ex);
    unknown_ds[2] = 253;
    w.answers[{"example.", 43}] = message(example, 43, 0, signed_set(w.root, dot, {rr(example, 43, unknown_ds)}, w.inception, w.expiration));
    auto v = w.validator();
    auto r = check(v, www_answer(w, w.inception, w.expiration));
    EXPECT_EQ(r.security, dns::security::insecure) << str(r.reason);
    World both;
    Bytes extra = ds_of(example, both.ex);
    extra[2] = 253;
    extra[0] ^= 1;
    both.answers[{"example.", 43}] = message(example, 43, 0, signed_set(both.root, dot, {rr(example, 43, ds_of(example, both.ex)), rr(example, 43, extra)}, both.inception, both.expiration));
    auto bv = both.validator();
    EXPECT_EQ(check(bv, www_answer(both, both.inception, both.expiration)).security, dns::security::secure);
}

// NSEC3 iterations past 50 (RFC 9276 §3.2): insecure, never bogus; at 50: the proof read
TEST(Dnssec, Nsec3IterationsLimit) {
    for (uint16_t iterations : {uint16_t(50), uint16_t(51), uint16_t(2500)}) {
        World w;
        auto v = w.validator();
        const nd::DnsName example = N("example."), q = N("nothere.example.");
        // NSEC3 records whose hashes cover everything: owner hash 0...0, next hash ff...f (opt-out clear); one at the apex too
        auto nsec3 = [&](const std::string& label, uint8_t next_fill) {
            Bytes rd = {1, 0, uint8_t(iterations >> 8), uint8_t(iterations), 0, 20};
            for (int i = 0; i < 20; ++i) {
                rd.push_back(next_fill);
            }
            rd.insert(rd.end(), {0, 1, 0x40});   // bitmap: window 0, A (type 1)
            nd::DnsName owner = N(label + ".example.");
            return rr(owner, 50, rd);
        };
        std::vector<Rr> auth;
        for (auto& s : signed_set(w.ex, example, {rr(example, 6, Bytes{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0})}, w.inception, w.expiration)) {
            auth.push_back(s);
        }
        for (auto& s : signed_set(w.ex, example, {nsec3("00000000000000000000000000000000", 0xFF)}, w.inception, w.expiration)) {
            auth.push_back(s);
        }
        auto r = check(v, message(q, 1, 3, {}, auth));
        if (iterations > 50) {
            EXPECT_EQ(r.security, dns::security::insecure) << iterations << " " << str(r.reason);
        } else {
            EXPECT_NE(r.security, dns::security::insecure) << iterations;   // read as a proof (here an incomplete one)
        }
    }
}

TEST(Dnssec, NegativeTrustAnchor) {
    World w;
    dns::validator::options o;
    Bytes ds = ds_of(N("."), w.root);
    o.trust_anchors = {nd::dns_record_of(N("."), 43, 3600, ds.data(), ds.size())};
    o.negative_trust_anchors = {"example."};
    World* self = &w;
    o.fetch = [self](const string& name, dns::type t) {
        return self->get(name, t);
    };
    dns::validator v(o);
    // even a bogus answer under it: insecure, nothing fetched (RFC 7646)
    auto r = check(v, www_answer(w, w.inception, now32() - 10));
    EXPECT_EQ(r.security, dns::security::insecure);
    EXPECT_NE(str(r.reason).find("negative trust anchor"), std::string::npos);
    EXPECT_EQ(w.fetches.load(), 0);
    // the contract of the options
    dns::validator::options bad;
    bad.trust_anchors = {dns::record{"x.", dns::type::a, 1, "192.0.2.1"}};
    EXPECT_THROW((dns::validator(bad)), std::invalid_argument);
    dns::validator::options bad_nta;
    bad_nta.negative_trust_anchors = {"a..b"};
    EXPECT_THROW((dns::validator(bad_nta)), std::invalid_argument);
}

// The keys kept: a second validation fetches nothing; past the keys' TTL
// (the manual clock) they are fetched again; a cache of one zone refetches as
// zones alternate; clear() drops them
TEST(Dnssec, KeyCache) {
    World w;
    auto v = w.validator();
    const Bytes m = www_answer(w, w.inception, w.expiration);
    ASSERT_EQ(check(v, m).security, dns::security::secure);
    const int first = w.fetches.load();
    EXPECT_EQ(first, 3);   // DNSKEY ., DS example., DNSKEY example.
    ASSERT_EQ(check(v, m).security, dns::security::secure);
    EXPECT_EQ(w.fetches.load(), first);
    v.clear();
    ASSERT_EQ(check(v, m).security, dns::security::secure);
    EXPECT_EQ(w.fetches.load(), 2 * first);
    {
        async::manual_clock clock;
        clock.install();
        clock.advance(std::chrono::seconds(3601));   // past the DNSKEY sets' TTL of 3600
        ASSERT_EQ(check(v, m).security, dns::security::secure);
        EXPECT_EQ(w.fetches.load(), 3 * first);
        clock.uninstall();
    }
    // a cache of one zone: example.'s keys pushed the root's out, so an answer of the root's own zone fetches
    // its keys again, and then example.'s are the ones gone
    World small;
    auto one = small.validator(1);
    const Bytes sm = www_answer(small, small.inception, small.expiration);
    ASSERT_EQ(check(one, sm).security, dns::security::secure);
    const int f1 = small.fetches.load();
    const Bytes ds_answer = small.answers[{"example.", 43}];
    ASSERT_EQ(check(one, ds_answer).security, dns::security::secure);   // signed by the root: its keys again
    EXPECT_GT(small.fetches.load(), f1);
}

namespace {
    // The world served over UDP on the loopback (the module's resolver asks it): each question answered from
    // the world's table (its id put in), counted; the keys' questions answered after a pause, so that
    // concurrent validations overlap
    struct WorldServer {
        World& w;
        net::udp::socket u;
        std::thread t;
        std::map<std::pair<std::string, uint16_t>, int> asked;
        std::mutex m;

        explicit WorldServer(World& world)
        : w(world) {
            u = net::udp::bind(sgcl::string("127.0.0.1:0")).value();
            t = std::thread([this] {
                std::vector<uint8_t> in(4096);
                for (;;) {
                    auto d = u.receive_from(span<byte>(reinterpret_cast<byte*>(in.data()), in.size()));
                    if (!d) {
                        return;
                    }
                    nd::DnsReader r(in.data(), d->size);
                    nd::DnsHeader h;
                    nd::DnsName q;
                    uint16_t type = 0, klass = 0;
                    if (!r.header(h) || !r.question(q, type, klass)) {
                        continue;
                    }
                    const std::string name = str(nd::dns_name_string(q));
                    {
                        std::lock_guard<std::mutex> g(m);
                        ++asked[{name, type}];
                    }
                    if (type == 48 || type == 43) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    }
                    auto it = w.answers.find({name, type});
                    if (it == w.answers.end()) {
                        continue;
                    }
                    Bytes out = it->second;
                    out[0] = in[0];
                    out[1] = in[1];
                    (void)u.send_to(span<const byte>(reinterpret_cast<const byte*>(out.data()), out.size()), d->from);
                }
            });
        }

        ~WorldServer() {
            (void)u.close();
            t.join();
        }

        int count(const std::string& name, uint16_t type) {
            std::lock_guard<std::mutex> g(m);
            return asked[{name, type}];
        }
    };
}

// Concurrent validations of the module's resolver on a cold cache join one
// fetch of each set (the keys' answers held 100 ms, so the others come
// first). A program's fetch is not joined (ReentrantFetchDoesNotDeadlock):
// its own resolver and cache are the place for that
TEST(Dnssec, ConcurrentValidationsJoin) {
    World w;
    w.answers[{"www.example.", 1}] = www_answer(w, w.inception, w.expiration);
    WorldServer server(w);
    dns::validator::options vo;
    Bytes ds = ds_of(N("."), w.root);
    vo.trust_anchors = {nd::dns_record_of(N("."), 43, 3600, ds.data(), ds.size())};
    dns::validator v(vo);
    dns::options o;
    o.servers = {server.u.local_endpoint().to_string()};
    o.timeout = 30 * second;
    o.dnssec = true;
    o.validator = v;
    std::vector<async::task<expected<dns::answer, io::error>>> all;
    for (int i = 0; i < 8; ++i) {
        all.push_back(async::spawn(dns::async_ask(sgcl::string("www.example."), dns::type::a, o)));
    }
    for (auto& t : all) {
        auto r = t.wait();
        ASSERT_TRUE(r) << str(r.error().message()) << " " << str(r.error().path());
        EXPECT_EQ(r->security, dns::security::secure) << str(r->security_reason);
    }
    EXPECT_EQ(server.count("www.example.", 1), 8);
    EXPECT_EQ(server.count(".", 48), 1);
    EXPECT_EQ(server.count("example.", 43), 1);
    EXPECT_EQ(server.count("example.", 48), 1);
    // a program's fetch: each validation fetches on its own
    World p;
    p.slow_ms = 50;
    auto pv = p.validator();
    const Bytes m = www_answer(p, p.inception, p.expiration);
    std::vector<async::task<dns::validator::result>> some;
    for (int i = 0; i < 4; ++i) {
        some.push_back(async::spawn(pv.async_validate(vector<byte>(reinterpret_cast<const byte*>(m.data()), reinterpret_cast<const byte*>(m.data() + m.size())))));
    }
    for (auto& t : some) {
        EXPECT_EQ(t.wait().security, dns::security::secure);
    }
    EXPECT_LE(p.fetches.load(), 12);
}

// A fetch that itself validates through the same validator (a program's
// resolver that validates): no lock is held across a fetch, so it completes
TEST(Dnssec, ReentrantFetchDoesNotDeadlock) {
    World w;
    const Bytes inner = www_answer(w, w.inception, w.expiration);
    dns::validator::options o;
    Bytes ds = ds_of(N("."), w.root);
    o.trust_anchors = {nd::dns_record_of(N("."), 43, 3600, ds.data(), ds.size())};
    World* self = &w;
    struct Holder {
        dns::validator v;
    };
    tracked_ptr<Holder> holder = make_tracked<Holder>();
    // a program's validating resolver as the fetch: each answer it fetches validated through the same
    // validator before it is handed back (the keys' sets of a zone validated while that zone's step is in
    // progress)
    o.fetch = [self, holder](const string& name, dns::type t) -> async::task<expected<vector<byte>, io::error>> {
        auto got = co_await self->get(name, t);
        if (got) {
            auto r = co_await holder->v.async_validate(*got);
            if (r.security == dns::security::bogus) {
                co_return unexpected(io::error(error_code(EIO, std::system_category()), "fetch", name));
            }
        }
        co_return got;
    };
    holder->v = dns::validator(o);
    std::atomic<bool> done{false};
    std::atomic<int> got{-1};
    std::thread t([&] {
        got = int(check(holder->v, inner).security);   // plain data back (RULES pitfall 12)
        done = true;
    });
    for (int i = 0; i < 600 && !done.load(); ++i) {   // a minute at most: a deadlock never ends
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    ASSERT_TRUE(done.load()) << "the validation did not end";
    t.join();
    EXPECT_EQ(got.load(), int(dns::security::secure));
}

// An upstream down: indeterminate (EDE 23), and through dns::ask an error, never secure
TEST(Dnssec, Indeterminate) {
    World w;
    w.failing = 43;
    auto v = w.validator();
    auto r = check(v, www_answer(w, w.inception, w.expiration));
    EXPECT_EQ(r.security, dns::security::indeterminate);
    EXPECT_EQ(r.ede, 23);
    EXPECT_FALSE(str(r.reason).empty());
}

// KeyTrap (CVE-2023-50387): an RRset under hundreds of RRSIGs and a zone of
// many keys of one key tag. The work stays bounded (RRSIGs tried per RRset,
// keys tried per RRSIG, signature checks per validation): a thousand RRSIGs
// cost what eight do, counted in instructions
TEST(Dnssec, SignatureWorkBounded) {
    World w;
    auto v = w.validator();
    const nd::DnsName www = N("www.example."), example = N("example.");
    ASSERT_EQ(check(v, www_answer(w, w.inception, w.expiration)).security, dns::security::secure);   // the keys cached
    auto gen = [&](size_t n) {
        std::vector<Rr> set = {rr(www, 1, a(1))};
        Bytes bad = rrsig(w.ex, example, set, w.inception, w.expiration);
        bad.back() ^= 1;
        for (size_t i = 0; i < n; ++i) {
            set.push_back(rr(www, 46, bad));
        }
        return message(www, 1, 0, set);
    };
    for (size_t n : {size_t(8), size_t(1000)}) {
        auto r = check(v, gen(n));
        EXPECT_EQ(r.security, dns::security::bogus) << n;
    }
    linearity::Options lo;
    lo.n = 64;
    lo.max_n = 4096;
    lo.max_ratio = 5;   // the reading grows with the message (4 times), the signature checks do not: no product of RRSIGs and keys
    EXPECT_LINEAR(gen, [&](const Bytes& m) { return check(v, m).security; }, lo);
}

// A chain of aliases longer than 16: bogus, the walk stopped
TEST(Dnssec, AliasChainBounded) {
    World w;
    auto v = w.validator();
    const nd::DnsName example = N("example.");
    std::vector<Rr> answer;
    for (int i = 0; i < 20; ++i) {
        nd::DnsName from = N("c" + std::to_string(i) + ".example.");
        nd::DnsName to = N("c" + std::to_string(i + 1) + ".example.");
        Bytes target(to.bytes, to.bytes + to.size);
        for (auto& r : signed_set(w.ex, example, {rr(from, 5, target)}, w.inception, w.expiration)) {
            answer.push_back(r);
        }
    }
    auto r = check(v, message(N("c0.example."), 1, 0, answer));
    EXPECT_EQ(r.security, dns::security::bogus);
    EXPECT_NE(str(r.reason).find("aliases"), std::string::npos) << str(r.reason);
}

// A deep name (127 labels, the most) validated on a thread of 128 KB: the
// walks are loops, nothing recurses on the data
TEST(Dnssec, DeepNameOnASmallStack) {
    World w;
    auto v = w.validator();
    std::string deep;
    for (int i = 0; i < 120; ++i) {   // 120 labels and example.: 249 bytes of the 255 a name may have
        deep += "a.";
    }
    deep += "example.";
    const nd::DnsName name = N(deep), example = N("example.");
    const Bytes m = message(name, 1, 0, signed_set(w.ex, example, {rr(name, 1, a(1))}, w.inception, w.expiration));
    // the result back as plain data (a string of the library written into another thread's stack would trip
    // the Debug placement check, RULES pitfall 12)
    dns::security got = dns::security::unchecked;
    small_stack::on_stack([&] {
        got = check(v, m).security;
    }, 128 * 1024 * small_stack::SanitizerFactor);
    EXPECT_EQ(got, dns::security::secure);
    // unsigned at that depth: the walk down asks DS label by label within its budget, then gives up (never secure)
    const Bytes u = message(name, 1, 0, {rr(name, 1, a(1))});
    small_stack::on_stack([&] {
        got = check(v, u).security;
    }, 128 * 1024 * small_stack::SanitizerFactor);
    EXPECT_NE(got, dns::security::secure);
}

// dns::ask with an answer it cannot read (an MX in the additional section whose exchange name points past the
// message): the server's fault, net::errc::server_misbehaving ("DNS server misbehaving"), as the resolver reports
// such answers. Before: malformed_message, whose text is "malformed mail message"
TEST(Dnssec, AskUnreadableAnswerIsTheServers) {
    World w;
    const Bytes m = {0, 0, 0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 1,
                     3, 'w', 'w', 'w', 7, 'e', 'x', 'a', 'm', 'p', 'l', 'e', 0, 0, 1, 0, 1,     // www.example. A IN
                     0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 192, 0, 2, 1,                  // its A
                     0xC0, 12, 0, 15, 0, 1, 0, 0, 0, 60, 0, 4, 0, 10, 0xC0, 0xFF};           // MX 10, a pointer past the end
    w.answers[{"www.example.", 1}] = m;
    WorldServer server(w);
    dns::options o;
    o.servers = {server.u.local_endpoint().to_string()};
    o.timeout = 30 * second;
    auto r = dns::ask("www.example.", dns::type::a, o);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), sgcl::net::errc::server_misbehaving) << str(r.error().message());
    EXPECT_EQ(r.error().code().message(), "DNS server misbehaving");
}

TEST(Dnssec, Boundaries) {
    World w;
    auto v = w.validator();
    EXPECT_TRUE(bool(v));
    dns::validator copy = v;
    EXPECT_TRUE(copy == v);
    EXPECT_FALSE(copy == w.validator());
    // nothing, garbage, two questions, a truncated record: bogus, nothing fetched
    const Bytes whole = message(N("www.example."), 1, 0, {});
    const Bytes cut(whole.begin(), whole.end() - 3);
    for (const Bytes& m : {Bytes{}, Bytes{1, 2, 3}, Bytes(12, 0), cut}) {
        auto r = check(v, m);
        EXPECT_EQ(r.security, dns::security::bogus);
    }
    Bytes two = www_answer(w, w.inception, w.expiration);
    two[5] = 2;   // QDCOUNT 2
    EXPECT_EQ(check(v, two).security, dns::security::bogus);
    EXPECT_EQ(w.fetches.load(), 0);
    // a record of another class: bogus
    Bytes chaos = www_answer(w, w.inception, w.expiration);
    // the first answer's class at 12 + name + 4 + name + 2
    const size_t q = 12 + N("www.example.").size + 4;
    chaos[q + N("www.example.").size + 3] = 3;
    EXPECT_EQ(check(v, chaos).security, dns::security::bogus);
    // a default (process) validator exists without I/O
    dns::validator process;
    EXPECT_TRUE(bool(process));
    process.clear();
}

// The parser's memory follows the message: bytes per byte of a response of n records, bounded
TEST(Dnssec, ParseMemoryLinear) {
    const nd::DnsName www = N("www.example.");
    auto gen = [&](size_t n) {
        std::vector<Rr> set;
        for (size_t i = 0; i < n; ++i) {
            set.push_back(rr(N("r" + std::to_string(i) + ".example."), 1, a(uint8_t(i))));
        }
        return message(www, 1, 0, set);
    };
    // a record of ~30 bytes on the wire becomes its RRset (owner 257 + rdata vector) in the parse: at most 512 bytes a record
    EXPECT_MEMORY_LINEAR(gen, [](const Bytes& m) {
        nd::DnssecMessage out;
        std::string why;
        nd::dnssec_parse(m.data(), m.size(), out, why);
        return out.sets.size();
    }, memory_linearity::Options{.n = 200, .peak_per_unit = 448, .allocated_per_unit = 448, .which = memory_linearity::memory::unmanaged});
}

namespace {
    // Two more zones beside the world's: evil. (an attacker's own, signed by its key, its DS in the root: anyone
    // can have one) and ins. (a DS of algorithm 253, PRIVATEDNS, signed by the root: an insecure zone)
    struct OtherZones {
        Key evil;
        Key insk;

        void add(World& w) {
            const nd::DnsName dot = N("."), ev = N("evil."), ins = N("ins.");
            w.answers[{"evil.", 43}] = message(ev, 43, 0, signed_set(w.root, dot, {rr(ev, 43, ds_of(ev, evil))}, w.inception, w.expiration));
            w.answers[{"evil.", 48}] = message(ev, 48, 0, signed_set(evil, ev, {rr(ev, 48, evil.rdata, 3600)}, w.inception, w.expiration));
            Bytes unknown = ds_of(ins, insk);
            unknown[2] = 253;
            w.answers[{"ins.", 43}] = message(ins, 43, 0, signed_set(w.root, dot, {rr(ins, 43, unknown)}, w.inception, w.expiration));
        }
    };

    Bytes tlsa_rd(uint8_t fill) {
        Bytes b = {3, 1, 1};
        for (int i = 0; i < 32; ++i) {
            b.push_back(fill);
        }
        return b;
    }

    std::vector<Rr> cat(std::vector<Rr> a, const std::vector<Rr>& b) {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }

    // The module's resolver asking the world's server, validated by a validator of the world's root
    dns::options through(WorldServer& server, World& w) {
        dns::validator::options vo;
        Bytes ds = ds_of(N("."), w.root);
        vo.trust_anchors = {nd::dns_record_of(N("."), 43, 3600, ds.data(), ds.size())};
        dns::options o;
        o.servers = {server.u.local_endpoint().to_string()};
        o.timeout = 30 * second;
        o.dnssec = true;
        o.validator = dns::validator(vo);
        return o;
    }
}

// A signed RRset of another secure zone beside the zone's own answer (review
// c1-g18-b C1): the attacker's TLSA of _25._tcp.mx.evil., signed by evil.'s
// own key, in the answer to _25._tcp.mx.example. TLSA. It is no part of the
// question's chain: never secure, and lookup_tlsa never hands out its record
// (before: secure, two records, the attacker's 0xEE among them)
TEST(Dnssec, ForeignSignedSetNeverSecure) {
    World w;
    OtherZones z;
    z.add(w);
    const nd::DnsName q = N("_25._tcp.mx.example."), ex = N("example."), evq = N("_25._tcp.mx.evil."), ev = N("evil.");
    const auto legit = signed_set(w.ex, ex, {rr(q, 52, tlsa_rd(0x11))}, w.inception, w.expiration);
    const auto foreign = signed_set(z.evil, ev, {rr(evq, 52, tlsa_rd(0xEE))}, w.inception, w.expiration);
    auto v = w.validator();
    auto r = check(v, message(q, 52, 0, cat(legit, foreign)));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    // the foreign set alone, as the answer to the question: bogus too (the question unanswered by it)
    EXPECT_EQ(check(v, message(q, 52, 0, foreign)).security, dns::security::bogus);
    // the zone's own answer alone: secure
    EXPECT_EQ(check(v, message(q, 52, 0, legit)).security, dns::security::secure);
    // through the module's resolver: no record of the attacker's handed out
    w.answers[{"_25._tcp.mx.example.", 52}] = message(q, 52, 0, cat(legit, foreign));
    w.answers[{"_25._tcp.mx1.example.", 52}] = message(N("_25._tcp.mx1.example."), 52, 0, signed_set(w.ex, ex, {rr(N("_25._tcp.mx1.example."), 52, tlsa_rd(0x11))}, w.inception, w.expiration));
    WorldServer server(w);
    const dns::options o = through(server, w);
    auto t = dns::lookup_tlsa("mx.example.", 25, o);
    if (t) {
        for (auto& x : *t) {
            EXPECT_NE(unsigned(x.data[0]), 0xEEu) << "the attacker's TLSA record handed out";
        }
        EXPECT_LE(t->size(), 1u);
    }
    EXPECT_FALSE(t);   // the response is bogus
    auto good = dns::lookup_tlsa("mx1.example.", 25, o);
    ASSERT_TRUE(good) << str(good.error().message());
    ASSERT_EQ(good->size(), 1u);
    EXPECT_EQ(unsigned((*good)[0].data[0]), 0x11u);
}

// An unrelated unsigned record of an insecure zone beside a secure answer (C2):
// never a downgrade to insecure. In the answer section it is off the chain
// (bogus: never handed out as validated); in the authority section it proves
// nothing and is not looked at (secure). Before: insecure, and lookup_tlsa
// returned no record (DANE gone)
TEST(Dnssec, UnrelatedRecordNeverDowngrades) {
    World w;
    OtherZones z;
    z.add(w);
    auto v = w.validator();
    const nd::DnsName q = N("www.example."), ex = N("example.");
    const auto legit = signed_set(w.ex, ex, {rr(q, 1, a(1))}, w.inception, w.expiration);
    auto r = check(v, message(q, 1, 0, cat(legit, {rr(N("x.ins."), 1, a(9))})));
    EXPECT_NE(r.security, dns::security::insecure) << str(r.reason);
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    r = check(v, message(q, 1, 0, legit, {rr(N("x.ins."), 16, Bytes{1, 'x'})}));
    EXPECT_EQ(r.security, dns::security::secure) << str(r.reason);
    // through the module's resolver: the TLSA with an unsigned record of ins. beside it never becomes "no DANE"
    const nd::DnsName t2 = N("_25._tcp.mx2.example.");
    w.answers[{"_25._tcp.mx2.example.", 52}] = message(t2, 52, 0, cat(signed_set(w.ex, ex, {rr(t2, 52, tlsa_rd(0x22))}, w.inception, w.expiration), {rr(N("x.ins."), 1, a(9))}));
    WorldServer server(w);
    auto t = dns::lookup_tlsa("mx2.example.", 25, through(server, w));
    EXPECT_FALSE(t && t->empty()) << "an unsigned record of another zone took DANE away";
}

// A fake referral in place of the answer (C3): an empty NOERROR with an NS of
// ins. in the authority. ins. is no ancestor of the qname, so this is no
// referral: a denial without a proof, bogus. A referral to a cut above the
// qname that is truly unsigned stays insecure. Through the module's resolver
// (a recursive one) an empty answer is a denial whatever its NS. Before:
// insecure, and lookup_tlsa returned no record
TEST(Dnssec, FakeReferralNeverDowngrades) {
    World w;
    OtherZones z;
    z.add(w);
    auto v = w.validator();
    const nd::DnsName ns_name = N("ns.ins.");
    const Bytes ns_rd(ns_name.bytes, ns_name.bytes + ns_name.size);
    auto r = check(v, message(N("www.example."), 1, 0, {}, {rr(N("ins."), 2, ns_rd)}));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    r = check(v, message(N("www.x.ins."), 1, 0, {}, {rr(N("ins."), 2, ns_rd)}));
    EXPECT_EQ(r.security, dns::security::insecure) << str(r.reason);
    const nd::DnsName t3 = N("_25._tcp.mx3.example.");
    w.answers[{"_25._tcp.mx3.example.", 52}] = message(t3, 52, 0, {}, {rr(N("ins."), 2, ns_rd)});
    WorldServer server(w);
    auto t = dns::lookup_tlsa("mx3.example.", 25, through(server, w));
    EXPECT_FALSE(t && t->empty()) << "a fake referral took DANE away";
}

// Decision 6's memory of a stripping resolver rests on the validator's own
// question of the root's keys (C4): an unsigned root DNSKEY set carried inside
// a response never marks the resolver. In the answer section it is off the
// chain (that response bogus); in the authority it is not looked at. Either
// way the next, untouched answer through the same server is secure, the
// root's keys asked once. Before: every validation through the server
// insecure for 600 s, the root's keys never asked
TEST(Dnssec, StrippingDecidedByOwnFetchOnly) {
    World w;
    const nd::DnsName ex = N("example."), dot = N(".");
    for (const char* name : {"www.example.", "www2.example.", "www3.example."}) {
        const nd::DnsName q = N(name);
        w.answers[{name, 1}] = message(q, 1, 0, signed_set(w.ex, ex, {rr(q, 1, a(1))}, w.inception, w.expiration));
    }
    const nd::DnsName q = N("www.example."), q3 = N("www3.example.");
    w.answers[{"www.example.", 1}] = message(q, 1, 0, cat(signed_set(w.ex, ex, {rr(q, 1, a(1))}, w.inception, w.expiration), {rr(dot, 48, w.root.rdata, 3600)}));
    w.answers[{"www3.example.", 1}] = message(q3, 1, 0, signed_set(w.ex, ex, {rr(q3, 1, a(3))}, w.inception, w.expiration), {rr(dot, 48, w.root.rdata, 3600)});
    WorldServer server(w);
    const dns::options o = through(server, w);
    auto poisoned = dns::ask("www.example.", dns::type::a, o);
    EXPECT_FALSE(poisoned && poisoned->security == dns::security::insecure) << "an injected root DNSKEY set made the answer insecure";
    auto in_authority = dns::ask("www3.example.", dns::type::a, o);
    ASSERT_TRUE(in_authority) << str(in_authority.error().message());
    EXPECT_EQ(in_authority->security, dns::security::secure) << str(in_authority->security_reason);
    auto after = dns::ask("www2.example.", dns::type::a, o);
    ASSERT_TRUE(after) << str(after.error().message());
    EXPECT_EQ(after->security, dns::security::secure) << str(after->security_reason);
    EXPECT_EQ(server.count(".", 48), 1);
}

// A wildcard answer needs the proof that the next closer name does not exist
// (C5, RFC 4035 §5.3.4): *.example. A signed, b.example. exists (its NSEC
// b -> c); an answer a.b.example. A of the wildcard's data and signature with
// that NSEC, which covers a.b.example. but not the next closer b.example.: the
// true answer is NXDOMAIN (the closest encloser is b.example.), so bogus. The
// control, an NSEC a -> c that covers b.example.: secure. Before: secure
TEST(Dnssec, WildcardNeedsNextCloserProof) {
    World w;
    auto v = w.validator();
    const nd::DnsName ex = N("example."), q = N("a.b.example."), b = N("b.example."), c = N("c.example.");
    const auto answer = signed_set(w.ex, ex, {rr(q, 1, a(7))}, w.inception, w.expiration, 1);
    Bytes rd(c.bytes, c.bytes + c.size);
    rd.insert(rd.end(), {0, 6, 0x40, 0, 0, 0, 0, 0x03});   // A RRSIG NSEC
    auto r = check(v, message(q, 1, 0, answer, signed_set(w.ex, ex, {rr(b, 47, rd)}, w.inception, w.expiration)));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    EXPECT_EQ(r.ede, 12);   // NSEC Missing
    r = check(v, message(q, 1, 0, answer, signed_set(w.ex, ex, {rr(N("a.example."), 47, rd)}, w.inception, w.expiration)));
    EXPECT_EQ(r.security, dns::security::secure) << str(r.reason);
    // the NSEC of another zone (the root's key over example.'s names) proves nothing of example.'s wildcard
    r = check(v, message(q, 1, 0, answer, signed_set(w.root, N("."), {rr(N("a.example."), 47, rd)}, w.inception, w.expiration)));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
}

// A delegation's NSEC and NSEC3 (NS without SOA: the parent's side of a cut)
// deny a DS there and nothing else (C6, RFC 6840 §4.4): NODATA of A at
// child.example. by example.'s NSEC at the cut is not proved (bogus; the
// child's zone holds the A), while NODATA of DS by the same NSEC is. Before:
// both secure
TEST(Dnssec, DelegationNsecDeniesOnlyDs) {
    World w;
    auto v = w.validator();
    const nd::DnsName ex = N("example."), child = N("child.example."), www = N("www.example.");
    Bytes rd(www.bytes, www.bytes + www.size);
    rd.insert(rd.end(), {0, 6, 0x20, 0, 0, 0, 0, 0x03});   // NS RRSIG NSEC: a cut without DS
    const auto auth = cat(w.soa, signed_set(w.ex, ex, {rr(child, 47, rd)}, w.inception, w.expiration));
    auto r = check(v, message(child, 1, 0, {}, auth));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
    r = check(v, message(child, 52, 0, {}, auth));   // a TLSA at the cut: never a "secure" absence
    EXPECT_NE(r.security, dns::security::secure) << str(r.reason);
    r = check(v, message(child, 43, 0, {}, auth));
    EXPECT_EQ(r.security, dns::security::secure) << str(r.reason);
    // the same with NSEC3 (no salt, no iterations): the NSEC3 matching child.example. with NS and no SOA
    uint8_t h[20];
    nd::nsec3_hash(child, nullptr, 0, 0, h);
    std::string label;
    nd::dns_base32hex_encode(h, 20, label, false);
    Bytes n3 = {1, 0, 0, 0, 0, 20};
    for (int i = 0; i < 20; ++i) {
        n3.push_back(uint8_t(h[i] + 1));   // the next hash: just past this one
    }
    n3.insert(n3.end(), {0, 6, 0x20, 0, 0, 0, 0, 0x02});   // NS RRSIG
    const auto auth3 = cat(w.soa, signed_set(w.ex, ex, {rr(N(label + ".example."), 50, n3)}, w.inception, w.expiration));
    r = check(v, message(child, 1, 0, {}, auth3));
    EXPECT_EQ(r.security, dns::security::bogus) << str(r.reason);
}

// RSA moduli past 4096 bits are no DNSSEC keys (C8, RFC 3110 §2, RFC 5702 §2):
// a DNSKEY of 8192 bits gets no verifier (its zone's checks unsupported), so
// that a zone of huge keys cannot make each of a validation's signature checks
// cost a millisecond (16384 bits: 1.1 ms against 76 us at 4096). Before: a
// verifier of any size the crypto module takes (up to 16384)
TEST(Dnssec, LargeRsaKeysRefused) {
    auto rsa_key = [](size_t bits) {
        Bytes rd = {1, 1, 3, 8, 3, 1, 0, 1};   // flags 257, protocol 3, RSASHA256; exponent 65537 (3 bytes)
        for (size_t i = 0; i < bits / 8; ++i) {
            rd.push_back(i == 0 ? 0xC5 : uint8_t(0x5A ^ i));
        }
        rd.back() |= 1;   // odd
        return rd;
    };
    for (size_t bits : {size_t(4104), size_t(8192), size_t(16384)}) {
        const Bytes rd = rsa_key(bits);
        EXPECT_FALSE(nd::dnssec_key(rd.data(), rd.size()).verifier) << bits;
    }
    for (size_t bits : {size_t(1024), size_t(2048), size_t(4096)}) {
        const Bytes rd = rsa_key(bits);
        EXPECT_TRUE(nd::dnssec_key(rd.data(), rd.size()).verifier) << bits;
    }
}

// A check's share of the validation's budget (DnssecMaxVerifications units):
// RSA by its modulus (the cost of a verification grows with its square), so
// that the budget bounds the time of the worst response whatever its keys
TEST(Dnssec, SignatureCostByKey) {
    auto rsa_key = [](size_t bits) {
        Bytes rd = {1, 1, 3, 8, 3, 1, 0, 1};
        for (size_t i = 0; i < bits / 8; ++i) {
            rd.push_back(i == 0 ? 0xC5 : uint8_t(0x5A ^ i));
        }
        rd.back() |= 1;
        return rd;
    };
    EXPECT_EQ(nd::dnssec_key(rsa_key(1024).data(), rsa_key(1024).size()).cost, 1);
    EXPECT_EQ(nd::dnssec_key(rsa_key(2048).data(), rsa_key(2048).size()).cost, 1);
    EXPECT_EQ(nd::dnssec_key(rsa_key(3072).data(), rsa_key(3072).size()).cost, 3);
    EXPECT_EQ(nd::dnssec_key(rsa_key(4096).data(), rsa_key(4096).size()).cost, 4);
    // the exponent's share: e = 2^31 - 1 (31 squarings, 31 multiplications) four times 65537's (16 + 1, 2 ones);
    // measured (review c1-g18-b re-check) 63.7 us against 19.9 us at 2048 bits, 255 against 74 at 4096
    auto big_e = [&](size_t bits) {
        Bytes rd = rsa_key(bits);
        rd.erase(rd.begin() + 4, rd.begin() + 8);
        rd.insert(rd.begin() + 4, {4, 0x7F, 0xFF, 0xFF, 0xFF});
        return rd;
    };
    EXPECT_EQ(nd::dnssec_key(big_e(2048).data(), big_e(2048).size()).cost, 4);
    EXPECT_EQ(nd::dnssec_key(big_e(4096).data(), big_e(4096).size()).cost, 16);
    EXPECT_TRUE(nd::dnssec_key(big_e(2048).data(), big_e(2048).size()).verifier);
    World w;
    EXPECT_EQ(nd::dnssec_key(w.ex.rdata.data(), w.ex.rdata.size()).cost, 1);   // Ed25519
}

// The records handed out are the chain's own: dns_chain_end takes the type's
// records at the end of the CNAME/DNAME chain from the name asked, never one
// of another owner
TEST(Dnssec, ChainEndRecords) {
    dns::answer a;
    a.answers.push_back(dns::record{"mx.example.", dns::type::cname, 300, "mx.target.example."});
    a.answers.push_back(dns::record{"MX.Target.example.", dns::type::mx, 300, "10 mail.example."});
    a.answers.push_back(dns::record{"evil.", dns::type::mx, 300, "0 mail.evil."});
    auto got = nd::dns_chain_end(a, "mx.example.", 15);
    ASSERT_EQ(got.size(), 1u);
    EXPECT_EQ(str(got[0].data), "10 mail.example.");
    EXPECT_TRUE(nd::dns_chain_end(a, "other.example.", 15).empty());
    // a DNAME above the name: the substitution followed
    dns::answer d;
    d.answers.push_back(dns::record{"sub.example.", dns::type::dname, 300, "other.test."});
    d.answers.push_back(dns::record{"_25._tcp.mx.other.test.", dns::type::tlsa, 300, sgcl::string("3 1 1 " + std::string(64, 'a'))});
    d.answers.push_back(dns::record{"_25._tcp.mx.evil.", dns::type::tlsa, 300, sgcl::string("3 1 1 " + std::string(64, 'e'))});
    auto t = nd::dns_chain_end(d, "_25._tcp.mx.sub.example.", 52);
    ASSERT_EQ(t.size(), 1u);
    EXPECT_EQ(str(t[0].name), "_25._tcp.mx.other.test.");
}

// A DS is the parent's data (RFC 4035 §5.2): at an unsigned cut its absence is
// proved by the parent's NSEC, and a response that lacks that proof (or an
// unsigned DS RRset, or an NXDOMAIN whose NSEC shows the name exists) is
// bogus, never insecure: the walk that says whether data may be unsigned
// goes to the parent's side of the cut, not into the unsigned child (both
// found by the dnssec_validate fuzz harness's ground truth: the first a
// regression of de624904b's joined validations, the second on 67bba3cdf too)
TEST(Dnssec, DsAtAnUnsignedCutJudgedByTheParent) {
    World w;
    w.cut = "child.example.";
    const nd::DnsName child = N("child.example.");
    std::vector<Rr> proof = w.soa;
    for (auto& r : w.cut_nsec()) {
        proof.push_back(r);
    }
    std::vector<Rr> stripped = w.soa;
    stripped.push_back(w.cut_nsec()[0]);   // the NSEC's RRSIG stripped: no proof from the signed parent
    // both ways a validation runs: a program's fetch (each on its own), and joined with others (the module's
    // resolver, the name server: the response's own sets never used for its chain)
    tracked_ptr<nd::DnssecValidatorState> st = make_tracked<nd::DnssecValidatorState>();
    nd::DnssecAnchor anchor;
    anchor.zone = N(".");
    Bytes root_ds = ds_of(anchor.zone, w.root);
    anchor.ds.emplace_back(nd::DnsBytes(root_ds.begin(), root_ds.end()), 2);
    st->anchors.push_back(anchor);
    World* self = &w;
    nd::DnssecFetch f = [self](const nd::DnsName& name, uint16_t type) {
        return self->get(nd::dns_name_string(name), dns::type(type));
    };
    auto v = w.validator();
    for (bool joined : {false, true}) {
        auto verdict = [&](const Bytes& m) {
            if (!joined) {
                return check(v, m);
            }
            return nd::dnssec_validate(st, vector<byte>(reinterpret_cast<const byte*>(m.data()), reinterpret_cast<const byte*>(m.data() + m.size())), f, int64_t(now32()),
                                       string(), true, async::stop_token())
                .wait();
        };
        EXPECT_EQ(verdict(message(child, 43, 0, {}, proof)).security, dns::security::secure) << joined;
        auto r = verdict(message(child, 43, 0, {}, stripped));
        EXPECT_EQ(r.security, dns::security::bogus) << joined << " " << str(r.reason);
        // the same proof under an NXDOMAIN: the NSEC shows the name exists, so no denial at all
        r = verdict(message(child, 43, 3, {}, proof));
        EXPECT_EQ(r.security, dns::security::bogus) << joined << " " << str(r.reason);
        // an unsigned DS RRset at the cut
        r = verdict(message(child, 43, 0, {rr(child, 43, ds_of(child, w.ex))}));
        EXPECT_EQ(r.security, dns::security::bogus) << joined << " " << str(r.reason);
        // the child's own data: insecure (the cut proved unsigned)
        r = verdict(message(N("www.child.example."), 1, 0, {rr(N("www.child.example."), 1, a(5))}));
        EXPECT_EQ(r.security, dns::security::insecure) << joined << " " << str(r.reason);
    }
}

namespace {
    // CPU time of this thread
    int64_t thread_cpu_ns() {
        timespec t;
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return int64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
    }

    // An NXDOMAIN of a name below example.: the SOA, and `n` NSEC RRsets of example.'s names whose RRSIGs carry the
    // key's tag and a signature that does not verify (each a check that fails)
    Bytes bad_nsecs(World& w, size_t n) {
        const nd::DnsName example = N("example.");
        std::vector<Rr> auth = w.soa;
        for (size_t i = 0; i < n; ++i) {
            const nd::DnsName owner = N("n" + std::to_string(i) + ".example."), next = N("n" + std::to_string(i) + "a.example.");
            Bytes rd(next.bytes, next.bytes + next.size);
            rd.insert(rd.end(), {0, 6, 0x40, 0, 0, 0, 0, 0x03});
            std::vector<Rr> set = {rr(owner, 47, rd)};
            Bytes sig = rrsig(w.ex, example, set, w.inception, w.expiration);
            sig.back() ^= 1;
            auth.push_back(set[0]);
            auth.push_back(rr(owner, 46, sig));
        }
        return message(N("nothere.example."), 1, 3, {}, auth);
    }
}

// One budget of signature checks and NSEC3 hashes per validation, whatever
// its passes (review c1-g18-b re-check D1): a response of 300 RRsets whose
// signatures do not verify, through validate(), async_validate() and the name
// server's hook, each of which first decides from the cache on the calling
// thread and then fetches the chain the proof needs, makes at most
// DnssecMaxVerifications (256) units of signature checks; an NXDOMAIN of a
// 121-label name proved by NSEC3 at most DnssecMaxNsec3Hashes hashes. Counted
// by the validator's own counters (dnssec_work), not timed (before: a fresh
// budget each pass, 768 checks through validate() and 512 through the others)
TEST(Dnssec, BudgetPerValidation) {
    World w;
    auto v = w.validator();
    ASSERT_EQ(check(v, www_answer(w, w.inception, w.expiration)).security, dns::security::secure);   // the keys cached
    const Bytes crafted = bad_nsecs(w, 300);
    // a deep NXDOMAIN proved by one NSEC3 span over every hash but the apex's, and the apex's own
    std::string deep;
    for (int i = 0; i < 119; ++i) {
        deep += "h.";
    }
    deep += "example.";
    uint8_t apex[20], after[20];
    nd::nsec3_hash(N("example."), nullptr, 0, 0, apex);
    std::copy(apex, apex + 20, after);
    for (int i = 19; i >= 0 && ++after[i] == 0; --i) {
    }
    auto nsec3_set = [&](const uint8_t* owner, const uint8_t* next, Bytes bitmap) {
        std::string label;
        nd::dns_base32hex_encode(owner, 20, label, false);
        Bytes rd = {1, 0, 0, 0, 0, 20};
        rd.insert(rd.end(), next, next + 20);
        rd.insert(rd.end(), bitmap.begin(), bitmap.end());
        return signed_set(w.ex, N("example."), {rr(N(label + ".example."), 50, rd)}, w.inception, w.expiration);
    };
    std::vector<Rr> auth = w.soa;
    for (auto& r : nsec3_set(apex, after, Bytes{0, 7, 0x22, 0, 0, 0, 0, 0x02, 0x90})) {
        auth.push_back(r);
    }
    for (auto& r : nsec3_set(after, apex, Bytes{0, 1, 0x40})) {
        auth.push_back(r);
    }
    const Bytes hashed = message(N(deep), 1, 3, {}, auth);
    ASSERT_EQ(check(v, hashed).security, dns::security::secure);
    tracked_ptr<nd::DnsValidateRequest> req = make_tracked<nd::DnsValidateRequest>();
    World* self = &w;
    req->fetch = [self](const nd::DnsName& name, uint16_t type) {
        return self->get(nd::dns_name_string(name), dns::type(type));
    };
    req->validator = static_pointer_cast<const void>(nd::DnsAccess::validator_state(v));
    auto as_vector = [](const Bytes& m) {
        return vector<byte>(reinterpret_cast<const byte*>(m.data()), reinterpret_cast<const byte*>(m.data() + m.size()));
    };
    for (const Bytes* m : {&crafted, &hashed}) {
        const char* what = m == &crafted ? "300 failing RRSIGs" : "a 121-label NSEC3 NXDOMAIN";
        req->qname = m == &crafted ? N("nothere.example.") : N(deep);
        req->qtype = 1;
        req->response = as_vector(*m);
        req->now = int64_t(now32());
        auto run = [&](const char* path, auto f) {
            const nd::DnssecWork before = nd::dnssec_work();
            f();
            const nd::DnssecWork after = nd::dnssec_work();
            EXPECT_LE(after.check_units - before.check_units, nd::DnssecMaxVerifications) << path << ", " << what;
            EXPECT_LE(after.hashes - before.hashes, nd::DnssecMaxNsec3Hashes) << path << ", " << what;
        };
        run("validate()", [&] { (void)check(v, *m); });
        run("async_validate()", [&] { (void)v.async_validate(as_vector(*m)).wait(); });
        run("the name server", [&] { (void)nd::dns_server_validate(req).wait(); });
    }
    // the crafted response does reach the budget (it is no proof by a cheap path)
    const nd::DnssecWork before = nd::dnssec_work();
    EXPECT_EQ(check(v, crafted).security, dns::security::bogus);
    EXPECT_GE(nd::dnssec_work().check_units - before.check_units, nd::DnssecMaxVerifications - 1);
}

// The zone-cut test of an RRset (a cut known between its signer and its owner)
// walks the owner's labels only for an RRset whose signature verified: a
// response of RRsets under a deep name whose RRSIGs name no key costs what
// its bytes do, not the square of the name's depth (review c1-g18-b re-check
// D1: 9.6 times the CPU at 118 labels against 30 for the same bytes before).
// The thread's CPU time of two responses of about the same size, NXDOMAINs
// proved by the apex's NSEC, beside N RRsets under the name at 118 and at 30
// labels
TEST(Dnssec, CutWalkLinearInTheName) {
    World w;
    auto v = w.validator();
    ASSERT_EQ(check(v, www_answer(w, w.inception, w.expiration)).security, dns::security::secure);
    const nd::DnsName example = N("example.");
    auto response = [&](int depth, size_t sets) {
        std::string deep;
        for (int i = 0; i < depth; ++i) {
            deep += "a.";
        }
        deep += "example.";
        std::vector<Rr> auth = w.soa;
        for (auto& r : w.apex_nsec) {
            auth.push_back(r);
        }
        for (size_t i = 0; i < sets; ++i) {
            const nd::DnsName owner = N("j" + std::to_string(i) + "." + deep);
            Bytes rd(owner.bytes, owner.bytes + owner.size);
            rd.insert(rd.end(), {0, 1, 0x40});
            std::vector<Rr> set = {rr(owner, 47, rd)};
            auth.push_back(set[0]);
            auth.push_back(rr(owner, 46, rrsig(w.ex, example, set, w.inception, w.expiration, -1, uint16_t(w.ex.tag ^ 0x5555))));
        }
        return message(N(deep), 1, 3, {}, auth);
    };
    const Bytes deep = response(117, 60), shallow = response(29, 156);
    ASSERT_NEAR(double(deep.size()), double(shallow.size()), 0.15 * double(deep.size()));
    ASSERT_EQ(check(v, deep).security, dns::security::secure);
    ASSERT_EQ(check(v, shallow).security, dns::security::secure);
    auto cost = [&](const Bytes& m) {
        const int64_t t0 = thread_cpu_ns();
        for (int i = 0; i < 20; ++i) {
            EXPECT_EQ(check(v, m).security, dns::security::secure);
        }
        return thread_cpu_ns() - t0;
    };
    const int64_t d = cost(deep), sh = cost(shallow);
    EXPECT_LT(d, 2 * sh) << "118 labels " << d << " ns, 30 labels " << sh << " ns (" << deep.size() << ", " << shallow.size() << " bytes)";
}

namespace {
    // The 20-byte hash one past h (big-endian)
    void next_hash(uint8_t h[20]) {
        for (int i = 19; i >= 0; --i) {
            if (++h[i] != 0) {
                break;
            }
        }
    }

    // example.'s NSEC3 (SHA-1, no salt, no iterations) at the hash `owner` to `next`, its type bitmap, its flags
    std::vector<Rr> nsec3(World& w, const uint8_t owner[20], const uint8_t next[20], uint8_t flags, Bytes bitmap) {
        std::string label;
        nd::dns_base32hex_encode(owner, 20, label, false);
        Bytes rd = {1, flags, 0, 0, 0, 20};
        rd.insert(rd.end(), next, next + 20);
        rd.insert(rd.end(), bitmap.begin(), bitmap.end());
        return signed_set(w.ex, N("example."), {rr(N(label + ".example."), 50, rd)}, w.inception, w.expiration);
    }
}

// An NSEC3 opt-out span over the next closer name proves no secure denial and
// no secure wildcard answer (RFC 5155 §9.2: the span may hold unsigned
// delegations, the name below one; review c1-g18-b re-check D2): the
// NXDOMAIN of www.child.example. (the apex's NSEC3 matching the closest
// encloser, one NSEC3 spanning child.example. and *.example.) and the
// wildcard's expansion www.child.example. A (RRSIG labels 1) with the span
// over child.example. are insecure with the Opt-Out flag, secure without it;
// so is a DS question at child.example. that the span alone answers (§8.6).
// Before: secure each way
TEST(Dnssec, OptOutNeverSecure) {
    World w;
    auto v = w.validator();
    const nd::DnsName example = N("example."), q = N("www.child.example.");
    uint8_t apex[20], after[20];
    nd::nsec3_hash(example, nullptr, 0, 0, apex);
    std::copy(apex, apex + 20, after);
    next_hash(after);
    for (uint8_t flags : {uint8_t(1), uint8_t(0)}) {
        const dns::security want = flags ? dns::security::insecure : dns::security::secure;
        // the apex's NSEC3 (SOA NS RRSIG DNSKEY NSEC3PARAM) up to the hash one past it; the span from there round
        // to the apex's hash covers every other name, child.example. and *.example. among them
        std::vector<Rr> auth = w.soa;
        for (auto& r : nsec3(w, apex, after, 0, Bytes{0, 7, 0x22, 0, 0, 0, 0, 0x02, 0x90})) {
            auth.push_back(r);
        }
        for (auto& r : nsec3(w, after, apex, flags, Bytes{0, 1, 0x40})) {
            auth.push_back(r);
        }
        auto r = check(v, message(q, 1, 3, {}, auth));
        EXPECT_EQ(r.security, want) << int(flags) << " NXDOMAIN " << str(r.reason);
        std::vector<Rr> span;
        for (auto& x : nsec3(w, after, apex, flags, Bytes{0, 1, 0x40})) {
            span.push_back(x);
        }
        r = check(v, message(q, 1, 0, signed_set(w.ex, example, {rr(q, 1, a(7))}, w.inception, w.expiration, 1), span));
        EXPECT_EQ(r.security, want) << int(flags) << " wildcard " << str(r.reason);
        // a DS question at child.example. (no NSEC3 of its own) proved by the span over it: with Opt-Out, an
        // unsigned delegation's absence of DS, insecure (RFC 5155 §8.6, §9.2); without, no proof at all
        r = check(v, message(N("child.example."), 43, 0, {}, auth));
        if (flags) {
            EXPECT_EQ(r.security, dns::security::insecure) << "DS " << str(r.reason);
        } else {
            EXPECT_NE(r.security, dns::security::secure) << "DS " << str(r.reason);
        }
    }
}

// A validation handed over to a task (a chain the cache lacks) leaves nothing
// of itself behind once it ends: its context and parsed message (std memory
// the collector does not count: ~0.3-0.5 MB for a large response) are freed
// with the task, not kept in a managed object until a collection (review
// c1-g18-b re-check M6: peak RSS 23 -> 147 MB for a repeated response).
// 200 validations of a response that needs a chain each time: the process's
// heap in use afterwards grows by less than two validations' allocation on
// this thread (the pass before the hand-over parses and checks here). Before:
// some 200 of them
TEST(Dnssec, HandedValidationReleasesItsContext) {
    World w;
    auto v = w.validator();
    ASSERT_EQ(check(v, www_answer(w, w.inception, w.expiration)).security, dns::security::secure);
    const Bytes crafted = bad_nsecs(w, 300);
    size_t one = 0;
    {
        memory_meter meter;
        EXPECT_EQ(check(v, crafted).security, dns::security::bogus);
        meter.stop();
        one = meter.unmanaged().allocated_bytes;
    }
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "unmanaged memory not counted in this build";
    }
    ASSERT_GT(one, 100000u);   // the response's context is large enough to see
    const size_t before = memory_meter::process_heap_in_use();
    for (int i = 0; i < 200; ++i) {
        ASSERT_EQ(check(v, crafted).security, dns::security::bogus);
    }
    const size_t after = memory_meter::process_heap_in_use();
    EXPECT_LT(after > before ? after - before : 0, 2 * one) << "heap " << before << " -> " << after << " B, one validation allocates " << one << " B";
}

// ---------------------------------------------------------------- the handle (DESIGN 1014)
// A validator joins the atomic protocol (on 34ecd489d req::handle was
// false: no atomic of a validator), and its fetch, a callable of the
// program kept in its state, may reach back to the object that holds the
// validator: the cycle is collected (RULES 11.10)
static_assert(sgcl::req::handle<dns::validator>);

namespace {
    async::task<expected<vector<byte>, io::error>> no_fetch() {
        co_return unexpected(io::error(std::make_error_code(std::errc::host_unreachable), "fetch", string()));
    }
}

TEST(Dnssec, AValidatorWhoseFetchHoldsItsHolderIsCollected) {
    struct Holder {
        dns::validator v;
    };
    weak_ptr<Holder> holder_gone;
    off_frame([&] {
        tracked_ptr<Holder> holder = make_tracked<Holder>();
        dns::validator::options o;
        o.fetch = [holder](const string&, dns::type) { return no_fetch(); };   // the closure holds the holder
        holder->v = dns::validator(o);
        holder_gone = holder;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
}
