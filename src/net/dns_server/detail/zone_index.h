//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/master_file.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns_server/zone.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// A zone version (RFC 1034 §4.2, §4.3.2): its nodes in DNSSEC's canonical
// order (RFC 4034 §6.1), each with its RRsets (the records of one type,
// their data in wire form, sorted and without duplicates), and an
// open-addressed table from a name's lowercased wire form to its node, so
// that the closest encloser of a name is one probe per label. Empty
// non-terminals are nodes without RRsets (RFC 8020: they exist). The
// checks of named-checkzone are made as the version is built; it never
// changes after.
//
// All of it but the NSEC3 salt (at most 255 B, plain, marked below) lies in
// managed memory, so that a version let go of is counted
// by the collector's trigger until its sweep (RULES 3.2, pitfall 34; DESIGN
// 920), and in a few vectors of the version's own rather than an object a
// node or a record: the names (each name with records in wire form, once,
// back to back), the nodes (the range of a name and the range of its
// RRsets), the RRsets of every node one after the other (a type, a TTL and
// the range of its records), the records' data back to back in one vector of
// bytes with their starts in another, and NSEC3's chain of hashes. An empty
// non-terminal's name is the suffix of the name below it that made it, so
// it costs no bytes of its own (DESIGN 921). A node's name, RRsets and an
// RRset's records are reached through the version (name_bytes, name,
// sets_of, find, rdata_of), whose vectors are what the nodes and the RRsets
// index.
namespace sgcl::inline v1::net::detail {
    struct ZoneData;

    // An RRset: the records [first, first + count) of the version's data,
    // canonical order (RFC 4034 §6.3), no duplicates. No initializers: a
    // trivial type, whose vector the collector never reads through
    struct DnsRrset {
        uint16_t type;
        uint32_t ttl;
        uint32_t first;
        uint32_t count;
    };

    // One record's data: a view of the version's bytes, valid while the
    // version lives; its address zeroed when it goes (RULES 3.5: a dead
    // frame keeps nothing of the version)
    struct DnsRdata {
        const uint8_t* bytes;
        size_t length;

        SGCL_INLINE_HOT ~DnsRdata() {
            *(const uint8_t* volatile*)&bytes = nullptr;
        }

        SGCL_INLINE_HOT const uint8_t* data() const noexcept {
            return bytes;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return length;
        }
    };

    // The records of an RRset: a view of the version's starts and bytes,
    // used where it is made (a frame's local), never kept; its addresses
    // zeroed when it goes, as its iterator's (RULES 3.5)
    class DnsRdataList {
    public:
        class iterator {
        public:
            SGCL_INLINE_HOT iterator(const uint32_t* at, const uint8_t* bytes) noexcept
            : _at(at)
            , _bytes(bytes) {
            }

            iterator(const iterator&) = default;
            iterator& operator=(const iterator&) = default;

            SGCL_INLINE_HOT ~iterator() {
                *(const uint32_t* volatile*)&_at = nullptr;
                *(const uint8_t* volatile*)&_bytes = nullptr;
            }

            SGCL_INLINE_HOT DnsRdata operator*() const noexcept {
                return DnsRdata{_bytes + _at[0], size_t(_at[1] - _at[0])};
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                ++_at;
                return *this;
            }

            SGCL_INLINE_HOT bool operator==(const iterator& o) const noexcept {
                return _at == o._at;
            }

        private:
            const uint32_t* _at;
            const uint8_t* _bytes;
        };

        SGCL_INLINE_HOT DnsRdataList(const uint32_t* at, const uint8_t* bytes, size_t count) noexcept
        : _at(at)
        , _bytes(bytes)
        , _count(count) {
        }

        DnsRdataList(const DnsRdataList&) = default;
        DnsRdataList& operator=(const DnsRdataList&) = default;

        SGCL_INLINE_HOT ~DnsRdataList() {
            *(const uint32_t* volatile*)&_at = nullptr;
            *(const uint8_t* volatile*)&_bytes = nullptr;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _count;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _count == 0;
        }

        SGCL_INLINE_HOT DnsRdata operator[](size_t i) const noexcept {
            return DnsRdata{_bytes + _at[i], size_t(_at[i + 1] - _at[i])};
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_at, _bytes);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(_at + _count, _bytes);
        }

