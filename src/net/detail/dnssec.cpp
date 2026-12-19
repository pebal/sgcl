//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// DNSSEC's pieces of data (src/net/detail/dnssec.h): the response read into
// RRsets, key tags, DS digests, keys, signatures (RFC 4034), NSEC3's hash
// (RFC 5155), the validator's cache and anchors. The chain of trust and the
// proofs are in dnssec_validate.cpp
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dnssec.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/p384.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/dns_server/detail/rdata.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    namespace {
        uint16_t be16(const uint8_t* p) noexcept {
            return uint16_t(uint16_t(p[0]) << 8 | p[1]);
        }

        uint32_t be32(const uint8_t* p) noexcept {
            return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
        }

        void put16(DnsBytes& out, uint16_t v) {
            out.push_back(uint8_t(v >> 8));
            out.push_back(uint8_t(v));
        }

        void put32(DnsBytes& out, uint32_t v) {
            put16(out, uint16_t(v >> 16));
            put16(out, uint16_t(v));
        }
    }

    namespace {
        std::atomic<uint64_t> work_checks{0};   // dnssec_work(): relaxed counts, one add per check or hash
        std::atomic<uint64_t> work_hashes{0};
    }

    uint8_t dnssec_labels(const DnsName& n) noexcept {
        uint8_t k = 0;
        for (size_t i = 0; i < n.size && n.bytes[i] != 0; i += size_t(n.bytes[i]) + 1) {
            ++k;
        }
        return k;
    }

    bool dnssec_parse(const uint8_t* m, size_t n, DnssecMessage& out, std::string& why) {
        DnsReader r(m, n);
        DnsHeader h;
        if (!r.header(h)) {
            why = "a message shorter than its header";
            return false;
        }
        if (h.questions != 1) {
            why = "a message without one question";
            return false;
        }
        uint16_t qclass = 0;
        if (!r.question(out.qname, out.qtype, qclass)) {
            why = "a question that does not read";
            return false;
        }
        dns_name_lower(out.qname);
        out.rcode = h.rcode();
        const size_t counts[3] = {h.answers, h.authorities, h.additionals};
        // the RRsets' room at once: at most one a record, and no more records than the bytes left can hold
        // (11 bytes the least of one): the declared counts trusted only as far as the data does
        out.sets.reserve(std::min<size_t>(counts[0] + counts[1] + counts[2], (n - r.position()) / 11));
        // RRSIGs gathered apart, joined to their RRsets after
        struct Pending {
            DnsName owner;
            uint8_t section;
            DnssecRrsig sig;
        };
        std::vector<Pending> sigs;
        for (uint8_t section = 0; section < 3; ++section) {
            for (size_t i = 0; i < counts[section]; ++i) {
                DnsReader::Record rec;
                if (!r.record(rec)) {
                    why = "a record that does not read";
                    return false;
                }
                if (rec.type == dns_type::opt || rec.type == 250) {
                    continue;   // OPT, TSIG: of the message, not of the data
                }
                DnsBytes rdata;
                if (!dns_rdata_from_message(r, rec, rdata)) {
                    why = "a record whose data does not read: " + dns_type_text(rec.type);
                    return false;
                }
                DnsName owner = rec.name;
                dns_name_lower(owner);
                if (rec.type == dns_type::rrsig) {
                    Pending p;
                    p.owner = owner;
                    p.section = uint8_t(section + 1);
                    DnssecRrsig& s = p.sig;
                    if (rdata.size() < 18) {
                        why = "an RRSIG too short";
                        return false;
                    }
                    s.covered = be16(rdata.data());
                    s.algorithm = rdata[2];
                    s.labels = rdata[3];
                    s.original_ttl = be32(rdata.data() + 4);
                    s.expiration = be32(rdata.data() + 8);
                    s.inception = be32(rdata.data() + 12);
                    s.key_tag = be16(rdata.data() + 16);
                    const size_t name_size = dns_wire_name_size(rdata.data() + 18, rdata.size() - 18);
                    if (name_size == 0) {
                        why = "an RRSIG whose signer does not read";
                        return false;
                    }
                    dns_wire_name_read(rdata.data() + 18, name_size, s.signer);
                    dns_name_lower(s.signer);
                    s.fields.assign(rdata.begin(), rdata.begin() + 18);
                    s.fields.insert(s.fields.end(), s.signer.bytes, s.signer.bytes + s.signer.size);
                    s.signature.assign(rdata.begin() + long(18 + name_size), rdata.end());
                    sigs.push_back(std::move(p));
                    continue;
                }
                // the RRset of this owner, type and class in this section: the last one most often
                DnssecRrset* set = nullptr;
                for (size_t k = out.sets.size(); k-- > 0;) {
                    DnssecRrset& s = out.sets[k];
                    if (s.section == section + 1 && s.type == rec.type && s.klass == rec.klass && s.owner == owner) {
                        set = &s;
                        break;
                    }
                    if (out.sets.size() - k > 8) {
                        break;   // a records' run interleaved past this: a new RRset (bounded work per record)
                    }
                }
                if (!set) {
                    out.sets.emplace_back();
                    set = &out.sets.back();
                    set->owner = owner;
                    set->type = rec.type;
                    set->klass = rec.klass;
                    set->ttl = rec.ttl;
                    set->section = uint8_t(section + 1);
                }
                set->ttl = std::min(set->ttl, rec.ttl);
                set->rdatas.push_back(std::move(rdata));
            }
        }
        // each RRSIG to the RRset it covers (its owner, section and type)
        for (auto& p : sigs) {
            DnssecRrset* set = nullptr;
            for (auto& s : out.sets) {
                if (s.section == p.section && s.type == p.sig.covered && s.owner == p.owner) {
                    set = &s;
                    break;
                }
            }
            if (set && set->sigs.size() < DnssecMaxSigsPerRrset) {
                set->sigs.push_back(std::move(p.sig));
            }
        }
        return true;
    }

    uint16_t dnssec_key_tag(const uint8_t* rdata, size_t n) noexcept {
        uint32_t ac = 0;
        for (size_t i = 0; i < n; ++i) {
            ac += (i & 1) ? rdata[i] : uint32_t(rdata[i]) << 8;
        }
        ac += (ac >> 16) & 0xFFFF;
        return uint16_t(ac & 0xFFFF);
    }

    bool dnssec_algorithm_supported(uint8_t a) noexcept {
        return a == 8 || a == 10 || a == 13 || a == 14 || a == 15;
    }

    bool dnssec_digest_supported(uint8_t d) noexcept {
        return d == 1 || d == 2 || d == 4;
    }

    bool dnssec_ds_digest(const DnsName& lower_owner, const uint8_t* dnskey, size_t n, uint8_t digest_type, DnsBytes& out) {
        auto feed = [&](auto h) {
            h.update(span<const byte>(reinterpret_cast<const byte*>(lower_owner.bytes), lower_owner.size));
            h.update(span<const byte>(reinterpret_cast<const byte*>(dnskey), n));
            auto v = h.value();
            out.assign(reinterpret_cast<const uint8_t*>(v.data()), reinterpret_cast<const uint8_t*>(v.data()) + v.size());
        };
        switch (digest_type) {
            case 1: feed(crypto::sha1()); return true;
            case 2: feed(crypto::sha256()); return true;
            case 4: feed(crypto::sha384()); return true;
            default: return false;
        }
    }

    namespace {
        // A key's verifier: its one owner, and the function that deletes it as its type
        template<class K>
        std::unique_ptr<const void, void (*)(const void*) noexcept> owned_verifier(K&& key) {
            return {new K(std::move(key)), +[](const void* p) noexcept { delete static_cast<const K*>(p); }};
        }
    }

    DnssecKey dnssec_key(const uint8_t* rdata, size_t n) {
        DnssecKey k;
        k.rdata.assign(rdata, rdata + n);
        if (n < 4) {
            return k;
        }
        k.flags = be16(rdata);
        k.algorithm = rdata[3];
        k.tag = dnssec_key_tag(rdata, n);
        const uint8_t* key = rdata + 4;
        const size_t size = n - 4;
        switch (k.algorithm) {
            case 8:
            case 10: {
                // RFC 3110 §2: the exponent's length (one byte, or zero and two), the exponent, the modulus
                if (size < 3) {
                    break;
                }
                size_t at = 1, elen = key[0];
                if (elen == 0) {
                    elen = be16(key + 1);
                    at = 3;
                }
                if (elen == 0 || elen > 4 || size < at + elen + 1) {
                    break;   // an exponent past 2^31 - 1 is not one the crypto module takes: unsupported
                }
                uint64_t e = 0;
                for (size_t i = 0; i < elen; ++i) {
                    e = e << 8 | key[at + i];
                }
                // the modulus's bits (leading zero bytes and bits not counted): past 4096 no DNSSEC key (RFC 3110
                // §2, RFC 5702 §2) and unsupported here, so that a zone of huge keys cannot price each check of the
                // validation's budget at a millisecond (16384 bits: 1.1 ms a check against 76 us at 4096)
                const uint8_t* mod = key + at + elen;
                size_t mod_size = size - at - elen;
                while (mod_size > 0 && mod[0] == 0) {
                    ++mod;
                    --mod_size;
                }
                if (mod_size == 0) {
                    break;
                }
                size_t bits = mod_size * 8;
                for (uint8_t top = mod[0]; !(top & 0x80); top = uint8_t(top << 1)) {
                    --bits;
                }
                if (bits > DnssecMaxRsaBits) {
                    break;
                }
                // a check's cost grows with the square of the modulus (1 unit up to 2048 bits) and with the
                // exponent's squarings and multiplications (bits + ones): e = 65537 (17 + 2) is the unit, 2^31 - 1
                // (31 + 31) four of them (measured 64 us against 20 at 2048 bits)
                const unsigned exp_work = unsigned(std::bit_width(e)) + unsigned(std::popcount(e));
                k.cost = uint8_t((bits <= 2048 ? 1 : bits <= 3072 ? 3 : 4) * ((exp_work + 18) / 19));
                auto pk = crypto::rsa::public_key::from_modulus(span<const byte>(reinterpret_cast<const byte*>(mod), mod_size), e);
                if (pk) {
                    k.verifier = owned_verifier<crypto::rsa::public_key>(std::move(*pk));   // below 1024 bits refused: unsupported
                }
                break;
            }
            case 13:
            case 14: {
                // RFC 6605 §4: x || y, without SEC 1's 0x04
                const size_t point = k.algorithm == 13 ? 64 : 96;
                if (size != point) {
                    break;
                }
                uint8_t sec1[97];
                sec1[0] = 0x04;
                sgcl::detail::copy_bytes(sec1 + 1, key, point);
                k.cost = k.algorithm == 14 ? 2 : 1;
                span<const byte> s(reinterpret_cast<const byte*>(sec1), point + 1);
                if (k.algorithm == 13) {
                    if (auto pk = crypto::p256::public_key::from_bytes(s)) {
                        k.verifier = owned_verifier<crypto::p256::public_key>(std::move(*pk));
                    }
                } else if (auto pk = crypto::p384::public_key::from_bytes(s)) {
                    k.verifier = owned_verifier<crypto::p384::public_key>(std::move(*pk));
                }
                break;
            }
            case 15: {
                if (size != 32) {
                    break;
                }
                if (auto pk = crypto::ed25519::public_key::from_bytes(span<const byte>(reinterpret_cast<const byte*>(key), 32))) {
                    k.verifier = owned_verifier<crypto::ed25519::public_key>(std::move(*pk));
                }
                break;
            }
            default:
                break;
        }
        return k;
    }

    namespace {
        // RFC 4034 §3.1.5: whether a precedes b in serial number arithmetic (RFC 1982)
        bool serial_le(uint32_t a, uint32_t b) noexcept {
            return int32_t(b - a) >= 0;
        }
    }

    DnssecSig dnssec_verify(const DnssecRrset& set, const DnssecRrsig& sig, const DnssecKey& key, int64_t now) {
        std::vector<DnsBytes> canonical;
        return dnssec_verify(set, sig, key, now, canonical);
    }

    DnssecSig dnssec_verify(const DnssecRrset& set, const DnssecRrsig& sig, const DnssecKey& key, int64_t now, std::vector<DnsBytes>& canonical) {
        if (!key.verifier || key.algorithm != sig.algorithm || !dnssec_algorithm_supported(sig.algorithm)) {
            return DnssecSig::unsupported;
        }
        const uint32_t t = uint32_t(uint64_t(now));
        if (!serial_le(sig.inception, t)) {
            return DnssecSig::not_yet_valid;
        }
        if (!serial_le(t, sig.expiration)) {
            return DnssecSig::expired;
        }
        // the owner: the RRset's, or the wildcard it came of (§3.1.8.1: labels fewer than the owner's)
        const uint8_t owner_labels = dnssec_labels(set.owner);
        if (sig.labels > owner_labels) {
            return DnssecSig::bad;
        }
        DnsName owner = set.owner;
        if (sig.labels < owner_labels) {
            // "*." and the rightmost `labels` labels
            size_t at = 0;
            for (uint8_t skip = owner_labels - sig.labels; skip > 0; --skip) {
                at += size_t(owner.bytes[at]) + 1;
            }
            DnsName w;
            w.bytes[0] = 1;
            w.bytes[1] = '*';
            const size_t rest = size_t(set.owner.size) - at;
            if (rest + 2 > DnsMaxName) {
                return DnssecSig::bad;
            }
            sgcl::detail::copy_bytes(w.bytes + 2, set.owner.bytes + at, rest);
            w.size = uint16_t(rest + 2);
            owner = w;
        }
        // the records in canonical form, sorted, duplicates once (RFC 4034 §6.3): once for the RRset, whatever
        // the RRSIGs and keys tried after
        if (canonical.empty()) {
            canonical.reserve(set.rdatas.size());
            for (auto& r : set.rdatas) {
                DnsBytes c;
                dns_rdata_canonical(set.type, r.data(), r.size(), c);
                canonical.push_back(std::move(c));
            }
            if (canonical.size() > 1) {
                std::sort(canonical.begin(), canonical.end());
                canonical.erase(std::unique(canonical.begin(), canonical.end()), canonical.end());
            }
        }
        DnsBytes data;
        size_t total = sig.fields.size();
        for (auto& c : canonical) {
            total += owner.size + 10 + c.size();
        }
        data.reserve(total);
        data.insert(data.end(), sig.fields.begin(), sig.fields.end());
        for (auto& c : canonical) {
            data.insert(data.end(), owner.bytes, owner.bytes + owner.size);
            put16(data, set.type);
            put16(data, set.klass);
            put32(data, sig.original_ttl);
            put16(data, uint16_t(c.size()));
            data.insert(data.end(), c.begin(), c.end());
        }
        work_checks.fetch_add(key.cost, std::memory_order_relaxed);
        span<const byte> msg(reinterpret_cast<const byte*>(data.data()), data.size());
        span<const byte> s(reinterpret_cast<const byte*>(sig.signature.data()), sig.signature.size());
        bool ok = false;
        switch (sig.algorithm) {
            case 8:
                ok = static_cast<const crypto::rsa::public_key*>(key.verifier.get())->verify(crypto::hash_id::sha256, msg, s);
                break;
            case 10:
                ok = static_cast<const crypto::rsa::public_key*>(key.verifier.get())->verify(crypto::hash_id::sha512, msg, s);
                break;
            case 13: {
                auto d = crypto::sha256::of(msg);
                ok = static_cast<const crypto::p256::public_key*>(key.verifier.get())->verify_digest_raw(span<const byte>(d.data(), d.size()), s);
                break;
            }
            case 14: {
                auto d = crypto::sha384::of(msg);
                ok = static_cast<const crypto::p384::public_key*>(key.verifier.get())->verify_digest_raw(span<const byte>(d.data(), d.size()), s);
                break;
            }
            case 15:
                ok = static_cast<const crypto::ed25519::public_key*>(key.verifier.get())->verify(msg, s);
                break;
            default:
                return DnssecSig::unsupported;
        }
        return ok ? DnssecSig::ok : DnssecSig::bad;
    }

    DnssecWork dnssec_work() noexcept {
        DnssecWork w;
        w.check_units = work_checks.load(std::memory_order_relaxed);
        w.hashes = work_hashes.load(std::memory_order_relaxed);
        return w;
    }

    void nsec3_hash(const DnsName& lower, const uint8_t* salt, size_t salt_size, uint16_t iterations, uint8_t out[20]) noexcept {
        work_hashes.fetch_add(1, std::memory_order_relaxed);
        crypto::sha1 h;
        h.update(span<const byte>(reinterpret_cast<const byte*>(lower.bytes), lower.size));
        h.update(span<const byte>(reinterpret_cast<const byte*>(salt), salt_size));
        auto v = h.value();
        for (uint16_t i = 0; i < iterations; ++i) {
            crypto::sha1 g;
            g.update(span<const byte>(v.data(), v.size()));
            g.update(span<const byte>(reinterpret_cast<const byte*>(salt), salt_size));
            v = g.value();
        }
        std::memcpy(out, v.data(), 20);
    }

    bool dnssec_bitmap_has(const uint8_t* p, size_t n, uint16_t type) noexcept {
        const uint8_t window = uint8_t(type >> 8);
        const uint8_t bit = uint8_t(type & 0xFF);
        size_t i = 0;
        while (n - i >= 2) {
            const uint8_t w = p[i];
            const size_t len = p[i + 1];
            if (len == 0 || len > 32 || n - i - 2 < len) {
                return false;
            }
            if (w == window) {
                const size_t byte = bit / 8;
                return byte < len && (p[i + 2 + byte] & (0x80 >> (bit % 8))) != 0;
            }
            i += 2 + len;
        }
        return false;
    }

    // ------------------------------------------------------------ the state
    bool DnssecValidatorState::find(const DnsName& lower, int64_t now, tracked_ptr<const DnssecZone>& into) {
        std::lock_guard<std::mutex> g(m);
        auto it = cache.find(std::string_view(reinterpret_cast<const char*>(lower.bytes), lower.size));
        if (it == cache.end()) {
            return false;
        }
        DnssecZoneSlot& s = slots[it->second];
        if (s.zone->expires <= now) {
            s.zone = nullptr;
            s.referenced = false;
            free_slots.push_back(it->second);
            cache.erase(it);
            return false;
        }
        if (!s.referenced) {
            s.referenced = true;
        }
        into = s.zone;
        return true;
    }

    uint8_t DnssecValidatorState::cut_between(const DnsName& owner, uint8_t from, uint8_t to, int64_t now) {
        // the offsets of the owner's labels, left to right: the suffix of k labels starts at starts[labels - k]
        size_t starts[128];
        uint8_t labels = 0;
        for (size_t i = 0; i < owner.size && owner.bytes[i] != 0 && labels < 128; i += size_t(owner.bytes[i]) + 1) {
            starts[labels++] = i;
        }
        std::lock_guard<std::mutex> g(m);
        for (uint8_t k = from; k <= to && k <= labels; ++k) {
            const size_t at = starts[labels - k];
            auto it = cache.find(std::string_view(reinterpret_cast<const char*>(owner.bytes + at), owner.size - at));
            if (it != cache.end() && slots[it->second].zone->expires > now) {
                return k;
            }
        }
        return 0;
    }

    void DnssecValidatorState::put(tracked_ptr<const DnssecZone> z) {
        std::lock_guard<std::mutex> g(m);
        const std::string_view key(reinterpret_cast<const char*>(z->zone.bytes), z->zone.size);
        auto it = cache.find(key);
        if (it != cache.end()) {
            DnssecZoneSlot& s = slots[it->second];
            s.zone = std::move(z);
            s.referenced = true;
            return;
        }
        if (cache_size == 0) {
            return;
        }
        uint32_t at;
        if (!free_slots.empty()) {
            at = free_slots.back();
            free_slots.pop_back();
        } else if (slots.size() < cache_size) {
            at = uint32_t(slots.size());
            slots.emplace_back();
        } else {
            // full: the hand passes the slots found since it last came by, clearing their bit, and takes the
            // first without (at most two turns: the first clears every bit)
            for (;;) {
                if (hand >= slots.size()) {
                    hand = 0;
                }
                DnssecZoneSlot& s = slots[hand];
                if (!s.referenced) {
                    break;
                }
                s.referenced = false;
                ++hand;
            }
            at = uint32_t(hand++);
            const DnssecZone& old = *slots[at].zone;
            cache.erase(cache.find(std::string_view(reinterpret_cast<const char*>(old.zone.bytes), old.zone.size)));
        }
        slots[at].zone = std::move(z);
        slots[at].referenced = false;
        cache.emplace(std::string(key), at);
    }

    void DnssecValidatorState::clear() noexcept {
        std::lock_guard<std::mutex> g(m);
        cache.clear();
        slots.clear();
        free_slots.clear();
        hand = 0;
        stripping.clear();
    }

    void dnssec_root_anchors(DnssecValidatorState& st) {
        // IANA's root-anchors.xml: KSK-2017 and KSK-2024 (both RSASHA256, SHA-256 digests); printed alike by
        // unbound-anchor -l (tests/net/dnssec.cpp checks them against it)
        DnssecAnchor root;
        static const char* const digests[2][2] = {{"20326", "E06D44B80B8F1D39A95C0B0D7C65D08458E880409BBC683457104237C7F8EC8D"},
                                                  {"38696", "683D2D0ACB8C9B712A1948B27F741219298D0A450D612C483AF444A4C0FB2B16"}};
        for (auto& d : digests) {
            DnsBytes ds;
            const uint16_t tag = uint16_t(std::atoi(d[0]));
            put16(ds, tag);
            ds.push_back(8);
            ds.push_back(2);
            DnsBytes digest;
            dns_hex_decode(d[1], digest);
            ds.insert(ds.end(), digest.begin(), digest.end());
            root.ds.emplace_back(std::move(ds), 2);
        }
        st.anchors.push_back(std::move(root));
    }

    const tracked_ptr<DnssecValidatorState>& dnssec_process_validator() {
        // never destroyed: lookups in static destructors may still validate
        static const root_ptr<DnssecValidatorState>* process = [] {
            tracked_ptr<DnssecValidatorState> s = make_tracked<DnssecValidatorState>();
            dnssec_root_anchors(*s);
            s->own_settings = true;
            return new root_ptr<DnssecValidatorState>(s);
        }();
        return process->ptr();
    }

    namespace {
        // One question through the module's resolver (DO and CD set): the response as it came
        async::task<expected<vector<byte>, io::error>> settings_fetch(DnsSettings s, DnsName name, uint16_t type) noexcept {
            if (!s.conf) {
                s.conf = resolv_conf_cache().get();
            }
            tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(s), async::stop_token());
            DnsAnswer a = co_await dns_ask(ctx, name, type, 0);
            if (a.status != DnsStatus::ok && a.status != DnsStatus::nodata && a.status != DnsStatus::nxdomain) {
                co_return unexpected(dns_error(a, dns_name_string(name)));
            }
            co_return std::move(ctx->kept);
        }

        async::task<expected<vector<byte>, io::error>> program_fetch(dns::validator::fetch_function f, DnsName name, uint16_t type) noexcept {
            co_return co_await f(dns_name_string(name), dns::type(type));
        }
    }

    DnssecFetch dnssec_settings_fetch(DnsSettings s) {
        s.keep = true;
        s.keep_referrals = true;
        s.dnssec_ok = true;
        s.checking_disabled = true;
        s.validator = nullptr;
        return [s](const DnsName& name, uint16_t type) {
            return settings_fetch(s, name, type);
        };
    }

    DnssecFetch dnssec_state_fetch(const tracked_ptr<DnssecValidatorState>& st) {
        if (st->program_fetch) {
            dns::validator::fetch_function f = st->program_fetch;
            return [f](const DnsName& name, uint16_t type) {
                return program_fetch(f, name, type);
            };
        }
        return dnssec_settings_fetch(st->settings);
    }
}
