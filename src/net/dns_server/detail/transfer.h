//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

// Zone transfers (RFC 5936 AXFR, RFC 1995 IXFR, RFC 9103 XoT), NOTIFY
// (RFC 1996) and the secondary zones they keep (RFC 1034 §4.3.5).
//
// Out: a version streamed whole (AXFR: the SOA, every record in canonical
// order, the SOA again, in messages of up to 64 KB); IXFR from the zone's
// journal of diffs, the full zone when the client's serial is not in it,
// the SOA alone when the client is up to date. Who may: a client of
// transfer_clients or an address of the zone's notify list.
//
// In: a secondary's first transfer (IXFR of the serial its file had, else
// AXFR), then the SOA's timers: REFRESH between checks of the primaries'
// serial (RFC 1982 arithmetic), RETRY after a failure, the zone SERVFAIL
// past EXPIRE without a check that worked; a primary's NOTIFY checks at
// once. A transfer read is checked as any zone; a bad one is refused and
// the version kept.
namespace sgcl::inline v1::net::detail {
    inline constexpr size_t NsTransferMessage = 65000;   // a transfer's message, below 64 KB with its framing
    // The records a secondary reads of one transfer, AXFR's or IXFR's
    // differences: a record parsed is about 300 B (its name in a buffer of 255
    // bytes), so a million is about 300 MB, a host's to hold
    inline constexpr size_t NsTransferMaxRecords = 1000000;
    inline constexpr size_t NsJournalMax = 64;

    // RFC 1982: whether serial a is after b
    SGCL_INLINE_HOT bool ns_serial_after(uint32_t a, uint32_t b) noexcept {
        return a != b && uint32_t(a - b) < 0x80000000u;
    }

    // ------------------------------------------------------------ the journal
    // The diff of a new version from the one before it, kept in the zone's
    // journal (the last 64, or fewer whose records weigh less than the zone)
    SGCL_API void ns_journal_add(NsZoneMeta& meta, const ZoneData& older, const ZoneData& newer);

    // ------------------------------------------------------------ writing a transfer
    // Messages of a transfer, each written as the records come
    struct NsTransferWriter {
        const DnsRequest& q;
        std::vector<uint8_t> buf;
        DnsWriter w;
        DnsHeader h;
        bool first = true;
        vector<vector<byte>> messages;

        explicit NsTransferWriter(const DnsRequest& request)
        : q(request)
        , buf(2 + NsTransferMessage)
        , w(buf.data() + 2, NsTransferMessage) {
            begin();
        }

        SGCL_API void begin();

        SGCL_API void finish();

        // One record; a new message when this one is full
        SGCL_API bool add(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t size);

        void end() {
            if (h.answers > 0 || messages.empty()) {
                finish();
            }
        }
    };

    // AXFR of a version (or IXFR's full form): the SOA, the rest, the SOA
    SGCL_API bool ns_write_full(NsTransferWriter& t, const ZoneData& z);

    // The client's serial of an IXFR request: the SOA in its authority section
    SGCL_API bool ns_ixfr_serial(const DnsRequest& q, uint32_t& serial) noexcept;

    // Who may transfer the view's zone: transfer_clients, the zone's notify list
    SGCL_API bool ns_may_transfer(const NsSettings& cfg, const NsView& v, const ip_address& client);

    // The messages of the transfer the request asks for (framed, two bytes
    // of length each), or one error message; empty for none
    SGCL_API vector<vector<byte>> ns_transfer_messages(NsQueryContext& qc, DnsRequest& q, bool stream, bool xot_ok);

    // ------------------------------------------------------------ reading a transfer
    // A transfer's messages read one at a time: AXFR's records, or IXFR's
    // diffs, or "up to date" (RFC 1995 §4, RFC 5936 §2.2)
    struct NsTransferReader {
        enum class State : uint8_t {
            more,
            done,
            failed
        };

