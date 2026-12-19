//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// TSIG (RFC 8945), written from the RFC
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/dns.h>
#include <src/crypto/detail/key_gate.h>
#include <src/net/detail/dns_message.h>
#include <src/net/detail/tsig.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace sgcl::inline v1::net::detail {
    TsigKeyState::~TsigKeyState() {
        if (!secret.empty()) {
            crypto::detail::secure_zero(secret.data(), secret.size());
        }
    }

    void TsigKeyState::wipe() const noexcept {
        if (!secret.empty()) {
            crypto::detail::secure_zero(secret.data(), secret.size());
        }
        std::vector<uint8_t>().swap(secret);   // the block given back zeroed
    }

    bool TsigKeyState::closed() const noexcept {
        const crypto::detail::KeyUse<const TsigKeyState> use(*this);
        return !use;
    }

    const char* tsig_algorithm_text(dns::tsig_algorithm a) noexcept {
        switch (a) {
            case dns::tsig_algorithm::hmac_sha256: return "hmac-sha256";
            case dns::tsig_algorithm::hmac_sha384: return "hmac-sha384";
            case dns::tsig_algorithm::hmac_sha512: return "hmac-sha512";
            case dns::tsig_algorithm::hmac_sha224: return "hmac-sha224";
            case dns::tsig_algorithm::hmac_sha1: return "hmac-sha1";
        }
        return "hmac-sha256";
    }

    DnsName tsig_algorithm_name(dns::tsig_algorithm a) noexcept {
        DnsName n;
        dns_name_from_text(tsig_algorithm_text(a), n);
        return n;
    }

    size_t tsig_hash_size(dns::tsig_algorithm a) noexcept {
        switch (a) {
            case dns::tsig_algorithm::hmac_sha256: return 32;
            case dns::tsig_algorithm::hmac_sha384: return 48;
            case dns::tsig_algorithm::hmac_sha512: return 64;
            case dns::tsig_algorithm::hmac_sha224: return 28;
            case dns::tsig_algorithm::hmac_sha1: return 20;
        }
        return 32;
    }

    bool tsig_algorithm_of(std::string_view text, dns::tsig_algorithm& out) noexcept {
        if (!text.empty() && text.back() == '.') {
            text.remove_suffix(1);
        }
        for (auto a : {dns::tsig_algorithm::hmac_sha256, dns::tsig_algorithm::hmac_sha384, dns::tsig_algorithm::hmac_sha512, dns::tsig_algorithm::hmac_sha224,
                       dns::tsig_algorithm::hmac_sha1}) {
            std::string_view name = tsig_algorithm_text(a);
            if (name.size() != text.size()) {
                continue;
            }
            bool same = true;
            for (size_t i = 0; i < name.size() && same; ++i) {
                char c = text[i];
                c = (c >= 'A' && c <= 'Z') ? char(c + 32) : c;
                same = c == name[i];
            }
            if (same) {
                out = a;
                return true;
            }
        }
        return false;
    }

    bool tsig_algorithm_of(const DnsName& name, dns::tsig_algorithm& out) noexcept {
        char text[DnsMaxNameText];
        const size_t n = dns_name_to_text(name, text);
        return tsig_algorithm_of(std::string_view(text, n), out);
    }

    namespace {
        // One HMAC of the five, streamed
        class Mac {
        public:
            // No key yet (a running MAC of a closed key): updates do nothing
            Mac() noexcept = default;

            Mac(dns::tsig_algorithm a, const std::vector<uint8_t>& key) {
                set_key(a, key);
            }

            void set_key(dns::tsig_algorithm a, const std::vector<uint8_t>& key) {
                span<const byte> k(reinterpret_cast<const byte*>(key.data()), key.size());
                switch (a) {
                    case dns::tsig_algorithm::hmac_sha256: _m.emplace<crypto::hmac<crypto::sha256>>(k); break;
                    case dns::tsig_algorithm::hmac_sha384: _m.emplace<crypto::hmac<crypto::sha384>>(k); break;
                    case dns::tsig_algorithm::hmac_sha512: _m.emplace<crypto::hmac<crypto::sha512>>(k); break;
                    case dns::tsig_algorithm::hmac_sha224: _m.emplace<crypto::hmac<crypto::sha224>>(k); break;
                    case dns::tsig_algorithm::hmac_sha1: _m.emplace<crypto::hmac<crypto::sha1>>(k); break;
                }
            }

            void update(const void* p, size_t n) noexcept {
                if (n == 0) {
                    return;
                }
                span<const byte> s(static_cast<const byte*>(p), n);
                std::visit([&](auto& m) {
                    if constexpr (!std::is_same_v<std::decay_t<decltype(m)>, std::monostate>) {
                        m.update(s);
                    }
                }, _m);
            }

            void u16(uint16_t v) noexcept {
                uint8_t b[2] = {uint8_t(v >> 8), uint8_t(v)};
                update(b, 2);
            }

            void final(uint8_t* out) noexcept {
                std::visit([&](auto& m) {
                    if constexpr (!std::is_same_v<std::decay_t<decltype(m)>, std::monostate>) {
                        auto v = m.value();
                        sgcl::detail::copy_bytes(out, v.data(), v.size());
                        crypto::detail::secure_zero(v.data(), v.size());
                    }
                }, _m);
            }

        private:
            std::variant<std::monostate, crypto::hmac<crypto::sha256>, crypto::hmac<crypto::sha384>, crypto::hmac<crypto::sha512>, crypto::hmac<crypto::sha224>,
                         crypto::hmac<crypto::sha1>>
                _m;
        };

        uint16_t be16(const uint8_t* p) noexcept {
            return uint16_t(uint16_t(p[0]) << 8 | p[1]);
        }

        void put16(uint8_t* p, uint16_t v) noexcept {
            p[0] = uint8_t(v >> 8);
            p[1] = uint8_t(v);
        }

        void lower(DnsName& n) noexcept {
            for (size_t i = 0; i < n.size;) {
                const size_t len = n.bytes[i];
                for (size_t k = 1; k <= len; ++k) {
                    uint8_t& b = n.bytes[i + k];
                    if (b >= 'A' && b <= 'Z') {
                        b = uint8_t(b + 32);
                    }
                }
                if (len == 0) {
                    break;
                }
                i += len + 1;
            }
        }
    }

    TsigFind tsig_find(const uint8_t* m, size_t n, TsigRecord& out) noexcept {
        DnsReader r(m, n);
        DnsHeader h;
        if (!r.header(h)) {
            return TsigFind::none;
        }
        for (uint16_t i = 0; i < h.questions; ++i) {
            DnsName name;
            uint16_t type = 0, klass = 0;
            if (!r.question(name, type, klass)) {
                return TsigFind::none;   // a message that does not read: no TSIG to find in it
            }
        }
        const size_t records = size_t(h.answers) + h.authorities + h.additionals;
        bool found = false;
        for (size_t i = 0; i < records; ++i) {
            const size_t at = r.position();
            DnsReader::Record rec;
            if (!r.record(rec)) {
                return found ? TsigFind::formerr : TsigFind::none;
            }
            if (rec.type != TsigType) {
                if (found) {
                    return TsigFind::formerr;   // a record after the TSIG
                }
                continue;
            }
            if (found || i != records - 1) {
                return TsigFind::formerr;   // not the last record (§5.2), or a second one
            }
            found = true;
            out.start = at;
            out.key = rec.name;
            if (rec.klass != TsigClassAny || rec.ttl != 0) {
                return TsigFind::formerr;
            }
            size_t p = rec.rdata;
            const size_t end = rec.rdata + rec.length;
            if (!r.name_at(p, out.algorithm) || end < p || end - p < 10) {
                return TsigFind::formerr;
            }
            out.time_signed = uint64_t(be16(m + p)) << 32 | uint64_t(be16(m + p + 2)) << 16 | be16(m + p + 4);
            out.fudge = be16(m + p + 6);
            out.mac_size = be16(m + p + 8);
            p += 10;
            if (end - p < size_t(out.mac_size) + 6) {
                return TsigFind::formerr;
            }
            out.mac = m + p;
            p += out.mac_size;
            out.original_id = be16(m + p);
            out.error = be16(m + p + 2);
            out.other_size = be16(m + p + 4);
            p += 6;
            if (end - p != out.other_size) {
                return TsigFind::formerr;
            }
            out.other = m + p;
        }
        return found ? TsigFind::found : TsigFind::none;
    }

    namespace {
        SGCL_INLINE_HOT void mac_prior(Mac& mac, const uint8_t* prior, size_t prior_size, bool prior_counted) noexcept {
            if (prior) {
                if (prior_counted) {
                    mac.u16(uint16_t(prior_size));
                }
                mac.update(prior, prior_size);
            }
        }

        // the message with its ID and ARCOUNT as signed, then the variables (or the timers alone), and the MAC
        SGCL_INLINE_HOT void mac_finish(Mac& mac, const TsigKeyState& k, const uint8_t* m, size_t size, uint16_t arcount_less, uint16_t id, const TsigVariables& v, bool timers_only,
                        uint8_t* out) noexcept {
            if (size >= DnsHeaderSize) {
                uint8_t h[DnsHeaderSize];
                std::memcpy(h, m, DnsHeaderSize);
                put16(h, id);
                put16(h + 10, uint16_t(be16(h + 10) - arcount_less));
                mac.update(h, DnsHeaderSize);
                mac.update(m + DnsHeaderSize, size - DnsHeaderSize);
            }
            uint8_t timers[8] = {uint8_t(v.time_signed >> 40), uint8_t(v.time_signed >> 32), uint8_t(v.time_signed >> 24), uint8_t(v.time_signed >> 16),
                                 uint8_t(v.time_signed >> 8),  uint8_t(v.time_signed),       uint8_t(v.fudge >> 8),        uint8_t(v.fudge)};
            if (timers_only) {
                mac.update(timers, 8);
            } else {
                mac.update(k.name.bytes, k.name.size);
                mac.u16(TsigClassAny);
                const uint8_t ttl[4] = {0, 0, 0, 0};
                mac.update(ttl, 4);
                DnsName alg = tsig_algorithm_name(k.algorithm);
                mac.update(alg.bytes, alg.size);
                mac.update(timers, 8);
                mac.u16(v.error);
                mac.u16(v.other_size);
                mac.update(v.other, v.other_size);
            }
            mac.final(out);
        }
    }

    bool tsig_mac(const TsigKeyState& k, const uint8_t* prior, size_t prior_size, bool prior_counted, const uint8_t* m, size_t size,
                  uint16_t arcount_less, uint16_t id, const TsigVariables& v, bool timers_only, uint8_t* out) noexcept {
        // the secret read under a use (the HMAC's key set up from it); the
        // MAC's own state, which the HMAC zeroes, is the call's
        Mac mac;
        {
            const crypto::detail::KeyUse<const TsigKeyState> use(k);
            if (!use) {
                return false;
            }
            mac.set_key(k.algorithm, k.secret);
        }
        mac_prior(mac, prior, prior_size, prior_counted);
        mac_finish(mac, k, m, size, arcount_less, id, v, timers_only, out);
        return true;
    }

    struct TsigRunningMac::State {
        const TsigKeyState& key;
        Mac mac;
        bool closed = false;   // the key was closed before the constructor read it

        explicit State(const TsigKeyState& k)
        : key(k) {
            const crypto::detail::KeyUse<const TsigKeyState> use(k);
            if (!use) {
                closed = true;
                return;
            }
            mac.set_key(k.algorithm, k.secret);
        }
    };

    TsigRunningMac::TsigRunningMac(const TsigKeyState& k, const uint8_t* prior, size_t prior_size)
    : _s(std::make_unique<State>(k)) {
        mac_prior(_s->mac, prior, prior_size, true);
    }

    TsigRunningMac::~TsigRunningMac() = default;

    void TsigRunningMac::message(const uint8_t* m, size_t size) noexcept {
        _s->mac.update(m, size);
    }

    bool TsigRunningMac::finish(const uint8_t* m, size_t size, uint16_t arcount_less, uint16_t id, const TsigVariables& v, uint8_t* out) noexcept {
        if (_s->closed) {
            return false;
        }
        mac_finish(_s->mac, _s->key, m, size, arcount_less, id, v, true, out);
        return true;
    }

    bool tsig_sign(uint8_t* m, size_t& size, size_t cap, const TsigKeyState& k, uint16_t original_id, const TsigVariables& v, const uint8_t* request_mac,
                   size_t request_mac_size, bool unsigned_record, uint8_t* mac_out, bool timers_only) noexcept {
        const size_t hash = tsig_hash_size(k.algorithm);
        const DnsName alg = tsig_algorithm_name(k.algorithm);
        const size_t mac_size = unsigned_record ? 0 : hash;
        const size_t rdata = alg.size + 10 + mac_size + 6 + v.other_size;
        const size_t need = k.name.size + 10 + rdata;
        if (size < DnsHeaderSize || cap < size || cap - size < need) {
            return false;
        }
        uint8_t mac[TsigMaxMac] = {};
        if (!unsigned_record) {
            if (!tsig_mac(k, request_mac, request_mac_size, true, m, size, 0, be16(m), v, timers_only, mac)) {
                return false;   // the key is closed
            }
            if (mac_out) {
                sgcl::detail::copy_bytes(mac_out, mac, hash);
            }
        }
        uint8_t* p = m + size;
        sgcl::detail::copy_bytes(p, k.name.bytes, k.name.size);
        p += k.name.size;
        put16(p, TsigType);
        put16(p + 2, TsigClassAny);
        std::memset(p + 4, 0, 4);
        put16(p + 8, uint16_t(rdata));
        p += 10;
        sgcl::detail::copy_bytes(p, alg.bytes, alg.size);
        p += alg.size;
        const uint64_t t = v.time_signed;
        const uint8_t timers[8] = {uint8_t(t >> 40), uint8_t(t >> 32), uint8_t(t >> 24), uint8_t(t >> 16), uint8_t(t >> 8), uint8_t(t), uint8_t(v.fudge >> 8), uint8_t(v.fudge)};
        std::memcpy(p, timers, 8);
        put16(p + 8, uint16_t(mac_size));
        p += 10;
        sgcl::detail::copy_bytes(p, mac, mac_size);
        p += mac_size;
        put16(p, original_id);
        put16(p + 2, v.error);
        put16(p + 4, v.other_size);
        p += 6;
        if (v.other_size) {
            sgcl::detail::copy_bytes(p, v.other, v.other_size);
        }
        put16(m + 10, uint16_t(be16(m + 10) + 1));
        size += need;
        crypto::detail::secure_zero(mac, sizeof mac);
        return true;
    }

    TsigCheck tsig_check(const uint8_t* m, size_t n, const TsigKeyState& k, const uint8_t* request_mac, size_t request_mac_size, int64_t now,
                         TsigRecord& t) noexcept {
        switch (tsig_find(m, n, t)) {
            case TsigFind::none: return TsigCheck::missing;
            case TsigFind::formerr: return TsigCheck::formerr;
            case TsigFind::found: break;
        }
        // 1. the key: its name and algorithm
        DnsName key = t.key, alg = t.algorithm;
        lower(key);
        lower(alg);
        dns::tsig_algorithm a;
        if (!(key == k.name) || !tsig_algorithm_of(alg, a) || a != k.algorithm) {
            return TsigCheck::badkey;
        }
        // 2. the MAC: its size (§5.2.2.1), then the MAC itself
        const size_t hash = tsig_hash_size(k.algorithm);
        if (t.mac_size == 0) {
            return TsigCheck::unsigned_error;
        }
        const size_t least = std::max<size_t>(10, hash / 2);
        if (t.mac_size > hash || t.mac_size < least) {
            return TsigCheck::formerr;
        }
        uint8_t mine[TsigMaxMac];
        TsigVariables v;
        v.time_signed = t.time_signed;
        v.fudge = t.fudge;
        v.error = t.error;
        v.other = t.other;
        v.other_size = t.other_size;
        if (!tsig_mac(k, request_mac, request_mac_size, true, m, t.start, 1, t.original_id, v, false, mine)) {
            return TsigCheck::closed;
        }
        const bool same = crypto::detail::equal_bytes(mine, t.mac, t.mac_size);
        crypto::detail::secure_zero(mine, sizeof mine);
        if (!same) {
            return TsigCheck::badsig;
        }
        // 3. the time
        const int64_t signed_at = int64_t(t.time_signed);
        if (now > signed_at + int64_t(t.fudge) || now < signed_at - int64_t(t.fudge)) {
            return TsigCheck::badtime;
        }
        return TsigCheck::ok;
    }
}

