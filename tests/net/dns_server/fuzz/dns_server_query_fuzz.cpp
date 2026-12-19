//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A name_server's handling of any query (src/net/dns_server/detail/faces.h's
// ns_handle, as each face calls it, no sockets): zones with wildcards, a
// DNAME, a delegation with glue, a signed name with NSEC, views, a
// blocklist, a policy zone, a cache with an answer in it, the hooks set.
// The first byte chooses the face (UDP, TCP, TLS, HTTPS) and a few
// settings; the rest is the query, read from libFuzzer's own buffer. What
// must hold: no read past the query (ASan); a response, when there is one,
// within the payload over UDP and 65535 bytes otherwise, read whole by the
// codec's reader, its id the query's, its question the query's (case and
// all); the asynchronous steps only for what needs them. Built with
// libFuzzer (tests/fuzz/run.sh tests/net/dns_server/fuzz/dns_server_query_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/dns_server.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/dns_server/detail/rpz.h>
#include <src/net/dns_server/detail/transfer.h>

#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;
    using dns = sgcl::net::dns;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct World {
        tracked_ptr<nd::NsState> st;
        tracked_ptr<nd::NsSettings> cfg[4];
    };

    root_ptr<World>& world() {
        static root_ptr<World>* w = [] {
            tracked_ptr<World> made = make_tracked<World>();
            made->st = make_tracked<nd::NsState>();
            auto put = [&](const char* text, const char* clients) {
                dns::zone z = dns::zone::parse(string(text)).value();
                nd::DnsName lower = nd::ZoneAccess::data(z)->origin;
                nd::dns_name_lower(lower);
                net::ip_set c = clients ? net::ip_set(string(clients)) : net::ip_set();
                nd::ns_publish_view(*made->st, lower, c, !clients, z, make_tracked<nd::NsZoneMeta>());
            };
            put(R"($ORIGIN example.test.
@ 60 SOA ns h 1 2 3 4 60
@ 60 NS ns
@ 60 MX 10 mail
ns 60 A 192.0.2.1
mail 60 A 192.0.2.2
* 60 TXT "wild"
*.w 60 CNAME www
www 60 A 192.0.2.3
d 60 DNAME other.test.
sub 60 NS ns.sub
ns.sub 60 A 192.0.2.4
big 60 TXT "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
big 60 TXT "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
big 60 TXT "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"
big 60 TXT "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
big 60 TXT "eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee"
)", nullptr);
            put("$ORIGIN example.test.\n@ 60 SOA ns h 1 2 3 4 60\nwww 60 A 10.0.0.3\n", "10.0.0.0/8");
            put(R"($ORIGIN other.test.
@ 60 SOA ns h 1 2 3 4 60
x.y 60 A 192.0.2.9
)", nullptr);
            put(R"($ORIGIN signed.test.
@ 300 SOA ns h 1 2 3 4 300
@ 300 DNSKEY 257 3 13 AAAA
@ 300 NSEC b.signed.test. SOA RRSIG NSEC DNSKEY
@ 300 RRSIG NSEC 13 2 300 20300101000000 20200101000000 1 signed.test. AAAA
@ 300 RRSIG SOA 13 2 300 20300101000000 20200101000000 1 signed.test. AAAA
b 300 A 192.0.2.2
b 300 RRSIG A 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
b 300 NSEC signed.test. A RRSIG NSEC
b 300 RRSIG NSEC 13 3 300 20300101000000 20200101000000 1 signed.test. AAAA
)", nullptr);
            put(R"($ORIGIN rpz.local.
@ 60 SOA ns h 1 2 3 4 60
blocked.example.test 60 CNAME .
*.cdn.example.test 60 CNAME *.
local.example.test 60 A 192.0.2.250
24.0.2.0.198.rpz-ip 60 CNAME rpz-drop.
)", nullptr);
            made->st->blocklist.store(nd::BlocklistAccess::data(dns::blocklist::parse("0.0.0.0 ads.example.test\n||tracker.test^\n@@||ok.tracker.test^\n")));
            for (int k = 0; k < 4; ++k) {
                tracked_ptr<nd::NsSettings> c = make_tracked<nd::NsSettings>();
                c->recursion_clients = net::ip_set(string("0.0.0.0/0, ::/0"));
                c->forward = make_tracked<nd::NsUpstream>(nd::DnsSettings());
                c->identity = "fuzz";
                c->prefetch = false;
                c->policy_zones.push_back([] {
                    nd::DnsName n;
                    nd::dns_name_from_text("rpz.local.", n);
                    return n;
                }());
                c->use_client_subnet = k & 1;
                c->dns64 = (k & 2) ? optional<net::ip_network>(net::ip_network(string("64:ff9b::/96"))) : nullopt;
                if (k == 3) {
                    c->on_query = [](const dns::query& q) {
                        if (q.name.starts_with("deny")) {
                            return decision<dns::answer>::deny("x", dns::nxdomain);
                        }
                        if (q.name.starts_with("replace")) {
                            return decision<dns::answer>::replace({.answers = {{"replace.", dns::type::a, 1, "192.0.2.1"}}});
                        }
                        return decision<dns::answer>::allow();
                    };
                    c->on_answer = [](const dns::query&, const dns::answer& a) { return decision<dns::answer>::replace(a); };
                }
                made->cfg[k] = c;
            }
            // a cached answer: www.cached.test. A
            uint8_t msg[512];
            nd::DnsWriter w(msg, sizeof msg);
            nd::DnsHeader h;
            h.flags = 0x8180;
            h.questions = 1;
            h.answers = 1;
            w.header(h);
            nd::DnsName n;
            nd::dns_name_from_text("www.cached.test.", n);
            w.question(n, 1, 1);
            w.record_begin(n, 1, 1, 300, true);
            uint8_t a[4] = {192, 0, 2, 50};
            w.bytes(a, 4);
            w.record_end();
            auto e = nd::ns_cache_entry(msg, w.size(), sgcl::clock::now(), nd::NsCacheLimits());
            nd::DnsName lower = n;
            auto cache = made->st->cache_of(1000);
            for (int f = 0; f < 4; ++f) {
                cache->put(nd::ns_cache_key(lower, 1, f & 1, f & 2), e);
            }
            return new root_ptr<World>(made);
        }();
        return *w;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    World& w = *world();
    const uint8_t mode = data[0];
    const uint8_t* in = data + 1;
    const size_t n = size - 1;
    nd::NsFaceInfo face;
    face.transport = mode & 3;
    face.client = net::endpoint((mode & 4) ? net::ip_address::v4(10, 1, 2, 3) : net::ip_address::v4(127, 0, 0, 1), 5353);
    face.xot = (mode & 8) != 0;
    tracked_ptr<nd::NsSettings> cfg = w.cfg[(mode >> 4) & 3];
    static uint8_t out[65536 + 1024];
    size_t got = 0;
    nd::NsQueryContext qc;
    nd::DnsRequest q;
    auto next = nd::ns_handle(w.st, cfg, face, in, n, out, sizeof out, got, qc, q);
    if (next == nd::NsNext::transfer) {
        auto messages = nd::ns_transfer_messages(qc, q, face.transport != 0, face.xot);
        for (auto& m : messages) {
            check(m.size() >= 2 + 12);
            size_t len = size_t(m[0]) << 8 | size_t(m[1]);
            check(len + 2 == m.size());
        }
        return 0;
    }
    if (next != nd::NsNext::send || got == 0) {
        return 0;
    }
    check(got <= 65535);
    if (face.transport == 0) {
        size_t limit = q.edns ? (q.payload < cfg->udp_payload ? q.payload : cfg->udp_payload) : 512;
        check(got <= (limit < 512 ? 512 : limit));
    }
    nd::DnsReader r(out, got);
    nd::DnsHeader h;
    check(r.header(h));
    check(h.id == q.header.id);
    check(h.flags & nd::DnsFlagResponse);
    if (h.questions == 1 && q.has_question) {
        nd::DnsName qn;
        uint16_t t = 0, c = 0;
        check(r.question(qn, t, c));
        check(qn.size == q.qname.size && std::memcmp(qn.bytes, q.qname.bytes, qn.size) == 0);
        check(t == q.qtype && c == q.qclass);
    }
    nd::DnsReader::Record rec;
    for (size_t i = 0; i < size_t(h.answers) + h.authorities + h.additionals; ++i) {
        check(r.record(rec));
        nd::DnsBytes d;
        if (rec.type != 41) {
            check(nd::dns_rdata_from_message(r, rec, d));
        }
    }
    check(r.position() == got);
    return 0;
}
