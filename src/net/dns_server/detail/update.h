//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/tracked_ptr.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/resolver.h>
#include <src/net/dns_server/detail/server.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

// DNS UPDATE (RFC 2136) on the server's own zones (Z-4): who may, a client
// of update_clients (TSIG keys come with r2-g18's merge, its hook verifies
// the request first); the zone section names a zone this server is the
// primary of (a secondary's: REFUSED, no forwarding); the prerequisites
// checked (§3.2), the updates prescanned (§3.4.1) and applied (§3.4.2) to
// the version as a whole, the serial raised, the new version published
// (its diff in the journal for IXFR, NOTIFY sent). The response: the
// header and the zone section, its rcode.
namespace sgcl::inline v1::net::detail {
    inline constexpr uint16_t DnsClassNone = 254;

    // A zone's records as an UPDATE reads and changes them: by owner
    // (lowercased wire form), type and canonical data, so that each
    // prerequisite and each change costs a lookup in the records it names,
    // never a pass over the zone (an UPDATE of thousands of records to a zone
    // of millions); the RRsets and owners left empty are taken out, so that
    // their presence is their size
    struct NsUpdateRecords {
        using Rrset = std::map<std::string, DnsParsedRecord>;   // by canonical data
        using Owner = std::map<uint16_t, Rrset>;                 // by type
        std::map<std::string, Owner> owners;                     // by the lowercased name

        static std::string owner_key(const DnsName& n) {
            DnsName l = n;
            dns_name_lower(l);
            return std::string(reinterpret_cast<const char*>(l.bytes), l.size);
        }

        static std::string data_key(const DnsParsedRecord& r) {
            DnsBytes canonical;
            dns_rdata_canonical(r.type, r.rdata.data(), r.rdata.size(), canonical);
            return std::string(reinterpret_cast<const char*>(canonical.data()), canonical.size());
        }

        const Owner* owner(const DnsName& n) const {
            auto it = owners.find(owner_key(n));
            return it == owners.end() ? nullptr : &it->second;
        }

        SGCL_API const Rrset* rrset(const DnsName& n, uint16_t type) const;

        bool name_in_use(const DnsName& n) const {
            return owner(n) != nullptr;
        }

        bool rrset_exists(const DnsName& n, uint16_t type) const {
            return rrset(n, type) != nullptr;
        }

        // Data at the name other than CNAME and DNSSEC's (RFC 2136 §3.4.2.2)
        SGCL_API bool has_other(const DnsName& n) const;

        // The record in; one already there (the same data) takes its TTL
        SGCL_API void put(DnsParsedRecord r);

        SGCL_API bool erase_rrset(const std::string& okey, uint16_t type);

        SGCL_API bool erase_record(const DnsParsedRecord& r);

        SGCL_API std::vector<DnsParsedRecord> records();
    };

    // What refuses an UPDATE without the zone (RFC 2136 §3.1, §3.3): not
    // opcode 5, no SOA question, a client not in update_clients; true with
    // the answer written (size). Checked as the message comes, before a job
    // is taken or the UPDATE lock waited for: a refused UPDATE never queues
    SGCL_API bool ns_update_refused(NsQueryContext& qc, const DnsRequest& q, uint8_t* out, size_t cap, size_t& size);

    // An UPDATE that passed ns_update_refused: at most NsMaxUpdates held at
    // once, one building at a time
    SGCL_API async::task<size_t> ns_update(tracked_ptr<NsJob> j) noexcept;
}