namespace sgcl::inline v1::net::detail {
    bool tsig_unsigned_error(uint8_t* m, size_t& size, size_t cap, const DnsName& key, const DnsName& algorithm, uint16_t original_id, uint16_t error,
                             uint64_t now) noexcept {
        const size_t rdata = algorithm.size + 10 + 6;
        const size_t need = key.size + 10 + rdata;
        if (size < DnsHeaderSize || cap < size || cap - size < need) {
            return false;
        }
        uint8_t* p = m + size;
        sgcl::detail::copy_bytes(p, key.bytes, key.size);
        p += key.size;
        put16(p, TsigType);
        put16(p + 2, TsigClassAny);
        std::memset(p + 4, 0, 4);
        put16(p + 8, uint16_t(rdata));
        p += 10;
        sgcl::detail::copy_bytes(p, algorithm.bytes, algorithm.size);
        p += algorithm.size;
        const uint8_t timers[8] = {uint8_t(now >> 40), uint8_t(now >> 32), uint8_t(now >> 24), uint8_t(now >> 16), uint8_t(now >> 8), uint8_t(now), 0x01, 0x2C};
        std::memcpy(p, timers, 8);
        put16(p + 8, 0);   // MAC Size 0
        put16(p + 10, original_id);
        put16(p + 12, error);
        put16(p + 14, 0);
        put16(m + 10, uint16_t(be16(m + 10) + 1));
        size += need;
        return true;
    }

