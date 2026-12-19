//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/zone_index.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/zone_index.h>
#include <src/core/detail/string_builder.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    void dns_nsec3_hash(const DnsName& name, const uint8_t* salt, size_t salt_size, uint32_t iterations, uint8_t out[20]) noexcept {
        DnsName lower = name;
        dns_name_lower(lower);
        uint8_t buf[DnsMaxName + 255];
        copy_bytes(buf, lower.bytes, lower.size);
        copy_bytes(buf + lower.size, salt, salt_size);
        crypto::sha1 h;
        h.update(span<const byte>(reinterpret_cast<const byte*>(buf), lower.size + salt_size));
        auto d = h.digest();
        std::memcpy(out, d.data(), 20);
        for (uint32_t k = 0; k < iterations; ++k) {
            std::memcpy(buf, out, 20);
            copy_bytes(buf + 20, salt, salt_size);
            crypto::sha1 again;
            again.update(span<const byte>(reinterpret_cast<const byte*>(buf), 20 + salt_size));
            auto e = again.digest();
            std::memcpy(out, e.data(), 20);
        }
    }

    int64_t ZoneData::lookup_lower(const DnsName& lower, uint64_t h) const noexcept {
        if (slots.empty()) {
            return -1;
        }
        size_t mask = slots.size() - 1;
        for (size_t i = size_t(h) & mask;; i = (i + 1) & mask) {
            uint32_t s = slots[i];
            if (s == 0) {
                return -1;
            }
            const DnsNode& n = nodes[s - 1];
            if (hashes[s - 1] == h && n.name_size == lower.size && dns_name_equal(names.data() + n.name_at, lower.bytes, lower.size)) {
                return int64_t(s - 1);
            }
        }
    }

    void ZoneData::build_index() {
        size_t cap = 16;
        while (cap < nodes.size() * 2) {
            cap <<= 1;
        }
        slots.assign(cap, 0);
        hashes.resize(nodes.size());
        for (size_t k = 0; k < nodes.size(); ++k) {
            DnsName lower = name(nodes[k]);
            dns_name_lower(lower);
            uint64_t h = hash_of(lower);
            hashes[k] = h;
            for (size_t i = size_t(h) & (cap - 1);; i = (i + 1) & (cap - 1)) {
                if (slots[i] == 0) {
                    slots[i] = uint32_t(k + 1);
                    break;
                }
            }
        }
    }

    DnsParsedRecord dns_default_soa(const DnsName& origin) {
        DnsParsedRecord r;
        r.owner = origin;
        r.type = dns_type::soa;
        r.ttl = 3600;
        dns_put_name(origin, r.rdata);
        DnsName host, label;
        dns_name_from_text("hostmaster", label);
        if (!dns_name_join(label, origin, host)) {
            host = origin;
        }
        dns_put_name(host, r.rdata);
        dns_put32(r.rdata, 1);
        dns_put32(r.rdata, 3600);
        dns_put32(r.rdata, 600);
        dns_put32(r.rdata, 86400);
        dns_put32(r.rdata, 3600);
        return r;
    }

    bool dns_build_zone(const DnsName& origin_in, std::vector<DnsParsedRecord> records, ZoneData& z, std::string& error, bool by_index) {
        DnsZoneRecords list;
        list.list.reserve(records.size());
        for (auto& r : records) {
            if (!list.add(r.owner, r.type, r.ttl, r.rdata, r.line, error)) {
                return false;
            }
            DnsBytes().swap(r.rdata);   // its data in the list now: given back as the list grows
        }
        std::vector<DnsParsedRecord>().swap(records);
        return dns_build_zone(origin_in, std::move(list), z, error, by_index);
    }

    bool dns_build_zone(const DnsName& origin_in, DnsZoneRecords zr, ZoneData& z, std::string& error, bool by_index) {
        std::vector<DnsZoneRecord>& records = zr.list;
        auto where = [&](const DnsZoneRecord& r, size_t k) {
            std::string at = by_index ? "record " + std::to_string(k) : "line " + std::to_string(r.line);
            return at + ": ";
        };
        auto owner_text = [&](const DnsZoneRecord& r) {
            std::string owner;
            dns_name_text(zr.owner(r), owner);
            return owner;
        };
        z.origin = origin_in;
        // the SOA first: one, at the apex
        size_t soas = 0;
        for (size_t k = 0; k < records.size(); ++k) {
            const auto& r = records[k];
            if (!dns_name_under(zr.owner_bytes(r), r.owner_size, z.origin.bytes, z.origin.size)) {
                error = where(r, k) + owner_text(r) + " is not in the zone";
                return false;
            }
            if (r.type == dns_type::soa) {
                if (!(r.owner_size == z.origin.size && dns_name_equal(zr.owner_bytes(r), z.origin.bytes, z.origin.size))) {
                    error = where(r, k) + "an SOA at " + owner_text(r) + ", not at the apex";
                    return false;
                }
                if (++soas > 1) {
                    error = where(r, k) + "a second SOA";
                    return false;
                }
            }
        }
        if (soas == 0) {
            const DnsParsedRecord soa = dns_default_soa(z.origin);
            if (!zr.add(soa.owner, soa.type, soa.ttl, soa.rdata, 0, error)) {   // last: the records keep their positions, and a name its case as first written
                return false;
            }
        }
        // nodes by name: each record's owner made once into a key of RFC 4034
        // §6.1's canonical order compared as bytes (its labels below the
        // origin from the right, each lowercased and ended by a zero, a byte
        // 0 or 1 of a label written 01 01 or 01 02, so that a zero ends a
        // label alone and a label before one it is a prefix of: a name's
        // ancestors come first), the positions sorted by the key, then by
        // type, the SOA first (a zone's text and its records() start with
        // it, as master files and transfers do), then as given; no record
        // and no name moved. The zeros two neighbouring keys share are the
        // labels their names share below the origin. A record whose owner is
        // the one before it (a blank owner, a name's lines together) shares
        // that record's key: a key costs a name's run of lines once
        const size_t origin_size = z.origin.size;
        auto same_owner = [&](size_t k) {
            const DnsZoneRecord& a = records[k];
            const DnsZoneRecord& b = records[k - 1];
            return a.owner_at == b.owner_at || (a.owner_size == b.owner_size && std::memcmp(zr.owner_bytes(a), zr.owner_bytes(b), a.owner_size) == 0);   // the same bytes: the same key (a name in another case gets its own)
        };
        size_t key_bytes = 0;
        for (size_t k = 0; k < records.size(); ++k) {
            const auto& r = records[k];
            if (k > 0 && same_owner(k)) {
                continue;
            }
            const uint8_t* o = zr.owner_bytes(r);
            const size_t below = size_t(r.owner_size) - origin_size;   // the labels below the origin: their lengths and bytes
            size_t escapes = 0;
            for (size_t i = 0; i < below; i += size_t(o[i]) + 1) {
                for (size_t k = 1; k <= o[i]; ++k) {
                    escapes += o[i + k] < 2;
                }
            }
            key_bytes += below + escapes;
        }
        if (key_bytes > 0xFFFFFFFFu) {
            error = "the zone's names hold more than 4 GiB";
            return false;
        }
        struct KeyRef {
            uint32_t at;       // the record's key: keys [at, at + size)
            uint32_t size;
        };
        std::vector<uint8_t> keys(key_bytes);
        std::vector<KeyRef> key_of(records.size());
        {
            uint8_t* out = keys.data();
            for (size_t k = 0; k < records.size(); ++k) {
                if (k > 0 && same_owner(k)) {
                    key_of[k] = key_of[k - 1];
                    continue;
                }
                const uint8_t* o = zr.owner_bytes(records[k]);
                const uint8_t* start = out;
                const size_t below = size_t(records[k].owner_size) - origin_size;
                size_t starts[128];
                size_t count = 0;
                for (size_t i = 0; i < below; i += size_t(o[i]) + 1) {
                    starts[count++] = i;
                }
                while (count > 0) {
                    const uint8_t* l = o + starts[--count];
                    for (size_t i = 1; i <= l[0]; ++i) {
                        uint8_t b = l[i];
                        b = uint8_t(b | (uint8_t(b - 'A') < 26 ? 0x20 : 0));
                        if (b < 2) {
                            *out++ = 1;
                            b = uint8_t(b + 1);
                        }
                        *out++ = b;
                    }
                    *out++ = 0;
                }
                key_of[k] = KeyRef{uint32_t(start - keys.data()), uint32_t(out - start)};
            }
        }
        struct Order {
            uint64_t prefix;   // the key's first 8 bytes, big-endian, zeros past its end
            uint32_t rank;     // the type's: the SOA 0, another its number + 1
            uint32_t at;       // the record
        };
        std::vector<Order> order(records.size());
        for (size_t k = 0; k < records.size(); ++k) {
            const uint8_t* key = keys.data() + key_of[k].at;
            const size_t n = key_of[k].size;
            uint64_t prefix = 0;
            for (size_t i = 0; i < 8; ++i) {
                prefix = prefix << 8 | (i < n ? key[i] : 0);
            }
            const uint16_t t = records[k].type;
            order[k] = Order{prefix, t == dns_type::soa ? 0u : uint32_t(t) + 1, uint32_t(k)};
        }
        // the whole keys of two records: <0, 0, >0
        auto key_compare = [&](uint32_t a, uint32_t b) {
            const size_t na = key_of[a].size, nb = key_of[b].size;
            const int c = std::memcmp(keys.data() + key_of[a].at, keys.data() + key_of[b].at, na < nb ? na : nb);
            return c != 0 ? c : na < nb ? -1 : na > nb ? 1 : 0;
        };
        std::sort(order.begin(), order.end(), [&](const Order& a, const Order& b) {
            if (a.prefix != b.prefix) {
                return a.prefix < b.prefix;
            }
            if (const int c = key_compare(a.at, b.at); c != 0) {
                return c < 0;
            }
            return a.rank != b.rank ? a.rank < b.rank : a.at < b.at;
        });
        // the names: where each name's records start in order, its record of
        // the lowest position (the text's first: its case the node's, the
        // SOA a build adds when the text has none counted last), its labels
        // below the origin and its
        // empty non-terminals, the ancestors no name before it in canonical
        // order has: those of more labels than it shares with the name
        // before it (a name between two that share an ancestor shares it
        // too), each a suffix of its own name, made just before it. The
        // apex's key is empty, the first; nothing above it is made
        struct NameRun {
            uint32_t from;     // its first record in order
            uint32_t first;    // its record of the lowest position: the name's bytes and case as first written
            uint8_t below;     // its labels below the origin
            uint8_t ents;      // the empty non-terminals made before it
        };
        std::vector<NameRun> runs;
        size_t name_bytes = 0, ents = 0, set_runs = 0;
        for (size_t i = 0; i < order.size(); ++i) {
            const uint32_t at = order[i].at;
            const bool fresh = i == 0 || order[i - 1].prefix != order[i].prefix || key_compare(order[i - 1].at, at) != 0;
            set_runs += fresh || records[order[i - 1].at].type != records[at].type;
            if (!fresh) {
                runs.back().first = at < runs.back().first ? at : runs.back().first;
                continue;
            }
            const uint8_t* key = keys.data() + key_of[at].at;
            const size_t n = key_of[at].size;
            const size_t below = size_t(std::count(key, key + n, uint8_t(0)));
            size_t shared = 0;
            if (!runs.empty()) {
                const uint32_t prev = order[runs.back().from].at;
                const uint8_t* p = keys.data() + key_of[prev].at;
                const size_t pn = key_of[prev].size;
                const uint8_t* end = std::mismatch(key, key + (n < pn ? n : pn), p).first;
                shared = size_t(std::count(key, end, uint8_t(0)));
            }
            const size_t made = below > shared + 1 ? below - 1 - shared : 0;
            runs.push_back(NameRun{uint32_t(i), at, uint8_t(below), uint8_t(made)});
            name_bytes += records[at].owner_size;
            ents += made;
        }
        if (name_bytes > 0xFFFFFFFFu) {
            error = "the zone's names hold more than 4 GiB";
            return false;
        }
        // the RRsets, each the run of one name and type in order: its
        // records' data in canonical order, duplicates out (RFC 2181 §5: an
        // RRset holds a record once), one TTL, the lowest (RFC 2181 §5.2).
        // The records kept are chosen first, their positions in `kept`, so
        // that the version's data and starts are made at the size of what
        // stays: a record given twice costs the version nothing (DESIGN 926)
        z.names.clear();
        z.nodes.clear();
        z.sets.clear();
        z.rdata_at.clear();
        z.rdata.clear();
        z.sets.reserve(set_runs);
        std::vector<uint32_t> kept;   // the records kept, RRset after RRset: plain, the call's (DESIGN 681)
        kept.reserve(order.size());
        size_t data_bytes = 0;
        {
            std::vector<std::pair<DnsBytes, uint32_t>> keyed;
            for (size_t i = 0; i < order.size();) {
                const DnsZoneRecord& head = records[order[i].at];
                size_t j = i + 1;
                while (j < order.size() && records[order[j].at].type == head.type && order[j].prefix == order[i].prefix && key_compare(order[j].at, order[i].at) == 0) {
                    ++j;
                }
                DnsRrset s{};
                s.type = head.type;
                s.ttl = head.ttl;
                s.first = uint32_t(kept.size());
                if (j - i == 1) {
                    kept.push_back(order[i].at);
                    data_bytes += head.data_size;
                } else {
                    keyed.clear();
                    for (size_t k = i; k < j; ++k) {
                        const DnsZoneRecord& r = records[order[k].at];
                        if (r.ttl < s.ttl) {
                            s.ttl = r.ttl;
                        }
                        DnsBytes canonical;
                        dns_rdata_canonical(r.type, zr.data_of(r), r.data_size, canonical);
                        keyed.emplace_back(std::move(canonical), order[k].at);
                    }
                    std::stable_sort(keyed.begin(), keyed.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
                    for (size_t k = 0; k < keyed.size(); ++k) {
                        if (k == 0 || keyed[k].first != keyed[k - 1].first) {
                            kept.push_back(keyed[k].second);
                            data_bytes += records[keyed[k].second].data_size;
                        }
                    }
                }
                s.count = uint32_t(kept.size() - s.first);
                z.sets.push_back(s);
                i = j;
            }
        }
        std::vector<uint8_t>().swap(keys);   // read no more: the runs, the order and the sets hold what the rest needs
        std::vector<KeyRef>().swap(key_of);
        if (data_bytes > 0xFFFFFFFFu) {
            error = "the zone's records hold more than 4 GiB of data";
            return false;
        }
        // the version's vectors, each made once at its size: the names, the
        // nodes (the runs and their empty non-terminals), the starts and the
        // bytes of the records kept
        z.names.reserve(name_bytes);
        z.nodes.reserve(runs.size() + ents);
        z.rdata_at.reserve(kept.size() + 1);
        z.rdata.reserve(data_bytes);
        z.rdata_at.push_back(0);
        for (const uint32_t at : kept) {
            const DnsZoneRecord& r = records[at];
            const uint8_t* d = zr.data_of(r);
            z.rdata.insert(z.rdata.end(), d, d + r.data_size);
            z.rdata_at.push_back(uint32_t(z.rdata.size()));
        }
        std::vector<uint32_t>().swap(kept);
        size_t set = 0;
        for (size_t g = 0; g < runs.size(); ++g) {
            const size_t from = runs[g].from, to = g + 1 < runs.size() ? runs[g + 1].from : order.size();
            const DnsZoneRecord& first = records[runs[g].first];
            const uint8_t* name = zr.owner_bytes(first);
            const size_t name_size = first.owner_size;
            const uint32_t name_at = uint32_t(z.names.size());
            z.names.insert(z.names.end(), name, name + name_size);
            if (runs[g].ents > 0) {
                // the label of index i from the left starts the ancestor of
                // below - i labels below the origin
                size_t starts[128];
                size_t count = 0;
                for (size_t i = 0; count < runs[g].below; i += size_t(name[i]) + 1) {
                    starts[count++] = i;
                }
                for (size_t j = size_t(runs[g].below) - runs[g].ents; j < runs[g].below; ++j) {
                    const size_t at = starts[runs[g].below - j];
                    z.nodes.push_back(DnsNode{uint32_t(name_at + at), uint32_t(set), 0, uint8_t(name_size - at), false, false, false});
                }
            }
            DnsNode n{name_at, uint32_t(set), 0, uint8_t(name_size), false, false, runs[g].below == 0};
            for (size_t i = from; i < to; ++i) {
                set += i == from || records[order[i - 1].at].type != records[order[i].at].type;   // the RRsets made above, one a run of a type
            }
            n.set_count = uint32_t(set - n.first_set);
            z.nodes.push_back(n);
        }
        std::vector<Order>().swap(order);
        std::vector<NameRun>().swap(runs);
        // the checks, the flags, the counts
        z.records = z.rdata_at.size() - 1;
        z.apex = 0;
        for (size_t k = 0; k < z.nodes.size(); ++k) {
            DnsNode& n = z.nodes[k];   // the apex the one name of no labels below the origin
            if (n.apex) {
                z.apex = k;
            }
            n.cut = !n.apex && z.find(n, dns_type::ns) != nullptr;
        }
        // below a cut: everything under a delegation (the nodes after a cut in
        // canonical order, while they are under it)
        for (size_t k = 0; k < z.nodes.size(); ++k) {
            if (!z.nodes[k].cut || z.nodes[k].below_cut) {
                continue;
            }
            const DnsNode& cut = z.nodes[k];
            for (size_t j = k + 1; j < z.nodes.size() && dns_name_under(z.name_bytes(z.nodes[j]), z.nodes[j].name_size, z.name_bytes(cut), cut.name_size); ++j) {
                z.nodes[j].below_cut = true;
            }
        }
        std::string why;
        auto name_of = [&](const DnsNode& n) {
            std::string s;
            dns_name_text(z.name(n), s);
            return s;
        };
        // where a node's first record was (its line, or its index): found
        // only when a check refuses the node, one pass over the records
        auto at_node = [&](const DnsNode& n) {
            for (size_t k = 0; k < records.size(); ++k) {
                if (dns_name_compare(zr.owner_bytes(records[k]), z.name_bytes(n)) == 0) {
                    return where(records[k], k);
                }
            }
            return std::string();
        };
        for (size_t k = 0; k < z.nodes.size(); ++k) {
            const DnsNode& n = z.nodes[k];
            const DnsRrset* cname = z.find(n, dns_type::cname);
            if (cname) {
                if (n.apex) {
                    error = at_node(n) + "a CNAME at the apex " + name_of(n);
                    return false;
                }
                for (const auto& s : z.sets_of(n)) {
                    if (s.type != dns_type::cname && s.type != dns_type::rrsig && s.type != dns_type::nsec) {
                        error = at_node(n) + "CNAME and other data at " + name_of(n);
                        return false;
                    }
                }
                if (cname->count > 1) {
                    error = at_node(n) + "more than one CNAME at " + name_of(n);
                    return false;
                }
            }
            const DnsRrset* dname = z.find(n, dns_type::dname);
            if (dname) {
                if (dname->count > 1) {
                    error = at_node(n) + "more than one DNAME at " + name_of(n);
                    return false;
                }
                if (k + 1 < z.nodes.size() && dns_name_under(z.name_bytes(z.nodes[k + 1]), z.nodes[k + 1].name_size, z.name_bytes(n), n.name_size)) {
                    error = at_node(n) + "data under the DNAME at " + name_of(n);
                    return false;
                }
            }
            if (n.cut) {
                for (const auto& s : z.sets_of(n)) {
                    if (s.type != dns_type::ns && s.type != dns_type::ds && s.type != dns_type::rrsig && s.type != dns_type::nsec &&
                        s.type != dns_type::a && s.type != dns_type::aaaa) {
                        error = at_node(n) + dns_type_text(s.type) + " at the delegation " + name_of(n) + " (only NS, DS and glue)";
                        return false;
                    }
                }
            }
            if (n.below_cut) {
                for (const auto& s : z.sets_of(n)) {
                    if (s.type != dns_type::a && s.type != dns_type::aaaa && s.type != dns_type::ns) {
                        error = at_node(n) + dns_type_text(s.type) + " under a delegation at " + name_of(n) + " (only glue)";
                        return false;
                    }
                }
            }
        }
        const DnsNode& apex = z.nodes[z.apex];
        const DnsRrset* soa = z.find(apex, dns_type::soa);
        if (!soa || soa->count == 0 || z.rdata_of(*soa)[0].size() < 22) {
            error = "no SOA";
            return false;
        }
        const DnsRdata sd = z.rdata_of(*soa)[0];
        z.serial = dns_u32(sd.data() + sd.size() - 20);
        z.minimum = dns_u32(sd.data() + sd.size() - 4);
        z.soa_ttl = soa->ttl;
        // DNSSEC data of the zone
        z.signed_zone = z.find(apex, dns_type::dnskey) != nullptr;
        z.nsec = false;
        z.nsec3 = false;
        z.nsec3_chain.clear();
        if (const DnsRrset* p = z.find(apex, dns_type::nsec3param)) {
            const DnsRdata d = z.rdata_of(*p)[0];   // §4.1: the first with a known algorithm; SHA-1 is the one there is
            z.nsec3 = d.size() >= 5 && d.data()[0] == 1;
            if (z.nsec3) {
                z.nsec3_algorithm = d.data()[0];
                z.nsec3_iterations = dns_u16(d.data() + 2);
                z.nsec3_salt.assign(d.data() + 5, d.data() + 5 + d.data()[4]);
            }
        }
        size_t links = 0;
        for (size_t k = 0; k < z.nodes.size(); ++k) {
            const DnsNode& n = z.nodes[k];
            if (z.find(n, dns_type::nsec)) {
                z.nsec = true;
            }
            links += z.nsec3 && z.find(n, dns_type::nsec3) && z.name_bytes(n)[0] > 0;
        }
        if (links > 0) {
            z.nsec3_chain.reserve(links);
            DnsBytes h;
            for (size_t k = 0; k < z.nodes.size(); ++k) {
                const DnsNode& n = z.nodes[k];
                const uint8_t* name = z.name_bytes(n);
                if (z.find(n, dns_type::nsec3) && name[0] > 0) {
                    std::string_view label(reinterpret_cast<const char*>(name + 1), name[0]);
                    h.clear();
                    if (dns_base32hex_decode(label, h) && h.size() <= sizeof(DnsNsec3Link::hash)) {   // a label of 63 characters: 39 bytes
                        DnsNsec3Link e{};
                        copy_bytes(e.hash, h.data(), h.size());
                        e.size = uint8_t(h.size());
                        e.node = uint32_t(k);
                        z.nsec3_chain.push_back(e);
                    }
                }
            }
            std::sort(z.nsec3_chain.begin(), z.nsec3_chain.end(), [](const DnsNsec3Link& a, const DnsNsec3Link& b) { return dns_nsec3_before(a, b.hash, b.size); });
        }
        z.build_index();
        return true;
    }

    std::vector<DnsParsedRecord> dns_zone_records(const ZoneData& z) {
        std::vector<DnsParsedRecord> out;
        out.reserve(z.records);
        for (const auto& n : z.nodes) {
            if (n.empty()) {
                continue;
            }
            const DnsName owner = z.name(n);
            for (const auto& s : z.sets_of(n)) {
                for (const DnsRdata d : z.rdata_of(s)) {
                    DnsParsedRecord r;
                    r.owner = owner;
                    r.type = s.type;
                    r.ttl = s.ttl;
                    r.rdata.assign(d.data(), d.data() + d.size());
                    out.push_back(std::move(r));
                }
            }
        }
        return out;
    }

    bool dns_same_record(const DnsParsedRecord& a, const DnsParsedRecord& b) {
        if (a.type != b.type || !(a.owner == b.owner)) {
            return false;
        }
        DnsBytes x, y;
        dns_rdata_canonical(a.type, a.rdata.data(), a.rdata.size(), x);
        dns_rdata_canonical(b.type, b.rdata.data(), b.rdata.size(), y);
        return x == y;
    }

    std::string dns_record_key(const uint8_t* owner, size_t owner_size, uint16_t type, const uint8_t* rdata, size_t n) {
        DnsName l;
        dns_wire_name_read(owner, owner_size, l);
        dns_name_lower(l);
        DnsBytes canonical;
        dns_rdata_canonical(type, rdata, n, canonical);
        std::string key(reinterpret_cast<const char*>(l.bytes), l.size);
        key += char(type >> 8);
        key += char(type);
        key.append(reinterpret_cast<const char*>(canonical.data()), canonical.size());
        return key;
    }

    std::string dns_record_key(const DnsParsedRecord& r) {
        return dns_record_key(r.owner.bytes, r.owner.size, r.type, r.rdata.data(), r.rdata.size());
    }

    DnsZoneRecords dns_zone_record_list(const ZoneData& z) {
        DnsZoneRecords out;
        out.list.reserve(z.records);
        out.data.reserve(z.rdata.size());
        std::string why;
        for (const auto& n : z.nodes) {
            if (n.empty()) {
                continue;
            }
            for (const auto& s : z.sets_of(n)) {
                for (const DnsRdata d : z.rdata_of(s)) {
                    out.add(z.name_bytes(n), n.name_size, s.type, s.ttl, d.data(), d.size(), 0, why);   // within a version's 4 GiB: never refused
                }
            }
        }
        return out;
    }

    size_t dns_remove_records(DnsZoneRecords& records, const std::vector<DnsParsedRecord>& remove) {
        if (remove.empty()) {
            return 0;
        }
        struct Wanted {
            size_t count = 0;
            size_t first = 0;
        };
        std::unordered_map<std::string, Wanted, sgcl::detail::KeyedHash, std::equal_to<>> wanted;
        wanted.reserve(remove.size());
        for (size_t k = 0; k < remove.size(); ++k) {
            Wanted& w = wanted[dns_record_key(remove[k])];
            if (w.count++ == 0) {
                w.first = k;
            }
        }
        size_t left = remove.size();
        std::erase_if(records.list, [&](const DnsZoneRecord& x) {
            if (left == 0) {
                return false;
            }
            auto it = wanted.find(dns_record_key(records.owner_bytes(x), x.owner_size, x.type, records.data_of(x), x.data_size));
            if (it == wanted.end() || it->second.count == 0) {
                return false;
            }
            --it->second.count;
            --left;
            return true;
        });
        size_t missing = remove.size();
        for (const auto& [key, w] : wanted) {
            if (w.count != 0 && w.first < missing) {
                missing = w.first;
            }
        }
        return missing;
    }

    void dns_zone_diff(const ZoneData& older, const ZoneData& newer, std::vector<DnsParsedRecord>& removed, std::vector<DnsParsedRecord>& added) {
        auto flat = [](const ZoneData& z) {
            std::vector<std::pair<std::string, DnsParsedRecord>> v;
            for (auto& r : dns_zone_records(z)) {
                if (r.type == dns_type::soa) {
                    continue;
                }
                DnsName l = r.owner;
                dns_name_lower(l);
                DnsBytes canonical;
                dns_rdata_canonical(r.type, r.rdata.data(), r.rdata.size(), canonical);
                std::string key(reinterpret_cast<const char*>(l.bytes), l.size);
                key += char(r.type >> 8);
                key += char(r.type);
                key += char(r.ttl >> 24);
                key += char(r.ttl >> 16);
                key += char(r.ttl >> 8);
                key += char(r.ttl);
                key.append(reinterpret_cast<const char*>(canonical.data()), canonical.size());
                v.emplace_back(std::move(key), std::move(r));
            }
            std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            return v;
        };
        auto a = flat(older), b = flat(newer);
        size_t i = 0, j = 0;
        while (i < a.size() || j < b.size()) {
            if (j == b.size() || (i < a.size() && a[i].first < b[j].first)) {
                removed.push_back(std::move(a[i++].second));
            } else if (i == a.size() || b[j].first < a[i].first) {
                added.push_back(std::move(b[j++].second));
            } else {
                ++i;
                ++j;
            }
        }
    }

    string dns_zone_text(const ZoneData& z) {
        // the apex's name as its SOA has it: the origin a parse of the text
        // takes (the case of a name given apart may differ), so that the
        // text read and written again is the same text. Every name below it
        // relative, the origin "@", a name outside it absolute (RFC 1035
        // §5.1): a long origin is written once, not on every line (DESIGN
        // 926). A record of the owner of the record before it is written
        // with a blank owner, its line starting with the tab (RFC 1035 §5.1:
        // the previous owner), so that an owner costs its text once, not a
        // line. The text built once into its string (detail::StringBuilder),
        // a line at a time through one buffer of the call's
        const DnsName origin = z.nodes.empty() ? z.origin : z.name(z.nodes[z.apex]);
        sgcl::detail::StringBuilder out;
        std::string line = "$ORIGIN ";
        dns_name_text(origin, line);
        line += '\n';
        out.append(line);
        std::string owner;
        for (const auto& n : z.nodes) {
            if (n.empty()) {
                continue;
            }
            owner.clear();
            dns_name_text(z.name_bytes(n), n.name_size, &origin, true, owner);   // an owner without case: nodes are keyed so
            bool first = true;   // the node's first record names it; the others are its blank owner's
            for (const auto& s : z.sets_of(n)) {
                for (const DnsRdata d : z.rdata_of(s)) {
                    line.clear();
                    if (first) {
                        line += owner;
                        first = false;
                    }
                    line += '\t';
                    line += std::to_string(s.ttl);
                    line += "\tIN\t";
                    line += dns_type_text(s.type);
                    line += '\t';
                    if (!dns_rdata_to_text(s.type, d.data(), d.size(), line, &origin)) {
                        line += "\\# " + std::to_string(d.size());
                        if (d.size()) {
                            line += ' ';
                            dns_hex_encode(d.data(), d.size(), line);
                        }
                    }
                    line += '\n';
                    out.append(line);
                }
            }
        }
        return out.finish();
    }
}
