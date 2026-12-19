//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Network Time Security (RFC 8915), written from the RFC: NTS-KE's records,
// the NTPv4 extension fields, the cookies of §6's suggested construction
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/crypto/gcm_siv.h>
#include <sgcl/crypto/siv.h>
#include <sgcl/io/error.h>
#include <sgcl/net/ntp.h>
#include <src/net/detail/nts.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/crypto/hkdf.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha256.h>

#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace sgcl::inline v1::net::ntp::detail {
    namespace {
        uint16_t be16(const uint8_t* p) noexcept {
            return uint16_t(uint16_t(p[0]) << 8 | p[1]);
        }

        void put16(uint8_t* p, uint16_t v) noexcept {
            p[0] = uint8_t(v >> 8);
            p[1] = uint8_t(v);
        }

        size_t pad4(size_t n) noexcept {
            return (n + 3) & ~size_t(3);
        }

        io::error ke_error(const std::string& what) noexcept {
            return ntp_error(errc::nts_key_exchange, "nts key exchange", string(what));
        }

        io::error not_authenticated() noexcept {
            return ntp_error(errc::malformed, "ntp", string("not authenticated"));
        }

        // An extension field written at out + at (header, body, zero padding): the new end
        size_t put_field(uint8_t* out, size_t at, uint16_t type, const void* body, size_t size) noexcept {
            const size_t len = 4 + pad4(size);
            put16(out + at, type);
            put16(out + at + 2, uint16_t(len));
            if (size) {
                sgcl::detail::copy_bytes(out + at + 4, body, size);
            }
            sgcl::detail::fill_bytes(out + at + 4 + size, 0, len - 4 - size);
            return at + len;
        }

        // The Authenticator's parts (§5.6): nonce and ciphertext inside its body, and the room after them
        struct Authenticator {
            const uint8_t* nonce = nullptr;
            size_t nonce_size = 0;
            const uint8_t* ciphertext = nullptr;
            size_t ciphertext_size = 0;
            size_t padded_nonce = 0;
            size_t extra = 0;    // the additional padding after the ciphertext
        };

        bool read_authenticator(const NtsField& f, Authenticator& a) noexcept {
            if (f.size < 4) {
                return false;
            }
            a.nonce_size = be16(f.body);
            a.ciphertext_size = be16(f.body + 2);
            a.padded_nonce = pad4(a.nonce_size);
            const size_t padded_ct = pad4(a.ciphertext_size);
            if (a.padded_nonce > f.size - 4 || padded_ct > f.size - 4 - a.padded_nonce) {
                return false;
            }
            a.nonce = f.body + 4;
            a.ciphertext = f.body + 4 + a.padded_nonce;
            a.extra = f.size - 4 - a.padded_nonce - padded_ct;
            return true;
        }
    }

    // ------------------------------------------------------------ the AEADs
    bool NtsAead::set(uint16_t aead, const uint8_t* key, size_t n) {
        siv.reset();
        gcm.reset();
        id = 0;
        if (key_size(aead) == 0 || n != key_size(aead)) {
            return false;
        }
        span<const byte> k(reinterpret_cast<const byte*>(key), n);
        if (aead == NtsAeadSivCmac256) {
            siv.emplace(k);
        } else {
            gcm.emplace(k);
        }
        id = aead;
        return true;
    }

    void NtsAead::seal(const uint8_t* nonce, size_t nonce_size, const uint8_t* aad, size_t aad_size, const uint8_t* in, size_t n, uint8_t* out) const {
        span<const byte> no(reinterpret_cast<const byte*>(nonce), nonce_size);
        span<const byte> ad(reinterpret_cast<const byte*>(aad), aad_size);
        span<const byte> pt(reinterpret_cast<const byte*>(in), n);
        span<byte> o(reinterpret_cast<byte*>(out), n + 16);
        if (siv) {
            siv->seal_to(o, no, pt, ad);
        } else {
            gcm->seal_to(o, no, pt, ad);
        }
    }

    bool NtsAead::open(const uint8_t* nonce, size_t nonce_size, const uint8_t* aad, size_t aad_size, const uint8_t* in, size_t n, uint8_t* out) const {
        if (n < 16 || !ready()) {
            return false;
        }
        span<const byte> no(reinterpret_cast<const byte*>(nonce), nonce_size);
        span<const byte> ad(reinterpret_cast<const byte*>(aad), aad_size);
        span<const byte> ct(reinterpret_cast<const byte*>(in), n);
        span<byte> o(reinterpret_cast<byte*>(out), n - 16);
        if (siv) {
            return bool(siv->open_to(o, no, ct, ad));
        }
        if (nonce_size != crypto::aes_gcm_siv::nonce_size) {
            return false;
        }
        return bool(gcm->open_to(o, no, ct, ad));
    }

    // ------------------------------------------------------------ NTS-KE records
    bool nts_ke_next(const uint8_t* p, size_t n, size_t& at, NtsKeRecord& r) noexcept {
        if (at > n || n - at < 4) {
            return false;
        }
        const size_t size = be16(p + at + 2);
        if (n - at - 4 < size) {
            return false;
        }
        r.critical = (p[at] & 0x80) != 0;
        r.type = uint16_t(be16(p + at) & 0x7FFF);
        r.body = p + at + 4;
        r.size = size;
        at += 4 + size;
        return true;
    }

    size_t nts_ke_end(const uint8_t* p, size_t n, size_t& from) noexcept {
        size_t at = from;
        NtsKeRecord r;
        while (nts_ke_next(p, n, at, r)) {
            if (r.type == NtsKeEnd && r.size == 0) {
                return at;   // §4.1.1: End of Message has an empty body (one with a body is no end, and malformed)
            }
            from = at;
        }
        return 0;
    }

    void nts_ke_put(std::string& out, bool critical, uint16_t type, const void* body, size_t size) {
        uint8_t h[4];
        put16(h, uint16_t((critical ? 0x8000 : 0) | (type & 0x7FFF)));
        put16(h + 2, uint16_t(size));
        out.append(reinterpret_cast<const char*>(h), 4);
        if (size) {
            out.append(static_cast<const char*>(body), size);
        }
    }

    void nts_ke_put16(std::string& out, bool critical, uint16_t type, uint16_t value) {
        uint8_t b[2];
        put16(b, value);
        nts_ke_put(out, critical, type, b, 2);
    }

    std::string nts_ke_request(const std::vector<uint16_t>& aeads) {
        std::string out;
        nts_ke_put16(out, true, NtsKeNextProtocol, NtsProtocolNtpv4);
        std::string list;
        for (uint16_t a : aeads) {
            uint8_t b[2];
            put16(b, a);
            list.append(reinterpret_cast<const char*>(b), 2);
        }
        nts_ke_put(out, true, NtsKeAead, list.data(), list.size());
        nts_ke_put(out, true, NtsKeEnd, nullptr, 0);
        return out;
    }

    expected<NtsKeResult, io::error> nts_ke_read_response(const uint8_t* p, size_t n, const std::vector<uint16_t>& offered) {
        NtsKeResult out;
        size_t at = 0;
        NtsKeRecord r;
        int next_protocols = 0, aeads = 0, servers = 0, ports = 0;
        bool ntpv4 = false, ended = false;
        while (!ended && nts_ke_next(p, n, at, r)) {
            switch (r.type) {
                case NtsKeEnd:
                    if (r.size != 0) {
                        return unexpected(ke_error("an End of Message with a body"));
                    }
                    ended = true;
                    break;
                case NtsKeNextProtocol:
                    if (++next_protocols > 1 || r.size % 2) {
                        return unexpected(ke_error("a malformed NTS Next Protocol Negotiation record"));
                    }
                    for (size_t i = 0; i < r.size; i += 2) {
                        if (be16(r.body + i) == NtsProtocolNtpv4) {
                            ntpv4 = true;
                        } else {
                            return unexpected(ke_error("a protocol the client did not offer"));
                        }
                    }
                    break;
                case NtsKeError:
                    return unexpected(ke_error("the server's error " + std::to_string(r.size == 2 ? be16(r.body) : -1)));
                case NtsKeWarning:
                    return unexpected(ke_error("the server's warning " + std::to_string(r.size == 2 ? be16(r.body) : -1)));
                case NtsKeAead:
                    if (++aeads > 1 || r.size > 2 || r.size % 2) {
                        return unexpected(ke_error("a malformed AEAD Algorithm Negotiation record"));
                    }
                    if (r.size == 2) {
                        out.aead = be16(r.body);
                    }
                    break;
                case NtsKeCookie:
                    if (r.size == 0 || r.size > NtsMaxCookie) {
                        return unexpected(ke_error("a cookie of " + std::to_string(r.size) + " bytes"));
                    }
                    if (out.cookies.size() < NtsCookiesHeld) {
                        out.cookies.emplace_back(reinterpret_cast<const char*>(r.body), r.size);
                    }
                    break;
                case NtsKeServer:
                    if (++servers > 1 || r.size == 0 || r.size > 255) {
                        return unexpected(ke_error("a malformed NTPv4 Server Negotiation record"));
                    }
                    out.server.assign(reinterpret_cast<const char*>(r.body), r.size);
                    for (char c : out.server) {
                        if (c <= ' ' || c > '~') {
                            return unexpected(ke_error("an NTPv4 server name outside ASCII"));
                        }
                    }
                    break;
                case NtsKePortRecord:
                    if (++ports > 1 || r.size != 2) {
                        return unexpected(ke_error("a malformed NTPv4 Port Negotiation record"));
                    }
                    out.port = be16(r.body);
                    break;
                default:
                    if (r.critical) {
                        return unexpected(ke_error("an unknown critical record " + std::to_string(r.type)));
                    }
                    break;
            }
        }
        if (!ended) {
            return unexpected(ke_error("a response without End of Message"));
        }
        if (next_protocols != 1 || !ntpv4) {
            return unexpected(ke_error("no NTPv4 in common"));
        }
        bool known = false;
        for (uint16_t a : offered) {
            known = known || a == out.aead;
        }
        if (aeads != 1 || out.aead == 0 || !known) {
            return unexpected(ke_error("no AEAD in common"));
        }
        if (out.cookies.empty()) {
            return unexpected(ke_error("no cookie"));
        }
        return out;
    }

    NtsKeRequest nts_ke_read_request(const uint8_t* p, size_t n) noexcept {
        NtsKeRequest out;
        size_t at = 0;
        NtsKeRecord r;
        int next_protocols = 0, aeads = 0, servers = 0, ports = 0;
        bool ended = false;
        while (!ended && nts_ke_next(p, n, at, r)) {
            switch (r.type) {
                case NtsKeEnd:
                    ended = r.size == 0;
                    if (!ended) {
                        out.error = 1;
                        return out;
                    }
                    break;
                case NtsKeNextProtocol:
                    if (++next_protocols > 1 || r.size == 0 || r.size % 2) {
                        out.error = 1;
                        return out;
                    }
                    for (size_t i = 0; i < r.size; i += 2) {
                        out.ntpv4 = out.ntpv4 || be16(r.body + i) == NtsProtocolNtpv4;
                    }
                    break;
                case NtsKeAead:
                    if (++aeads > 1 || r.size == 0 || r.size % 2) {
                        out.error = 1;
                        return out;
                    }
                    // the client's preference honoured: its first of the two we have
                    for (size_t i = 0; i < r.size && out.aead == 0; i += 2) {
                        const uint16_t a = be16(r.body + i);
                        if (a == NtsAeadSivCmac256 || a == NtsAeadGcmSiv128) {
                            out.aead = a;
                        }
                    }
                    break;
                case NtsKeError:
                case NtsKeWarning:
                case NtsKeCookie:
                    out.error = 1;   // §4.1.3, §4.1.4, §4.1.6: never in a request
                    return out;
                case NtsKeServer:
                    if (++servers > 1) {
                        out.error = 1;
                        return out;
                    }
                    break;
                case NtsKePortRecord:
                    if (++ports > 1 || r.size != 2) {
                        out.error = 1;
                        return out;
                    }
                    break;
                default:
                    if (r.critical) {
                        out.error = 0;
                        return out;
                    }
                    break;
            }
        }
        if (!ended || next_protocols != 1 || (out.ntpv4 && aeads != 1)) {
            out.error = 1;
        }
        return out;
    }

    // ------------------------------------------------------------ cookies
    NtsCookieKeysState::~NtsCookieKeysState() {
        if (!secret.empty()) {
            crypto::detail::secure_zero(secret.data(), secret.size());
        }
    }

    uint32_t nts_period(const NtsCookieKeysState& k, int64_t now_ns) noexcept {
        const int64_t p = now_ns <= 0 ? 0 : now_ns / k.period_ns;
        return uint32_t(p) + k.rotated;
    }

    namespace {
        // The slot of the key `id`, made when it may be (derived keys always, random keys only the current
        // one); null for an id it has no key of. Called under the lock
        crypto::aes_siv* key_of(NtsCookieKeysState& k, uint32_t id, uint32_t current) {
            if (id > current || current - id > 2) {
                return nullptr;   // a period not started (an id ahead of the clock), or past the two kept
            }
            for (auto& s : k.slots) {
                if (s.used && s.id == id) {
                    return s.key.get();
                }
            }
            if (!k.derived && id != current) {
                return nullptr;   // a random key gone (or never made: the process started after its period)
            }
            uint8_t raw[32];
            if (k.derived) {
                uint8_t info[24] = {'s', 'g', 'c', 'l', ' ', 'n', 't', 's', ' ', 'c', 'o', 'o', 'k', 'i', 'e', ' ', 'k', 'e', 'y', ' '};
                info[20] = uint8_t(id >> 24);
                info[21] = uint8_t(id >> 16);
                info[22] = uint8_t(id >> 8);
                info[23] = uint8_t(id);
                crypto::hkdf<crypto::sha256>::derive_to(span<byte>(reinterpret_cast<byte*>(raw), 32), span<const byte>(),
                                                        span<const byte>(k.secret.data(), k.secret.size()),
                                                        span<const byte>(reinterpret_cast<const byte*>(info), sizeof info));
            } else {
                crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), 32));
            }
            // the slot of the oldest id (or an unused one)
            NtsCookieKeysState::Slot* victim = &k.slots[0];
            for (auto& s : k.slots) {
                if (!s.used) {
                    victim = &s;
                    break;
                }
                if (s.id < victim->id) {
                    victim = &s;
                }
            }
            victim->used = true;
            victim->id = id;
            victim->key = std::make_unique<crypto::aes_siv>(span<const byte>(reinterpret_cast<const byte*>(raw), 32));
            crypto::detail::secure_zero(raw, sizeof raw);
            return victim->key.get();
        }
    }

    std::string nts_cookie_seal(NtsCookieKeysState& k, int64_t now_ns, uint16_t aead, const uint8_t* c2s, const uint8_t* s2c, size_t key_size) {
        uint8_t plain[4 + 64];
        put16(plain, aead);
        plain[2] = plain[3] = 0;
        sgcl::detail::copy_bytes(plain + 4, c2s, key_size);
        sgcl::detail::copy_bytes(plain + 4 + key_size, s2c, key_size);
        const size_t pn = 4 + 2 * key_size;
        std::string out(4 + 16 + 16 + pn, '\0');
        uint8_t* o = reinterpret_cast<uint8_t*>(out.data());
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(o + 4), 16));
        {
            std::lock_guard<std::mutex> g(k.m);
            const uint32_t id = nts_period(k, now_ns);
            o[0] = uint8_t(id >> 24);
            o[1] = uint8_t(id >> 16);
            o[2] = uint8_t(id >> 8);
            o[3] = uint8_t(id);
            crypto::aes_siv* key = key_of(k, id, id);
            key->seal_to(span<byte>(reinterpret_cast<byte*>(o + 20), 16 + pn), span<const byte>(reinterpret_cast<const byte*>(o + 4), 16),
                         span<const byte>(reinterpret_cast<const byte*>(plain), pn), span<const byte>(reinterpret_cast<const byte*>(o), 4));
        }
        crypto::detail::secure_zero(plain, sizeof plain);
        return out;
    }

    bool nts_cookie_open(NtsCookieKeysState& k, int64_t now_ns, const uint8_t* cookie, size_t n, uint16_t& aead, uint8_t* c2s, uint8_t* s2c, size_t& key_size) {
        // the two layouts this server makes: SIV-CMAC-256's 104 bytes, GCM-SIV-128's 72
        if (n != 4 + 16 + 16 + 4 + 64 && n != 4 + 16 + 16 + 4 + 32) {
            return false;
        }
        const uint32_t id = uint32_t(cookie[0]) << 24 | uint32_t(cookie[1]) << 16 | uint32_t(cookie[2]) << 8 | cookie[3];
        uint8_t plain[4 + 64];
        const size_t pn = n - 36;
        bool ok = false;
        {
            std::lock_guard<std::mutex> g(k.m);
            crypto::aes_siv* key = key_of(k, id, nts_period(k, now_ns));
            if (key) {
                ok = bool(key->open_to(span<byte>(reinterpret_cast<byte*>(plain), pn), span<const byte>(reinterpret_cast<const byte*>(cookie + 4), 16),
                                       span<const byte>(reinterpret_cast<const byte*>(cookie + 20), n - 20), span<const byte>(reinterpret_cast<const byte*>(cookie), 4)));
            }
        }
        if (ok) {
            aead = be16(plain);
            key_size = NtsAead::key_size(aead);
            ok = key_size != 0 && pn == 4 + 2 * key_size;
            if (ok) {
                sgcl::detail::copy_bytes(c2s, plain + 4, key_size);
                sgcl::detail::copy_bytes(s2c, plain + 4 + key_size, key_size);
            }
        }
        crypto::detail::secure_zero(plain, sizeof plain);
        return ok;
    }

    // ------------------------------------------------------------ the NTP packets
    bool nts_fields(const uint8_t* p, size_t n, size_t start, std::vector<NtsField>& out, size_t max) {
        out.clear();
        size_t at = start;
        while (at < n) {
            if (out.size() >= max || n - at < 4) {
                return false;
            }
            const size_t len = be16(p + at + 2);
            if (len < 4 || len % 4 || len > n - at) {
                return false;
            }
            NtsField f;
            f.type = be16(p + at);
            f.at = at;
            f.length = len;
            f.body = p + at + 4;
            f.size = len - 4;
            out.push_back(f);
            at += len;
        }
        return true;
    }

    size_t nts_request(uint8_t* out, size_t cap, uint64_t transmit, const uint8_t* uid, const std::string& cookie, size_t placeholders, const NtsAead& c2s) {
        const size_t cookie_len = 4 + pad4(cookie.size());
        const size_t nonce = NtsAead::nonce_size(c2s.id);
        const size_t auth = 4 + 4 + pad4(nonce) + 16;
        const size_t total = 48 + 4 + NtsUniqueIdSize + cookie_len * (1 + placeholders) + auth;
        if (total > cap || !c2s.ready()) {
            return 0;
        }
        ntp_request(out, transmit);
        size_t at = put_field(out, 48, NtsEfUniqueId, uid, NtsUniqueIdSize);
        at = put_field(out, at, NtsEfCookie, cookie.data(), cookie.size());
        for (size_t i = 0; i < placeholders; ++i) {
            at = put_field(out, at, NtsEfPlaceholder, nullptr, 0);
            sgcl::detail::fill_bytes(out + at, 0, cookie_len - 4);   // a body of the cookie's length, zeros (§5.5)
            put16(out + at - 2, uint16_t(cookie_len));
            at += cookie_len - 4;
        }
        const size_t aad = at;
        put16(out + at, NtsEfAuthenticator);
        put16(out + at + 2, uint16_t(auth));
        put16(out + at + 4, uint16_t(nonce));
        put16(out + at + 6, 16);
        uint8_t* n = out + at + 8;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(n), nonce));
        sgcl::detail::fill_bytes(n + nonce, 0, pad4(nonce) - nonce);
        c2s.seal(n, nonce, out, aad, nullptr, 0, n + pad4(nonce));
        return total;
    }

    expected<NtsReply, io::error> nts_read_reply(const uint8_t* p, size_t n, const uint8_t* uid, const NtsAead& s2c) {
        if (n < 48) {
            return unexpected(not_authenticated());
        }
        std::vector<NtsField> fields;
        if (!nts_fields(p, n, 48, fields)) {
            return unexpected(not_authenticated());
        }
        const NtsField* id = nullptr;
        const NtsField* auth = nullptr;
        for (auto& f : fields) {
            if (f.type == NtsEfUniqueId && !id && !auth) {
                id = &f;
            } else if (f.type == NtsEfAuthenticator && !auth) {
                auth = &f;
            }
        }
        if (!id || id->size != NtsUniqueIdSize || std::memcmp(id->body, uid, NtsUniqueIdSize) != 0) {
            return unexpected(not_authenticated());
        }
        NtsReply out;
        if (!auth) {
            // a Kiss-o'-Death NTSN echoing the UID (§5.7)
            if (p[1] == 0 && std::memcmp(p + 12, "NTSN", 4) == 0 && (p[0] & 7) == 4) {
                out.nak = true;
                return out;
            }
            return unexpected(not_authenticated());
        }
        Authenticator a;
        if (!read_authenticator(*auth, a) || a.ciphertext_size < 16) {
            return unexpected(not_authenticated());
        }
        std::vector<uint8_t> plain(a.ciphertext_size - 16);
        if (!s2c.open(a.nonce, a.nonce_size, p, auth->at, a.ciphertext, a.ciphertext_size, plain.data())) {
            return unexpected(not_authenticated());
        }
        std::vector<NtsField> inner;
        if (!nts_fields(plain.data(), plain.size(), 0, inner, NtsCookiesHeld + 8)) {
            return unexpected(not_authenticated());
        }
        for (auto& f : inner) {
            if (f.type == NtsEfCookie && f.size > 0 && f.size <= NtsMaxCookie && out.cookies.size() < NtsCookiesHeld) {
                out.cookies.emplace_back(reinterpret_cast<const char*>(f.body), f.size);
            }
        }
        return out;
    }

    bool nts_request_has_nts(const uint8_t* in, size_t n) noexcept {
        if (n <= 48) {
            return false;
        }
        size_t at = 48;
        while (n - at >= 4) {
            const uint16_t type = be16(in + at);
            const size_t len = be16(in + at + 2);
            if (type == NtsEfUniqueId || type == NtsEfCookie || type == NtsEfAuthenticator || type == NtsEfPlaceholder) {
                return true;
            }
            if (len < 4 || len % 4 || len > n - at) {
                return false;
            }
            at += len;
        }
        return false;
    }

    size_t nts_answer(const uint8_t* in, size_t n, uint8_t* out, size_t cap, const NtpServerSettings& s, NtsCookieKeysState& keys, int64_t t2, int64_t t3) {
        if (n < 48 || cap < n || ((in[0] >> 3) & 7) != 4) {
            return 0;   // NTS is NTPv4's alone
        }
        std::vector<NtsField> fields;
        if (!nts_fields(in, n, 48, fields)) {
            return 0;
        }
        const NtsField* id = nullptr;
        const NtsField* cookie = nullptr;
        const NtsField* auth = nullptr;
        size_t placeholders = 0;
        for (auto& f : fields) {
            if (auth) {
                break;   // after the Authenticator: neither authenticated nor read (§5.7)
            }
            if (f.type == NtsEfUniqueId) {
                if (id) {
                    return 0;
                }
                id = &f;
            } else if (f.type == NtsEfCookie) {
                if (cookie) {
                    return 0;
                }
                cookie = &f;
            } else if (f.type == NtsEfPlaceholder) {
                ++placeholders;
            } else if (f.type == NtsEfAuthenticator) {
                auth = &f;
            }
        }
        if (!id || id->size < NtsUniqueIdSize) {
            return 0;   // nothing to answer a NAK with: dropped
        }
        const size_t header = ntp_answer(in, n, out, s, t2, t3);
        if (header != 48) {
            return 0;
        }
        size_t at = put_field(out, 48, NtsEfUniqueId, id->body, id->size);
        auto nak = [&]() -> size_t {
            // Kiss-o'-Death NTSN (§5.7, RFC 5905 §7.4): LI 3, stratum 0, the code as reference, the UID echoed
            out[0] = uint8_t(3 << 6 | (out[0] & 0x3F));
            out[1] = 0;
            std::memcpy(out + 12, "NTSN", 4);
            return at;
        };
        Authenticator a;
        if (!cookie || !auth || !read_authenticator(*auth, a)) {
            return nak();
        }
        uint16_t aead = 0;
        uint8_t c2s_key[32], s2c_key[32];
        size_t key_size = 0;
        if (!nts_cookie_open(keys, t2, cookie->body, cookie->size, aead, c2s_key, s2c_key, key_size)) {
            return nak();
        }
        // §5.6: a request's nonce, with its additional padding, at least N_REQ
        if (a.padded_nonce + a.extra < NtsAead::nonce_required(aead) || a.ciphertext_size < 16) {
            crypto::detail::secure_zero(c2s_key, sizeof c2s_key);
            crypto::detail::secure_zero(s2c_key, sizeof s2c_key);
            return 0;
        }
        NtsAead c2s, s2c;
        c2s.set(aead, c2s_key, key_size);
        s2c.set(aead, s2c_key, key_size);
        std::vector<uint8_t> plain(a.ciphertext_size - 16);
        const bool ok = c2s.open(a.nonce, a.nonce_size, in, auth->at, a.ciphertext, a.ciphertext_size, plain.data());
        if (!ok) {
            crypto::detail::secure_zero(c2s_key, sizeof c2s_key);
            crypto::detail::secure_zero(s2c_key, sizeof s2c_key);
            return nak();
        }
        // placeholders inside the encrypted part count too (§5.7: they MAY be encrypted); each must have the
        // cookie's length (§5.5)
        std::vector<NtsField> inner;
        if (nts_fields(plain.data(), plain.size(), 0, inner, 16)) {
            for (auto& f : inner) {
                placeholders += f.type == NtsEfPlaceholder ? 1 : 0;
            }
        }
        size_t valid = 0;
        for (auto& f : fields) {
            if (&f == auth) {
                break;
            }
            valid += f.type == NtsEfPlaceholder && f.size == cookie->size ? 1 : 0;
        }
        for (auto& f : inner) {
            valid += f.type == NtsEfPlaceholder && f.size == cookie->size ? 1 : 0;
        }
        (void)placeholders;
        // the answer: 1 + valid placeholders new cookies (at most 8), never past the request's size
        const size_t nonce = NtsAead::nonce_size(aead);
        const size_t one = 4 + pad4(4 + 16 + 16 + 4 + 2 * key_size);
        size_t count = 1 + (valid < NtsCookiesHeld - 1 ? valid : NtsCookiesHeld - 1);
        while (count > 1 && at + 8 + pad4(nonce) + count * one + 16 > n) {
            --count;
        }
        std::vector<uint8_t> cookies(count * one);
        size_t c = 0;
        for (size_t i = 0; i < count; ++i) {
            std::string fresh = nts_cookie_seal(keys, t2, aead, c2s_key, s2c_key, key_size);
            c = put_field(cookies.data(), c, NtsEfCookie, fresh.data(), fresh.size());
        }
        crypto::detail::secure_zero(c2s_key, sizeof c2s_key);
        crypto::detail::secure_zero(s2c_key, sizeof s2c_key);
        const size_t auth_len = 8 + pad4(nonce) + pad4(c + 16);
        if (at + auth_len > cap) {
            return 0;
        }
        const size_t aad = at;
        put16(out + at, NtsEfAuthenticator);
        put16(out + at + 2, uint16_t(auth_len));
        put16(out + at + 4, uint16_t(nonce));
        put16(out + at + 6, uint16_t(c + 16));
        uint8_t* no = out + at + 8;
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(no), nonce));
        sgcl::detail::fill_bytes(no + nonce, 0, pad4(nonce) - nonce);
        s2c.seal(no, nonce, out, aad, cookies.data(), c, no + pad4(nonce));
        sgcl::detail::fill_bytes(no + pad4(nonce) + c + 16, 0, pad4(c + 16) - (c + 16));
        return at + auth_len;
    }
}
