//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/transfer.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/select.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/error.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <src/async/wake_walk.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dns_resolver.h>
#include <src/net/detail/dns_tls.h>
#include <src/net/detail/resolv_conf.h>
#include <src/net/detail/tsig.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/master_file.h>
#include <src/net/dns_server/detail/rdata.h>
#include <src/net/dns_server/detail/server.h>
#include <src/net/dns_server/detail/transfer.h>
#include <src/net/dns_server/detail/faces.h>
#include <src/net/detail/lent.h>
#include <src/net/dns_server/detail/zone_index.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::detail {
    void ns_journal_add(NsZoneMeta& meta, const ZoneData& older, const ZoneData& newer) {
        if (!ns_serial_after(newer.serial, older.serial)) {
            std::lock_guard g(meta.m);
            meta.journal.clear();   // an older or equal serial: no diff a client could follow
            meta.journal_weight = 0;
            return;
        }
        NsZoneMeta::Diff d;
        d.from = older.serial;
        d.to = newer.serial;
        auto soa_of = [](const ZoneData& z) {
            DnsParsedRecord r;
            r.owner = z.origin;
            r.type = dns_type::soa;
            r.ttl = z.soa_ttl;
            const DnsRdata d = z.rdata_of(*z.soa())[0];
            r.rdata.assign(d.data(), d.data() + d.size());
            return r;
        };
        d.removed.push_back(soa_of(older));
        d.added.push_back(soa_of(newer));
        dns_zone_diff(older, newer, d.removed, d.added);
        d.weight = d.removed.size() + d.added.size();
        std::lock_guard g(meta.m);
        meta.journal.push_back(std::move(d));
        meta.journal_weight += meta.journal.back().weight;
        while (meta.journal.size() > NsJournalMax || (meta.journal.size() > 1 && meta.journal_weight > newer.records)) {
            meta.journal_weight -= meta.journal.front().weight;
            meta.journal.pop_front();
        }
    }

    void NsTransferWriter::begin() {
        w = DnsWriter(buf.data() + 2, NsTransferMessage);
        h = DnsHeader();
        h.id = q.header.id;
        h.flags = uint16_t(DnsFlagResponse | DnsFlagAuthoritative | (q.header.flags & 0x7800));
        w.header(h);
        if (first) {
            h.questions = 1;
            w.question(q.qname, q.qtype, q.qclass, false);
        }
    }

    void NsTransferWriter::finish() {
        w.set_header(h);
        size_t n = w.size();
        buf[0] = uint8_t(n >> 8);
        buf[1] = uint8_t(n);
        messages.push_back(vector<byte>(reinterpret_cast<const byte*>(buf.data()), reinterpret_cast<const byte*>(buf.data()) + n + 2));
        first = false;
    }

    bool NsTransferWriter::add(const DnsName& owner, uint16_t type, uint32_t ttl, const uint8_t* rdata, size_t size) {
        size_t before = w.size();
        if (w.record_begin(owner, type, DnsClassIn, ttl, true) && dns_write_rdata(w, type, rdata, size) && w.record_end()) {
            ++h.answers;
            return true;
        }
        w.truncate(before);
        if (h.answers == 0) {
            return false;   // a record bigger than a message
        }
        finish();
        begin();
        if (w.record_begin(owner, type, DnsClassIn, ttl, true) && dns_write_rdata(w, type, rdata, size) && w.record_end()) {
            ++h.answers;
            return true;
        }
        return false;
    }

    bool ns_write_full(NsTransferWriter& t, const ZoneData& z) {
        const DnsNode& apex = z.nodes[z.apex];
        const DnsName apex_name = z.name(apex);
        const DnsRrset* soa = z.find(apex, dns_type::soa);
        const DnsRdata soa_data = z.rdata_of(*soa)[0];
        if (!t.add(apex_name, dns_type::soa, soa->ttl, soa_data.data(), soa_data.size())) {
            return false;
        }
        for (const auto& n : z.nodes) {
            if (n.empty()) {
                continue;
            }
            const DnsName owner = z.name(n);
            for (const auto& s : z.sets_of(n)) {
                if (s.type == dns_type::soa) {
                    continue;
                }
                for (const DnsRdata d : z.rdata_of(s)) {
                    if (!t.add(owner, s.type, s.ttl, d.data(), d.size())) {
                        return false;
                    }
                }
            }
        }
        return t.add(apex_name, dns_type::soa, soa->ttl, soa_data.data(), soa_data.size());
    }

    bool ns_ixfr_serial(const DnsRequest& q, uint32_t& serial) noexcept {
        DnsReader r(q.message, q.size);
        DnsHeader h;
        DnsName n;
        uint16_t t = 0, c = 0;
        if (!r.header(h) || !r.question(n, t, c)) {
            return false;
        }
        DnsReader::Record rec;
        for (size_t i = 0; i < h.answers; ++i) {
            if (!r.record(rec)) {
                return false;
            }
        }
        for (size_t i = 0; i < h.authorities; ++i) {
            if (!r.record(rec)) {
                return false;
            }
            if (rec.type == dns_type::soa) {
                DnsSoa soa;
                if (!dns_read_soa(r, rec, soa)) {
                    return false;
                }
                serial = soa.serial;
                return true;
            }
        }
        return false;
    }

    bool ns_may_transfer(const NsSettings& cfg, const NsView& v, const ip_address& client) {
        if (cfg.transfer_clients.contains(client)) {
            return true;
        }
        std::lock_guard g(v.meta->m);
        for (const auto& s : v.meta->notify) {
            auto spec = dns_server_spec(s.address);
            if (spec && spec->address.is_valid() && spec->address.address().unmap() == client.unmap()) {
                return true;
            }
        }
        return false;
    }

    vector<vector<byte>> ns_transfer_messages(NsQueryContext& qc, DnsRequest& q, bool stream, bool xot_ok) {
        const NsSettings& cfg = *qc.cfg;
        NsState& st = *qc.st;
        vector<vector<byte>> out;
        auto error = [&](int rcode, uint16_t ede = dns_ede::none, std::string_view text = {}) {
            std::vector<uint8_t> buf(2 + 1024);
            size_t n = dns_write_error(q, rcode, qc.options, buf.data() + 2, 1024, ede, text);
            buf[0] = uint8_t(n >> 8);
            buf[1] = uint8_t(n);
            out.push_back(vector<byte>(reinterpret_cast<const byte*>(buf.data()), reinterpret_cast<const byte*>(buf.data()) + n + 2));
            return out;
        };
        if (q.qtype == dns_type::axfr && !stream) {
            return error(dns_rcode::format_error);   // RFC 5936 §4.2: never over UDP
        }
        if (q.transport == uint8_t(dns::transport::tls) && !xot_ok) {
            return error(dns_rcode::refused, dns_ede::prohibited, "a zone transfer over TLS needs ALPN dot (RFC 9103)");
        }
        tracked_ptr<NsZoneSet> zones = st.zones.load(std::memory_order_acquire);
        int64_t k = zones->find(q.lower);
        const NsView* v = nullptr;
        if (k >= 0) {
            for (const auto& view : zones->origins[size_t(k)].views) {
                if (view.everyone ? !v : view.clients.contains(q.client.address())) {
                    v = &view;
                    if (!view.everyone) {
                        break;
                    }
                }
            }
        }
        if (!v) {
            return error(dns_rcode::not_auth);
        }
        if (!ns_may_transfer(cfg, *v, q.client.address())) {
            st.counters.refused.add();
            return error(dns_rcode::refused, dns_ede::prohibited, "zone transfer refused");
        }
        if (!v->zone) {
            return error(dns_rcode::server_failure, dns_ede::no_reachable_authority, "the zone has no data yet");
        }
        const ZoneData& z = *ZoneAccess::data(v->zone);
        NsTransferWriter t(q);
        st.counters.transfers.add();
        if (q.qtype == dns_type::ixfr) {
            uint32_t serial = 0;
            if (!ns_ixfr_serial(q, serial)) {
                return error(dns_rcode::format_error);
            }
            const DnsNode& apex = z.nodes[z.apex];
            const DnsName apex_name = z.name(apex);
            const DnsRrset* soa = z.find(apex, dns_type::soa);
            const DnsRdata soa_data = z.rdata_of(*soa)[0];
            if (!ns_serial_after(z.serial, serial)) {
                t.add(apex_name, dns_type::soa, soa->ttl, soa_data.data(), soa_data.size());   // up to date: the SOA alone
                t.end();
                return t.messages;
            }
            if (!stream) {
                DnsPlan plan;
                plan.tc = true;   // RFC 1995 §2: over UDP only what fits; a whole answer over TCP
                std::vector<uint8_t> buf(2 + 1024);
                size_t n = dns_write_response(q, plan, qc.options, buf.data() + 2, 1024);
                buf[0] = uint8_t(n >> 8);
                buf[1] = uint8_t(n);
                out.push_back(vector<byte>(reinterpret_cast<const byte*>(buf.data()), reinterpret_cast<const byte*>(buf.data()) + n + 2));
                return out;
            }
            std::vector<const NsZoneMeta::Diff*> chain;
            {
                std::lock_guard g(v->meta->m);
                uint32_t at = serial;
                for (const auto& d : v->meta->journal) {
                    if (d.from == at) {
                        chain.push_back(&d);
                        at = d.to;
                    } else if (!chain.empty()) {
                        break;
                    }
                }
                if (chain.empty() || at != z.serial) {
                    chain.clear();
                }
                if (!chain.empty()) {
                    // RFC 1995 §4: the new SOA, then each diff (old SOA, removed, new SOA, added), the new SOA
                    t.add(apex_name, dns_type::soa, soa->ttl, soa_data.data(), soa_data.size());
                    for (const auto* d : chain) {
                        for (const auto& r : d->removed) {
                            t.add(r.owner, r.type, r.ttl, r.rdata.data(), r.rdata.size());
                        }
                        for (const auto& r : d->added) {
                            t.add(r.owner, r.type, r.ttl, r.rdata.data(), r.rdata.size());
                        }
                    }
                    t.add(apex_name, dns_type::soa, soa->ttl, soa_data.data(), soa_data.size());
                    t.end();
                    return t.messages;
                }
            }
        }
        if (!ns_write_full(t, z)) {
            return error(dns_rcode::server_failure);
        }
        t.end();
        return t.messages;
    }

    auto NsTransferReader::feed(const uint8_t* m, size_t n) -> State {
        DnsReader r(m, n);
        DnsHeader h;
        if (!r.header(h) || !(h.flags & DnsFlagResponse) || h.id != id) {
            return fail("a message that is not the transfer's");
        }
        if (h.rcode() != 0) {
            return fail("the primary answered rcode " + std::to_string(h.rcode()));
        }
        if (first_message && h.questions != 1) {
            return fail("the first message has no question");
        }
        for (size_t i = 0; i < h.questions; ++i) {
            DnsName qn;
            uint16_t t = 0, c = 0;
            if (!r.question(qn, t, c)) {
                return fail("a question that does not read");
            }
            dns_name_lower(qn);
            if (!(qn == origin)) {
                return fail("the transfer of another zone");
            }
        }
        first_message = false;
        DnsReader::Record rec;
        DnsBytes data;
        for (size_t i = 0; i < h.answers; ++i) {
            if (!r.record(rec)) {
                return fail("a record that does not read");
            }
            if (rec.klass != DnsClassIn) {
                return fail("a record of another class");
            }
            if (!dns_rdata_from_message(r, rec, data)) {
                return fail("a record's data that does not read");
            }
            DnsParsedRecord p;
            p.owner = rec.name;
            p.type = rec.type;
            p.ttl = rec.ttl;
            p.rdata = data;
            State s = record(std::move(p));
            if (s != State::more) {
                return s;
            }
        }
        if (h.answers == 0) {
            return fail("an empty message");
        }
        if (ixfr && seen == 1 && !ns_serial_after(serial, current_serial)) {
            up_to_date = true;   // the SOA alone: nothing newer (RFC 1995 §4)
            return State::done;
        }
        return State::more;
    }

    auto NsTransferReader::record(DnsParsedRecord p) -> State {
        if (++seen > max_records) {
            return fail("a transfer past " + std::to_string(max_records) + " records");   // AXFR's records and IXFR's differences alike
        }
        const bool is_soa = p.type == dns_type::soa;
        uint32_t s = is_soa && p.rdata.size() >= 20 ? dns_u32(p.rdata.data() + p.rdata.size() - 20) : 0;
        if (seen == 1) {
            if (!is_soa) {
                return fail("a transfer that does not start with the SOA");
            }
            DnsName lower = p.owner;
            dns_name_lower(lower);
            if (!(lower == origin)) {
                return fail("an SOA of another zone");
            }
            serial = s;
            records.push_back(std::move(p));
            return State::more;
        }
        if (seen == 2 && ixfr) {
            if (is_soa && s == serial && !ns_serial_after(serial, current_serial)) {
                up_to_date = true;   // only the SOA, again, of no newer serial: nothing new
                return State::done;
            }
            if (is_soa && s != serial) {
                // incremental: an old SOA starts the first diff, of the
                // secondary's own version (RFC 1995 §4)
                if (s != current_serial) {
                    return fail("an IXFR whose first difference is not from the secondary's serial");
                }
                diffs.emplace_back();
                diffs.back().first.push_back(std::move(p));
                phase = 0;
                return State::more;
            }
            full = true;   // the AXFR form
        }
        if (!ixfr || full) {
            full = true;
            if (is_soa) {
                if (s != serial) {
                    return fail("a second SOA of another serial");
                }
                return State::done;   // the closing SOA
            }
            DnsName lower = p.owner;
            dns_name_lower(lower);
            if (!dns_name_under(lower, origin)) {
                return fail("a record outside the zone");
            }
            records.push_back(std::move(p));
            return State::more;
        }
        // incremental
        if (is_soa) {
            if (phase == 0) {
                phase = 1;   // the new SOA of this diff: its additions follow
                diffs.back().second.push_back(std::move(p));
                return State::more;
            }
            if (s == serial) {
                // the closing SOA, or the next diff's old SOA of the last version
                const auto& last_new = diffs.back().second.front();
                if (dns_u32(last_new.rdata.data() + last_new.rdata.size() - 20) == serial) {
                    return State::done;
                }
            }
            diffs.emplace_back();
            diffs.back().first.push_back(std::move(p));
            phase = 0;
            return State::more;
        }
        if (diffs.empty()) {
            return fail("an IXFR record before its SOA");
        }
        (phase == 0 ? diffs.back().first : diffs.back().second).push_back(std::move(p));
        return State::more;
    }

    std::vector<DnsParsedRecord> ns_apply_diffs(std::vector<DnsParsedRecord> records,
                                                       std::vector<std::pair<std::vector<DnsParsedRecord>, std::vector<DnsParsedRecord>>>& diffs) {
        std::unordered_map<std::string, DnsParsedRecord, sgcl::detail::KeyedHash, std::equal_to<>> live;
        live.reserve(records.size());
        std::string soa_key;
        for (auto& r : records) {
            std::string k = dns_record_key(r);
            if (r.type == dns_type::soa) {
                soa_key = k;
            }
            live.insert_or_assign(std::move(k), std::move(r));
        }
        records.clear();
        records.shrink_to_fit();
        for (auto& [removed, added] : diffs) {
            for (const auto& x : removed) {
                live.erase(dns_record_key(x));
            }
            for (auto& x : added) {
                std::string k = dns_record_key(x);
                if (x.type == dns_type::soa) {
                    if (!soa_key.empty()) {
                        live.erase(soa_key);
                    }
                    soa_key = k;
                }
                live.insert_or_assign(std::move(k), std::move(x));
            }
        }
        std::vector<DnsParsedRecord> out;
        out.reserve(live.size());
        for (auto& [k, r] : live) {
            out.push_back(std::move(r));
        }
        return out;
    }

    expected<DnsServerSpec, io::error> ns_primary_spec(const dns::server& p) noexcept {
        dns::options o;
        o.servers.push_back(p);
        auto s = DnsAccess::settings(o);
        if (!s) {
            return unexpected(s.error());
        }
        return s->servers[0];
    }

    // A message of a signed exchange checked (RFC 8945 §5.4, §5.3.1): its TSIG the key's, its MAC over the
    // prior MAC (the request's for the first message; with only the timers after it for the later ones) and,
    // given `running`, the unsigned messages since the last signed one, its time within the fudge; the TSIG
    // then taken out (the size returned, the header's count one less) and its MAC the next prior
    // Why a message's check failed: its text, and whether it was the key's close() (DESIGN 1101): io::errc::closed
    // of the transfer then, never the primary's misbehaviour
    struct NsTsigFailure {
        // plain: one of the five literals of ns_tsig_check_message, at most 48 bytes; made on a failure path once per
        // check, it lives as long as the failure, which the transfer turns into its error at once
        std::string why;
        bool closed = false;
    };

    expected<size_t, NsTsigFailure> ns_tsig_check_message(const TsigKeyState& key, uint8_t* prior, size_t& prior_size, bool first, uint8_t* m,
                                                          size_t len, TsigRunningMac* running) {
        TsigRecord t;
        if (tsig_find(m, len, t) != TsigFind::found) {
            return unexpected(NsTsigFailure{std::string("a message of a signed exchange without its TSIG")});
        }
        DnsName name = t.key, alg = t.algorithm;
        dns_name_lower(name);
        dns_name_lower(alg);
        dns::tsig_algorithm a;
        const size_t hash = tsig_hash_size(key.algorithm);
        if (!(name == key.name) || !tsig_algorithm_of(alg, a) || a != key.algorithm || t.error != 0 || t.mac_size != hash) {
            return unexpected(NsTsigFailure{std::string("a message signed by another key, or a TSIG error")});
        }
        uint8_t mine[TsigMaxMac];
        TsigVariables v;
        v.time_signed = t.time_signed;
        v.fudge = t.fudge;
        v.error = t.error;
        v.other = t.other;
        v.other_size = t.other_size;
        if (running ? !running->finish(m, t.start, 1, t.original_id, v, mine) : !tsig_mac(key, prior, prior_size, true, m, t.start, 1, t.original_id, v, !first, mine)) {
            return unexpected(NsTsigFailure{std::string("the TSIG key is closed"), true});
        }
        const bool same = crypto::detail::equal_bytes(mine, t.mac, hash);
        crypto::detail::secure_zero(mine, sizeof mine);
        if (!same) {
            return unexpected(NsTsigFailure{std::string("a message whose TSIG does not verify")});
        }
        const int64_t now = int64_t(ns_wall_seconds());
        if (now > int64_t(t.time_signed) + t.fudge || now < int64_t(t.time_signed) - t.fudge) {
            return unexpected(NsTsigFailure{std::string("a message signed outside the fudge of this clock")});
        }
        sgcl::detail::copy_bytes(prior, t.mac, hash);
        prior_size = hash;
        const uint16_t ar = uint16_t(m[10] << 8 | m[11]);
        m[10] = uint8_t((ar - 1) >> 8);
        m[11] = uint8_t(ar - 1);
        return t.start;
    }

    // rules-lint: ok the program's configuration, held for the call it awaits
    async::task<expected<void, io::error>> ns_transfer_from(tracked_ptr<NsSecondary> sec, DnsServerSpec spec, tracked_ptr<NsTransferReader> reader, uint16_t qtype,
                                                                     async::stop_token stop) noexcept {
        auto fail = [&](const std::string& why) { return unexpected(net_error(errc::server_misbehaving, "zone transfer", string(std::string_view(why)))); };
        expected<net::connection, io::error> c = unexpected(net_error(errc::server_failure, "zone transfer", spec.host));
        if (spec.transport == DnsTransport::tls) {
            DnsSettings s;
            // rules-lint: ok the program's server name, held for the call it awaits
            std::string address(spec.host.as_string_view());
            if (address.find(':') != std::string::npos) {
                address = "[" + address + "]";
            }
            address += ':';
            address += std::to_string(spec.port);
            c = co_await tls::async_connect(string(std::string_view(address)), dot_config(s, spec, std::chrono::seconds(30), tls::session_cache(0)));
            if (c && !spec.pins.empty() && !dot_pinned(*c, s, spec)) {
                (void)c->close();
                co_return fail("the primary's key is not pinned");
            }
        } else if (spec.transport == DnsTransport::https) {
            co_return fail("a primary over HTTPS: zone transfers go over TCP or TLS");
        } else {
            c = co_await tcp::async_connect(spec.address.to_string(), stop);
        }
        if (!c) {
            co_return unexpected(c.error());
        }
        c->set_deadline(sgcl::clock::now() + std::chrono::minutes(10));
        reader->id = dns_random16();
        // rules-lint: ok fixed: 602 bytes
        std::vector<uint8_t> q(2 + 600);
        DnsWriter w(q.data() + 2, 600);
        DnsHeader h;
        h.id = reader->id;
        h.questions = 1;
        h.authorities = qtype == dns_type::ixfr ? 1 : 0;
        w.header(h);
        w.question(sec->origin, qtype, DnsClassIn, false);
        if (qtype == dns_type::ixfr) {
            // the SOA of the serial the secondary has (RFC 1995 §3): its serial is what the primary reads
            DnsBytes soa;
            dns_put_name(sec->origin, soa);
            dns_put_name(sec->origin, soa);
            dns_put32(soa, reader->current_serial);
            for (int k = 0; k < 4; ++k) {
                dns_put32(soa, 0);
            }
            w.record_begin(sec->origin, dns_type::soa, DnsClassIn, 0, false);
            w.bytes(soa.data(), soa.size());
            w.record_end();
        }
        size_t n = w.size();
        // signed (RFC 8945): the request's TSIG appended, its MAC the first answer's prefix
        uint8_t prior[TsigMaxMac];
        size_t prior_size = 0;
        if (sec->key) {
            TsigVariables v;
            v.time_signed = uint64_t(ns_wall_seconds());
            if (!tsig_sign(q.data() + 2, n, 600, *sec->key, reader->id, v, nullptr, 0, false, prior)) {
                (void)c->close();
                co_return sec->key->closed() ? unexpected(closed_error("zone transfer", string("the TSIG key is closed"))) : fail("no room for the TSIG");
            }
            prior_size = tsig_hash_size(sec->key->algorithm);
        }
        q[0] = uint8_t(n >> 8);
        q[1] = uint8_t(n);
        auto wr = co_await net::detail::async_lent_write(*c, span<const byte>(reinterpret_cast<const byte*>(q.data()), n + 2));
        if (!wr) {
            (void)c->close();
            co_return unexpected(wr.error());
        }
        tracked_ptr<array<byte, 2>> head = make_tracked<array<byte, 2>>();
        bool first_message = true;
        // RFC 8945 §5.3.1: up to 99 messages without a TSIG between signed ones, the first and the last signed;
        // the unsigned ones go into the next signed one's MAC as they come
        // rules-lint: ok fixed: 8 bytes
        std::unique_ptr<TsigRunningMac> running;
        size_t unsigned_messages = 0;
        for (;;) {
            auto r = co_await c->async_read_full(slice<byte>(head, head->data(), 2));
            if (!r || *r != 2) {
                (void)c->close();
                co_return r ? fail("the primary closed before the transfer's end") : unexpected(r.error());
            }
            size_t len = size_t((*head)[0]) << 8 | size_t((*head)[1]);
            vector<byte> msg(len);
            auto rr = co_await c->async_read_full(msg.as_slice());
            if (!rr || *rr != len) {
                (void)c->close();
                co_return rr ? fail("a message cut short") : unexpected(rr.error());
            }
            size_t body = len;
            bool signed_message = true;
            if (sec->key) {
                TsigRecord t;
                const TsigFind found = tsig_find(reinterpret_cast<const uint8_t*>(msg.data()), len, t);
                if (found == TsigFind::none && !first_message) {
                    if (++unsigned_messages > TsigMaxUnsigned) {
                        (void)c->close();
                        co_return fail("more than " + std::to_string(TsigMaxUnsigned) + " messages of a signed transfer without a TSIG");
                    }
                    if (!running) {
                        running = std::make_unique<TsigRunningMac>(*sec->key, prior, prior_size);
                    }
                    running->message(reinterpret_cast<const uint8_t*>(msg.data()), len);
                    signed_message = false;
                } else {
                    auto checked = ns_tsig_check_message(*sec->key, prior, prior_size, first_message, reinterpret_cast<uint8_t*>(msg.data()), len, running.get());
                    if (!checked) {
                        (void)c->close();
                        co_return checked.error().closed ? unexpected(closed_error("zone transfer", string("the TSIG key is closed"))) : fail(checked.error().why);
                    }
                    running.reset();
                    unsigned_messages = 0;
                    first_message = false;
                    body = *checked;
                }
            }
            auto s = reader->feed(reinterpret_cast<const uint8_t*>(msg.data()), body);
            if (s == NsTransferReader::State::failed) {
                (void)c->close();
                co_return fail(reader->error);
            }
            if (s == NsTransferReader::State::done) {
                if (!signed_message) {
                    (void)c->close();
                    co_return fail("the last message of a signed transfer without its TSIG");
                }
                break;
            }
        }
        (void)c->close();
        co_return expected<void, io::error>();
    }

    // rules-lint: ok the program's configuration, held for the call it awaits
    async::task<expected<uint32_t, io::error>> ns_primary_serial(DnsServerSpec spec, DnsName origin, tracked_ptr<NsState> st, tracked_ptr<TsigKeyState> key) noexcept {
        if (key) {
            // signed: the SOA asked over a stream, the request signed, the answer verified (RFC 8945)
            auto fail = [&](const std::string& why) { return unexpected(net_error(errc::server_misbehaving, "zone transfer", string(std::string_view(why)))); };
            auto c = co_await tcp::async_connect(spec.address.to_string(), st->stop.token());
            if (!c) {
                co_return unexpected(c.error());
            }
            c->set_deadline(sgcl::clock::now() + std::chrono::seconds(10));
            const uint16_t id = dns_random16();
            // rules-lint: ok fixed: 602 bytes
            std::vector<uint8_t> q(2 + 600);
            size_t n = dns_write_query(q.data() + 2, 600, id, origin, dns_type::soa, false, 0, false, false, false);
            uint8_t prior[TsigMaxMac];
            size_t prior_size = 0;
            TsigVariables v;
            v.time_signed = uint64_t(ns_wall_seconds());
            if (!n || !tsig_sign(q.data() + 2, n, 600, *key, id, v, nullptr, 0, false, prior)) {
                (void)c->close();
                co_return n && key->closed() ? unexpected(closed_error("zone transfer", string("the TSIG key is closed"))) : fail("no room for the TSIG");
            }
            prior_size = tsig_hash_size(key->algorithm);
            q[0] = uint8_t(n >> 8);
            q[1] = uint8_t(n);
            auto wr = co_await net::detail::async_lent_write(*c, span<const byte>(reinterpret_cast<const byte*>(q.data()), n + 2));
            tracked_ptr<array<byte, 2>> head = make_tracked<array<byte, 2>>();
            auto r = wr ? co_await c->async_read_full(slice<byte>(head, head->data(), 2)) : expected<size_t, io::error>(unexpected(wr.error()));
            if (!r || *r != 2) {
                (void)c->close();
                co_return r ? fail("the primary closed before its answer") : unexpected(r.error());
            }
            const size_t len = size_t((*head)[0]) << 8 | size_t((*head)[1]);
            vector<byte> msg(len);
            auto rr = co_await c->async_read_full(msg.as_slice());
            (void)c->close();
            if (!rr || *rr != len) {
                co_return rr ? fail("an answer cut short") : unexpected(rr.error());
            }
            auto body = ns_tsig_check_message(*key, prior, prior_size, true, reinterpret_cast<uint8_t*>(msg.data()), len, nullptr);
            if (!body) {
                co_return body.error().closed ? unexpected(closed_error("zone transfer", string("the TSIG key is closed"))) : fail(body.error().why);
            }
            DnsReader rd(reinterpret_cast<const uint8_t*>(msg.data()), *body);
            DnsHeader h;
            DnsName qn;
            uint16_t qt = 0, qc = 0;
            if (rd.header(h) && h.id == id && rd.question(qn, qt, qc)) {
                DnsReader::Record rec;
                for (size_t i = 0; i < h.answers && rd.record(rec); ++i) {
                    if (rec.type == dns_type::soa) {
                        DnsSoa soa;
                        if (dns_read_soa(rd, rec, soa)) {
                            co_return soa.serial;
                        }
                    }
                }
            }
            co_return fail("no SOA in the primary's signed answer");
        }
        DnsSettings s;
        s.servers.push_back(spec);
        s.keep = true;
        s.conf = resolv_conf_cache().get();
        s.timeout = std::chrono::seconds(5);
        s.attempts = 1;
        tracked_ptr<DnsContext> ctx = make_tracked<DnsContext>(std::move(s), st->stop.token());
        const NsExchangeHold hold(*st, ctx);   // close() cancels it at once
        DnsAnswer a = co_await dns_exchange(ctx, 0, origin, dns_type::soa, sgcl::clock::now() + std::chrono::seconds(5));
        if (a.status != DnsStatus::ok || ctx->kept.empty()) {
            co_return unexpected(dns_error(a, dns_name_string(origin)));
        }
        DnsReader r(reinterpret_cast<const uint8_t*>(ctx->kept.data()), ctx->kept.size());
        DnsHeader h;
        DnsName n;
        uint16_t t = 0, c = 0;
        if (r.header(h) && r.question(n, t, c)) {
            DnsReader::Record rec;
            for (size_t i = 0; i < h.answers && r.record(rec); ++i) {
                if (rec.type == dns_type::soa) {
                    DnsSoa soa;
                    if (dns_read_soa(r, rec, soa)) {
                        co_return soa.serial;
                    }
                }
            }
        }
        co_return unexpected(net_error(errc::server_misbehaving, "zone transfer", dns_name_string(origin)));
    }

    async::task<expected<void, io::error>> ns_secondary_refresh(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsSecondary> sec, bool check_first) noexcept {
        expected<void, io::error> last = unexpected(net_error(errc::server_failure, "zone transfer", dns_name_string(sec->origin)));
        tracked_ptr<NsZoneSet> zones = st->zones.load();
        dns::zone current;
        if (int64_t k = zones->find(sec->lower); k >= 0) {
            for (const auto& view : zones->origins[size_t(k)].views) {
                if (view.meta == sec->meta) {
                    current = view.zone;
                }
            }
        }
        for (const auto& p : sec->primaries) {
            auto spec = ns_primary_spec(p);   // its pins too: a pinned XoT primary is checked (r2-g9 review 8)
            if (!spec) {
                last = unexpected(spec.error());
                continue;
            }
            if (current && check_first) {
                auto serial = co_await ns_primary_serial(*spec, sec->origin, st, sec->key);
                if (!serial) {
                    last = unexpected(serial.error());
                    continue;
                }
                if (!ns_serial_after(*serial, current.serial())) {
                    sec->last_ok = sgcl::clock::now();
                    co_return expected<void, io::error>();   // up to date
                }
            }
            tracked_ptr<NsTransferReader> reader = make_tracked<NsTransferReader>();
            reader->origin = sec->lower;
            reader->ixfr = (bool)current;
            reader->current_serial = current ? current.serial() : 0;
            auto r = co_await ns_transfer_from(sec, *spec, reader, current ? dns_type::ixfr : dns_type::axfr, st->stop.token());
            if (!r) {
                reader->release();   // what a broken transfer read, given back now
                last = r;
                continue;
            }
            if (reader->up_to_date) {
                reader->release();
                sec->last_ok = sgcl::clock::now();
                co_return expected<void, io::error>();
            }
            // rules-lint: ok the zone the primary sent, moved into dns_build_zone (a call that never suspends) before the next suspension of its scope; empty from then on, across the zone file's write
            std::vector<DnsParsedRecord> records;
            if (reader->full) {
                records = std::move(reader->records);
            } else {
                records = ns_apply_diffs(dns_zone_records(*ZoneAccess::data(current)), reader->diffs);
            }
            reader->release();
            tracked_ptr<ZoneData> z = make_tracked<ZoneData>();
            // rules-lint: ok short: a reason
            std::string why;
            if (!dns_build_zone(sec->origin, std::move(records), *z, why, true)) {
                cfg->report(string("secondary ") + dns_name_string(sec->origin) + ": the transfer is no zone: " + string(std::string_view(why)));
                last = unexpected(zone_error("zone transfer", why));
                continue;
            }
            dns::zone next = ZoneAccess::make(z);
            {
                std::lock_guard g(st->m);
                ns_publish_view(*st, sec->lower, sec->clients, sec->everyone, next, sec->meta);
            }
            sec->has_data = true;
            sec->last_ok = sgcl::clock::now();
            ns_notify_all(st, sec->meta, next);
            if (sec->catalog) {
                ns_catalog_apply(st, cfg, sec, next);
            }
            if (!sec->file.empty()) {
                auto w = co_await io::async_write_file(sec->file, next.to_string(), io::write_options{.atomic = true});
                if (!w) {
                    cfg->report(string("secondary ") + dns_name_string(sec->origin) + ": " + w.error().message());
                }
            }
            co_return expected<void, io::error>();
        }
        co_return last;
    }

    async::task<> ns_secondary_loop(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsSecondary> sec, bool ok) noexcept {
        for (;;) {
            if (sec->stopped.load() || st->closed.load()) {
                co_return;
            }
            uint32_t refresh = 3600, retry = 600, expire = 604800;
            tracked_ptr<NsZoneSet> zones = st->zones.load();
            int64_t k = zones->find(sec->lower);
            if (k >= 0) {
                for (const auto& view : zones->origins[size_t(k)].views) {
                    if (view.meta == sec->meta && view.zone) {
                        const ZoneData& z = *ZoneAccess::data(view.zone);
                        const DnsRdata d = z.rdata_of(*z.soa())[0];
                        refresh = dns_u32(d.data() + d.size() - 16);
                        retry = dns_u32(d.data() + d.size() - 12);
                        expire = dns_u32(d.data() + d.size() - 8);
                    }
                }
            }
            duration wait = std::chrono::seconds(ok ? refresh : retry);
            if (wait < duration(std::chrono::seconds(1))) {
                wait = std::chrono::seconds(1);
            }
            bool stopped = false;
            async::stop_token token = st->stop.token();
            co_await async::select(sec->poke.on_receive([](optional<bool>) {}), async::timeout(sgcl::clock::now() + wait, [] {}),
                                   token.on_stop([&] { stopped = true; }));
            if (stopped || sec->stopped.load()) {
                co_return;
            }
            auto r = co_await ns_secondary_refresh(st, cfg, sec, true);
            ok = (bool)r;
            if (!ok) {
                cfg->report(string("secondary ") + dns_name_string(sec->origin) + ": " + r.error().message());
                if (sec->has_data && sgcl::clock::now() - sec->last_ok > std::chrono::seconds(expire)) {
                    std::lock_guard g(st->m);
                    ns_publish_view(*st, sec->lower, sec->clients, sec->everyone, dns::zone(), sec->meta);   // expired: SERVFAIL
                    sec->has_data = false;
                }
            }
        }
    }

    async::task<> ns_notify_one(tracked_ptr<NsState> st, tracked_ptr<NsZoneMeta> meta, uint64_t round, dns::zone z, string target) noexcept {
        auto spec = dns_server_spec(target);
        if (!spec || !spec->address.is_valid()) {
            co_return;
        }
        // what the NOTIFY sends, copied out of the version before the first
        // co_await: the apex's name, the SOA's TTL and data (RULES 3.5)
        DnsName apex_name;
        uint32_t soa_ttl = 0;
        // rules-lint: ok the server's own SOA record
        DnsBytes soa_bytes;
        {
            const ZoneData& data = *ZoneAccess::data(z);
            const DnsNode& apex = data.nodes[data.apex];
            const DnsRrset* soa = data.find(apex, dns_type::soa);
            const DnsRdata d = data.rdata_of(*soa)[0];
            apex_name = data.name(apex);
            soa_ttl = soa->ttl;
            soa_bytes.assign(d.data(), d.data() + d.size());
        }
        duration wait = std::chrono::seconds(2);
        for (int attempt = 0; attempt < 5; ++attempt) {
            {
                std::lock_guard g(meta->m);
                if (meta->notify_round != round) {
                    co_return;
                }
            }
            if (st->closed.load()) {
                co_return;
            }
            auto u = connect_udp_to(spec->address, string());
            if (u) {
                uint16_t id = dns_random16();
                // rules-lint: ok fixed: 1024 bytes
                std::vector<uint8_t> buf(1024);
                DnsWriter w(buf.data(), buf.size());
                DnsHeader h;
                h.id = id;
                h.flags = uint16_t(4 << 11 | DnsFlagAuthoritative);
                h.questions = 1;
                h.answers = 1;
                w.header(h);
                w.question(apex_name, dns_type::soa, DnsClassIn, false);
                w.record_begin(apex_name, dns_type::soa, DnsClassIn, soa_ttl, true);
                dns_write_rdata(w, dns_type::soa, soa_bytes.data(), soa_bytes.size());
                w.record_end();
                (void)co_await net::detail::async_lent_send(*u, span<const byte>(reinterpret_cast<const byte*>(buf.data()), w.size()));
                u->set_read_deadline(sgcl::clock::now() + wait);
                tracked_ptr<array<byte, 512>> in = make_tracked<array<byte, 512>>();
                for (;;) {
                    auto d = co_await u->async_receive_from(slice<byte>(in, in->data(), in->size()));
                    if (!d) {
                        break;
                    }
                    DnsReader r(reinterpret_cast<const uint8_t*>(in->data()), d->size);
                    DnsHeader rh;
                    if (r.header(rh) && (rh.flags & DnsFlagResponse) && rh.id == id && rh.opcode() == 4) {
                        (void)u->close();
                        co_return;   // answered
                    }
                }
                (void)u->close();
            } else {
                co_await async::sleep(wait);
            }
            wait = wait * 2;
        }
    }

    void ns_notify_all(const tracked_ptr<NsState>& st, const tracked_ptr<NsZoneMeta>& meta, const dns::zone& z) {
        vector<dns::server> targets;
        uint64_t round;
        {
            std::lock_guard g(meta->m);
            targets = meta->notify;
            round = ++meta->notify_round;
        }
        // Every target's NOTIFY started, then the first error rethrown
        // (DESIGN 1119, 1130): a start that cannot start the workers has
        // queued its task, and the targets after it are told here or by nobody
        async::detail::WakeWalk walk;
        for (const auto& t : targets) {
            walk([&] { async::go(ns_notify_one(st, meta, round, z, t.address)); });
        }
        walk.rethrow();
    }

    size_t ns_notify_in(NsQueryContext& qc, DnsRequest& q, uint8_t* out, size_t cap) {
        NsState& st = *qc.st;
        if (!q.has_question || q.qtype != dns_type::soa) {
            return dns_write_error(q, dns_rcode::format_error, qc.options, out, cap);
        }
        tracked_ptr<NsZoneSet> zones = st.zones.load(std::memory_order_acquire);
        int64_t k = zones->find(q.lower);
        if (k < 0) {
            return dns_write_error(q, dns_rcode::not_auth, qc.options, out, cap);
        }
        for (const auto& v : zones->origins[size_t(k)].views) {
            tracked_ptr<NsSecondary> sec;
            {
                std::lock_guard g(v.meta->m);
                sec = v.meta->secondary;
            }
            if (!sec) {
                continue;
            }
            bool from_primary = false;
            for (const auto& p : sec->primaries) {
                auto spec = dns_server_spec(p.address);
                if (spec && spec->address.is_valid() && spec->address.address().unmap() == q.client.address().unmap()) {
                    from_primary = true;
                }
                if (spec && spec->transport == DnsTransport::tls) {
                    auto host = ip_address::parse(spec->host);
                    from_primary = from_primary || (host && host->unmap() == q.client.address().unmap());
                }
            }
            if (!from_primary) {
                st.counters.refused.add();
                return dns_write_error(q, dns_rcode::refused, qc.options, out, cap, dns_ede::prohibited, "NOTIFY from an address that is no primary of the zone");
            }
            if (sec->key) {
                // the primary's NOTIFY signed by the zone's key (RFC 8945), its answer signed back
                TsigRecord t;
                tracked_ptr<TsigKeyState> key;
                vector<tracked_ptr<TsigKeyState>> one;
                one.push_back(sec->key);
                if (tsig_server_check(q.message, q.size, one, vector<tracked_ptr<TsigKeyState>>(), int64_t(ns_wall_seconds()), t, key) != TsigServerCheck::ok) {
                    st.counters.refused.add();
                    return dns_write_error(q, dns_rcode::not_auth, qc.options, out, cap, dns_ede::prohibited, "NOTIFY without the zone's TSIG");
                }
                qc.tsig_key = key;
                sgcl::detail::copy_bytes(qc.tsig_mac, t.mac, t.mac_size);
                qc.tsig_mac_size = uint8_t(t.mac_size);
                qc.tsig_id = t.original_id;
            }
            sec->poke.try_send(true);
        }
        DnsPlan plan;
        plan.aa = true;
        size_t size = dns_write_response(q, plan, qc.options, out, cap);
        ns_tsig_answer(qc, q, out, cap, size);
        return size;
    }

    void ns_publish_view(NsState& st, const DnsName& lower, const net::ip_set& clients, bool everyone, const dns::zone& z, const tracked_ptr<NsZoneMeta>& meta) {
        tracked_ptr<NsZoneSet> old = st.zones.load();
        tracked_ptr<NsZoneSet> next = make_tracked<NsZoneSet>();
        next->origins = old->origins;
        int64_t k = old->find(lower);
        if (k < 0) {
            NsOrigin o;
            o.origin = lower;
            next->origins.push_back(std::move(o));
            k = int64_t(next->origins.size() - 1);
        }
        NsOrigin& o = next->origins[size_t(k)];
        vector<NsView> views = o.views;   // the origin's views copied: the old set stays as it was
        bool replaced = false;
        for (auto& v : views) {
            if (v.meta == meta || (v.everyone == everyone && (everyone || v.clients == clients))) {
                if (v.zone && z && v.meta == meta) {
                    ns_journal_add(*meta, *ZoneAccess::data(v.zone), *ZoneAccess::data(z));
                }
                v.zone = z;
                v.clients = clients;
                v.everyone = everyone;
                v.meta = meta;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            NsView v;
            v.zone = z;
            v.clients = clients;
            v.everyone = everyone;
            v.meta = meta;
            views.push_back(std::move(v));
        }
        o.views = std::move(views);
        next->index();
        st.zones.store(next);
    }

    void ns_stop_secondaries(NsState& st) {
        tracked_ptr<NsZoneSet> zones = st.zones.load();
        // Every secondary stopped and poked, then the first error rethrown
        // (DESIGN 1119, 1130): a wake that cannot start the workers has
        // queued its task, and the secondaries after it are poked here or
        // wait for their next refresh
        async::detail::WakeWalk walk;
        for (const auto& o : zones->origins) {
            for (const auto& v : o.views) {
                std::lock_guard g(v.meta->m);
                if (v.meta->secondary) {
                    v.meta->secondary->stopped.store(true);
                    walk([&v] { v.meta->secondary->poke.try_send(true); });
                }
            }
        }
        walk.rethrow();
    }

    bool ns_erase_origin(NsState& st, const DnsName& lower) {
        std::lock_guard g(st.m);
        tracked_ptr<NsZoneSet> old = st.zones.load();
        int64_t k = old->find(lower);
        if (k < 0) {
            return false;
        }
        // every view's secondary stopped and poked and the origin erased,
        // then the first error rethrown (DESIGN 1119, 1130)
        async::detail::WakeWalk walk;
        for (const auto& v : old->origins[size_t(k)].views) {
            std::lock_guard mg(v.meta->m);
            if (v.meta->secondary) {
                v.meta->secondary->stopped.store(true);
                walk([&v] { v.meta->secondary->poke.try_send(true); });
            }
        }
        tracked_ptr<NsZoneSet> next = make_tracked<NsZoneSet>();
        for (size_t i = 0; i < old->origins.size(); ++i) {
            if (int64_t(i) != k) {
                next->origins.push_back(old->origins[i]);
            }
        }
        next->index();
        st.zones.store(next);
        walk.rethrow();
        return true;
    }

    tracked_ptr<NsSecondary> ns_make_secondary(const DnsName& origin, const vector<dns::server>& primaries, const string& file, const net::ip_set& clients,
                                               const vector<dns::server>& notify, bool catalog) {
        tracked_ptr<NsSecondary> sec = make_tracked<NsSecondary>();
        sec->origin = origin;
        sec->lower = origin;
        dns_name_lower(sec->lower);
        sec->primaries = primaries;
        sec->file = file;
        sec->clients = clients;
        sec->everyone = clients.networks().empty();
        sec->catalog = catalog;
        tracked_ptr<NsZoneMeta> meta = make_tracked<NsZoneMeta>();
        meta->notify = notify;
        meta->secondary = sec;
        sec->meta = meta;
        return sec;
    }

    void ns_publish_secondaries(NsState& st, const vector<tracked_ptr<NsSecondary>>& secs) {
        tracked_ptr<NsZoneSet> old = st.zones.load();
        tracked_ptr<NsZoneSet> next = make_tracked<NsZoneSet>();
        next->origins = old->origins;
        std::unordered_map<std::string, size_t, sgcl::detail::KeyedHash, std::equal_to<>> fresh;   // the origins this batch added
        for (const auto& sec : secs) {
            int64_t k = old->find(sec->lower);
            const std::string key(reinterpret_cast<const char*>(sec->lower.bytes), sec->lower.size);
            if (k < 0) {
                if (auto it = fresh.find(key); it != fresh.end()) {
                    k = int64_t(it->second);
                }
            }
            if (k < 0) {
                NsOrigin o;
                o.origin = sec->lower;
                next->origins.push_back(std::move(o));
                k = int64_t(next->origins.size() - 1);
                fresh.emplace(key, size_t(k));
            }
            NsOrigin& o = next->origins[size_t(k)];
            bool replaced = false;
            for (auto& v : o.views) {
                if (v.everyone == sec->everyone && (sec->everyone || v.clients == sec->clients)) {
                    {
                        std::lock_guard mg(v.meta->m);
                        if (v.meta->secondary) {
                            v.meta->secondary->stopped.store(true);   // a secondary of the view replaced
                            v.meta->secondary->poke.try_send(true);
                        }
                    }
                    v.zone = dns::zone();
                    v.meta = sec->meta;
                    replaced = true;
                    break;
                }
            }
            if (!replaced) {
                NsView v;
                v.clients = sec->clients;
                v.everyone = sec->everyone;
                v.meta = sec->meta;
                o.views.push_back(std::move(v));
            }
        }
        next->index();
        st.zones.store(next);
    }

    void ns_erase_origins(NsState& st, const std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>>& lower) {
        std::lock_guard g(st.m);
        tracked_ptr<NsZoneSet> old = st.zones.load();
        tracked_ptr<NsZoneSet> next = make_tracked<NsZoneSet>();
        for (const auto& o : old->origins) {
            if (!lower.count(std::string(reinterpret_cast<const char*>(o.origin.bytes), o.origin.size))) {
                next->origins.push_back(o);
                continue;
            }
            for (const auto& v : o.views) {
                std::lock_guard mg(v.meta->m);
                if (v.meta->secondary) {
                    v.meta->secondary->stopped.store(true);
                    v.meta->secondary->poke.try_send(true);
                }
            }
        }
        next->index();
        st.zones.store(next);
    }

    async::task<expected<void, io::error>> ns_put_secondary(tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, string origin, vector<dns::server> primaries, string file,
                                                                   // rules-lint: ok the program's configuration, held for the call it awaits
                                                                   net::ip_set clients, vector<dns::server> notify, bool catalog, tracked_ptr<TsigKeyState> key) noexcept {
        DnsName o;
        if (!dns_name_from_text(origin.as_string_view(), o)) {
            co_return unexpected(net_error(errc::invalid_address, "put_secondary", origin));
        }
        if (primaries.empty()) {
            co_return unexpected(net_error(errc::invalid_address, "put_secondary", string("no primary")));
        }
        for (const auto& p : primaries) {
            if (auto spec = ns_primary_spec(p); !spec) {
                co_return unexpected(spec.error());   // an address or a pin that does not read
            }
        }
        tracked_ptr<NsSecondary> sec = ns_make_secondary(o, primaries, file, clients, notify, catalog);
        sec->key = key;
        tracked_ptr<NsZoneMeta> meta = sec->meta;
        dns::zone initial;
        if (!file.empty()) {
            auto z = co_await dns::zone::async_load(file, origin);
            if (z) {
                initial = *z;   // a missing or bad file: the first transfer makes it
            }
        }
        {
            std::lock_guard g(st->m);
            tracked_ptr<NsZoneSet> zones = st->zones.load();
            if (int64_t k = zones->find(sec->lower); k >= 0) {
                for (const auto& v : zones->origins[size_t(k)].views) {
                    if (v.everyone == sec->everyone && (sec->everyone || v.clients == clients)) {
                        std::lock_guard mg(v.meta->m);
                        if (v.meta->secondary) {
                            v.meta->secondary->stopped.store(true);
                            v.meta->secondary->poke.try_send(true);
                        }
                    }
                }
            }
            ns_publish_view(*st, sec->lower, clients, sec->everyone, initial, meta);
        }
        sec->has_data = (bool)initial;
        if (initial) {
            sec->last_ok = sgcl::clock::now();
            if (catalog) {
                ns_catalog_apply(st, cfg, sec, initial);
            }
        }
        auto r = co_await ns_secondary_refresh(st, cfg, sec, (bool)initial);
        async::go(ns_secondary_loop(st, cfg, sec, (bool)r));
        co_return r;
    }

    void ns_catalog_apply(const tracked_ptr<NsState>& st, const tracked_ptr<NsSettings>& cfg, const tracked_ptr<NsSecondary>& sec, const dns::zone& z) {
        const ZoneData& data = *ZoneAccess::data(z);
        DnsName version, version_label, zones_label, zones_name;
        dns_name_from_text("version", version_label);
        dns_name_join(version_label, data.origin, version);
        dns_name_from_text("zones", zones_label);
        dns_name_join(zones_label, data.origin, zones_name);
        bool v2 = false;
        if (int64_t k = data.lookup(version); k >= 0) {
            if (const DnsRrset* txt = data.find(data.nodes[size_t(k)], dns_type::txt)) {
                for (const DnsRdata d : data.rdata_of(*txt)) {
                    v2 = v2 || (d.size() == 2 && d.data()[0] == 1 && d.data()[1] == '2');
                }
            }
        }
        if (!v2) {
            cfg->report(string("catalog ") + dns_name_string(data.origin) + ": no version \"2\" (RFC 9432 §4.2.1): left alone");
            return;
        }
        // the members, deduplicated and compared with the ones made before
        // through keyed hash sets of their lowercased names: one pass each
        auto key_of = [](const DnsName& n) { return std::string(reinterpret_cast<const char*>(n.bytes), n.size); };
        std::vector<DnsName> members;
        std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> now;
        for (const auto& n : data.nodes) {
            const DnsName name = data.name(n);
            if (name.labels() != zones_name.labels() + 1 || !dns_name_under(name, zones_name)) {
                continue;
            }
            if (const DnsRrset* ptr = data.find(n, dns_type::ptr)) {
                if (ptr->count != 1) {
                    continue;   // §4.3.1: a member's PTR RRset holds one record
                }
                DnsName m;
                const DnsRdata pd = data.rdata_of(*ptr)[0];
                size_t len = dns_wire_name_size(pd.data(), pd.size());
                if (len == 0) {
                    continue;
                }
                dns_wire_name_read(pd.data(), len, m);
                dns_name_lower(m);
                if (now.insert(key_of(m)).second) {
                    members.push_back(m);
                }
            }
        }
        std::vector<DnsName> added;
        std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> removed;
        {
            std::lock_guard g(sec->meta->m);
            std::unordered_set<std::string, sgcl::detail::KeyedHash, std::equal_to<>> before;
            before.reserve(sec->members.size());
            for (const auto& m : sec->members) {
                before.insert(key_of(m));
                if (!now.count(key_of(m))) {
                    removed.insert(key_of(m));
                }
            }
            for (const auto& m : members) {
                if (!before.count(key_of(m))) {
                    added.push_back(m);
                }
            }
            sec->members = std::move(members);
        }
        // the removed members out and the added ones in, each in one new set
        // of the server's zones (one copy and one index for the batch)
        if (!removed.empty()) {
            ns_erase_origins(*st, removed);
        }
        if (added.empty()) {
            return;
        }
        vector<tracked_ptr<NsSecondary>> made;
        for (const auto& m : added) {
            made.push_back(ns_make_secondary(m, sec->primaries, string(), sec->clients, vector<dns::server>(), false));
            made.back()->key = sec->key;   // a catalog's members transferred with its key
        }
        {
            std::lock_guard g(st->m);
            ns_publish_secondaries(*st, made);
        }
        for (const auto& member : made) {
            async::go([](tracked_ptr<NsState> st, tracked_ptr<NsSettings> cfg, tracked_ptr<NsSecondary> member) -> async::task<> {
                auto r = co_await ns_secondary_refresh(st, cfg, member, false);
                if (!r) {
                    cfg->report(string("catalog member ") + dns_name_string(member->origin) + ": " + r.error().message());
                }
                co_await ns_secondary_loop(st, cfg, member, (bool)r);
            }(st, cfg, member));
        }
    }
}