        DnsName origin;                            // lowercased
        uint16_t id = 0;
        uint32_t current_serial = 0;               // the secondary's (IXFR)
        bool ixfr = false;
        size_t max_records = NsTransferMaxRecords;   // the records read in all, AXFR's or IXFR's differences
        // what was read
        bool full = false;                         // a whole zone (AXFR, or IXFR's AXFR form)
        bool up_to_date = false;
        uint32_t serial = 0;                       // the new serial
        // plain: a transfer's records, at most max_records (NsTransferMaxRecords, 1 000 000, about 300 B each), given back by release() at every end of the refresh that reads them, so that a reader let go of keeps none (DESIGN 920)
        std::vector<DnsParsedRecord> records;      // full: every record (the SOA once)
        // plain: IXFR's differences, at most max_records records in all, as records, given back by release() as they are (DESIGN 920)
        std::vector<std::pair<std::vector<DnsParsedRecord>, std::vector<DnsParsedRecord>>> diffs;   // IXFR: removed, added
        std::string error;   // plain: one failure's message (DESIGN 886)
        // the reading's state
        size_t seen = 0;                           // records read so far
        int phase = 0;                             // IXFR: 0 removing (after an old SOA), 1 adding (after a new SOA)
        bool first_message = true;

        State fail(std::string why) {
            error = std::move(why);
            return State::failed;
        }

        // The records read given back to the heap: the refresh that made
        // the reader calls it when the transfer failed and once it has
        // taken what it read, so that their plain memory never waits for
        // the reader's sweep (RULES 3.13, DESIGN 920)
        void release() noexcept {
            std::vector<DnsParsedRecord>().swap(records);
            std::vector<std::pair<std::vector<DnsParsedRecord>, std::vector<DnsParsedRecord>>>().swap(diffs);
        }

        // One message (without its framing)
        SGCL_API State feed(const uint8_t* m, size_t n);

        SGCL_API State record(DnsParsedRecord p);
    };

    // The differences of an IXFR applied in their order to a version's
    // records: the records by their identity (dns_record_key) in a keyed hash
    // table, each removal and addition one lookup, so that a stream of many
    // small differences costs what it carries, not a pass over the zone each
    // (a removal not there is passed over; an SOA added replaces the SOA)
    SGCL_API std::vector<DnsParsedRecord> ns_apply_diffs(std::vector<DnsParsedRecord> records,
                                                       std::vector<std::pair<std::vector<DnsParsedRecord>, std::vector<DnsParsedRecord>>>& diffs);

    // A primary as the transfers ask it: its address and transport, the
    // name its certificate is checked for and the pins of its key (RFC 9103
    // §9.3.3: XoT authenticated as DoT is), converted as a lookup's server is
    SGCL_API expected<DnsServerSpec, io::error> ns_primary_spec(const dns::server& p) noexcept;

    // ------------------------------------------------------------ the secondary
    struct NsSecondary {
        DnsName origin;                            // as given
        DnsName lower;
        vector<dns::server> primaries;
        string file;
        net::ip_set clients;   // plain: the program's networks allowed transfers, its configuration (net::ip_set, a value the program keeps in any memory) (DESIGN 886)
        bool everyone = true;
        async::detail::ChannelState<bool> poke{1};  // a NOTIFY: check now
        std::atomic<bool> stopped{false};
        time_point last_ok;                        // the last check or transfer that worked
        bool has_data = false;
        tracked_ptr<NsZoneMeta> meta;
        bool catalog = false;                      // RFC 9432: its members are secondaries of the same primaries
        // plain: a catalog zone's member names, one a member (DESIGN 886)
        std::vector<DnsName> members;              // a catalog's members made so far (lowercased)
        tracked_ptr<TsigKeyState> key;             // secondary_options::key: transfers and SOA checks signed, NOTIFY verified
    };

    // A view's zone replaced in the set (the same origin and clients), the
    // journal updated, the zone's notify list told; the server's lock held by the caller
    SGCL_API void ns_publish_view(NsState& st, const DnsName& lower, const net::ip_set& clients, bool everyone, const dns::zone& z, const tracked_ptr<NsZoneMeta>& meta);
    SGCL_API void ns_notify_all(const tracked_ptr<NsState>& st, const tracked_ptr<NsZoneMeta>& meta, const dns::zone& z);

    SGCL_API void ns_catalog_apply(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const tracked_ptr<NsSecondary>& sec, const dns::zone& z);