    TsigServerCheck tsig_server_check(const uint8_t* m, size_t n, const vector<tracked_ptr<TsigKeyState>>& keys, const vector<tracked_ptr<TsigKeyState>>& more,
                                      int64_t now, TsigRecord& t, tracked_ptr<TsigKeyState>& key) noexcept {
        switch (tsig_find(m, n, t)) {
            case TsigFind::none: return TsigServerCheck::none;
            case TsigFind::formerr: return TsigServerCheck::formerr;
            case TsigFind::found: break;
        }
        DnsName name = t.key, alg = t.algorithm;
        lower(name);
        lower(alg);
        dns::tsig_algorithm a;
        const bool known_alg = tsig_algorithm_of(alg, a);
        key = nullptr;
        for (auto* list : {&keys, &more}) {
            for (const auto& k : *list) {
                if (known_alg && k->name == name && k->algorithm == a) {
                    key = k;
                }
            }
        }
        if (!key) {
            return TsigServerCheck::badkey;   // §5.2.1
        }
        const size_t hash = tsig_hash_size(key->algorithm);
        const size_t least = std::max<size_t>(10, hash / 2);
        if (t.mac_size > hash || t.mac_size < least) {
            return TsigServerCheck::formerr;   // §5.2.2.1
        }
        uint8_t mine[TsigMaxMac];
        TsigVariables v;
        v.time_signed = t.time_signed;
        v.fudge = t.fudge;
        v.error = t.error;
        v.other = t.other;
        v.other_size = t.other_size;
        if (!tsig_mac(*key, nullptr, 0, true, m, t.start, 1, t.original_id, v, false, mine)) {
            key = nullptr;
            return TsigServerCheck::badkey;   // a key closed: one the server no longer knows (§5.2.1)
        }
        const bool same = crypto::detail::equal_bytes(mine, t.mac, t.mac_size);
        crypto::detail::secure_zero(mine, sizeof mine);
        if (!same) {
            return TsigServerCheck::badsig;   // §5.2.2
        }
        const int64_t signed_at = int64_t(t.time_signed);
        if (now > signed_at + int64_t(t.fudge) || now < signed_at - int64_t(t.fudge)) {
            return TsigServerCheck::badtime;   // §5.2.3
        }
        return TsigServerCheck::ok;
    }
}
