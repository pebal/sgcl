//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DNSSEC tests' own signer (tests/net/dnssec.cpp, the fuzz harness
// tests/net/fuzz/dnssec_validate_fuzz.cpp): Ed25519 zone keys (algorithm 15),
// RRSIGs over RRsets with the signed data of RFC 4034 §3.1.8.1 written here,
// apart from the library's, DS records of keys, and messages of records.
// Not the library's: online signing is no part of it (net-dnssec-dane.md Q1).
#pragma once

#include <sgcl/crypto/ed25519.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/dnssec.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace dnssec_signer {
    using namespace sgcl;
    namespace nd = sgcl::net::detail;
    using Bytes = std::vector<uint8_t>;

    // A name, lowercased (the root for a text that does not read)
    inline nd::DnsName N(const std::string& text) {
        nd::DnsName n;
        nd::dns_name_from_text(text, n);
        nd::dns_name_lower(n);
        return n;
    }

    inline void put16(Bytes& b, uint16_t v) {
        b.push_back(uint8_t(v >> 8));
        b.push_back(uint8_t(v));
    }

    inline void put32(Bytes& b, uint32_t v) {
        put16(b, uint16_t(v >> 16));
        put16(b, uint16_t(v));
    }

    inline void put_name(Bytes& b, const nd::DnsName& n) {
        b.insert(b.end(), n.bytes, n.bytes + n.size);
    }

    // A zone key of the test's own (Ed25519, algorithm 15); a fixed one from a seed for the fuzz harness
    struct Key {
        crypto::ed25519::private_key k = crypto::ed25519::private_key::generate();
        uint16_t flags = 257;
        uint8_t algorithm = 15;
        Bytes rdata;
        uint16_t tag = 0;

        explicit Key(uint16_t f = 257, uint8_t alg = 15)
        : flags(f), algorithm(alg) {
            init();
        }

        // a key of a fixed seed (the fuzz harness's: the same world every run)
        Key(const uint8_t (&seed)[32], uint16_t f)
        : k(crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed), 32)).value()), flags(f) {
            init();
        }

        void init() {
            rdata.clear();
            put16(rdata, flags);
            rdata.push_back(3);
            rdata.push_back(algorithm);
            auto pub = k.public_key().bytes();
            rdata.insert(rdata.end(), reinterpret_cast<const uint8_t*>(pub.data()), reinterpret_cast<const uint8_t*>(pub.data()) + 32);
            tag = nd::dnssec_key_tag(rdata.data(), rdata.size());
        }
    };

    struct Rr {
        nd::DnsName owner;
        uint16_t type = 1;
        uint32_t ttl = 300;
        Bytes rdata;
    };

    // An RRSIG record (its rdata) over the RRset of the records given: RFC 4034 §3.1.8.1 written here,
    // apart from the library's
    inline Bytes rrsig(const Key& key, const nd::DnsName& signer, const std::vector<Rr>& set, uint32_t inception, uint32_t expiration, int labels = -1,
                uint16_t tag_override = 0) {
        const nd::DnsName& owner = set[0].owner;
        uint8_t owner_labels = 0;
        for (size_t i = 0; owner.bytes[i]; i += owner.bytes[i] + 1) {
            ++owner_labels;
        }
        Bytes fields;
        put16(fields, set[0].type);
        fields.push_back(key.algorithm);
        fields.push_back(uint8_t(labels < 0 ? owner_labels : labels));
        put32(fields, set[0].ttl);
        put32(fields, expiration);
        put32(fields, inception);
        put16(fields, tag_override ? tag_override : key.tag);
        put_name(fields, signer);
        nd::DnsName signed_owner = owner;
        if (labels >= 0 && labels < owner_labels) {
            size_t at = 0;
            for (int skip = owner_labels - labels; skip > 0; --skip) {
                at += owner.bytes[at] + 1;
            }
            signed_owner.bytes[0] = 1;
            signed_owner.bytes[1] = '*';
            std::memcpy(signed_owner.bytes + 2, owner.bytes + at, owner.size - at);
            signed_owner.size = uint16_t(owner.size - at + 2);
        }
        std::vector<Bytes> rdatas;
        for (auto& r : set) {
            rdatas.push_back(r.rdata);
        }
        std::sort(rdatas.begin(), rdatas.end());
        Bytes data = fields;
        for (auto& r : rdatas) {
            put_name(data, signed_owner);
            put16(data, set[0].type);
            put16(data, 1);
            put32(data, set[0].ttl);
            put16(data, uint16_t(r.size()));
            data.insert(data.end(), r.begin(), r.end());
        }
        auto sig = key.k.sign(span<const byte>(reinterpret_cast<const byte*>(data.data()), data.size()));
        Bytes out = fields;
        out.insert(out.end(), reinterpret_cast<const uint8_t*>(sig.data()), reinterpret_cast<const uint8_t*>(sig.data()) + 64);
        return out;
    }

    inline Rr rr(const nd::DnsName& owner, uint16_t type, Bytes rdata, uint32_t ttl = 300) {
        return Rr{owner, type, ttl, std::move(rdata)};
    }

    inline Bytes a(uint8_t last) {
        return Bytes{192, 0, 2, last};
    }

    inline Bytes ds_of(const nd::DnsName& owner, const Key& k) {
        Bytes out;
        put16(out, k.tag);
        out.push_back(k.algorithm);
        out.push_back(2);
        nd::DnsBytes d;
        nd::dnssec_ds_digest(owner, k.rdata.data(), k.rdata.size(), 2, d);
        out.insert(out.end(), d.begin(), d.end());
        return out;
    }

    // A message: the question, then the sections' records (each its own wire form)
    inline Bytes message(const nd::DnsName& qname, uint16_t qtype, int rcode, const std::vector<Rr>& answer, const std::vector<Rr>& authority = {}) {
        Bytes m;
        put16(m, 0x1234);
        put16(m, uint16_t(0x8000 | 0x0400 | rcode));
        put16(m, 1);
        put16(m, uint16_t(answer.size()));
        put16(m, uint16_t(authority.size()));
        put16(m, 0);
        put_name(m, qname);
        put16(m, qtype);
        put16(m, 1);
        for (auto* section : {&answer, &authority}) {
            for (auto& r : *section) {
                put_name(m, r.owner);
                put16(m, r.type);
                put16(m, 1);
                put32(m, r.ttl);
                put16(m, uint16_t(r.rdata.size()));
                m.insert(m.end(), r.rdata.begin(), r.rdata.end());
            }
        }
        return m;
    }

    // The RRset and its RRSIG
    inline std::vector<Rr> signed_set(const Key& key, const nd::DnsName& zone, std::vector<Rr> set, uint32_t inception, uint32_t expiration, int labels = -1) {
        Rr sig = rr(set[0].owner, 46, rrsig(key, zone, set, inception, expiration, labels), set[0].ttl);
        set.push_back(sig);
        return set;
    }

}
