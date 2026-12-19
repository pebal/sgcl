//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/mdns_message.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/dns.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/mdns_message.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::detail {
    bool mdns_canonical_rdata(const DnsReader& r, const DnsReader::Record& rec, std::string& out) {
        out.clear();
        const uint8_t* m = r.data();
        switch (rec.type) {
            case dns_type::ptr:
            case dns_type::cname:
            case dns_type::ns: {
                DnsName n;
                if (!dns_read_name_rdata(r, rec, n)) {
                    return false;
                }
                mdns_append_name(out, n);
                return true;
            }
            case dns_type::srv: {
                DnsSrv s;
                if (!dns_read_srv(r, rec, s)) {
                    return false;
                }
                out.append(reinterpret_cast<const char*>(m + rec.rdata), 6);
                mdns_append_name(out, s.target);
                return true;
            }
            case dns_type::mx: {
                DnsMx x;
                if (!dns_read_mx(r, rec, x)) {
                    return false;
                }
                out.append(reinterpret_cast<const char*>(m + rec.rdata), 2);
                mdns_append_name(out, x.host);
                return true;
            }
            case dns_type::nsec: {
                // the next name (RFC 4034 §4.1; RFC 6762 §6.1: never
                // compressed by an mDNS sender, read all the same) and the
                // type bitmaps as they are
                size_t p = rec.rdata;
                DnsName next;
                if (!r.name_at(p, next) || p > rec.rdata + rec.length) {
                    return false;
                }
                mdns_append_name(out, next);
                out.append(reinterpret_cast<const char*>(m + p), rec.rdata + rec.length - p);
                return true;
            }
            case dns_type::a:
                if (rec.length != 4) {
                    return false;
                }
                break;
            case dns_type::aaaa:
                if (rec.length != 16) {
                    return false;
                }
                break;
            default:
                break;
        }
        out.append(reinterpret_cast<const char*>(m + rec.rdata), rec.length);
        return true;
    }

    bool mdns_read(const uint8_t* message, size_t size, MdnsMessage& out) {
        out.bytes.clear();
        out.questions.clear();
        out.answers.clear();
        out.authorities.clear();
        out.additionals.clear();
        if (size > MdnsMaxMessage) {
            return false;
        }
        DnsReader r(message, size);
        if (!r.header(out.header)) {
            return false;
        }
        if (out.header.opcode() != 0) {
            return false;   // §18.3: a message of another opcode is silently ignored
        }
        size_t room = size - DnsHeaderSize;
        if (size_t(out.header.questions) * 5 > room || (size_t(out.header.answers) + out.header.authorities + out.header.additionals) * 11 > room) {
            return false;   // more than the bytes can hold: a question is 5 bytes at least, a record 11
        }
        out.questions.reserve(out.header.questions);
        for (size_t i = 0; i < out.header.questions; ++i) {
            MdnsQuestionAt q;
            q.name = uint16_t(r.position());
            DnsName name;
            uint16_t klass = 0;
            if (!r.question(name, q.type, klass)) {
                return false;
            }
            q.unicast = (klass & MdnsClassTopBit) != 0;
            q.klass = uint16_t(klass & ~MdnsClassTopBit);
            out.questions.push_back(q);
        }
        std::vector<MdnsRecordAt>* sections[3] = {&out.answers, &out.authorities, &out.additionals};
        size_t counts[3] = {out.header.answers, out.header.authorities, out.header.additionals};
        std::string canonical;   // each rdata made once to check it reads, the room reused
        for (int s = 0; s < 3; ++s) {
            sections[s]->reserve(counts[s]);
            for (size_t i = 0; i < counts[s]; ++i) {
                MdnsRecordAt m;
                m.owner = uint16_t(r.position());
                DnsReader::Record rec;
                if (!r.record(rec)) {
                    return false;
                }
                m.type = rec.type;
                m.ttl = rec.ttl;
                if (rec.type == dns_type::opt) {
                    m.klass = rec.klass;   // OPT's class is a payload size, no bit to take apart
                } else {
                    m.unique = (rec.klass & MdnsClassTopBit) != 0;
                    m.klass = uint16_t(rec.klass & ~MdnsClassTopBit);
                }
                if (!mdns_canonical_rdata(r, rec, canonical)) {
                    return false;
                }
                m.rdata = uint16_t(rec.rdata);
                m.length = uint16_t(rec.length);
                sections[s]->push_back(m);
            }
        }
        out.bytes.assign(message, message + size);   // what the places point into: the message's own copy
        return true;
    }

    DnsName MdnsMessage::name(const MdnsRecordAt& r) const noexcept {
        DnsReader reader(bytes.data(), bytes.size());
        size_t p = r.owner;
        DnsName n;
        (void)reader.name_at(p, n);   // read once by mdns_read
        return n;
    }

    std::string MdnsMessage::rdata(const MdnsRecordAt& r) const {
        std::string out;
        rdata(r, out);
        return out;
    }

    void MdnsMessage::rdata(const MdnsRecordAt& r, std::string& out) const {
        DnsReader reader(bytes.data(), bytes.size());
        DnsReader::Record rec;
        rec.type = r.type;
        rec.rdata = r.rdata;
        rec.length = r.length;
        (void)mdns_canonical_rdata(reader, rec, out);   // read once by mdns_read; out cleared first
    }

    MdnsRecord MdnsMessage::record(const MdnsRecordAt& r) const {
        MdnsRecord m;
        m.name = name(r);
        m.type = r.type;
        m.klass = r.klass;
        m.unique = r.unique;
        m.ttl = r.ttl;
        m.rdata = rdata(r);
        return m;
    }

    MdnsQuestion MdnsMessage::question(const MdnsQuestionAt& q) const noexcept {
        DnsReader reader(bytes.data(), bytes.size());
        size_t p = q.name;
        MdnsQuestion out;
        (void)reader.name_at(p, out.name);
        out.type = q.type;
        out.klass = q.klass;
        out.unicast = q.unicast;
        return out;
    }

    bool MdnsMessage::same(const MdnsRecordAt& a, const MdnsRecord& b) const {
        return a.type == b.type && a.klass == b.klass && owned_by(a, b.name) && rdata(a) == b.rdata;
    }

    bool MdnsMessage::owned_by(const MdnsRecordAt& r, const DnsName& n) const noexcept {
        return name(r) == n;
    }

    std::string mdns_txt_rdata(const std::vector<std::string>& entries) {
        std::string out;
        if (entries.empty()) {
            out += '\0';
            return out;
        }
        for (auto& e : entries) {
            out += char(uint8_t(e.size()));
            out += e;
        }
        return out;
    }
}
