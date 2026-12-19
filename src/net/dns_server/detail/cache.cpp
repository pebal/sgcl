//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/dns_server/detail/cache.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/dns_server/detail/answer.h>
#include <src/net/dns_server/detail/cache.h>
#include <src/net/dns_server/detail/rdata.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::detail {
    size_t ns_cache_weight(const string& key, const tracked_ptr<NsCacheEntry>& e) noexcept {
        size_t w = key.size() + 64;   // the key and the map's node
        if (e) {
            w += sizeof(NsCacheEntry) + e->message.size() + e->ttl_at.size() * sizeof(uint16_t) + e->ttls.size() * sizeof(uint32_t) + e->ede_text.size();
        }
        return w;
    }

    string ns_cache_key(const DnsName& lower, uint16_t type, bool dnssec_ok, bool checking_disabled, uint8_t tag) {
        char buf[DnsMaxName + 4];
        copy_bytes(buf, lower.bytes, lower.size);
        buf[lower.size] = char(type >> 8);
        buf[lower.size + 1] = char(type);
        buf[lower.size + 2] = char((dnssec_ok ? 1 : 0) | (checking_disabled ? 2 : 0));
        buf[lower.size + 3] = char(tag);
        return string(std::string_view(buf, size_t(lower.size) + 4));
    }

    tracked_ptr<NsCacheEntry> ns_cache_entry(const uint8_t* m, size_t n, time_point now, const NsCacheLimits& lim) {
        DnsReader r(m, n);
        DnsHeader h;
        DnsName qname;
        uint16_t qtype = 0, qclass = 0;
        if (!r.header(h) || h.questions != 1 || !r.question(qname, qtype, qclass)) {
            return nullptr;
        }
        int rcode = h.rcode();
        tracked_ptr<NsCacheEntry> e = make_tracked<NsCacheEntry>();
        e->message = vector<byte>(n + 512);   // a rewritten message is at most a little longer (names compressed afresh)
        uint8_t* out = reinterpret_cast<uint8_t*>(e->message.data());
        DnsWriter w(out, e->message.size());
        DnsHeader oh;
        oh.flags = uint16_t(h.flags & ~0x8000u & ~0x7800u);   // QR and the opcode set when served
        oh.questions = 1;
        w.header(oh);
        w.question(qname, qtype, qclass, false);
        uint32_t least = 0xFFFFFFFFu;
        bool soa_seen = false;
        uint32_t negative = 0xFFFFFFFFu;
        DnsReader::Record rec;
        DnsBytes data;
        const size_t total = size_t(h.answers) + h.authorities + h.additionals;
        for (size_t i = 0; i < total; ++i) {
            if (!r.record(rec)) {
                return nullptr;
            }
            if (rec.type == dns_type::opt || rec.type == dns_type::tsig) {
                continue;
            }
            if (!dns_rdata_from_message(r, rec, data)) {
                return nullptr;
            }
            uint32_t ttl = rec.ttl & 0x80000000u ? 0 : rec.ttl;   // RFC 2181 §8
            if (ttl < lim.min_ttl) {
                ttl = lim.min_ttl;
            }
            if (ttl > lim.max_ttl) {
                ttl = lim.max_ttl;
            }
            const bool additional = i >= size_t(h.answers) + h.authorities;
            if (!additional) {
                if (ttl < least) {
                    least = ttl;
                }
                if (i >= h.answers && rec.type == dns_type::soa && data.size() >= 20) {
                    soa_seen = true;
                    uint32_t minimum = dns_u32(data.data() + data.size() - 4);
                    uint32_t neg = ttl < minimum ? ttl : minimum;
                    if (neg < negative) {
                        negative = neg;
                    }
                }
            }
            if (!w.record_begin(rec.name, rec.type, rec.klass, ttl, true)) {
                return nullptr;
            }
            e->ttl_at.push_back(uint16_t(w.size() - 6));
            e->ttls.push_back(ttl);
            if (!dns_write_rdata(w, rec.type, data.data(), data.size()) || !w.record_end()) {
                return nullptr;
            }
            if (i < h.answers) {
                ++e->answers;
            } else if (!additional) {
                ++e->authorities;
            } else {
                ++e->additionals;
            }
        }
        if (!w.ok() || w.size() > 65535) {
            return nullptr;
        }
        oh.answers = e->answers;
        oh.authorities = e->authorities;
        oh.additionals = e->additionals;
        w.set_header(oh);
        e->message.resize(w.size());
        e->rcode = rcode;
        e->stored = now;
        bool negative_answer = rcode == dns_rcode::name_error || (rcode == 0 && h.answers == 0);
        if (negative_answer) {
            if (soa_seen) {
                e->ttl = negative < lim.max_negative_ttl ? negative : lim.max_negative_ttl;
            }
        } else if (rcode == 0) {
            e->ttl = least == 0xFFFFFFFFu ? 0 : least;
        }
        e->cacheable = e->ttl > 0;
        return e;
    }

    tracked_ptr<NsCacheEntry> ns_cache_failure(time_point now, uint16_t ede) {
        tracked_ptr<NsCacheEntry> e = make_tracked<NsCacheEntry>();
        e->failure = true;
        e->rcode = dns_rcode::server_failure;
        e->ttl = 5;
        e->stored = now;
        e->ede = ede;
        return e;
    }

    size_t ns_cache_respond(const NsCacheEntry& e, const DnsRequest& q, const DnsResponseOptions& o, time_point now, bool stale, uint16_t ede, std::string_view ede_text,
                                   uint8_t* buf, size_t cap) {
        if (e.failure) {
            DnsPlan plan;
            plan.rcode = dns_rcode::server_failure;
            plan.ede = e.ede;
            return dns_write_response(q, plan, o, buf, cap);
        }
        size_t limit = cap < 65535 ? cap : 65535;
        if (o.udp) {
            size_t client = q.edns ? q.payload : 512;
            size_t payload = o.udp_payload < 512 ? 512 : o.udp_payload;
            limit = client < payload ? client : payload;
            if (limit > cap) {
                limit = cap;
            }
        }
        DnsPlan plan;
        plan.rcode = e.rcode;
        plan.ede = ede;
        plan.ede_text = std::string(ede_text);
        if (e.security == 1 && q.dnssec_ok) {   // secure (r2-g18: state 0 + 1)
            plan.ad = true;
        }
        const size_t opt = q.edns ? dns_opt_size(q, plan, o) : 0;
        const size_t pad_to = (q.edns && q.padded && o.encrypted) ? DnsResponsePadBlock : 0;
        const size_t body = e.message.size();
        if (body + opt + pad_to > limit) {
            plan.tc = true;
            return dns_write_response(q, plan, o, buf, cap);
        }
        copy_bytes(buf, e.message.data(), body);
        // the header: the client's id, the response's flags; the question in the client's case
        uint16_t flags = uint16_t(DnsFlagResponse | (q.header.flags & (0x7800 | DnsFlagRecursionDesired | DnsFlagCd)) | DnsFlagRecursionAvailable | (e.rcode & 0xF));
        if (plan.ad) {
            flags |= DnsFlagAd;
        }
        buf[0] = uint8_t(q.header.id >> 8);
        buf[1] = uint8_t(q.header.id);
        buf[2] = uint8_t(flags >> 8);
        buf[3] = uint8_t(flags);
        if (q.qname.size == q.lower.size) {
            copy_bytes(buf + DnsHeaderSize, q.qname.bytes, q.qname.size);
        }
        uint32_t age = e.age(now);
        for (size_t i = 0; i < e.ttl_at.size(); ++i) {
            uint32_t t = stale ? 30 : (e.ttls[i] > age ? e.ttls[i] - age : 0);
            uint8_t* p = buf + e.ttl_at[i];
            p[0] = uint8_t(t >> 24);
            p[1] = uint8_t(t >> 16);
            p[2] = uint8_t(t >> 8);
            p[3] = uint8_t(t);
        }
        size_t size = body;
        if (q.edns) {
            DnsWriter w(buf + size, cap - size);
            uint16_t payload = o.udp_payload < 512 ? 512 : o.udp_payload;
            if (!dns_write_opt(w, buf + size, q, plan, o, payload, pad_to, size)) {
                return 0;
            }
            size += w.size();
            uint16_t ar = uint16_t(e.additionals + 1);
            buf[10] = uint8_t(ar >> 8);
            buf[11] = uint8_t(ar);
        }
        return size;
    }
}