    // One exchange with a primary over a stream: the request framed, the
    // response's messages fed to the reader until it is done
    SGCL_API async::task<expected<void, io::error>> ns_transfer_from(tracked_ptr<NsSecondary> sec, DnsServerSpec spec, tracked_ptr<NsTransferReader> reader, uint16_t qtype,
                                                                     async::stop_token stop) noexcept;

    // A primary's SOA serial (asked as a question of type SOA)
    SGCL_API async::task<expected<uint32_t, io::error>> ns_primary_serial(DnsServerSpec spec, DnsName origin, tracked_ptr<NsState> st,
                                                                          tracked_ptr<TsigKeyState> key = nullptr) noexcept;

    // One refresh of a secondary: the primaries in order, the first whose
    // transfer works; the new version published
    SGCL_API async::task<expected<void, io::error>> ns_secondary_refresh(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsSecondary> sec, bool check_first) noexcept;

    // The timers of a secondary (RFC 1034 §4.3.5): REFRESH, RETRY, EXPIRE
    SGCL_API async::task<> ns_secondary_loop(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsSecondary> sec, bool ok) noexcept;

    // ------------------------------------------------------------ NOTIFY (RFC 1996)
    // NOTIFY to one server, retried at 2, 4, 8, 16, 32 s until it answers;
    // a newer round of the zone supersedes it
    SGCL_API async::task<> ns_notify_one(tracked_ptr<NsState> st, tracked_ptr<NsZoneMeta> meta, uint64_t round, dns::zone z, string target) noexcept;

    SGCL_API void ns_notify_all(const tracked_ptr<NsState>& st, const tracked_ptr<NsZoneMeta>& meta, const dns::zone& z);

    // A NOTIFY received: for a secondary of ours, from an address of its
    // primaries, a check started (NOERROR, AA); from anyone else REFUSED;
    // for a zone we are primary of NOERROR; for none NOTAUTH
    SGCL_API size_t ns_notify_in(NsQueryContext& qc, DnsRequest& q, uint8_t* out, size_t cap);

    // ------------------------------------------------------------ publishing views
    SGCL_API void ns_publish_view(NsState& st, const DnsName& lower, const net::ip_set& clients, bool everyone, const dns::zone& z, const tracked_ptr<NsZoneMeta>& meta);

    // ------------------------------------------------------------ secondaries made, zones erased
    // Every secondary's timers stopped (close, shutdown)
    SGCL_API void ns_stop_secondaries(NsState& st);

    // Every view of the origin taken out; false when none
    SGCL_API bool ns_erase_origin(NsState& st, const DnsName& lower);

    // Many origins (lowercased wire names) taken out in one new set
    SGCL_API void ns_erase_origins(NsState& st, const std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>>& lower);

    // A secondary's state, not yet in the server
    SGCL_API tracked_ptr<NsSecondary> ns_make_secondary(const DnsName& origin, const vector<dns::server>& primaries, const string& file, const net::ip_set& clients,
                                                        const vector<dns::server>& notify, bool catalog);

    // Secondaries put in, without data yet, in one new set of the server's
    // zones (a catalog's members: one copy and one index for the batch); the
    // server's lock held by the caller
    SGCL_API void ns_publish_secondaries(NsState& st, const vector<tracked_ptr<NsSecondary>>& secs);

    // A secondary made (or put in place of the origin's and clients' zone):
    // its file read first, its first transfer, its timers started
    SGCL_API async::task<expected<void, io::error>> ns_put_secondary(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, string origin, vector<dns::server> primaries, string file,
                                                                   net::ip_set clients, vector<dns::server> notify, bool catalog, tracked_ptr<TsigKeyState> key = nullptr) noexcept;

    // ------------------------------------------------------------ catalog zones (RFC 9432)
    // A catalog's version: its members (the PTR targets under zones.<catalog>)
    // made secondaries of the catalog's primaries, those gone erased; a
    // catalog of a schema other than "2" left alone (§3)
    SGCL_API void ns_catalog_apply(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const tracked_ptr<NsSecondary>& sec, const dns::zone& z);
}