    private:
        const uint32_t* _at;
        const uint8_t* _bytes;
        size_t _count;
    };

    // A name of the zone. No initializers: a trivial type, as DnsRrset
    struct DnsNode {
        uint32_t name_at;                // its name, absolute, its case as first written (its record of the lowest position): the version's names [name_at, name_at + name_size)
        uint32_t first_set;              // its RRsets: the version's sets [first_set, first_set + set_count), by type
        uint32_t set_count;
        uint8_t name_size;               // at most DnsMaxName, 255
        bool cut;                        // NS below the apex: a delegation
        bool below_cut;                  // under a delegation: glue only, never authoritative
        bool apex;

        bool empty() const noexcept {
            return set_count == 0;
        }
    };

    // A node of NSEC3's chain: the hash its owner's first label gives in
    // base32hex (20 bytes for SHA-1; up to 39 for a label of 63 characters,
    // as read), the node. Trivial, as DnsRrset
    struct DnsNsec3Link {
        uint8_t hash[40];
        uint8_t size;
        uint32_t node;
    };

    // Whether a link's hash comes before the given bytes, in the order of
    // their bytes (a shorter prefix first)
    SGCL_INLINE_HOT bool dns_nsec3_before(const DnsNsec3Link& e, const uint8_t* h, size_t n) noexcept {
        const size_t m = e.size < n ? e.size : n;
        const int c = m == 0 ? 0 : std::memcmp(e.hash, h, m);
        return c < 0 || (c == 0 && e.size < n);
    }

    // NSEC3's hash of a name (RFC 5155 §5): SHA-1 of the lowercased wire
    // name and the salt, then `iterations` more of the digest and the salt
    SGCL_API void dns_nsec3_hash(const DnsName& name, const uint8_t* salt, size_t salt_size, uint32_t iterations, uint8_t out[20]) noexcept;

    struct ZoneData {
        DnsName origin;
        vector<uint8_t> names;           // the nodes' names in wire form, each name with records once; an empty non-terminal's a suffix of one
        vector<DnsNode> nodes;           // canonical order; nodes[apex] the apex
        vector<DnsRrset> sets;           // every node's RRsets, node after node
        vector<uint32_t> rdata_at;       // record k's data: rdata[rdata_at[k], rdata_at[k + 1]); one more than the records
        vector<uint8_t> rdata;           // every record's data, RRset after RRset
        size_t apex = 0;
        size_t records = 0;              // records of RRsets (the SOA counted)
        uint32_t serial = 0;
        uint32_t soa_ttl = 0;
        uint32_t minimum = 0;
        // the index: slots of node + 1 (0 empty), by the hash of the lowercased
        // name; managed, as the zone's state (DESIGN 886)
        vector<uint32_t> slots;
        vector<uint64_t> hashes;         // per node
        // NSEC3 (RFC 5155): the apex's NSEC3PARAM, and the NSEC3 nodes by their hash
        bool nsec3 = false;
        uint8_t nsec3_algorithm = 1;
        uint32_t nsec3_iterations = 0;
        DnsBytes nsec3_salt;   // plain: the NSEC3 salt, at most 255 B (RFC 5155) (DESIGN 886)
        vector<DnsNsec3Link> nsec3_chain;   // sorted by hash
        bool nsec = false;               // signed with NSEC
        bool signed_zone = false;        // DNSKEY at the apex

        static uint64_t hash_of(const DnsName& lower) noexcept {
            return hash_bytes(lower.bytes, lower.size);
        }

        // A node's name in wire form: a view of the version's names, valid
        // while the version lives (an answer's owner)
        SGCL_INLINE_HOT const uint8_t* name_bytes(const DnsNode& n) const noexcept {
            return names.data() + n.name_at;
        }

        // A node's name, copied
        SGCL_INLINE_HOT DnsName name(const DnsNode& n) const noexcept {
            DnsName out;
            copy_bytes(out.bytes, names.data() + n.name_at, n.name_size);
            out.size = n.name_size;
            return out;
        }

        // A node's RRsets, by type
        SGCL_INLINE_HOT span<const DnsRrset> sets_of(const DnsNode& n) const noexcept {
            return span<const DnsRrset>(sets.data() + n.first_set, n.set_count);
        }

        // A node's RRset of a type, null for none: called per RRset an answer
        // takes, in the header (RULES §5 "Inline")
        SGCL_INLINE_HOT const DnsRrset* find(const DnsNode& n, uint16_t type) const noexcept {
            const DnsRrset* s = sets.data() + n.first_set;
            for (const DnsRrset* end = s + n.set_count; s != end; ++s) {
                if (s->type == type) {
                    return s;
                }
            }
            return nullptr;
        }

        // An RRset's records
        SGCL_INLINE_HOT DnsRdataList rdata_of(const DnsRrset& s) const noexcept {
            return DnsRdataList(rdata_at.data() + s.first, rdata.data(), s.count);
        }

        // The node of a name (any case), -1 for none
        int64_t lookup(const DnsName& name) const noexcept {
            DnsName lower = name;
            dns_name_lower(lower);
            return lookup_lower(lower, hash_of(lower));
        }

        SGCL_API int64_t lookup_lower(const DnsName& lower, uint64_t h) const noexcept;

        SGCL_API void build_index();

        const DnsRrset* soa() const noexcept {
            return find(nodes[apex], dns_type::soa);
        }
    };

    // The default SOA of a zone given none: origin. SOA origin. hostmaster.origin. 1 3600 600 86400 3600
    SGCL_API DnsParsedRecord dns_default_soa(const DnsName& origin);

    // The version of the records under origin, checked; false with "why"
    // (and the record's line or index in it)
    SGCL_API bool dns_build_zone(const DnsName& origin_in, DnsZoneRecords records, ZoneData& z, std::string& error, bool by_index = false);

    // The same of records each with its own owner (a transfer's, an
    // UPDATE's), made into a list first, each record's data given back as it
    // is copied: refused past 4 GiB of names or data
    SGCL_API bool dns_build_zone(const DnsName& origin_in, std::vector<DnsParsedRecord> records, ZoneData& z, std::string& error, bool by_index = false);

    // The records of a version, every RRset's records with its TTL
    SGCL_API std::vector<DnsParsedRecord> dns_zone_records(const ZoneData& z);

    // The same as a list, a node's records sharing its name's bytes (a
    // version to be changed: zone::apply)
    SGCL_API DnsZoneRecords dns_zone_record_list(const ZoneData& z);

    // Whether two records are the same record (name without case, type, data in canonical form)
    SGCL_API bool dns_same_record(const DnsParsedRecord& a, const DnsParsedRecord& b);

    // A record's identity as a key: its owner lowercased (the wire form,
    // self-delimiting), its type, its data in canonical form (RFC 4034 §6.2):
    // two records are the same record (dns_same_record) when their keys are equal
    SGCL_API std::string dns_record_key(const DnsParsedRecord& r);

    SGCL_API std::string dns_record_key(const uint8_t* owner, size_t owner_size, uint16_t type, const uint8_t* rdata, size_t n);

    // One record equal to each of `remove` taken out of `records` (a
    // multiset: a record named twice takes two), in one pass over the
    // records and a keyed hash table of the removals, never a search per
    // removal (a transfer's or a program's thousands of removals from a zone
    // of millions of records). The index in `remove` of the first one not
    // found, remove.size() when all were
    SGCL_API size_t dns_remove_records(DnsZoneRecords& records, const std::vector<DnsParsedRecord>& remove);

    // The difference of two versions as IXFR has it: the records of the
    // old not in the new, the records of the new not in the old (SOA
    // excluded: the caller brackets with the two SOAs), TTL changes as a
    // removal and an addition
    SGCL_API void dns_zone_diff(const ZoneData& older, const ZoneData& newer, std::vector<DnsParsedRecord>& removed, std::vector<DnsParsedRecord>& added);

    // The master-file text of a version: $ORIGIN, then each record's line,
    // its names relative to the origin ("@" the origin, absolute outside
    // it), a record of the owner before it with a blank owner (RFC 1035
    // §5.1), read back as the same records
    SGCL_API string dns_zone_text(const ZoneData& z);

    // ------------------------------------------------------------ dns::zone's state (sgcl/net/dns_server/zone.h)
    struct ZoneAccess {
        static const tracked_ptr<ZoneData>& data(const dns::zone& z) noexcept {
            return z._z;
        }

        static dns::zone make(const tracked_ptr<ZoneData>& d) noexcept {
            dns::zone z;
            z._z = d;
            return z;
        }
    };
}
