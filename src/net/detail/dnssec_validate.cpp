//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DNSSEC validation (RFC 4035 §5, RFC 5155 §8, RFC 6840, RFC 6672): the
// chain of trust walked down from the closest anchor, the RRsets of an
// answer verified with their signers' keys, the proofs of denial checked.
//
// What decides a verdict is the question's own chain alone: the qname, each
// CNAME and DNAME step from it, the records of the type asked at its end,
// or the proof that there are none (the SOA and the NSEC/NSEC3 of the zone
// that holds the end's name, signed by it), or a referral's DS for a cut
// above the qname. An RRset of the answer section off that chain makes the
// response bogus (it is never handed out as validated); an RRset of the
// authority or additional section that proves nothing of the chain is not
// looked at. A signed RRset of another zone therefore never makes an answer
// secure, and an unsigned one never makes it insecure.
//
// The decision runs from the cache first, synchronously (a warm validator
// does no coroutine, lock across a call or allocation of a fetch); a chain
// the cache does not hold is walked by a coroutine (chain_to) and the
// decision run again with it, its signature checks kept. Every walk is a
// loop with a budget (dnssec.h's limits); no lock is held across a fetch.
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dnssec.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/unique_ptr.h>
#include <src/net/dns_server/detail/rdata.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    namespace {
        using security = dns::security;

        int rank(security s) noexcept {
            switch (s) {
                case security::secure: return 0;
                case security::unchecked: return 0;
                case security::insecure: return 1;
                case security::indeterminate: return 2;
                case security::bogus: return 3;
            }
            return 3;
        }

        struct Verdict {
            security sec = security::secure;
            std::string reason;
            uint16_t ede = 0;
            uint32_t ttl_cap = 0;   // the least of the secure RRsets'; 0: none yet

            void worsen(security s, const std::string& why, uint16_t code) {
                if (rank(s) > rank(sec)) {
                    sec = s;
                    reason = why;
                    ede = code;
                }
            }

            void cap(uint32_t t) {
                if (!ttl_cap || t < ttl_cap) {
                    ttl_cap = t ? t : 1;
                }
            }
        };

        std::string text(const DnsName& n) {
            return std::string(dns_name_string(n).as_string_view());
        }

        std::string type_text(uint16_t t) {
            return dns_type_text(t);
        }

        // ------------------------------------------------------------ names
        // Whether a is b or under it, both lowercased
        bool under(const DnsName& a, const DnsName& b) noexcept {
            return dns_name_under(a, b);
        }

        bool strictly_under(const DnsName& a, const DnsName& b) noexcept {
            return !(a == b) && under(a, b);
        }

        // The name of the k rightmost labels of n
        DnsName suffix(const DnsName& n, uint8_t k) {
            const uint8_t total = dnssec_labels(n);
            size_t at = 0;
            for (uint8_t skip = total > k ? total - k : 0; skip > 0; --skip) {
                at += size_t(n.bytes[at]) + 1;
            }
            DnsName out;
            out.size = uint16_t(n.size - at);
            sgcl::detail::copy_bytes(out.bytes, n.bytes + at, out.size);
            return out;
        }

        // "*." before a name (false past 255 bytes)
        bool wildcard_of(const DnsName& n, DnsName& out) noexcept {
            if (size_t(n.size) + 2 > DnsMaxName) {
                return false;
            }
            out.bytes[0] = 1;
            out.bytes[1] = '*';
            sgcl::detail::copy_bytes(out.bytes + 2, n.bytes, n.size);
            out.size = uint16_t(n.size + 2);
            return true;
        }

        // The longest common ancestor of two names (lowercased)
        DnsName common(const DnsName& a, const DnsName& b) {
            const uint8_t la = dnssec_labels(a), lb = dnssec_labels(b);
            for (uint8_t k = std::min(la, lb); k > 0; --k) {
                DnsName x = suffix(a, k), y = suffix(b, k);
                if (x == y) {
                    return x;
                }
            }
            return DnsName();
        }

        bool is_wildcard(const DnsName& n) noexcept {
            return n.size >= 3 && n.bytes[0] == 1 && n.bytes[1] == '*';
        }

        // RFC 6672 §2.2: the name's labels above the DNAME's owner, then its target (false past 255 bytes: YXDOMAIN)
        bool dname_substitute(const DnsName& name, const DnsName& owner, const DnsName& target, DnsName& out) noexcept {
            const size_t keep = size_t(name.size) - owner.size;
            if (keep + target.size > DnsMaxName) {
                return false;
            }
            sgcl::detail::copy_bytes(out.bytes, name.bytes, keep);
            sgcl::detail::copy_bytes(out.bytes + keep, target.bytes, target.size);
            out.size = uint16_t(keep + target.size);
            return true;
        }

        // The name in a CNAME's or DNAME's rdata, lowercased
        DnsName target_of(const DnssecRrset& s) noexcept {
            DnsName t;
            dns_wire_name_read(s.rdatas[0].data(), s.rdatas[0].size(), t);
            dns_name_lower(t);
            return t;
        }

        // The name whose chain says whether data at `owner` of `type` can be unsigned: the owner, or for a DS the
        // parent's side of the cut (RFC 4035 §5.2: the DS is the parent's; an unsigned child proves nothing of it)
        DnsName unsigned_target(const DnsName& owner, uint16_t type) {
            if (type != dns_type::ds || owner.is_root()) {
                return owner;
            }
            return suffix(owner, uint8_t(dnssec_labels(owner) - 1));
        }

        // ------------------------------------------------------------ the validation's context
        // A zone's keys as the walk reached them, or why it did not
        struct Chain {
            security sec = security::bogus;
            tracked_ptr<const DnssecZone> zone;
            std::string reason;
            uint16_t ede = dnssec_ede::bogus;
        };

        Chain chain_fail(security s, std::string why, uint16_t ede) {
            Chain c;
            c.sec = s;
            c.reason = std::move(why);
            c.ede = ede;
            return c;
        }

        Chain chain_insecure(std::string why) {
            return chain_fail(security::insecure, std::move(why), 0);
        }

        Chain chain_secure(tracked_ptr<const DnssecZone> z) {
            Chain c;
            c.sec = security::secure;
            c.zone = std::move(z);
            c.ede = 0;
            return c;
        }

        // An RRset checked: its verdict, and of a secure one its signer and the labels of the RRSIG that verified
        struct SetCheck {
            security sec = security::bogus;
            std::string reason;
            uint16_t ede = dnssec_ede::rrsigs_missing;
            uint32_t ttl_cap = 0;
            uint8_t labels = 0;       // the verified RRSIG's labels: fewer than the owner's, a wildcard's expansion
            DnsName signer;           // secure: the zone whose key verified it
        };

        // A chain the decision needs: to a target, stopping at a signer when one is given
        struct ChainNeed {
            DnsName target;
            bool has_signer = false;
            DnsName signer;

            bool same(const DnsName& t, const optional<DnsName>& s) const noexcept {
                return target == t && has_signer == bool(s) && (!s || signer == *s);
            }
        };

        struct ChainMemo {
            ChainNeed key;
            Chain chain;
        };

        struct Ctx {
            tracked_ptr<DnssecValidatorState> st;
            DnssecFetch fetch;
            int64_t now = 0;
            bool stub = false;
            async::stop_token stop;
            size_t fetches = 0;
            size_t verifications = 0;    // in units of the keys' cost
            size_t hashes = 0;
            std::string strip_key;
            const DnssecMessage* msg = nullptr;   // the response validated: its own DS and DNSKEY sets used before any fetch
                                                  // when its validations do not join others (a program's fetch)
            bool coalesce = true;                 // concurrent validations join one another's steps (not with a program's
                                                  // fetch, which may validate through this validator: joining its own
                                                  // step would wait on itself)
            // what the decision has learnt so far, kept across its rounds
            optional<ChainNeed> need;             // the chain the last round lacked
            deque<ChainMemo> memo;                // the chains walked or found in the cache (a few: the chain's zones)
            std::vector<SetCheck> checks;         // by the message's RRsets
            std::vector<uint8_t> checked;
            // the proofs' outcome (wildcard expansions, the denial and its zone's SOA cap), worked out once: a round
            // that stops after them for a chain takes them as they are (no NSEC3 hashed twice)
            struct Proofs {
                Verdict wild;
                uint8_t denial = 0;
                uint32_t soa_cap = 0;
            };
            optional<Proofs> proofs;
        };

        // A question of the validation, within its budget
        async::task<expected<vector<byte>, std::string>> ask(Ctx& ctx, DnsName name, uint16_t type) {
            if (ctx.stop.stop_requested()) {
                co_return unexpected(std::string("stopped"));
            }
            if (++ctx.fetches > DnssecMaxFetches) {
                co_return unexpected(std::string("more than " + std::to_string(DnssecMaxFetches) + " questions for one validation"));
            }
            auto r = co_await ctx.fetch(name, type);
            if (!r) {
                co_return unexpected(std::string(r.error().message().as_string_view()) + " (" + type_text(type) + " of " + text(name) + ")");
            }
            co_return std::move(*r);
        }

        // The RRset of the message at (owner, type) in a section (0: any)
        const DnssecRrset* find(const DnssecMessage& m, const DnsName& owner, uint16_t type, uint8_t section = 0) {
            for (auto& s : m.sets) {
                if (s.type == type && (section == 0 || s.section == section) && s.owner == owner) {
                    return &s;
                }
            }
            return nullptr;
        }

        // ------------------------------------------------------------ signatures
        // The RRset verified with a zone's keys: a signature of that zone of a key it has, in its time window. The
        // reason of a failure is put into words only once it is the outcome
        SetCheck verify_with(Ctx& ctx, const DnssecRrset& set, const DnssecZone& zone) {
            SetCheck out;
            int best = 0;   // how far the best failure got: 1 no key, 2 a time, 3 a bad signature
            DnssecSig time_failure = DnssecSig::expired;
            uint16_t missing_tag = 0;
            const uint8_t owner_labels = dnssec_labels(set.owner);
            std::vector<DnsBytes> canonical;   // the records' canonical form, made once for the RRset
            for (auto& sig : set.sigs) {
                if (!(sig.signer == zone.zone) || sig.labels > owner_labels || (is_wildcard(set.owner) && sig.labels >= owner_labels)) {
                    continue;
                }
                size_t tried = 0;
                for (auto& key : zone.keys) {
                    if (key.tag != sig.key_tag || key.algorithm != sig.algorithm) {
                        continue;
                    }
                    if (++tried > DnssecMaxKeysPerSig) {
                        break;
                    }
                    ctx.verifications += key.cost;
                    if (ctx.verifications > DnssecMaxVerifications) {
                        out.reason = "more than " + std::to_string(DnssecMaxVerifications) + " signature checks (in units of a key's cost) in one validation";
                        out.ede = dnssec_ede::bogus;
                        return out;
                    }
                    const DnssecSig got = dnssec_verify(set, sig, key, ctx.now, canonical);
                    switch (got) {
                        case DnssecSig::ok: {
                            out.sec = security::secure;
                            out.ede = 0;
                            const int64_t left = int64_t(sig.expiration) - int64_t(uint32_t(uint64_t(ctx.now)));
                            out.ttl_cap = uint32_t(std::min<int64_t>({int64_t(sig.original_ttl), int64_t(set.ttl), left > 0 ? left : 1}));
                            out.labels = sig.labels;
                            out.signer = zone.zone;
                            return out;
                        }
                        case DnssecSig::expired:
                        case DnssecSig::not_yet_valid:
                            if (best < 2) {
                                best = 2;
                                time_failure = got;
                            }
                            break;
                        case DnssecSig::bad:
                            best = 3;
                            break;
                        case DnssecSig::unsupported:
                            break;
                    }
                }
                if (tried == 0 && best < 1) {
                    best = 1;
                    missing_tag = sig.key_tag;
                }
            }
            const std::string what = text(set.owner) + " " + type_text(set.type);
            switch (best) {
                case 0:
                    out.reason = "no RRSIG of " + text(zone.zone) + " over " + what;
                    out.ede = dnssec_ede::rrsigs_missing;
                    break;
                case 1:
                    out.reason = "no DNSKEY of " + text(zone.zone) + " with the key tag " + std::to_string(missing_tag) + " of the RRSIG over " + what;
                    out.ede = dnssec_ede::dnskey_missing;
                    break;
                case 2:
                    out.reason = "RRSIG of " + what + (time_failure == DnssecSig::expired ? " expired" : " not yet valid");
                    out.ede = time_failure == DnssecSig::expired ? dnssec_ede::expired : dnssec_ede::not_yet_valid;
                    break;
                default:
                    out.reason = "the RRSIG of " + what + " does not verify";
                    out.ede = dnssec_ede::bogus;
                    break;
            }
            return out;
        }

        // A DNSKEY RRset's keys as a zone: those with the zone-key bit and not revoked (RFC 5011 §3)
        unique_ptr<DnssecZone> zone_of(const DnsName& name, const DnssecRrset& keys, uint32_t ttl_cap, int64_t now) {
            unique_ptr<DnssecZone> z = make_tracked<DnssecZone>();
            z->zone = name;
            for (auto& r : keys.rdatas) {
                DnssecKey k = dnssec_key(r.data(), r.size());
                if ((k.flags & 0x0100) && !(k.flags & 0x0080)) {
                    z->keys.push_back(std::move(k));
                }
            }
            z->expires = now + std::max<int64_t>(1, ttl_cap);
            return z;
        }

        // The keys of a DNSKEY RRset that a DS (or an anchor's DS or DNSKEY) points to: their indexes
        struct DsEntry {
            uint16_t tag;
            uint8_t algorithm;
            uint8_t digest_type;
            const uint8_t* digest;
            size_t digest_size;
        };

        bool read_ds(const DnsBytes& r, DsEntry& e) {
            if (r.size() < 5) {
                return false;
            }
            e.tag = uint16_t(r[0] << 8 | r[1]);
            e.algorithm = r[2];
            e.digest_type = r[3];
            e.digest = r.data() + 4;
            e.digest_size = r.size() - 4;
            return true;
        }

        // The DS entries usable (RFC 4509 §3: SHA-1 only for a key with no stronger digest; RFC 6840 §5.2: unknown digests ignored)
        std::vector<DsEntry> usable_ds(const std::vector<DsEntry>& all) {
            std::vector<DsEntry> out;
            for (auto& e : all) {
                if (!dnssec_algorithm_supported(e.algorithm) || !dnssec_digest_supported(e.digest_type)) {
                    continue;
                }
                if (e.digest_type == 1) {
                    bool stronger = false;
                    for (auto& o : all) {
                        stronger = stronger || (o.tag == e.tag && o.algorithm == e.algorithm && (o.digest_type == 2 || o.digest_type == 4));
                    }
                    if (stronger) {
                        continue;
                    }
                }
                out.push_back(e);
            }
            return out;
        }

        // A DNSKEY RRset of `name` trusted by DS entries (or anchor keys): its self-signature by a key a DS
        // names checked; the zone, or why not
        Chain trust_keys(Ctx& ctx, const DnsName& name, const DnssecRrset& keys, const std::vector<DsEntry>& ds, const std::vector<DnsBytes>& anchor_keys) {
            DnssecZone trusted;
            trusted.zone = name;
            for (auto& r : keys.rdatas) {
                DnssecKey k = dnssec_key(r.data(), r.size());
                if (!(k.flags & 0x0100) || (k.flags & 0x0080)) {
                    continue;   // RFC 4035 §5.2: the Zone Flag set; RFC 5011: a revoked key signs nothing
                }
                bool named = false;
                for (auto& a : anchor_keys) {
                    named = named || a == r;
                }
                for (auto& e : ds) {
                    if (named) {
                        break;
                    }
                    if (e.tag != k.tag || e.algorithm != k.algorithm) {
                        continue;
                    }
                    DnsBytes d;
                    if (dnssec_ds_digest(name, r.data(), r.size(), e.digest_type, d) && d.size() == e.digest_size && std::memcmp(d.data(), e.digest, d.size()) == 0) {
                        named = true;
                    }
                }
                if (named) {
                    trusted.keys.push_back(std::move(k));
                }
            }
            if (trusted.keys.empty()) {
                return chain_fail(security::bogus, "no DNSKEY of " + text(name) + " matches its DS", dnssec_ede::dnskey_missing);
            }
            SetCheck c = verify_with(ctx, keys, trusted);
            if (c.sec != security::secure) {
                return chain_fail(security::bogus, c.reason, c.ede ? c.ede : dnssec_ede::bogus);
            }
            return chain_secure(zone_of(name, keys, c.ttl_cap, ctx.now));
        }

        // ------------------------------------------------------------ NSEC
        struct Nsec {
            const DnssecRrset* set;
            DnsName next;           // lowercased
            const uint8_t* bitmap;
            size_t bitmap_size;
        };

        bool read_nsec(const DnssecRrset& s, Nsec& out) {
            if (s.rdatas.size() != 1) {
                return false;
            }
            const DnsBytes& r = s.rdatas[0];
            const size_t n = dns_wire_name_size(r.data(), r.size());
            if (n == 0) {
                return false;
            }
            dns_wire_name_read(r.data(), n, out.next);
            dns_name_lower(out.next);
            out.set = &s;
            out.bitmap = r.data() + n;
            out.bitmap_size = r.size() - n;
            return true;
        }

        bool has(const Nsec& n, uint16_t type) {
            return dnssec_bitmap_has(n.bitmap, n.bitmap_size, type);
        }

        // Whether the NSEC may speak of names below its owner (RFC 6840 §4.1: not a delegation's or a DNAME's)
        bool speaks_below(const Nsec& n) {
            return !((has(n, dns_type::ns) && !has(n, dns_type::soa)) || has(n, dns_type::dname));
        }

        // owner < name < next in the canonical order, the last NSEC of a zone wrapping to its apex
        bool covers(const Nsec& n, const DnsName& name) {
            const DnsName& owner = n.set->owner;
            if (dns_name_compare(owner, name) >= 0) {
                return false;
            }
            if (under(name, owner) && !speaks_below(n)) {
                return false;
            }
            const int next = dns_name_compare(name, n.next);
            const bool last = dns_name_compare(n.next, owner) <= 0;
            return next < 0 || last;
        }

        // ------------------------------------------------------------ NSEC3
        struct Nsec3 {
            const DnssecRrset* set;
            DnsName zone;
            uint8_t owner_hash[20];
            uint8_t next_hash[20];
            uint8_t flags = 0;
            uint16_t iterations = 0;
            const uint8_t* salt = nullptr;
            size_t salt_size = 0;
            const uint8_t* bitmap = nullptr;
            size_t bitmap_size = 0;
        };

        bool read_nsec3(const DnssecRrset& s, Nsec3& out) {
            if (s.rdatas.size() != 1 || s.owner.size < 2 || s.owner.bytes[0] != 32) {
                return false;   // the first label: 32 characters of base32hex for SHA-1's 20 bytes
            }
            const DnsBytes& r = s.rdatas[0];
            if (r.size() < 5 || r[0] != 1 || (r[1] & 0xFE) != 0) {
                return false;   // RFC 5155 §8.1, §8.2: SHA-1 and flags 0 or 1 alone
            }
            out.flags = r[1];
            out.iterations = uint16_t(r[2] << 8 | r[3]);
            const size_t salt = r[4];
            if (r.size() < 5 + salt + 1) {
                return false;
            }
            out.salt = r.data() + 5;
            out.salt_size = salt;
            const size_t hl = r[5 + salt];
            if (hl != 20 || r.size() < 6 + salt + hl) {
                return false;
            }
            std::memcpy(out.next_hash, r.data() + 6 + salt, 20);
            out.bitmap = r.data() + 6 + salt + hl;
            out.bitmap_size = r.size() - 6 - salt - hl;
            DnsBytes raw;
            if (!dns_base32hex_decode(std::string_view(reinterpret_cast<const char*>(s.owner.bytes + 1), 32), raw) || raw.size() != 20) {
                return false;
            }
            std::memcpy(out.owner_hash, raw.data(), 20);
            out.zone.size = uint16_t(s.owner.size - 33);
            sgcl::detail::copy_bytes(out.zone.bytes, s.owner.bytes + 33, out.zone.size);
            out.set = &s;
            return true;
        }

        bool has3(const Nsec3& n, uint16_t type) {
            return dnssec_bitmap_has(n.bitmap, n.bitmap_size, type);
        }

        // The NSEC3s of one zone with one set of parameters (the first's): their hashes of names
        struct Nsec3Proof {
            std::vector<Nsec3> all;
            bool too_many_iterations = false;

            bool hash(Ctx& ctx, const DnsName& name, uint8_t out[20]) const {
                if (all.empty() || ++ctx.hashes > DnssecMaxNsec3Hashes) {
                    return false;
                }
                nsec3_hash(name, all[0].salt, all[0].salt_size, all[0].iterations, out);
                return true;
            }

            const Nsec3* matching(Ctx& ctx, const DnsName& name) const {
                uint8_t h[20];
                if (!hash(ctx, name, h)) {
                    return nullptr;
                }
                for (auto& n : all) {
                    if (std::memcmp(n.owner_hash, h, 20) == 0) {
                        return &n;
                    }
                }
                return nullptr;
            }

            const Nsec3* covering(Ctx& ctx, const DnsName& name) const {
                uint8_t h[20];
                if (!hash(ctx, name, h)) {
                    return nullptr;
                }
                for (auto& n : all) {
                    const int a = std::memcmp(n.owner_hash, h, 20);
                    const int b = std::memcmp(h, n.next_hash, 20);
                    const bool last = std::memcmp(n.next_hash, n.owner_hash, 20) <= 0;
                    if (a < 0 && (b < 0 || last)) {
                        return &n;
                    }
                    if (last && a > 0 && b < 0) {
                        return &n;   // the wrap of the last NSEC3: below the first hash
                    }
                }
                return nullptr;
            }

            // RFC 5155 §8.3: the closest encloser of name and the NSEC3 that covers the next closer name; false when not proved
            bool closest_encloser(Ctx& ctx, const DnsName& name, DnsName& ce, const Nsec3*& next_closer) const {
                if (all.empty()) {
                    return false;
                }
                const DnsName& zone = all[0].zone;
                const uint8_t zl = dnssec_labels(zone), nl = dnssec_labels(name);
                if (!under(name, zone)) {
                    return false;
                }
                // from the name up: the first ancestor matched, the one below it covered
                for (uint8_t k = nl; k >= zl && k > 0; --k) {
                    DnsName x = suffix(name, k);
                    const Nsec3* m = matching(ctx, x);
                    if (!m) {
                        continue;
                    }
                    if (k == nl) {
                        return false;   // the name itself exists: no closest encloser below it
                    }
                    if (has3(*m, dns_type::dname) || (has3(*m, dns_type::ns) && !has3(*m, dns_type::soa))) {
                        return false;   // a delegation's or a DNAME's NSEC3 cannot deny below it (§8.3)
                    }
                    DnsName nc = suffix(name, uint8_t(k + 1));
                    const Nsec3* c = covering(ctx, nc);
                    if (!c) {
                        return false;
                    }
                    ce = x;
                    next_closer = c;
                    return true;
                }
                return false;
            }
        };

        // The NSEC3 RRsets of the message of a zone (validated by the caller), the first's parameters
        Nsec3Proof nsec3_of(const DnssecMessage& m, const DnsName& zone, const std::vector<bool>& valid) {
            Nsec3Proof p;
            for (size_t i = 0; i < m.sets.size(); ++i) {
                const auto& s = m.sets[i];
                if (s.type != dns_type::nsec3 || !valid[i]) {
                    continue;
                }
                Nsec3 n;
                if (!read_nsec3(s, n) || !(n.zone == zone)) {
                    continue;
                }
                if (!p.all.empty() && (n.iterations != p.all[0].iterations || n.salt_size != p.all[0].salt_size ||
                                       std::memcmp(n.salt, p.all[0].salt, n.salt_size) != 0)) {
                    continue;   // §8.2: other parameters ignored
                }
                if (n.iterations > DnssecMaxNsec3Iterations) {
                    p.too_many_iterations = true;
                }
                p.all.push_back(n);
            }
            return p;
        }

        // ------------------------------------------------------------ what a denial proves
        enum class Denial : uint8_t {
            none,          // proves nothing about the name
            nodata,        // the name exists without the type
            nxdomain,      // the name does not exist (and no wildcard covers it)
            no_cut,        // DS: the name is no zone cut (no NS)
            insecure_cut,  // DS: a delegation without DS, or NSEC3 opt-out over it
            insecure,      // NSEC3 iterations past the limit
            opt_out        // the next closer name in an NSEC3 opt-out span (RFC 5155 §9.2: insecure at most)
        };

        // The denial the NSEC RRsets (validated) give of (name, type)
        Denial nsec_denial(Ctx& ctx, const DnssecMessage& m, const std::vector<bool>& valid, const DnsName& zone, const DnsName& name, uint16_t type, bool name_error) {
            (void)ctx;
            std::vector<Nsec> all;
            for (size_t i = 0; i < m.sets.size(); ++i) {
                Nsec n;
                if (m.sets[i].type == dns_type::nsec && valid[i] && under(m.sets[i].owner, zone) && read_nsec(m.sets[i], n)) {
                    all.push_back(n);
                }
            }
            if (all.empty()) {
                return Denial::none;
            }
            // the name itself: NODATA (DS: whether it is a cut); it exists, so never an NXDOMAIN
            for (auto& n : all) {
                if (n.set->owner == name) {
                    if (name_error) {
                        return Denial::none;
                    }
                    if (type == dns_type::ds) {
                        if (has(n, dns_type::ds) || has(n, dns_type::soa)) {
                            return Denial::none;
                        }
                        return has(n, dns_type::ns) ? Denial::insecure_cut : Denial::no_cut;
                    }
                    // RFC 6840 §4.4: the parent's NSEC at a cut (NS without SOA) speaks of the parent's side alone:
                    // it denies a DS there, never another type, which the child's zone holds
                    if (has(n, type) || has(n, dns_type::cname) || (has(n, dns_type::ns) && !has(n, dns_type::soa))) {
                        return Denial::none;
                    }
                    return Denial::nodata;
                }
            }
            // covered: the name does not exist, or is an empty non-terminal
            const Nsec* cover = nullptr;
            for (auto& n : all) {
                if (covers(n, name)) {
                    cover = &n;
                    break;
                }
            }
            if (!cover) {
                return Denial::none;
            }
            if (strictly_under(cover->next, name)) {
                // an empty non-terminal: the name exists, with nothing (RFC 4035 §5.4)
                if (name_error) {
                    return Denial::none;
                }
                return type == dns_type::ds ? Denial::no_cut : Denial::nodata;
            }
            // the closest encloser and its wildcard (RFC 4035 §5.4)
            DnsName ce = common(name, cover->set->owner);
            DnsName ce2 = common(name, cover->next);
            if (dnssec_labels(ce2) > dnssec_labels(ce)) {
                ce = ce2;
            }
            if (!under(ce, zone)) {
                return Denial::none;
            }
            DnsName wild;
            if (!wildcard_of(ce, wild)) {
                return Denial::none;
            }
            for (auto& n : all) {
                if (n.set->owner == wild) {
                    // a wildcard that exists: NODATA of the wildcard (RFC 4035 §3.1.3.4) when it lacks the type
                    if (!name_error && !has(n, type) && !has(n, dns_type::cname)) {
                        return Denial::nodata;
                    }
                    return Denial::none;
                }
            }
            for (auto& n : all) {
                if (covers(n, wild)) {
                    return type == dns_type::ds ? Denial::nxdomain : (name_error ? Denial::nxdomain : Denial::none);
                }
            }
            return Denial::none;
        }

        Denial nsec3_denial(Ctx& ctx, const Nsec3Proof& p, const DnsName& name, uint16_t type, bool name_error) {
            if (p.all.empty()) {
                return Denial::none;
            }
            if (p.too_many_iterations) {
                return Denial::insecure;   // RFC 9276 §3.2
            }
            // §8.5, §8.6: a matching NSEC3
            if (const Nsec3* m = p.matching(ctx, name)) {
                if (name_error) {
                    return Denial::none;
                }
                if (type == dns_type::ds) {
                    if (has3(*m, dns_type::ds) || has3(*m, dns_type::soa)) {
                        return Denial::none;
                    }
                    return has3(*m, dns_type::ns) ? Denial::insecure_cut : Denial::no_cut;
                }
                // RFC 6840 §4.4: a delegation's NSEC3 (NS without SOA) denies a DS at the cut alone
                if (has3(*m, type) || has3(*m, dns_type::cname) || (has3(*m, dns_type::ns) && !has3(*m, dns_type::soa))) {
                    return Denial::none;
                }
                return Denial::nodata;
            }
            DnsName ce;
            const Nsec3* next_closer = nullptr;
            if (!p.closest_encloser(ctx, name, ce, next_closer)) {
                return Denial::none;
            }
            if (type == dns_type::ds && !name_error) {
                // §8.6: no matching NSEC3: the next closer's covering NSEC3 must be opt-out — and then the denial
                // is insecure at most (§9.2): the span may hide an unsigned delegation
                return (next_closer->flags & 1) ? Denial::opt_out : Denial::none;
            }
            DnsName wild;
            if (!wildcard_of(ce, wild)) {
                return Denial::none;
            }
            // RFC 5155 §9.2: an opt-out span over the next closer name may hold unsigned delegations (the name
            // may exist below one), so neither an NXDOMAIN nor a wildcard's NODATA it takes part in is secure
            const bool opt_out = (next_closer->flags & 1) != 0;
            if (const Nsec3* w = p.matching(ctx, wild)) {
                // §8.7: wildcard NODATA
                if (!name_error && !has3(*w, type) && !has3(*w, dns_type::cname)) {
                    return opt_out ? Denial::opt_out : Denial::nodata;
                }
                return Denial::none;
            }
            if (p.covering(ctx, wild)) {
                if (name_error) {
                    return opt_out ? Denial::opt_out : Denial::nxdomain;   // §8.4
                }
                return Denial::none;   // NODATA of a name that does not exist: no proof of either
            }
            return Denial::none;
        }

        // ------------------------------------------------------------ the chain of trust
        // The keys of an anchor's zone: its DNSKEY set fetched, matched to the anchor, self-signed
        // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s, attempts
        // rounds; sgcl/net/dns.h)
        async::task<Chain> anchor_zone(Ctx& ctx, DnssecAnchor anchor) {
            if (tracked_ptr<const DnssecZone> z; ctx.st->find(anchor.zone, ctx.now, z)) {
                Chain c;
                c.sec = z->insecure ? security::insecure : security::secure;
                c.zone = z;
                c.reason = z->reason;
                c.ede = 0;
                co_return c;
            }
            // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
            // attempts rounds; sgcl/net/dns.h)
            std::vector<DsEntry> all;
            for (auto& d : anchor.ds) {
                DsEntry e;
                if (read_ds(d.first, e)) {
                    all.push_back(e);
                }
            }
            // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
            // attempts rounds; sgcl/net/dns.h)
            std::vector<DsEntry> ds = usable_ds(all);
            bool key_supported = false;
            for (auto& k : anchor.keys) {
                key_supported = key_supported || (k.size() >= 4 && dnssec_algorithm_supported(k[3]));
            }
            if (ds.empty() && !key_supported) {
                co_return chain_insecure("the trust anchor of " + text(anchor.zone) + " has no supported algorithm");
            }
            // the response's own set only for a validation that joins no other (a program's fetch validating what
            // it fetched); a joined step is shared, and a response's sets must never decide for another validation
            // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
            // attempts rounds; sgcl/net/dns.h)
            DnssecMessage m;
            const DnssecRrset* keys = !ctx.coalesce && ctx.msg ? find(*ctx.msg, anchor.zone, dns_type::dnskey, 1) : nullptr;
            bool fetched = false;
            if (!keys) {
                auto got = co_await ask(ctx, anchor.zone, dns_type::dnskey);
                if (!got) {
                    co_return chain_fail(security::indeterminate, got.error(), dnssec_ede::network_error);
                }
                std::string why;
                if (!dnssec_parse(reinterpret_cast<const uint8_t*>(got->data()), got->size(), m, why)) {
                    co_return chain_fail(security::bogus, "the DNSKEY answer of " + text(anchor.zone) + ": " + why, dnssec_ede::dnskey_missing);
                }
                keys = find(m, anchor.zone, dns_type::dnskey, 1);
                fetched = true;
            }
            // decision 6: a resolver that passes no DNSSEC records (the root's DNSKEY set without its RRSIG, or no
            // such set at all where the root must have one) makes everything insecure through it, for the module's
            // resolver alone; remembered for DnssecStripMemory seconds. Only the validator's own question of the
            // root's keys decides it, never a set inside the response validated
            if (ctx.stub && fetched && anchor.zone.is_root() && (!keys || keys->sigs.empty())) {
                std::lock_guard<std::mutex> g(ctx.st->m);
                ctx.st->stripping[ctx.strip_key] = ctx.now + DnssecStripMemory;
                co_return chain_insecure("the resolver passes no DNSSEC records");
            }
            if (!keys) {
                co_return chain_fail(security::bogus, "no DNSKEY at the trust anchor " + text(anchor.zone), dnssec_ede::dnskey_missing);
            }
            Chain c = trust_keys(ctx, anchor.zone, *keys, ds, anchor.keys);
            if (c.sec == security::secure) {
                ctx.st->put(c.zone);
            }
            co_return c;
        }

        // One step down from a secure zone to `name` below it: the DS of name and the child's keys, or a
        // proof that name is no cut, an unsigned cut, or no name
        enum class StepKind : uint8_t {
            child,
            no_cut,
            insecure,
            nonexistent,
            fail
        };

        struct Step {
            StepKind kind = StepKind::fail;
            Chain chain;      // child: the child's; fail: why
        };

        async::task<Step> step_down(Ctx& ctx, tracked_ptr<const DnssecZone> parent, DnsName name) {
            // rules-lint: ok short: a step's reason
            Step out;
            // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
            // attempts rounds; sgcl/net/dns.h)
            DnssecMessage fetched;
            // rules-lint: ok short: a reason text
            std::string why;
            const DnssecMessage* mp = nullptr;
            if (!ctx.coalesce && ctx.msg && ctx.msg->qtype == dns_type::ds && ctx.msg->qname == name) {
                mp = ctx.msg;   // the response is this DS answer itself (a program's fetch validating what it fetched)
            } else {
                auto got = co_await ask(ctx, name, dns_type::ds);
                if (!got) {
                    out.chain = chain_fail(security::indeterminate, got.error(), dnssec_ede::network_error);
                    co_return out;
                }
                if (!dnssec_parse(reinterpret_cast<const uint8_t*>(got->data()), got->size(), fetched, why)) {
                    out.chain = chain_fail(security::bogus, "the DS answer of " + text(name) + ": " + why, dnssec_ede::bogus);
                    co_return out;
                }
                mp = &fetched;
            }
            const DnssecMessage& m = *mp;
            if (const DnssecRrset* ds = find(m, name, dns_type::ds, 1)) {
                // rules-lint: ok short: a check's reason
                SetCheck c = verify_with(ctx, *ds, *parent);
                if (c.sec != security::secure) {
                    out.chain = chain_fail(security::bogus, c.reason, c.ede);
                    co_return out;
                }
                // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
                // attempts rounds; sgcl/net/dns.h)
                std::vector<DsEntry> all;
                for (auto& r : ds->rdatas) {
                    DsEntry e;
                    if (read_ds(r, e)) {
                        all.push_back(e);
                    }
                }
                // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
                // attempts rounds; sgcl/net/dns.h)
                std::vector<DsEntry> usable = usable_ds(all);
                if (usable.empty()) {
                    // RFC 4035 §5.2: a DS of algorithms or digests none of which is supported: an insecure child
                    out.kind = StepKind::insecure;
                    out.chain = chain_insecure("the DS of " + text(name) + " has no supported algorithm or digest");
                    co_return out;
                }
                // the child's DNSKEY set: the response's own when it is that set and the validation joins no other
                // (a program's fetch that validates what it fetches through this validator then needs no fetch of
                // the set it is validating), else fetched
                // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s,
                // attempts rounds; sgcl/net/dns.h)
                DnssecMessage km;
                const DnssecRrset* keys = !ctx.coalesce && ctx.msg ? find(*ctx.msg, name, dns_type::dnskey, 1) : nullptr;
                if (!keys) {
                    auto keys_got = co_await ask(ctx, name, dns_type::dnskey);
                    if (!keys_got) {
                        out.chain = chain_fail(security::indeterminate, keys_got.error(), dnssec_ede::network_error);
                        co_return out;
                    }
                    if (!dnssec_parse(reinterpret_cast<const uint8_t*>(keys_got->data()), keys_got->size(), km, why)) {
                        out.chain = chain_fail(security::bogus, "the DNSKEY answer of " + text(name) + ": " + why, dnssec_ede::dnskey_missing);
                        co_return out;
                    }
                    keys = find(km, name, dns_type::dnskey, 1);
                }
                if (!keys) {
                    out.chain = chain_fail(security::bogus, "no DNSKEY at " + text(name) + ", which its DS names", dnssec_ede::dnskey_missing);
                    co_return out;
                }
                out.chain = trust_keys(ctx, name, *keys, usable, {});
                out.kind = out.chain.sec == security::secure ? StepKind::child : StepKind::fail;
                co_return out;
            }
            // no DS: a proof from the parent's zone, its NSEC/NSEC3 signed by it
            std::vector<bool> valid(m.sets.size(), false);
            bool any_sig = false;
            for (size_t i = 0; i < m.sets.size(); ++i) {
                const auto& s = m.sets[i];
                any_sig = any_sig || !s.sigs.empty();
                if ((s.type == dns_type::nsec || s.type == dns_type::nsec3) && s.section == 2) {
                    valid[i] = verify_with(ctx, s, *parent).sec == security::secure;
                }
            }
            // a CNAME at the name: the name exists (an alias), and is no cut
            if (const DnssecRrset* cname = find(m, name, dns_type::cname, 1)) {
                if (verify_with(ctx, *cname, *parent).sec == security::secure) {
                    out.kind = StepKind::no_cut;
                    co_return out;
                }
            }
            Denial d = nsec_denial(ctx, m, valid, parent->zone, name, dns_type::ds, m.rcode == 3);
            if (d == Denial::none) {
                Nsec3Proof p = nsec3_of(m, parent->zone, valid);
                d = nsec3_denial(ctx, p, name, dns_type::ds, m.rcode == 3);
            }
            switch (d) {
                case Denial::no_cut:
                case Denial::nodata:
                    out.kind = StepKind::no_cut;
                    co_return out;
                case Denial::insecure_cut:
                    out.kind = StepKind::insecure;
                    out.chain = chain_insecure("the delegation to " + text(name) + " has no DS (proved by " + text(parent->zone) + ")");
                    co_return out;
                case Denial::opt_out:
                    out.kind = StepKind::insecure;
                    out.chain = chain_insecure("an NSEC3 opt-out span of " + text(parent->zone) + " over " + text(name));
                    co_return out;
                case Denial::insecure:
                    out.kind = StepKind::insecure;
                    out.chain = chain_insecure("NSEC3 of " + text(parent->zone) + " with more than " + std::to_string(DnssecMaxNsec3Iterations) + " iterations");
                    co_return out;
                case Denial::nxdomain:
                    out.kind = StepKind::nonexistent;
                    co_return out;
                case Denial::none:
                    break;
            }
            out.chain = chain_fail(security::bogus, std::string(any_sig ? "no proof" : "no signed proof") + " that " + text(name) + " has no DS in " + text(parent->zone),
                                   dnssec_ede::nsec_missing);
            co_return out;
        }

        // What the cache says of a chain before any fetch: a verdict already (a negative anchor, no anchor, a
        // signer that cannot be, an insecure cut known), or the deepest zone known on the way (none: the anchor's
        // keys must be fetched)
        struct ChainStart {
            optional<Chain> done;
            tracked_ptr<const DnssecZone> cur;
            const DnssecAnchor* anchor = nullptr;
            DnsName stop_at;
            uint8_t to = 0;
        };

        ChainStart chain_start(Ctx& ctx, const DnsName& target, const optional<DnsName>& signer) {
            ChainStart s;
            // a negative trust anchor (RFC 7646): the target insecure
            for (auto& n : ctx.st->negative) {
                if (under(target, n)) {
                    s.done = chain_insecure("a negative trust anchor at " + text(n));
                    return s;
                }
            }
            for (auto& a : ctx.st->anchors) {
                if (under(target, a.zone) && (!s.anchor || dnssec_labels(a.zone) > dnssec_labels(s.anchor->zone))) {
                    s.anchor = &a;
                }
            }
            if (!s.anchor) {
                s.done = chain_insecure("no trust anchor above " + text(target));
                return s;
            }
            if (signer && !under(target, *signer)) {
                s.done = chain_fail(security::bogus, "an RRSIG signer " + text(*signer) + " above which " + text(target) + " is not", dnssec_ede::bogus);
                return s;
            }
            if (signer && !under(*signer, s.anchor->zone)) {
                s.done = chain_fail(security::bogus, "an RRSIG signer " + text(*signer) + " outside the trust anchor's tree", dnssec_ede::bogus);
                return s;
            }
            s.stop_at = signer ? *signer : target;
            // the deepest zone known between the anchor and where the walk stops: secure keys or an insecure cut
            const uint8_t from = dnssec_labels(s.anchor->zone);
            s.to = dnssec_labels(s.stop_at);
            for (uint8_t k = s.to; k >= from; --k) {
                if (ctx.st->find(suffix(s.stop_at, k), ctx.now, s.cur)) {
                    if (s.cur->insecure) {
                        s.done = chain_insecure(s.cur->reason);
                        s.cur = nullptr;
                        return s;
                    }
                    break;
                }
                if (k == 0) {
                    break;
                }
            }
            return s;
        }

        // The chain from the cache alone; nullopt when a fetch is needed
        optional<Chain> chain_cached(Ctx& ctx, const DnsName& target, const optional<DnsName>& signer) {
            ChainStart s = chain_start(ctx, target, signer);
            if (s.done) {
                return std::move(*s.done);
            }
            if (s.cur && dnssec_labels(s.cur->zone) == s.to) {
                return chain_secure(s.cur);   // the zone of the stop itself (with a signer: the signer's keys)
            }
            return nullopt;
        }

        // The chain from the closest anchor down to `target` (lowercased): the keys of the deepest secure zone
        // on the way, stopping at `signer` when one is given (a signed RRset's zone), or why the chain ends
        // (an unsigned cut proved: insecure). A loop over the labels between: each label one step
        async::task<Chain> chain_to(Ctx& ctx, DnsName target, optional<DnsName> signer) {
            // rules-lint: ok short: a chain's start
            ChainStart s = chain_start(ctx, target, signer);
            if (s.done) {
                co_return std::move(*s.done);
            }
            tracked_ptr<const DnssecZone> cur = s.cur;
            const DnsName stop_at = s.stop_at;
            const uint8_t to = s.to;
            if (!cur) {
                // concurrent validations of a cold cache join one fetch of the anchor's keys
                // rules-lint: ok the program's trust anchor
                DnssecAnchor copy = *s.anchor;
                // rules-lint: ok short: a memo key
                const std::string key = "anchor:" + std::string(reinterpret_cast<const char*>(copy.zone.bytes), copy.zone.size);
                Chain a = ctx.coalesce ? co_await ctx.st->flights.run(string(key), [&ctx, copy]() {
                    return anchor_zone(ctx, copy);
                }) : co_await anchor_zone(ctx, copy);
                if (a.sec != security::secure) {
                    co_return a;
                }
                cur = a.zone;
            }
            for (uint8_t k = uint8_t(dnssec_labels(cur->zone) + 1); k <= to; ++k) {
                DnsName child = suffix(stop_at, k);
                // rules-lint: ok short: a memo key
                const std::string key(reinterpret_cast<const char*>(child.bytes), child.size);
                // concurrent validations needing this cut join one step (no lock held across the fetch)
                tracked_ptr<const DnssecZone> parent = cur;
                Step st = ctx.coalesce ? co_await ctx.st->flights.run(string(key), [&ctx, parent, child]() {
                    return step_down(ctx, parent, child);
                }) : co_await step_down(ctx, parent, child);
                switch (st.kind) {
                    case StepKind::child:
                        ctx.st->put(st.chain.zone);
                        cur = st.chain.zone;
                        break;
                    case StepKind::no_cut:
                        break;
                    case StepKind::insecure: {
                        unique_ptr<DnssecZone> z = make_tracked<DnssecZone>();
                        z->zone = child;
                        z->insecure = true;
                        z->reason = st.chain.reason;
                        z->expires = ctx.now + 300;
                        ctx.st->put(std::move(z));
                        co_return chain_insecure(st.chain.reason);
                    }
                    case StepKind::nonexistent:
                        if (signer) {
                            co_return chain_fail(security::bogus, "the RRSIG signer " + text(*signer) + " is below " + text(child) + ", which " + text(cur->zone) + " proves does not exist",
                                                 dnssec_ede::bogus);
                        }
                        co_return chain_secure(cur);   // nothing below exists: the target is denied in cur's zone
                    case StepKind::fail:
                        co_return st.chain;
                }
            }
            if (signer && !(cur->zone == *signer)) {
                co_return chain_fail(security::bogus, "the RRSIG signer " + text(*signer) + " is no zone cut of " + text(cur->zone), dnssec_ede::bogus);
            }
            co_return chain_secure(cur);
        }

        // The chain the decision asks for: walked already in this validation, or the cache's; null (and noted as the
        // round's need) when it must be walked first
        const Chain* chain_of(Ctx& ctx, const DnsName& target, const optional<DnsName>& signer) {
            for (auto& e : ctx.memo) {
                if (e.key.same(target, signer)) {
                    return &e.chain;
                }
            }
            if (auto c = chain_cached(ctx, target, signer)) {
                ChainMemo e;
                e.key.target = target;
                e.key.has_signer = bool(signer);
                if (signer) {
                    e.key.signer = *signer;
                }
                e.chain = std::move(*c);
                ctx.memo.push_back(std::move(e));
                return &ctx.memo.back().chain;
            }
            ChainNeed n;
            n.target = target;
            n.has_signer = bool(signer);
            if (signer) {
                n.signer = *signer;
            }
            ctx.need = n;
            return nullptr;
        }

        // An RRset of the response: verified with its signer's keys; unsigned, insecure only where the chain
        // proves an unsigned cut above it (else bogus: RRSIGs missing). Kept for the validation's later rounds;
        // null while its chain is still to be walked
        const SetCheck* set_check(Ctx& ctx, const DnssecMessage& m, size_t i) {
            if (ctx.checked[i]) {
                return &ctx.checks[i];
            }
            const DnssecRrset& set = m.sets[i];
            optional<DnsName> signer;
            for (auto& s : set.sigs) {
                if (under(set.owner, s.signer)) {
                    signer = s.signer;
                    break;
                }
            }
            const Chain* c = chain_of(ctx, signer ? *signer : unsigned_target(set.owner, set.type), signer);
            if (!c) {
                return nullptr;
            }
            SetCheck out;
            if (c->sec != security::secure) {
                out.sec = c->sec;
                out.reason = c->reason;
                out.ede = c->ede;
            } else if (!signer) {
                out.sec = security::bogus;
                out.reason = "no RRSIG over " + text(set.owner) + " " + type_text(set.type) + " in the signed zone " + text(c->zone->zone);
                out.ede = dnssec_ede::rrsigs_missing;
            } else {
                out = verify_with(ctx, set, *c->zone);
                // RFC 4035 §5.3.1: the signer is the zone that holds the RRset: a zone cut known between the two (a
                // zone validated or proved unsigned below the signer, above the owner) makes the signature a parent's
                // over its child's data (a DS and an NSEC, at the cut itself, are the parent's own: RFC 4035 §2.4,
                // RFC 6840 §4.4). Looked for only when the signature verified (it can only take the verdict back),
                // so its walk over the labels is paid for by a signature check of the validation's budget
                const uint8_t sl = dnssec_labels(*signer), ol = dnssec_labels(set.owner);
                const uint8_t last = (set.type == dns_type::ds || set.type == dns_type::nsec) ? uint8_t(ol - 1) : ol;
                if (out.sec == security::secure && last > sl) {
                    if (const uint8_t k = ctx.st->cut_between(set.owner, uint8_t(sl + 1), last, ctx.now)) {
                        out = SetCheck();
                        out.sec = security::bogus;
                        out.reason = "the RRSIG of " + text(*signer) + " over " + text(set.owner) + " " + type_text(set.type) + ", below the zone cut at " + text(suffix(set.owner, k));
                        out.ede = dnssec_ede::bogus;
                    }
                }
            }
            ctx.checks[i] = std::move(out);
            ctx.checked[i] = 1;
            return &ctx.checks[i];
        }

        // ------------------------------------------------------------ the response
        // The zone an RRset claims to be of: the signer of its first RRSIG whose signer is at or above its owner
        optional<DnsName> signer_of(const DnssecRrset& set) {
            for (auto& s : set.sigs) {
                if (under(set.owner, s.signer)) {
                    return s.signer;
                }
            }
            return nullopt;
        }

        // Whether the chain an RRset's check needs is at hand (walked, or in the cache); false notes it as the need
        bool chain_ready(Ctx& ctx, const DnssecMessage& m, size_t i) {
            if (ctx.checked[i]) {
                return true;
            }
            optional<DnsName> signer = signer_of(m.sets[i]);
            return chain_of(ctx, signer ? *signer : unsigned_target(m.sets[i].owner, m.sets[i].type), signer) != nullptr;
        }

        // What an RRset of the answer section is to the question
        enum Role : uint8_t {
            off,           // no part of the chain
            answer,        // the type asked, at the chain's end
            alias,         // a CNAME on the way
            dname,         // a DNAME above a name on the way
            synthesized    // a DNAME's CNAME (RFC 6672 §5.3.1: unsigned, of its DNAME's security)
        };

        dns::validator::result result_of(const Verdict& v) {
            dns::validator::result out;
            out.security = v.sec;
            out.reason = string(v.reason);
            out.ede = v.sec == security::secure || v.sec == security::insecure ? 0 : (v.ede ? v.ede : dnssec_ede::bogus);
            out.ttl_cap = v.sec == security::secure ? v.ttl_cap : 0;
            return out;
        }

        dns::validator::result bogus_result(std::string why, uint16_t ede) {
            Verdict v;
            v.worsen(security::bogus, why, ede);
            return result_of(v);
        }

        // One round of the decision over the response: its verdict, or nullopt when a chain must be walked first
        // (ctx.need). The RRsets' checks, the chains and the proofs' outcome are kept for the next round: nothing is
        // checked or hashed twice in a validation, whatever its rounds
        optional<dns::validator::result> decide(Ctx& ctx, const DnssecMessage& m) {
            const size_t n = m.sets.size();
            if (ctx.checked.size() != n) {
                ctx.checks.assign(n, SetCheck());
                ctx.checked.assign(n, 0);
            }
            ctx.need.reset();
            for (auto& s : m.sets) {
                if (s.section != 3 && s.klass != DnsClassIn) {
                    return bogus_result("a record of a class other than IN", dnssec_ede::bogus);
                }
            }
            // 1. the question's chain: the qname, its CNAME and DNAME steps, the records of the type at the end
            std::vector<uint8_t> role(n, off);
            std::vector<size_t> synthesis(n, n);   // a synthesized CNAME's DNAME
            DnsName name = m.qname;
            bool answered = false;
            for (size_t hops = 0;; ++hops) {
                if (hops > DnssecMaxHops) {
                    return bogus_result("a chain of more than " + std::to_string(DnssecMaxHops) + " aliases", dnssec_ede::bogus);
                }
                bool found = false;
                const DnssecRrset* cname = nullptr;
                size_t ci = n, di = n;
                for (size_t i = 0; i < n; ++i) {
                    const auto& s = m.sets[i];
                    if (s.section != 1) {
                        continue;
                    }
                    if (s.owner == name && (s.type == m.qtype || m.qtype == 255)) {
                        role[i] = answer;
                        found = true;
                    } else if (s.owner == name && s.type == dns_type::cname) {
                        cname = &s;
                        ci = i;
                    } else if (s.type == dns_type::dname && s.rdatas.size() == 1 && strictly_under(name, s.owner) &&
                               (di == n || dnssec_labels(s.owner) > dnssec_labels(m.sets[di].owner))) {
                        di = i;
                    }
                }
                if (found) {
                    answered = true;
                    break;
                }
                if (di != n) {
                    // a DNAME above the name (RFC 6672 §2.2): the synthesized CNAME follows from it, signed or not
                    if (role[di] == off) {
                        role[di] = dname;
                    }
                    DnsName next;
                    if (!dname_substitute(name, m.sets[di].owner, target_of(m.sets[di]), next)) {
                        break;   // YXDOMAIN: the substitution does not fit
                    }
                    if (cname) {
                        if (cname->rdatas.size() != 1 || !(target_of(*cname) == next)) {
                            return bogus_result("the CNAME at " + text(name) + " is not the synthesis of the DNAME at " + text(m.sets[di].owner), dnssec_ede::bogus);
                        }
                        role[ci] = synthesized;
                        synthesis[ci] = di;
                    }
                    name = next;
                    continue;
                }
                if (cname) {
                    if (cname->rdatas.size() != 1) {
                        return bogus_result("a CNAME RRset of " + std::to_string(cname->rdatas.size()) + " records at " + text(name), dnssec_ede::bogus);
                    }
                    role[ci] = alias;
                    name = target_of(*cname);
                    continue;
                }
                break;
            }
            // 2. the answer section holds the chain alone: anything else is not the question's, and is never
            // handed out as validated (a signed RRset of another zone, an unsigned one of anywhere)
            for (size_t i = 0; i < n; ++i) {
                if (m.sets[i].section == 1 && role[i] == off) {
                    return bogus_result("the answer section holds " + text(m.sets[i].owner) + " " + type_text(m.sets[i].type) + ", which is no part of the question's chain",
                                        dnssec_ede::bogus);
                }
            }
            // 3. the chain's RRsets verified with their signers' keys (the chains first: no check of a round that
            // still lacks one)
            auto signed_or_own = [&](size_t i) {
                return role[i] != synthesized || !m.sets[i].sigs.empty();
            };
            for (size_t i = 0; i < n; ++i) {
                if (role[i] != off && signed_or_own(i) && !chain_ready(ctx, m, i)) {
                    return nullopt;
                }
            }
            Verdict v;
            for (size_t i = 0; i < n; ++i) {
                if (role[i] == off) {
                    continue;
                }
                const SetCheck* c = signed_or_own(i) ? set_check(ctx, m, i) : set_check(ctx, m, synthesis[i]);
                if (!c) {
                    return nullopt;
                }
                v.worsen(c->sec, c->reason, c->ede);
                if (c->sec == security::secure) {
                    v.cap(c->ttl_cap);
                }
            }
            if (v.sec == security::bogus) {
                return result_of(v);
            }
            // 4. what the proofs need: wildcard expansions (the next closer name absent, RFC 4035 §5.3.4, RFC 5155
            // §8.8), a denial of the chain's end, or a referral's DS
            std::vector<size_t> expanded;
            for (size_t i = 0; i < n; ++i) {
                const auto& s = m.sets[i];
                if ((role[i] == answer || role[i] == alias) && ctx.checks[i].sec == security::secure &&
                    ctx.checks[i].labels < dnssec_labels(s.owner) - (is_wildcard(s.owner) ? 1 : 0)) {
                    expanded.push_back(i);
                }
            }
            bool answers = false, soa_any = false, proof_any = false;
            size_t ns = n;
            for (size_t i = 0; i < n; ++i) {
                const auto& s = m.sets[i];
                answers = answers || s.section == 1;
                if (s.section != 2) {
                    continue;
                }
                soa_any = soa_any || s.type == dns_type::soa;
                proof_any = proof_any || s.type == dns_type::soa || s.type == dns_type::nsec || s.type == dns_type::nsec3;
                // a delegation above the qname (the deepest): the only NS that makes a referral
                if (s.type == dns_type::ns && under(m.qname, s.owner) && (ns == n || dnssec_labels(s.owner) > dnssec_labels(m.sets[ns].owner))) {
                    ns = i;
                }
            }
            // a referral as a final answer comes only from an authoritative server: through the module's resolver
            // (a recursive one) an empty answer is a denial and needs its proof
            const bool referral = !ctx.stub && !answers && !soa_any && ns != n && m.rcode == 0;
            // a chain that leaves the server's zones unfinished (an authoritative server stops at a CNAME or a
            // DNAME into a zone it does not have): nothing is said of the target, and a resolver asks it on its
            // own; with an SOA or a denial in the authority, the target's absence is claimed and must be proved
            const bool partial = !answered && !referral && m.rcode == 0 && !(name == m.qname) && !proof_any;
            const bool negative = !answered && !referral && !partial;
            // the authority's RRsets that may prove: signed, of the zone of the name they speak of
            std::vector<bool> candidate(n, false);
            for (size_t i = 0; i < n; ++i) {
                const auto& s = m.sets[i];
                if (s.section != 2) {
                    continue;
                }
                optional<DnsName> signer = signer_of(s);
                if (referral) {
                    candidate[i] = s.type == dns_type::ds && s.owner == m.sets[ns].owner;
                    continue;
                }
                if (!signer || (s.type != dns_type::soa && s.type != dns_type::nsec && s.type != dns_type::nsec3)) {
                    continue;
                }
                if (negative && under(name, *signer) && (s.type != dns_type::soa || under(name, s.owner))) {
                    candidate[i] = true;
                }
                for (size_t e : expanded) {
                    if (s.type != dns_type::soa && *signer == ctx.checks[e].signer) {
                        candidate[i] = true;
                    }
                }
            }
            for (size_t i = 0; i < n; ++i) {
                if (candidate[i] && !chain_ready(ctx, m, i)) {
                    return nullopt;
                }
            }
            std::vector<bool> valid(n, false);
            for (size_t i = 0; i < n; ++i) {
                if (candidate[i]) {
                    const SetCheck* c = set_check(ctx, m, i);
                    if (!c) {
                        return nullopt;
                    }
                    valid[i] = c->sec == security::secure;
                }
            }
            // 5. wildcard expansions: the next closer name proved absent in the expansion's own zone; 6. a negative
            // answer: the name at the chain's end denied by the zone that holds it. Worked out once a validation
            if (!ctx.proofs) {
                Ctx::Proofs pr;
                for (size_t i : expanded) {
                    const auto& s = m.sets[i];
                    const DnsName& zone = ctx.checks[i].signer;
                    const uint8_t ce_labels = ctx.checks[i].labels;
                    const DnsName next_closer = suffix(s.owner, uint8_t(ce_labels + 1));
                    bool proved = false;
                    for (size_t k = 0; k < n && !proved; ++k) {
                        Nsec nsec;
                        proved = m.sets[k].type == dns_type::nsec && valid[k] && ctx.checks[k].signer == zone && read_nsec(m.sets[k], nsec) && covers(nsec, next_closer);
                    }
                    if (!proved) {
                        Nsec3Proof p = nsec3_of(m, zone, valid);
                        if (p.too_many_iterations) {
                            pr.wild.worsen(security::insecure, "NSEC3 with more than " + std::to_string(DnssecMaxNsec3Iterations) + " iterations", 0);
                            proved = true;
                        } else if (const Nsec3* c = p.covering(ctx, next_closer)) {
                            proved = true;
                            if (c->flags & 1) {
                                // RFC 5155 §9.2: an opt-out span may hold an unsigned delegation at the next closer name
                                pr.wild.worsen(security::insecure, "an NSEC3 opt-out span over " + text(next_closer), 0);
                            }
                        }
                    }
                    if (!proved) {
                        pr.wild.worsen(security::bogus, "the wildcard answer of " + text(s.owner) + " without a proof that " + text(next_closer) + " does not exist",
                                       dnssec_ede::nsec_missing);
                        break;
                    }
                }
                if (negative && pr.wild.sec != security::bogus && (m.rcode == 0 || m.rcode == 3)) {
                    // the zone the proof comes from: the deepest validated SOA above the name, else the signer of a
                    // validated NSEC/NSEC3
                    optional<DnsName> zone;
                    for (size_t i = 0; i < n; ++i) {
                        if (valid[i] && m.sets[i].type == dns_type::soa && (!zone || dnssec_labels(m.sets[i].owner) > dnssec_labels(*zone))) {
                            zone = m.sets[i].owner;
                            pr.soa_cap = ctx.checks[i].ttl_cap;
                        }
                    }
                    for (size_t i = 0; i < n && !zone; ++i) {
                        if (valid[i] && (m.sets[i].type == dns_type::nsec || m.sets[i].type == dns_type::nsec3)) {
                            zone = ctx.checks[i].signer;
                        }
                    }
                    Denial d = Denial::none;
                    if (zone) {
                        d = nsec_denial(ctx, m, valid, *zone, name, m.qtype == 255 ? uint16_t(0) : m.qtype, m.rcode == 3);
                        if (d == Denial::none) {
                            Nsec3Proof p = nsec3_of(m, *zone, valid);
                            d = nsec3_denial(ctx, p, name, m.qtype, m.rcode == 3);
                        }
                    }
                    pr.denial = uint8_t(d);
                }
                ctx.proofs = std::move(pr);
            }
            v.worsen(ctx.proofs->wild.sec, ctx.proofs->wild.reason, ctx.proofs->wild.ede);
            if (v.sec == security::bogus) {
                return result_of(v);
            }
            if (negative) {
                const bool name_error = m.rcode == 3;
                if (m.rcode != 0 && m.rcode != 3) {
                    v.worsen(security::bogus, "a response of rcode " + std::to_string(m.rcode), dnssec_ede::bogus);
                    return result_of(v);
                }
                if (ctx.proofs->soa_cap) {
                    v.cap(ctx.proofs->soa_cap);
                }
                const Denial d = Denial(ctx.proofs->denial);
                // a DS question's NODATA at an unsigned delegation (or under an opt-out span) is a proof of
                // its own: "no DS here" is what was asked (RFC 5155 §8.6, RFC 4035 §5.4)
                const bool ok = (name_error && d == Denial::nxdomain) || (!name_error && (d == Denial::nodata || d == Denial::no_cut)) ||
                                (!name_error && m.qtype == dns_type::ds && d == Denial::insecure_cut);
                if (ok) {
                    // proved
                } else if (d == Denial::insecure || d == Denial::insecure_cut || d == Denial::opt_out) {
                    v.worsen(security::insecure, d == Denial::insecure ? "NSEC3 with more than " + std::to_string(DnssecMaxNsec3Iterations) + " iterations"
                                                                       : "an NSEC3 opt-out span over " + text(name),
                             0);
                } else if (v.sec == security::secure) {
                    // nothing signed proves the denial: an insecure zone (the chain to the name proves it; for a DS,
                    // to the parent's side of the cut), else bogus
                    const Chain* c = chain_of(ctx, unsigned_target(name, m.qtype), nullopt);
                    if (!c) {
                        return nullopt;
                    }
                    if (c->sec == security::secure) {
                        v.worsen(security::bogus, std::string(name_error ? "NXDOMAIN" : "NODATA") + " of " + text(name) + " " + type_text(m.qtype) + " without a proof",
                                 dnssec_ede::nsec_missing);
                    } else {
                        v.worsen(c->sec, c->reason, c->ede);
                    }
                }
            }
            // 7. a referral to a cut above the qname: its DS validated, or its absence proved by the chain
            if (referral) {
                const DnsName& owner = m.sets[ns].owner;
                bool has_ds = false;
                for (size_t i = 0; i < n; ++i) {
                    if (candidate[i]) {
                        has_ds = true;
                        v.worsen(ctx.checks[i].sec, ctx.checks[i].reason, ctx.checks[i].ede);
                    }
                }
                if (!has_ds) {
                    const Chain* c = chain_of(ctx, owner, nullopt);
                    if (!c) {
                        return nullopt;
                    }
                    if (c->sec != security::secure) {
                        v.worsen(c->sec, c->reason, c->ede);
                    } else {
                        v.worsen(security::bogus, "a referral to " + text(owner) + " without its DS or a proof of none", dnssec_ede::nsec_missing);
                    }
                }
            }
            return result_of(v);
        }

        // The response read and what is decided before any chain: a message that does not read, a question of
        // RRSIGs, a resolver remembered as one that strips DNSSEC
        optional<dns::validator::result> begin(Ctx& ctx, DnssecMessage& m, const uint8_t* p, size_t size) {
            std::string why;
            if (!dnssec_parse(p, size, m, why)) {
                return bogus_result("a message that does not read: " + why, dnssec_ede::bogus);
            }
            if (m.qtype == dns_type::rrsig) {
                // RRSIGs are not RRsets of their own and are not signed (RFC 4035 §5.3): nothing to validate them by
                dns::validator::result r;
                r.security = dns::security::insecure;
                r.reason = "RRSIG records are not signed";
                return r;
            }
            if (ctx.stub) {
                std::lock_guard<std::mutex> g(ctx.st->m);
                auto it = ctx.st->stripping.find(ctx.strip_key);
                if (it != ctx.st->stripping.end() && it->second > ctx.now) {
                    dns::validator::result r;
                    r.security = dns::security::insecure;
                    r.reason = "the resolver passes no DNSSEC records";
                    return r;
                }
            }
            return nullopt;
        }
    }

    // A validation that needs a chain the cache lacks: its context and message, handed from the pass on the calling
    // thread to the task that walks the chains (its checks, chains and budgets go on from where they were); the
    // task takes both into its own frame at once, so the object holds nothing after
    struct DnssecRun {
        Ctx ctx;   // plain: a hand-off: the task moves the context into its frame at once, the object holds nothing after (DESIGN 886)
        DnssecMessage m;   // plain: a hand-off: the task moves the message into its frame at once, the object holds nothing after (DESIGN 886)
    };

    optional<dns::validator::result> dnssec_validate_now(const tracked_ptr<DnssecValidatorState>& st, const uint8_t* response, size_t size, int64_t now, std::string_view stub_server,
                                                         tracked_ptr<DnssecRun>* rest) {
        Ctx ctx;
        ctx.st = st;
        ctx.now = now;
        ctx.stub = !stub_server.empty();
        ctx.strip_key = std::string(stub_server);
        DnssecMessage m;
        if (auto early = begin(ctx, m, response, size)) {
            return early;
        }
        ctx.msg = &m;
        auto r = decide(ctx, m);
        if (!r && rest) {
            tracked_ptr<DnssecRun> run = make_tracked<DnssecRun>();
            run->ctx = std::move(ctx);
            run->m = std::move(m);
            run->ctx.msg = &run->m;
            *rest = std::move(run);
        }
        return r;
    }

    async::task<dns::validator::result> dnssec_validate_rest(tracked_ptr<DnssecRun> run, DnssecFetch fetch, bool coalesce, async::stop_token stop) noexcept {
        // the context and the message taken out of the managed object into this frame, the object let go: what
        // they own (RRsets, checks, chains: ~0.3-0.5 MB for a 64 KB response) is std memory the collector does not
        // count, freed here when the validation ends, whichever way it ends
        // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s, attempts
        // rounds; sgcl/net/dns.h)
        Ctx ctx = std::move(run->ctx);
        // rules-lint: ok DNS records; the waits are lookups the resolver bounds (dns::options::timeout an attempt, resolv.conf's or 5 s, attempts
        // rounds; sgcl/net/dns.h)
        DnssecMessage m = std::move(run->m);
        run = nullptr;
        ctx.msg = &m;
        ctx.fetch = std::move(fetch);
        ctx.coalesce = coalesce;
        ctx.stop = std::move(stop);
        // rounds: the chain the decision lacked walked, the decision again; each round walks a chain not walked
        // before (a chain's walk is bounded by the fetches and checks of the validation)
        for (size_t round = 0;; ++round) {
            if (!ctx.need || round >= DnssecMaxRounds) {
                co_return bogus_result("more than " + std::to_string(DnssecMaxRounds) + " chains for one validation", dnssec_ede::bogus);
            }
            // rules-lint: ok short: a memo's reason
            ChainMemo e;
            e.key = *ctx.need;
            optional<DnsName> signer;
            if (e.key.has_signer) {
                signer = e.key.signer;
            }
            e.chain = co_await chain_to(ctx, e.key.target, signer);
            ctx.memo.push_back(std::move(e));
            if (auto r = decide(ctx, m)) {
                co_return std::move(*r);
            }
        }
    }

    async::task<dns::validator::result> dnssec_validate(tracked_ptr<DnssecValidatorState> st, vector<byte> response, DnssecFetch fetch, int64_t now, string stub_server,
                                                        bool coalesce, async::stop_token stop) noexcept {
        tracked_ptr<DnssecRun> rest;
        if (auto r = dnssec_validate_now(st, reinterpret_cast<const uint8_t*>(response.data()), response.size(), now, stub_server.as_string_view(), &rest)) {
            co_return std::move(*r);
        }
        co_return co_await dnssec_validate_rest(std::move(rest), std::move(fetch), coalesce, std::move(stop));
    }
}
