//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::dns's DNSSEC validation (src/net/detail/dnssec*.cpp) of any response,
// in a fixed world whose every zone the harness knows as data: the root;
// example. (signed, an NSEC chain, a CNAME, a wildcard *.example. beside an
// existing b.example., an unsigned delegation child.example.); evil. (an
// attacker's own signed zone, its DS in the root); ins. (a DS of algorithm
// 253: insecure); o3. (signed with NSEC3, a wildcard, an unsigned delegation
// child.o3. inside the one span whose Opt-Out flag is set). Ed25519 keys of fixed seeds, the keys' and DS answers
// served from the zones (no network), a fixed time. The first byte picks
// the form: odd, the rest of the input is the response; even, one of the
// world's own responses (the second byte picks which: honest answers, and
// the forgeries of review c1-g18-b C1-C6 — a foreign signed set beside an
// answer, an unsigned record of an insecure zone, a fake referral, a
// wildcard's signature replayed under an existing name, a delegation's NSEC
// as a NODATA) with the rest XORed over it from the offset the third byte
// gives. What must hold, re-derived from the world's data alone:
//
// - the validation ends (its budgets) and says one of the five states;
// - "secure" only when every RRset of the answer section is one of the
//   question's true chain (the qname, its CNAMEs, the records of the type at
//   the end, wildcards expanded as the zone expands them), and a denial (an
//   NXDOMAIN, or a NOERROR without the type and with an SOA or NSEC in the
//   authority) only where the world truly has no such name, or no such type
//   at it: a signed set of another zone, a replayed wildcard signature, a
//   delegation's NSEC used for another type is never secure;
// - "insecure" only for a question below an unsigned cut (child.example.,
//   ins., child.o3.), of RRSIG records, or whose proof rests on o3.'s
//   opt-out span (RFC 5155 §9.2): an unrelated unsigned record or a fake
//   referral never makes an answer of a signed zone insecure, and an
//   opt-out span never makes a denial or a wildcard answer secure;
// - every honest response is secure (or insecure below a cut).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/dnssec_validate_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <tests/net/dnssec_signer.h>
#include <src/net/detail/dnssec.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstdint>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {
    using namespace dnssec_signer;

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }

    const uint32_t Now = 1800000000;

    std::string wire(const nd::DnsName& n) {
        return std::string(reinterpret_cast<const char*>(n.bytes), n.size);
    }

    // the canonical form (RFC 4034 §6.2: the names of RFC 1035's types lowercased, as signed): one key per RRset
    std::string key_of(const nd::DnsName& owner, uint16_t type, std::vector<Bytes> rdatas) {
        for (auto& r : rdatas) {
            nd::DnsBytes c;
            nd::dns_rdata_canonical(type, r.data(), r.size(), c);
            r.assign(c.begin(), c.end());
        }
        std::sort(rdatas.begin(), rdatas.end());
        rdatas.erase(std::unique(rdatas.begin(), rdatas.end()), rdatas.end());
        nd::DnsName lower = owner;
        nd::dns_name_lower(lower);
        std::string k = wire(lower);
        k += char(type >> 8);
        k += char(type);
        for (auto& r : rdatas) {
            k += char(r.size() >> 8);
            k += char(r.size());
            k.append(reinterpret_cast<const char*>(r.data()), r.size());
        }
        return k;
    }

    // NSEC's type bitmap of a set of types (RFC 4034 §4.1.2)
    Bytes bitmap(const std::set<uint16_t>& types) {
        Bytes out;
        std::map<uint8_t, Bytes> windows;
        for (uint16_t t : types) {
            Bytes& w = windows[uint8_t(t >> 8)];
            const size_t at = (t & 0xFF) / 8;
            if (w.size() <= at) {
                w.resize(at + 1, 0);
            }
            w[at] |= uint8_t(0x80 >> (t % 8));
        }
        for (auto& [n, w] : windows) {
            out.push_back(n);
            out.push_back(uint8_t(w.size()));
            out.insert(out.end(), w.begin(), w.end());
        }
        return out;
    }

    // A zone of the world: its names' RRsets (lowercased wire name -> type -> rdatas), signed by its key
    struct Zone {
        nd::DnsName apex;
        const Key* key = nullptr;
        bool nsec = false;                                          // an NSEC chain over its names
        bool nsec3 = false;                                         // an NSEC3 chain (SHA-1, no salt, no iterations)
        std::map<std::string, std::map<uint16_t, std::vector<Bytes>>> names;
        std::set<std::string> cuts;                                 // delegations without DS (unsigned children)
        struct N3 {
            Bytes hash;                                             // 20 bytes
            nd::DnsName owner;
            Bytes rdata;
            bool opt_out = false;
        };
        std::vector<N3> n3;                                         // by hash

        static Bytes hash_of(const nd::DnsName& n) {
            uint8_t h[20];
            nd::nsec3_hash(n, nullptr, 0, 0, h);
            return Bytes(h, h + 20);
        }

        // the NSEC3 chain over the names but the cuts (opt-out leaves unsigned delegations out), the flag set on
        // the span whose interval holds a cut's hash
        void close3() {
            std::vector<std::pair<Bytes, std::string>> hashed;
            for (auto& [w, types] : names) {
                if (!cuts.count(w)) {
                    nd::DnsName n;
                    n.size = uint16_t(w.size());
                    std::copy(w.begin(), w.end(), n.bytes);
                    hashed.emplace_back(hash_of(n), w);
                }
            }
            std::sort(hashed.begin(), hashed.end());
            for (size_t i = 0; i < hashed.size(); ++i) {
                const Bytes& h = hashed[i].first;
                const Bytes& next = hashed[(i + 1) % hashed.size()].first;
                N3 r;
                r.hash = h;
                for (auto& c : cuts) {
                    nd::DnsName cn;
                    cn.size = uint16_t(c.size());
                    std::copy(c.begin(), c.end(), cn.bytes);
                    const Bytes ch = hash_of(cn);
                    r.opt_out = r.opt_out || (next > h ? (ch > h && ch < next) : (ch > h || ch < next));
                }
                std::string label;
                nd::dns_base32hex_encode(h.data(), 20, label, false);
                r.owner = N(label + "." + std::string(nd::dns_name_string(apex).as_string_view()));
                std::set<uint16_t> types = {46};
                for (auto& [t, rd] : names[hashed[i].second]) {
                    types.insert(t);
                }
                r.rdata = {1, uint8_t(r.opt_out ? 1 : 0), 0, 0, 0, 20};
                r.rdata.insert(r.rdata.end(), next.begin(), next.end());
                Bytes bm = bitmap(types);
                r.rdata.insert(r.rdata.end(), bm.begin(), bm.end());
                n3.push_back(r);
            }
        }

        const N3* matching3(const nd::DnsName& n) const {
            const Bytes h = hash_of(n);
            for (auto& r : n3) {
                if (r.hash == h) {
                    return &r;
                }
            }
            return nullptr;
        }

        const N3* covering3(const nd::DnsName& n) const {
            const Bytes h = hash_of(n);
            for (size_t i = 0; i < n3.size(); ++i) {
                const Bytes& next = n3[(i + 1) % n3.size()].hash;
                const Bytes& own = n3[i].hash;
                if (next > own ? (h > own && h < next) : (h > own || h < next)) {
                    return &n3[i];
                }
            }
            return nullptr;
        }

        bool hashed(const nd::DnsName& n) const {
            return nsec3 && matching3(n) != nullptr;
        }

        // the deepest ancestor of a name the zone holds (an unsigned cut not counted with NSEC3: it has no NSEC3)
        nd::DnsName closest_encloser(const nd::DnsName& n) const {
            for (uint8_t k = nd::dnssec_labels(n); k > 0; --k) {
                size_t at = 0;
                for (uint8_t skip = uint8_t(nd::dnssec_labels(n) - k); skip > 0; --skip) {
                    at += size_t(n.bytes[at]) + 1;
                }
                nd::DnsName a;
                a.size = uint16_t(n.size - at);
                std::copy(n.bytes + at, n.bytes + n.size, a.bytes);
                if (names.count(wire(a)) && !(nsec3 && cuts.count(wire(a)))) {
                    return a;
                }
            }
            return apex;
        }

        // RFC 5155 §9.2: a name without an NSEC3 of its own whose next closer name lies in an opt-out span
        bool opt_out_over(const nd::DnsName& n) const {
            if (!nsec3 || hashed(n)) {
                return false;
            }
            const nd::DnsName ce = closest_encloser(n);
            size_t at = 0;
            for (uint8_t skip = uint8_t(nd::dnssec_labels(n) - nd::dnssec_labels(ce) - 1); skip > 0; --skip) {
                at += size_t(n.bytes[at]) + 1;
            }
            nd::DnsName nc;
            nc.size = uint16_t(n.size - at);
            std::copy(n.bytes + at, n.bytes + n.size, nc.bytes);
            const N3* c = covering3(nc);
            return c && c->opt_out;
        }

        std::vector<Rr> signed3(const N3& r) const {
            return signed_set(*key, apex, {rr(r.owner, 50, r.rdata)}, Now - 3600, Now + 86400);
        }

        void add(const std::string& name, uint16_t type, Bytes rdata) {
            names[wire(N(name))][type].push_back(std::move(rdata));
        }

        bool is_cut_above(const nd::DnsName& n) const {
            for (auto& c : cuts) {
                nd::DnsName cn;
                cn.size = uint16_t(c.size());
                std::copy(c.begin(), c.end(), cn.bytes);
                if (nd::dns_name_under(n, cn)) {
                    return true;
                }
            }
            return false;
        }

        // the NSEC chain made over the names, in canonical order (types RRSIG and NSEC added)
        void close() {
            if (!nsec) {
                return;
            }
            std::vector<nd::DnsName> order;
            for (auto& [w, types] : names) {
                nd::DnsName n;
                n.size = uint16_t(w.size());
                std::copy(w.begin(), w.end(), n.bytes);
                order.push_back(n);
            }
            std::sort(order.begin(), order.end(), [](const nd::DnsName& a, const nd::DnsName& b) {
                return nd::dns_name_compare(a, b) < 0;
            });
            for (size_t i = 0; i < order.size(); ++i) {
                const nd::DnsName& next = order[(i + 1) % order.size()];
                std::set<uint16_t> types = {46, 47};
                for (auto& [t, r] : names[wire(order[i])]) {
                    types.insert(t);
                }
                Bytes rd(next.bytes, next.bytes + next.size);
                Bytes bm = bitmap(types);
                rd.insert(rd.end(), bm.begin(), bm.end());
                names[wire(order[i])][47].push_back(rd);
            }
        }

        std::vector<Rr> set(const nd::DnsName& owner, uint16_t type, const std::vector<Bytes>& rdatas) const {
            std::vector<Rr> s;
            for (auto& r : rdatas) {
                s.push_back(rr(owner, type, r, type == 48 ? 3600 : 300));
            }
            return s;
        }

        // The RRset at a name, signed (a wildcard's expansion signed with the wildcard's labels)
        std::vector<Rr> signed_at(const nd::DnsName& owner, uint16_t type, const std::vector<Bytes>& rdatas, int labels = -1) const {
            return signed_set(*key, apex, set(owner, type, rdatas), Now - 3600, Now + 86400, labels);
        }
    };

    nd::DnsName name_of(const std::string& w) {
        nd::DnsName n;
        n.size = uint16_t(w.size());
        std::copy(w.begin(), w.end(), n.bytes);
        return n;
    }

    struct World {
        Key root, ex, evil, insk, o3k;
        Zone dot, example, evilz, o3z;
        std::vector<Bytes> responses;
        std::vector<int> expect;           // each response as made: 0 secure, 1 insecure, 2 bogus

        static const uint8_t (&seed(int i))[32] {
            static const uint8_t seeds[5][32] = {{8, 7, 6, 5, 4, 3, 2, 1, 8, 7, 6, 5, 4, 3, 2, 1, 8, 7, 6, 5, 4, 3, 2, 1, 8, 7, 6, 5, 4, 3, 2, 1},{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32},
                                                 {9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7},
                                                 {6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5},
                                                 {4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 3, 3, 3, 3, 3, 3, 3, 3}};
            return seeds[(i + 1) % 5];
        }

        World()
        : root(seed(0), 257), ex(seed(1), 257), evil(seed(2), 257), insk(seed(3), 257), o3k(seed(4), 257) {
            const nd::DnsName ns = N("ns.example.");
            dot.apex = N(".");
            dot.key = &root;
            dot.add(".", 48, root.rdata);
            dot.add("example.", 43, ds_of(N("example."), ex));
            dot.add("evil.", 43, ds_of(N("evil."), evil));
            Bytes unknown = ds_of(N("ins."), insk);
            unknown[2] = 253;   // PRIVATEDNS: no supported algorithm, the child insecure
            dot.add("ins.", 43, unknown);
            dot.add("o3.", 43, ds_of(N("o3."), o3k));
            example.apex = N("example.");
            example.key = &ex;
            example.nsec = true;
            example.add("example.", 6, Bytes(22, 0));
            example.add("example.", 2, Bytes(ns.bytes, ns.bytes + ns.size));
            example.add("example.", 48, ex.rdata);
            example.add("www.example.", 1, a(1));
            example.add("www.example.", 1, a(2));
            const nd::DnsName www = N("www.example.");
            example.add("alias.example.", 5, Bytes(www.bytes, www.bytes + www.size));
            example.add("b.example.", 1, a(3));
            example.add("*.example.", 1, a(7));
            example.add("child.example.", 2, Bytes(ns.bytes, ns.bytes + ns.size));
            example.cuts.insert(wire(N("child.example.")));
            example.close();
            evilz.apex = N("evil.");
            evilz.key = &evil;
            evilz.add("evil.", 48, evil.rdata);
            evilz.add("www.evil.", 1, a(9));
            evilz.add("_25._tcp.mx.evil.", 52, Bytes{3, 1, 1, 0xEE, 0xEE});
            const nd::DnsName ns3 = N("ns.o3.");
            o3z.apex = N("o3.");
            o3z.key = &o3k;
            o3z.nsec3 = true;
            o3z.add("o3.", 6, Bytes(22, 0));
            o3z.add("o3.", 2, Bytes(ns3.bytes, ns3.bytes + ns3.size));
            o3z.add("o3.", 48, o3k.rdata);
            o3z.add("www.o3.", 1, a(4));
            o3z.add("*.o3.", 1, a(8));
            o3z.add("child.o3.", 2, Bytes(ns3.bytes, ns3.bytes + ns3.size));
            o3z.cuts.insert(wire(N("child.o3.")));
            o3z.close3();

            // honest responses
            responses.push_back(positive(N("www.example."), 1));
            responses.push_back(positive(N("alias.example."), 1));
            responses.push_back(positive(N("q.example."), 1));              // a wildcard expansion and its proof
            responses.push_back(negative(N("nothere.b.example."), 1));      // NXDOMAIN under an existing name
            responses.push_back(negative(N("www.example."), 16));           // NODATA
            responses.push_back(negative(N("child.example."), 43));         // no DS at the unsigned cut
            responses.push_back(positive(N("www.evil."), 1));
            responses.push_back(message(N("x.ins."), 1, 0, {rr(N("x.ins."), 1, a(9))}));
            responses.push_back(positive(N("example."), 48));
            // the forgeries of C1-C6 (none may be secure; none may make example.'s answers insecure)
            auto cat = [](std::vector<Rr> a, const std::vector<Rr>& b) {
                a.insert(a.end(), b.begin(), b.end());
                return a;
            };
            const auto www_a = example.signed_at(www, 1, {a(1), a(2)});
            const auto evil_a = evilz.signed_at(N("www.evil."), 1, {a(9)});
            responses.push_back(message(www, 1, 0, cat(www_a, evil_a)));                                       // C1
            responses.push_back(message(www, 1, 0, cat(www_a, {rr(N("x.ins."), 1, a(9))})));                   // C2
            responses.push_back(message(www, 1, 0, www_a, {rr(N("x.ins."), 16, Bytes{1, 'x'})}));              // C2, authority
            responses.push_back(message(www, 1, 0, {}, {rr(N("ins."), 2, Bytes(ns.bytes, ns.bytes + ns.size))}));   // C3
            const nd::DnsName ab = N("a.b.example.");
            responses.push_back(message(ab, 1, 0, example.signed_at(ab, 1, {a(7)}, 1), nsec_of(N("b.example."))));     // C5
            responses.push_back(message(N("child.example."), 1, 0, {}, cat(soa(), nsec_of(N("child.example.")))));     // C6
            responses.push_back(message(www, 1, 0, cat(www_a, {rr(N("."), 48, root.rdata, 3600)})));                    // C4
            expect = {0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 2, 0, 2, 2, 1, 2};
            // o3.: NSEC3, an opt-out span over child.o3. (RFC 5155 §9.2: what rests on it insecure at most)
            auto add3 = [&](std::vector<Rr>& to, const Zone::N3* r) {
                if (r) {
                    auto x = o3z.signed3(*r);
                    to.insert(to.end(), x.begin(), x.end());
                }
            };
            const auto soa3 = o3z.signed_at(o3z.apex, 6, {Bytes(22, 0)});
            const nd::DnsName w3 = N("www.o3."), q3 = N("q.o3."), x3 = N("x.www.o3."), c3 = N("child.o3."), wc3 = N("www.child.o3.");
            responses.push_back(message(w3, 1, 0, o3z.signed_at(w3, 1, {a(4)})));
            expect.push_back(0);
            std::vector<Rr> qa = o3z.signed_at(q3, 1, {a(8)}, 1), qp;
            add3(qp, o3z.covering3(q3));
            responses.push_back(message(q3, 1, 0, qa, qp));                                    // a wildcard expansion
            expect.push_back(o3z.opt_out_over(q3) ? 1 : 0);
            std::vector<Rr> nx = soa3;
            add3(nx, o3z.matching3(w3));
            add3(nx, o3z.covering3(x3));
            if (o3z.covering3(wildcard(w3)) != o3z.covering3(x3)) {
                add3(nx, o3z.covering3(wildcard(w3)));
            }
            responses.push_back(message(x3, 1, 3, {}, nx));                                    // an NXDOMAIN
            expect.push_back(o3z.opt_out_over(x3) ? 1 : 0);
            std::vector<Rr> dsn = soa3;
            add3(dsn, o3z.matching3(o3z.apex));
            add3(dsn, o3z.covering3(c3));
            responses.push_back(message(c3, 43, 0, {}, dsn));                                  // no DS at the cut: insecure
            expect.push_back(1);
            std::vector<Rr> span;
            add3(span, o3z.covering3(c3));
            responses.push_back(message(wc3, 1, 0, o3z.signed_at(wc3, 1, {a(8)}, 1), span));  // the wildcard over the span: insecure
            expect.push_back(1);
        }

        static nd::DnsName wildcard(const nd::DnsName& ce) {
            nd::DnsName w;
            w.bytes[0] = 1;
            w.bytes[1] = '*';
            std::copy(ce.bytes, ce.bytes + ce.size, w.bytes + 2);
            w.size = uint16_t(ce.size + 2);
            return w;
        }

        static nd::DnsName next_closer(const nd::DnsName& n, const nd::DnsName& ce) {
            size_t at = 0;
            for (uint8_t skip = uint8_t(nd::dnssec_labels(n) - nd::dnssec_labels(ce) - 1); skip > 0; --skip) {
                at += size_t(n.bytes[at]) + 1;
            }
            nd::DnsName nc;
            nc.size = uint16_t(n.size - at);
            std::copy(n.bytes + at, n.bytes + n.size, nc.bytes);
            return nc;
        }

        const Zone* zone_of(const nd::DnsName& n, uint16_t type) const {
            // the parent holds the DS of a cut
            nd::DnsName q = n;
            if (type == 43 && !q.is_root()) {
                q = nd::DnsName();
                size_t at = size_t(n.bytes[0]) + 1;
                q.size = uint16_t(n.size - at);
                std::copy(n.bytes + at, n.bytes + n.size, q.bytes);
            }
            if (nd::dns_name_under(q, example.apex)) {
                return &example;
            }
            if (nd::dns_name_under(q, evilz.apex)) {
                return &evilz;
            }
            if (nd::dns_name_under(q, o3z.apex)) {
                return &o3z;
            }
            if (nd::dns_name_under(q, N("ins."))) {
                return nullptr;
            }
            return &dot;
        }

        std::vector<Rr> soa() const {
            return example.signed_at(example.apex, 6, {Bytes(22, 0)});
        }

        std::vector<Rr> nsec_of(const nd::DnsName& n) const {
            auto it = example.names.find(wire(n));
            return example.signed_at(n, 47, it->second.at(47));
        }

        // example.'s NSEC covering a name that does not exist (owner < name < next)
        std::vector<Rr> covering(const nd::DnsName& n) const {
            nd::DnsName best;
            bool found = false;
            for (auto& [w, types] : example.names) {
                nd::DnsName o = name_of(w);
                if (nd::dns_name_compare(o, n) < 0 && (!found || nd::dns_name_compare(o, best) > 0)) {
                    best = o;
                    found = true;
                }
            }
            return found ? nsec_of(best) : std::vector<Rr>();
        }

        // example.'s closest encloser of a name it does not have: its deepest ancestor that exists
        nd::DnsName closest_encloser(const nd::DnsName& n) const {
            return example.closest_encloser(n);
        }

        Bytes positive(const nd::DnsName& q, uint16_t type) const {
            const Zone* z = zone_of(q, type);
            std::vector<Rr> answer;
            nd::DnsName name = q;
            for (int hops = 0; hops < 4; ++hops) {
                auto it = z->names.find(wire(name));
                if (it != z->names.end()) {
                    if (auto t = it->second.find(type); t != it->second.end()) {
                        auto s = z->signed_at(name, type, t->second);
                        answer.insert(answer.end(), s.begin(), s.end());
                        break;
                    }
                    auto c = it->second.find(5);
                    auto s = z->signed_at(name, 5, c->second);
                    answer.insert(answer.end(), s.begin(), s.end());
                    nd::dns_wire_name_read(c->second[0].data(), c->second[0].size(), name);
                    continue;
                }
                // the wildcard's expansion, signed with its labels, and the NSEC that covers the next closer name
                auto s = z->signed_at(name, type, z->names.at(wire(N("*.example."))).at(type), 1);
                answer.insert(answer.end(), s.begin(), s.end());
                return message(q, type, 0, answer, covering(name));
            }
            return message(q, type, 0, answer);
        }

        Bytes negative(const nd::DnsName& q, uint16_t type) const {
            std::vector<Rr> auth = soa();
            auto it = example.names.find(wire(q));
            if (it != example.names.end()) {
                auto n = nsec_of(q);
                auth.insert(auth.end(), n.begin(), n.end());
                return message(q, type, 0, {}, auth);
            }
            auto c = covering(q);
            auth.insert(auth.end(), c.begin(), c.end());
            // the closest encloser's wildcard, absent: the NSEC covering it (here the one that covers the name)
            return message(q, type, 3, {}, auth);
        }

        // A DS question's answer from the zone that holds the cut (fetches)
        Bytes ds_answer(const nd::DnsName& q) const {
            const Zone* z = zone_of(q, 43);
            if (z == &dot) {
                auto it = dot.names.find(wire(q));
                if (it != dot.names.end() && it->second.count(43)) {
                    return message(q, 43, 0, dot.signed_at(q, 43, it->second.at(43)));
                }
                return Bytes();
            }
            if (z == &o3z) {
                std::vector<Rr> auth = o3z.signed_at(o3z.apex, 6, {Bytes(22, 0)});
                auto add3 = [&](const Zone::N3* r) {
                    if (r) {
                        auto x = o3z.signed3(*r);
                        auth.insert(auth.end(), x.begin(), x.end());
                    }
                };
                if (o3z.hashed(q)) {
                    add3(o3z.matching3(q));
                    return message(q, 43, 0, {}, auth);
                }
                // the closest encloser proof; the wildcard's NSEC3 when it exists (NODATA), else the one covering it
                const nd::DnsName ce = o3z.closest_encloser(q);
                add3(o3z.matching3(ce));
                add3(o3z.covering3(next_closer(q, ce)));
                if (o3z.names.count(wire(wildcard(ce)))) {
                    add3(o3z.matching3(wildcard(ce)));
                    return message(q, 43, 0, {}, auth);
                }
                add3(o3z.covering3(wildcard(ce)));
                return message(q, 43, 3, {}, auth);
            }
            if (z != &example) {
                return Bytes();
            }
            std::vector<Rr> auth = soa();
            if (example.names.count(wire(q))) {
                auto n = nsec_of(q);
                auth.insert(auth.end(), n.begin(), n.end());
                return message(q, 43, 0, {}, auth);
            }
            // a name that does not exist: the covering NSEC, then the wildcard's when the closest encloser is the
            // apex (*.example. matches the name: NODATA, the wildcard has no DS), else NXDOMAIN
            auto c = covering(q);
            auth.insert(auth.end(), c.begin(), c.end());
            if (closest_encloser(q) == example.apex) {
                auto w = nsec_of(N("*.example."));
                auth.insert(auth.end(), w.begin(), w.end());
                return message(q, 43, 0, {}, auth);   // the wildcard has no DS: NODATA
            }
            return message(q, 43, 3, {}, auth);
        }

        // What the world says of (name, type): the chain's RRsets (canonical keys) and the end
        struct Truth {
            std::set<std::string> chain;    // the CNAMEs on the way and the final RRset(s)
            nd::DnsName end;
            bool exists = false;            // the end name exists (or a wildcard matches it)
            bool has_type = false;          // ... with the type
            bool provable = false;          // its zone can prove a denial (an NSEC chain)
            bool insecure = false;          // below an unsigned cut
            bool opt_out = false;           // the end has no NSEC3 of its own and its next closer name is in an opt-out span
        };

        Truth truth(const nd::DnsName& q, uint16_t type) const {
            Truth t;
            nd::DnsName name = q;
            for (int hops = 0; hops < 20; ++hops) {
                t.end = name;
                const Zone* z = zone_of(name, type);
                if (!z || (z->is_cut_above(name) && !(type == 43 && z->cuts.count(wire(name))))) {
                    t.insecure = true;
                    return t;
                }
                t.provable = z->nsec || z->nsec3;
                auto it = z->names.find(wire(name));
                const std::map<uint16_t, std::vector<Bytes>>* types = nullptr;
                int labels = -1;
                if (it == z->names.end() || (z->nsec3 && !z->hashed(name))) {
                    t.opt_out = z->opt_out_over(name);
                }
                if (it != z->names.end()) {
                    types = &it->second;
                } else if (auto wit = z->names.find(wire(wildcard(z->closest_encloser(name)))); wit != z->names.end()) {
                    types = &wit->second;   // the wildcard of the closest encloser matches the name
                    labels = 1;
                }
                if (!types) {
                    return t;   // no such name
                }
                (void)labels;
                t.exists = true;
                for (auto& [ty, rd] : *types) {
                    if (ty == type || type == 255) {
                        t.chain.insert(key_of(name, ty, rd));
                        t.has_type = true;
                    }
                }
                if (t.has_type) {
                    return t;
                }
                auto c = types->find(5);
                if (c == types->end()) {
                    return t;   // NODATA
                }
                t.chain.insert(key_of(name, 5, c->second));
                nd::dns_wire_name_read(c->second[0].data(), c->second[0].size(), name);
                nd::dns_name_lower(name);
                t.exists = false;
            }
            return t;
        }
    };

    World& world() {
        static World* w = new World();
        return *w;
    }

    async::task<expected<vector<byte>, io::error>> fetch(nd::DnsName name, uint16_t type) {
        auto& w = world();
        Bytes m;
        if (type == 43) {
            m = w.ds_answer(name);
        } else if (type == 48) {
            for (const Zone* z : {&w.dot, &w.example, &w.evilz, &w.o3z}) {
                if (z->apex == name) {
                    m = message(name, 48, 0, z->signed_at(name, 48, z->names.at(wire(name)).at(48)));
                }
            }
        }
        if (m.empty()) {
            co_return unexpected(io::error(error_code(EHOSTUNREACH, std::system_category()), "fetch", string("fuzz")));
        }
        co_return vector<byte>(reinterpret_cast<const byte*>(m.data()), reinterpret_cast<const byte*>(m.data() + m.size()));
    }

    tracked_ptr<nd::DnssecValidatorState>& state() {
        static root_ptr<nd::DnssecValidatorState>* s = [] {
            tracked_ptr<nd::DnssecValidatorState> st = make_tracked<nd::DnssecValidatorState>();
            nd::DnssecAnchor a;
            a.zone = N(".");
            Bytes ds = ds_of(a.zone, world().root);
            a.ds.emplace_back(nd::DnsBytes(ds.begin(), ds.end()), 2);
            st->anchors.push_back(a);
            return new root_ptr<nd::DnssecValidatorState>(st);
        }();
        return s->ptr();
    }

    // The ground truth of a verdict over the message: what "secure" and "insecure" may be said of
    void judge(const World& w, const Bytes& m, net::dns::security sec) {
        nd::DnssecMessage parsed;
        std::string why;
        if (!nd::dnssec_parse(m.data(), m.size(), parsed, why)) {
            check(sec == net::dns::security::bogus);
            return;
        }
        const World::Truth t = w.truth(parsed.qname, parsed.qtype);
        if (sec == net::dns::security::insecure) {
            // only a question below an unsigned cut, or of RRSIG records
            check(t.insecure || t.opt_out || parsed.qtype == 46);
            return;
        }
        if (sec != net::dns::security::secure) {
            return;
        }
        check(!t.insecure && !t.opt_out);
        // every RRset of the answer section one of the true chain's, and the chain's end as the response has it
        bool final_set = false;
        nd::DnsName end = parsed.qname;
        for (auto& s : parsed.sets) {
            if (s.section != 1) {
                continue;
            }
            std::vector<Bytes> rdatas;
            for (auto& d : s.rdatas) {
                rdatas.push_back(Bytes(d.begin(), d.end()));
            }
            check(t.chain.count(key_of(s.owner, s.type, rdatas)) == 1);   // never secure what is not the question's
            if (s.type == parsed.qtype || parsed.qtype == 255) {
                final_set = true;
            }
        }
        for (int hops = 0; hops < 20; ++hops) {
            bool moved = false;
            for (auto& s : parsed.sets) {
                if (s.section == 1 && s.type == 5 && s.owner == end && s.rdatas.size() == 1) {
                    nd::dns_wire_name_read(s.rdatas[0].data(), s.rdatas[0].size(), end);
                    nd::dns_name_lower(end);
                    moved = true;
                    break;
                }
            }
            if (!moved) {
                break;
            }
        }
        if (final_set) {
            check(t.has_type);
            return;
        }
        // a denial claimed (NXDOMAIN, or an SOA or a denial in the authority): true of the world at the end
        bool claimed = parsed.rcode == 3;
        bool ns = false, soa = false;
        for (auto& s : parsed.sets) {
            claimed = claimed || (s.section == 2 && (s.type == 6 || s.type == 47 || s.type == 50));
            ns = ns || (s.section == 2 && s.type == 2);
            soa = soa || (s.section == 2 && s.type == 6);
        }
        bool any_answer = false;
        for (auto& s : parsed.sets) {
            any_answer = any_answer || s.section == 1;
        }
        if (!claimed) {
            if (any_answer) {
                return;   // a chain left unfinished: nothing said of its end
            }
            // a referral: an NS of a cut above the qname, and that cut's DS the world's
            (void)ns;
            (void)soa;
            bool referral = false;
            for (auto& s : parsed.sets) {
                if (s.section == 2 && s.type == 2 && nd::dns_name_under(parsed.qname, s.owner)) {
                    for (auto& d : parsed.sets) {
                        if (d.section == 2 && d.type == 43 && d.owner == s.owner) {
                            std::vector<Bytes> rdatas;
                            for (auto& x : d.rdatas) {
                                rdatas.push_back(Bytes(x.begin(), x.end()));
                            }
                            referral = referral || w.truth(s.owner, 43).chain.count(key_of(d.owner, 43, rdatas)) == 1;
                        }
                    }
                }
            }
            check(referral);
            return;
        }
        const World::Truth at = w.truth(end, parsed.qtype);
        check(at.provable && !at.opt_out);
        if (parsed.rcode == 3) {
            check(!at.exists && !at.has_type && at.chain.empty());
        } else {
            check(!at.has_type && at.chain.empty());   // NODATA: the name without the type, and no CNAME on from it
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 3) {
        return 0;
    }
    auto& w = world();
    Bytes m;
    bool pristine = false;
    size_t which = 0;
    if (data[0] & 1) {
        m.assign(data + 1, data + size);
    } else {
        which = data[1] % w.responses.size();
        m = w.responses[which];
        const size_t from = data[2] % (m.size() ? m.size() : 1);
        pristine = true;
        for (size_t i = 3; i < size && from + i - 3 < m.size(); ++i) {
            m[from + i - 3] ^= data[i];
            pristine = pristine && data[i] == 0;
        }
    }
    nd::DnssecFetch f = [](const nd::DnsName& name, uint16_t type) {
        return fetch(name, type);
    };
    state()->clear();   // every input from a cold cache: the same work each time
    auto r = nd::dnssec_validate(state(), vector<byte>(reinterpret_cast<const byte*>(m.data()), reinterpret_cast<const byte*>(m.data() + m.size())), f, Now, string(), true,
                                 async::stop_token())
                 .wait();
    check(r.security == net::dns::security::secure || r.security == net::dns::security::insecure || r.security == net::dns::security::bogus ||
          r.security == net::dns::security::indeterminate);
    // the world's responses as made (World::expect): the honest ones secure (the one below ins. insecure), the
    // forgeries bogus (the unsigned record in the authority beside a true answer: secure, the record not looked
    // at; the A of child.example. denied by example.'s NSEC at the cut: insecure, the child unsigned); o3.'s
    // answers resting on its opt-out span insecure
    if (pristine) {
        check(w.responses.size() == w.expect.size());
        const net::dns::security want[] = {net::dns::security::secure, net::dns::security::insecure, net::dns::security::bogus};
        check(r.security == want[w.expect[which]]);
    }
    judge(w, m, r.security);
    return 0;
}
