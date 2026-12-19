//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/dns_message.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::detail {
    bool operator==(const DnsName& a, const DnsName& b) noexcept {
        if (a.size != b.size) {
            return false;
        }
        uint8_t diff = 0;
        for (size_t i = 0; i < a.size; ++i) {
            uint8_t x = a.bytes[i], y = b.bytes[i];
            x = uint8_t(x | (uint8_t(x - 'A') < 26 ? 0x20 : 0));
            y = uint8_t(y | (uint8_t(y - 'A') < 26 ? 0x20 : 0));
            diff = uint8_t(diff | (x ^ y));
        }
        return diff == 0;
    }

    size_t dns_name_to_text(const DnsName& name, char* out) noexcept {
        if (name.is_root()) {
            out[0] = '.';
            return 1;
        }
        size_t w = 0;
        size_t i = 0;
        while (name.bytes[i] != 0) {
            size_t len = name.bytes[i++];
            for (size_t k = 0; k < len; ++k) {
                uint8_t b = name.bytes[i++];
                if (b == '.' || b == '\\') {
                    out[w++] = '\\';
                    out[w++] = char(b);
                } else if (b < 0x21 || b > 0x7E) {
                    out[w++] = '\\';
                    out[w++] = char('0' + b / 100);
                    out[w++] = char('0' + b / 10 % 10);
                    out[w++] = char('0' + b % 10);
                } else {
                    out[w++] = char(b);
                }
            }
            out[w++] = '.';
        }
        return w;
    }

    string dns_name_string(const DnsName& name) noexcept {
        char text[DnsMaxNameText];
        size_t n = dns_name_to_text(name, text);
        return string(std::string_view(text, n));
    }

    bool dns_name_join(const DnsName& name, const DnsName& suffix, DnsName& out) noexcept {
        size_t head = size_t(name.size) - 1;
        if (head + suffix.size > DnsMaxName) {
            return false;
        }
        copy_bytes(out.bytes, name.bytes, head);
        copy_bytes(out.bytes + head, suffix.bytes, suffix.size);
        out.size = uint16_t(head + suffix.size);
        return true;
    }

    bool dns_read_mx(const DnsReader& r, const DnsReader::Record& rec, DnsMx& out) noexcept {
        if (rec.length < 3) {
            return false;
        }
        out.preference = r.u16_at(rec.rdata);
        size_t p = rec.rdata + 2;
        return r.name_at(p, out.host) && p == rec.rdata + rec.length;
    }

    bool dns_read_srv(const DnsReader& r, const DnsReader::Record& rec, DnsSrv& out) noexcept {
        if (rec.length < 7) {
            return false;
        }
        out.priority = r.u16_at(rec.rdata);
        out.weight = r.u16_at(rec.rdata + 2);
        out.port = r.u16_at(rec.rdata + 4);
        size_t p = rec.rdata + 6;
        return r.name_at(p, out.target) && p == rec.rdata + rec.length;
    }

    bool dns_read_soa(const DnsReader& r, const DnsReader::Record& rec, DnsSoa& out) noexcept {
        size_t p = rec.rdata;
        size_t end = rec.rdata + rec.length;
        if (!r.name_at(p, out.mname) || !r.name_at(p, out.rname) || p > end || end - p != 20) {
            return false;
        }
        out.serial = r.u32_at(p);
        out.refresh = r.u32_at(p + 4);
        out.retry = r.u32_at(p + 8);
        out.expire = r.u32_at(p + 12);
        out.minimum = r.u32_at(p + 16);
        return true;
    }

    bool dns_txt_size(const DnsReader& r, const DnsReader::Record& rec, size_t& total) noexcept {
        size_t p = rec.rdata, end = rec.rdata + rec.length;
        total = 0;
        while (p < end) {
            size_t len = r.data()[p];
            if (end - p - 1 < len) {
                return false;
            }
            total += len;
            p += len + 1;
        }
        return true;
    }

    void dns_txt_join(const DnsReader& r, const DnsReader::Record& rec, char* out) noexcept {
        size_t p = rec.rdata, end = rec.rdata + rec.length;
        while (p < end) {
            size_t len = r.data()[p];
            copy_bytes(out, r.data() + p + 1, len);
            out += len;
            p += len + 1;
        }
    }

    bool dns_read_txt(const DnsReader& r, const DnsReader::Record& rec, string& out) noexcept {
        size_t total = 0;
        if (!dns_txt_size(r, rec, total)) {
            return false;
        }
        // joined straight into the string's own object: its size is known
        out = sgcl::detail::StringAccess::filled<string>(total, [&](char* chars) {
            dns_txt_join(r, rec, chars);
        });
        return true;
    }

    bool dns_svc_value_ok(uint16_t key, const uint8_t* v, size_t n) noexcept {
        switch (key) {
            case dns_svc_key::mandatory: {
                if (n == 0 || n % 2 != 0) {
                    return false;
                }
                uint32_t previous = 0;   // key 0 may not be listed: every key above it
                for (size_t i = 0; i < n; i += 2) {
                    uint32_t k = dns_u16(v + i);
                    if (k <= previous) {
                        return false;
                    }
                    previous = k;
                }
                return true;
            }
            case dns_svc_key::alpn: {
                if (n == 0) {
                    return false;
                }
                size_t i = 0;
                while (i < n) {
                    size_t len = v[i];
                    if (len == 0 || n - i - 1 < len) {
                        return false;
                    }
                    i += len + 1;
                }
                return true;
            }
            case dns_svc_key::no_default_alpn:
                return n == 0;
            case dns_svc_key::port:
                return n == 2;
            case dns_svc_key::ipv4hint:
                return n != 0 && n % 4 == 0;
            case dns_svc_key::ipv6hint:
                return n != 0 && n % 16 == 0;
            case dns_svc_key::invalid:
                return false;   // §14.3.2: reserved, "Invalid key"
            default:
                return true;
        }
    }

    bool dns_svc_params_ok(const uint8_t* p, size_t n) noexcept {
        size_t i = 0;
        int32_t previous = -1;
        const uint8_t* mandatory = nullptr;
        size_t mandatory_length = 0;
        while (i < n) {
            if (n - i < 4) {
                return false;
            }
            const uint16_t key = dns_u16(p + i);
            const size_t len = dns_u16(p + i + 2);
            i += 4;
            if (int32_t(key) <= previous || n - i < len || !dns_svc_value_ok(key, p + i, len)) {
                return false;
            }
            if (key == dns_svc_key::mandatory) {
                mandatory = p + i;
                mandatory_length = len;
            }
            previous = key;
            i += len;
        }
        // both lists ascending: one walk over the keys for all of mandatory's
        size_t at = 0;
        for (size_t m = 0; m < mandatory_length; m += 2) {
            const uint16_t want = dns_u16(mandatory + m);
            for (;;) {
                if (at >= n) {
                    return false;
                }
                const uint16_t key = dns_u16(p + at);
                at += 4 + size_t(dns_u16(p + at + 2));
                if (key == want) {
                    break;
                }
                if (key > want) {
                    return false;
                }
            }
        }
        return true;
    }

    bool dns_read_svcb(const DnsReader& r, const DnsReader::Record& rec, DnsSvcb& out) noexcept {
        if (rec.length < 3) {
            return false;
        }
        out.priority = r.u16_at(rec.rdata);
        size_t p = rec.rdata + 2;
        const size_t end = rec.rdata + rec.length;
        if (!r.name_at(p, out.target) || p > end) {
            return false;
        }
        out.params = p;
        out.params_length = end - p;
        return out.priority == 0 || dns_svc_params_ok(r.data() + p, end - p);
    }

    bool dns_decode(const DnsReader& r, const DnsReader::Record& rec, uint16_t type, vector<DnsRecordData>& out) noexcept {
        DnsRecordData d;
        switch (type) {
            case dns_type::mx: {
                DnsMx mx;
                if (!dns_read_mx(r, rec, mx)) {
                    return false;
                }
                d.first = mx.preference;
                d.name = dns_name_string(mx.host);
                break;
            }
            case dns_type::srv: {
                DnsSrv srv;
                if (!dns_read_srv(r, rec, srv)) {
                    return false;
                }
                d.first = srv.priority;
                d.second = srv.weight;
                d.third = srv.port;
                d.name = dns_name_string(srv.target);
                break;
            }
            case dns_type::ns:
            case dns_type::cname:
            case dns_type::ptr: {
                DnsName n;
                if (!dns_read_name_rdata(r, rec, n)) {
                    return false;
                }
                d.name = dns_name_string(n);
                break;
            }
            case dns_type::txt:
                if (!dns_read_txt(r, rec, d.text)) {
                    return false;
                }
                break;
            case dns_type::svcb:
            case dns_type::https: {
                DnsSvcb svcb;
                if (!dns_read_svcb(r, rec, svcb)) {
                    return false;
                }
                d.first = svcb.priority;
                d.name = dns_name_string(svcb.target);
                if (svcb.priority != 0) {
                    d.text = string(std::string_view(reinterpret_cast<const char*>(r.data() + svcb.params), svcb.params_length));
                }
                break;
            }
            case dns_type::a:
            case dns_type::aaaa:
                if (rec.length != (type == dns_type::a ? 4u : 16u)) {
                    return false;
                }
                copy_bytes(d.address, r.data() + rec.rdata, rec.length);
                d.address_size = uint8_t(rec.length);
                break;
            default:
                break;
        }
        out.push_back(std::move(d));
        return true;
    }

    DnsStatus dns_read_answer(const uint8_t* message, size_t size, uint16_t id, const DnsName& qname, uint16_t qtype, bool tcp, DnsAnswer& out) noexcept {
        out.records.clear();
        out.hops = 0;
        out.end = qname;
        DnsReader r(message, size);
        DnsHeader h;
        if (!r.header(h) || !(h.flags & DnsFlagResponse) || h.id != id || h.opcode() != 0 || h.questions != 1) {
            return out.status = DnsStatus::foreign;
        }
        DnsName q;
        uint16_t qt = 0, qc = 0;
        if (!r.question(q, qt, qc) || qt != qtype || qc != DnsClassIn || !(q == qname)) {
            return out.status = DnsStatus::foreign;
        }
        if (!tcp && (h.flags & DnsFlagTruncated)) {
            return out.status = DnsStatus::truncated;
        }
        size_t answers_at = r.position();
        DnsReader::Record rec;
        for (size_t i = 0; i < size_t(h.answers) + h.authorities; ++i) {
            if (!r.record(rec)) {
                return out.status = DnsStatus::misbehaving;
            }
        }
        int extended = 0;
        bool opt = false;
        for (size_t i = 0; i < h.additionals; ++i) {
            if (!r.record(rec)) {
                return out.status = DnsStatus::misbehaving;
            }
            if (rec.type == dns_type::opt) {
                if (opt || !rec.name.is_root()) {
                    return out.status = DnsStatus::misbehaving;   // RFC 6891 §6.1.1: one OPT, at the root
                }
                opt = true;
                extended = int(rec.ttl >> 24);
            }
        }
        int rcode = extended << 4 | h.rcode();
        if (rcode == dns_rcode::server_failure) {
            return out.status = DnsStatus::servfail;
        }
        if (rcode != dns_rcode::no_error && rcode != dns_rcode::name_error) {
            return out.status = DnsStatus::misbehaving;
        }
        // the chain, from the question's name: a CNAME whose owner is the
        // name reached so far moves it on, in any order the records come
        DnsName current = qname;
        int hops = 0;
        if (qtype != dns_type::cname) {
            for (bool moved = true; moved;) {
                moved = false;
                DnsReader a(message, size);
                a.seek(answers_at);
                for (size_t i = 0; i < h.answers; ++i) {
                    a.record(rec);
                    if (rec.type == dns_type::cname && rec.klass == DnsClassIn && rec.name == current) {
                        DnsName target;
                        if (!dns_read_name_rdata(a, rec, target)) {
                            return out.status = DnsStatus::misbehaving;
                        }
                        if (++hops > DnsMaxHops) {
                            return out.status = DnsStatus::misbehaving;   // a loop, or a chain past the bound
                        }
                        current = target;
                        moved = true;
                        break;
                    }
                }
            }
        }
        out.end = current;
        out.hops = hops;
        if (rcode == dns_rcode::name_error) {
            return out.status = DnsStatus::nxdomain;
        }
        DnsReader a(message, size);
        a.seek(answers_at);
        for (size_t i = 0; i < h.answers; ++i) {
            a.record(rec);
            if (rec.type == qtype && rec.klass == DnsClassIn && rec.name == current) {
                if (!dns_decode(a, rec, qtype, out.records)) {
                    out.records.clear();
                    return out.status = DnsStatus::misbehaving;
                }
            }
        }
        if (!out.records.empty()) {
            return out.status = DnsStatus::ok;
        }
        if (hops == 0 && h.answers == 0 && !(h.flags & (DnsFlagAuthoritative | DnsFlagRecursionAvailable))) {
            return out.status = DnsStatus::misbehaving;   // a lame referral: a server that neither knows nor asks
        }
        return out.status = DnsStatus::nodata;
    }

    bool DnsWriter::txt(std::string_view text) noexcept {
        if (text.empty()) {
            return u8(0);
        }
        while (!text.empty()) {
            size_t take = text.size() < 255 ? text.size() : 255;
            if (!u8(uint8_t(take)) || !bytes(text.data(), take)) {
                return false;
            }
            text.remove_prefix(take);
        }
        return true;
    }

    bool DnsWriter::opt_padded(uint16_t payload, size_t block, uint32_t ttl) noexcept {
        size_t after = _size + 11 + 4;   // the record's fixed part, the option's code and length
        size_t pad = (block - after % block) % block;
        if (!(u8(0) && u16(dns_type::opt) && u16(payload) && u32(ttl) && u16(uint16_t(4 + pad)) && u16(DnsOptionPadding) && u16(uint16_t(pad)))) {
            return false;
        }
        if (!_ok || _cap - _size < pad) {
            return _fail();
        }
        fill_bytes(_b + _size, 0, pad);
        _size += pad;
        return true;
    }

    void DnsWriter::truncate(size_t size) noexcept {
        if (size > _size) {
            return;
        }
        _size = size;
        _ok = true;
        while (_labels > 0 && _label[_labels - 1] >= size) {
            --_labels;
        }
    }

    size_t dns_write_query(uint8_t* buffer, size_t capacity, uint16_t id, const DnsName& name, uint16_t type, bool edns, size_t pad_block,
                           bool dnssec_ok, bool checking_disabled, bool recursion_desired) noexcept {
        DnsWriter w(buffer, capacity);
        DnsHeader h;
        h.id = id;
        h.flags = uint16_t((recursion_desired ? DnsFlagRecursionDesired : 0) | (checking_disabled ? 0x0010 : 0));
        h.questions = 1;
        h.additionals = edns ? 1 : 0;
        w.header(h);
        w.question(name, type, DnsClassIn);
        const uint32_t ttl = dnssec_ok ? 0x8000u : 0u;   // DO: the TTL's bit 15 (RFC 3225 §3)
        if (edns && pad_block) {
            w.opt_padded(DnsUdpPayload, pad_block, ttl);
        } else if (edns) {
            w.opt(DnsUdpPayload, ttl);
        }
        return w.ok() ? w.size() : 0;
    }
}
