//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// SNMP's messages and USM (src/net/snmp/detail/message.h), written from RFC
// 3412, 3414, 3416, 3417, 3826 and 7860
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/crypto/detail/bytes.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/asn1.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/snmp/value.h>
#include <src/net/snmp/detail/ber.h>
#include <src/net/snmp/detail/message.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/detail/aes_core.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/crypto/sha1.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/crypto/sha512.h>
#include <src/crypto/detail/wiped.h>

#include <sgcl/core/detail/bytes.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace sgcl::inline v1::net::snmp::detail {
    namespace {
        using encoding::detail::Asn1Access;

        // ------------------------------------------------------------ hashes and MACs by auth protocol
        // f called with the auth protocol's hasher type (std::type_identity<H>)
        template<class F>
        decltype(auto) with_hash(snmp::auth a, F&& f) {
            switch (a) {
                case snmp::auth::sha224: return f(std::type_identity<crypto::sha224>());
                case snmp::auth::sha256: return f(std::type_identity<crypto::sha256>());
                case snmp::auth::sha384: return f(std::type_identity<crypto::sha384>());
                case snmp::auth::sha512: return f(std::type_identity<crypto::sha512>());
                default: return f(std::type_identity<crypto::sha1>());
            }
        }

        // The hash of what feed(h) gives, finished in place straight into the secret_bytes it returns (every
        // digest here is a key or a step of one): no value(), which would copy the hasher and leave the copy,
        // and the hasher, which holds the chaining state and the last block's bytes (a password's, Ku's), zeroed
        // on its way out (Wiped). Where the compression keeps its message schedule in memory (the fallback roads
        // of DESIGN 588, as hmac.h), the stack under this frame is zeroed after it too: twice hmac's depth, since
        // the blocks are compressed under feed's frame and the stream's, one level deeper than hmac's
        template<class H, class Feed>
        crypto::secret_bytes hash_secret(Feed&& feed) {
            crypto::secret_bytes out(H::digest_size);
            {
                crypto::detail::Wiped<H> h;
                feed(*h);
                crypto::detail::HashAccess::finish(*h, reinterpret_cast<unsigned char*>(out.as_span().data()));
            }
            constexpr int fixed = crypto::detail::HashAccess::stack_cleared_fixed<H>();
            if constexpr (fixed != 0) {
                if (fixed == 1 || crypto::detail::HashAccess::stack_cleared<H>()) {
                    crypto::detail::secure_zero_stack<2 * crypto::detail::compression_stack>();
                }
            }
            return out;
        }

        crypto::secret_bytes digest(snmp::auth a, const uint8_t* p1, size_t n1, const uint8_t* p2 = nullptr, size_t n2 = 0, const uint8_t* p3 = nullptr,
                                    size_t n3 = 0) {
            return with_hash(a, [&]<class H>(std::type_identity<H>) {
                return hash_secret<H>([&](H& h) {
                    h.update(span<const byte>(reinterpret_cast<const byte*>(p1), n1));
                    if (n2) {
                        h.update(span<const byte>(reinterpret_cast<const byte*>(p2), n2));
                    }
                    if (n3) {
                        h.update(span<const byte>(reinterpret_cast<const byte*>(p3), n3));
                    }
                });
            });
        }

        const uint8_t* u8(const crypto::secret_bytes& b) noexcept {
            return reinterpret_cast<const uint8_t*>(b.as_span().data());
        }

        void mac_of(snmp::auth a, const crypto::secret_bytes& key, const uint8_t* m, size_t n, uint8_t* out) {
            const span<const byte> k = key.as_span();
            const span<const byte> d(reinterpret_cast<const byte*>(m), n);
            auto run = [&](auto mac) {
                mac.update(d);
                auto v = mac.value();
                sgcl::detail::copy_bytes(out, v.data(), v.size());
                crypto::detail::secure_zero(v.data(), v.size());
            };
            switch (a) {
                case snmp::auth::sha224: run(crypto::hmac<crypto::sha224>(k)); break;
                case snmp::auth::sha256: run(crypto::hmac<crypto::sha256>(k)); break;
                case snmp::auth::sha384: run(crypto::hmac<crypto::sha384>(k)); break;
                case snmp::auth::sha512: run(crypto::hmac<crypto::sha512>(k)); break;
                default: run(crypto::hmac<crypto::sha1>(k)); break;
            }
        }

        bool octets(const BerItem& it, std::vector<uint8_t>& out, size_t max) {
            if (it.tag != ber::octet_string || it.n > max) {
                return false;
            }
            out.assign(it.p, it.p + it.n);
            return true;
        }

        bool text(const BerItem& it, std::string& out, size_t max) {
            if (it.tag != ber::octet_string || it.n > max) {
                return false;
            }
            out.assign(reinterpret_cast<const char*>(it.p), it.n);
            return true;
        }
    }

    // ------------------------------------------------------------ values and PDUs
    void value_write(BerWriter& w, const value& v) {
        const slice<const byte> b = v.as_bytes();
        switch (v.type()) {
            case snmp::type::integer:
                w.integer(*v.as_int());
                break;
            case snmp::type::octet_string:
                w.octets(ber::octet_string, b.data(), b.size());
                break;
            case snmp::type::null:
                w.null();
                break;
            case snmp::type::object_identifier: {
                auto id = v.as_oid();
                w.octets(ber::oid, Asn1Access::oid_bytes(*id), Asn1Access::oid_size(*id));
                break;
            }
            case snmp::type::ip_address: {
                auto ip = v.as_ip();
                auto bytes = ip->bytes();
                w.octets(ber::ip_address, bytes.data() + 12, 4);
                break;
            }
            case snmp::type::counter32:
                w.unsigned_value(ber::counter32, *v.as_unsigned());
                break;
            case snmp::type::gauge32:
                w.unsigned_value(ber::gauge32, *v.as_unsigned());
                break;
            case snmp::type::timeticks:
                w.unsigned_value(ber::timeticks, *v.as_unsigned());
                break;
            case snmp::type::opaque:
                w.octets(ber::opaque, b.data(), b.size());
                break;
            case snmp::type::counter64:
                w.unsigned_value(ber::counter64, *v.as_unsigned());
                break;
            case snmp::type::no_such_object:
                w.null(ber::no_such_object);
                break;
            case snmp::type::no_such_instance:
                w.null(ber::no_such_instance);
                break;
            case snmp::type::end_of_mib_view:
                w.null(ber::end_of_mib_view);
                break;
        }
    }

    bool value_read(const BerItem& it, value& out) {
        int64_t i = 0;
        uint64_t u = 0;
        switch (it.tag) {
            case ber::integer:
                if (!ber_int(it, i) || i < -2147483648LL || i > 2147483647LL) {
                    return false;
                }
                out = value::integer(int32_t(i));
                return true;
            case ber::octet_string:
                out = value::octets(span<const byte>(reinterpret_cast<const byte*>(it.p), it.n));
                return true;
            case ber::null:
                if (it.n != 0) {
                    return false;
                }
                out = value();
                return true;
            case ber::oid: {
                oid id;
                if (!Asn1Access::oid_of(it.p, it.n, id)) {
                    return false;
                }
                out = value::object_id(id);
                return true;
            }
            case ber::ip_address:
                if (it.n != 4) {
                    return false;
                }
                out = value::ip(ip_address::v4(it.p[0], it.p[1], it.p[2], it.p[3]));
                return true;
            case ber::counter32:
            case ber::gauge32:
            case ber::timeticks:
                if (!ber_uint(it, 32, u)) {
                    return false;
                }
                out = it.tag == ber::counter32 ? value::counter32(uint32_t(u)) : it.tag == ber::gauge32 ? value::gauge32(uint32_t(u)) : value::timeticks(uint32_t(u));
                return true;
            case ber::opaque:
                out = value::opaque(span<const byte>(reinterpret_cast<const byte*>(it.p), it.n));
                return true;
            case ber::counter64:
                if (!ber_uint(it, 64, u)) {
                    return false;
                }
                out = value::counter64(u);
                return true;
            case ber::no_such_object:
            case ber::no_such_instance:
            case ber::end_of_mib_view:
                if (it.n != 0) {
                    return false;
                }
                out = value::exception(it.tag == ber::no_such_object ? snmp::type::no_such_object
                                     : it.tag == ber::no_such_instance ? snmp::type::no_such_instance
                                                                         : snmp::type::end_of_mib_view);
                return true;
            default:
                return false;
        }
    }

    void pdu_write(BerWriter& w, const SnmpPdu& p) {
        const size_t pdu = w.mark();
        const size_t list = w.mark();
        for (size_t i = p.bindings.size(); i-- > 0;) {
            const size_t vb = w.mark();
            value_write(w, p.bindings[i].value);
            const oid& name = p.bindings[i].name;
            w.octets(ber::oid, Asn1Access::oid_bytes(name), Asn1Access::oid_size(name));
            w.close(ber::sequence, vb);
        }
        w.close(ber::sequence, list);
        w.integer(p.error_index);
        w.integer(p.error_status);
        w.integer(p.request_id);
        w.close(p.type, pdu);
    }

    bool pdu_read(const BerItem& it, SnmpPdu& out, size_t max_bindings) {
        if (it.tag < ber::get || it.tag > ber::report || it.tag == 0xA4) {
            return false;   // 0xA4 is SNMPv1's Trap: no v1 here
        }
        out.type = it.tag;
        BerReader r(it.p, it.n);
        BerItem x;
        int64_t v = 0;
        if (!r.next(x) || !ber_int_in(x, -2147483648LL, SnmpMaxInt, v)) {
            return false;
        }
        out.request_id = int32_t(v);
        if (!r.next(x) || !ber_int_in(x, -2147483648LL, SnmpMaxInt, v)) {
            return false;
        }
        out.error_status = int32_t(v);
        if (!r.next(x) || !ber_int_in(x, -2147483648LL, SnmpMaxInt, v)) {
            return false;
        }
        out.error_index = int32_t(v);
        BerItem list;
        if (!r.next(ber::sequence, list) || !r.empty()) {
            return false;
        }
        BerReader lr(list.p, list.n);
        out.bindings.clear();
        BerItem vb;
        while (!lr.empty()) {
            if (out.bindings.size() >= max_bindings || !lr.next(ber::sequence, vb)) {
                return false;
            }
            BerReader br(vb.p, vb.n);
            BerItem name, val;
            if (!br.next(ber::oid, name) || !br.next(val) || !br.empty()) {
                return false;
            }
            variable var;
            if (!Asn1Access::oid_of(name.p, name.n, var.name) || !value_read(val, var.value)) {
                return false;   // a name past the 63 bytes an oid holds is malformed here (sketch decision 3)
            }
            out.bindings.push_back(std::move(var));
        }
        return true;
    }

    // ------------------------------------------------------------ SNMPv2c
    std::vector<uint8_t> v2c_encode(const std::string& community, const SnmpPdu& p) {
        BerWriter w(64 + 32 * p.bindings.size());
        const size_t msg = w.mark();
        pdu_write(w, p);
        w.octets(ber::octet_string, community.data(), community.size());
        w.integer(1);
        w.close(ber::sequence, msg);
        return w.take();
    }

    int message_version(const uint8_t* m, size_t n) noexcept {
        BerReader r(m, n);
        BerItem whole, ver;
        if (!r.next(ber::sequence, whole)) {
            return -1;
        }
        BerReader in(whole.p, whole.n);
        int64_t v = 0;
        if (!in.next(ver) || !ber_int_in(ver, 0, 3, v)) {
            return -1;
        }
        return int(v);
    }

    bool v2c_decode(const uint8_t* m, size_t n, std::string& community, SnmpPdu& p) {
        BerReader r(m, n);
        BerItem whole;
        if (!r.next(ber::sequence, whole)) {
            return false;
        }
        BerReader in(whole.p, whole.n);
        BerItem ver, comm, pdu;
        int64_t v = 0;
        if (!in.next(ver) || !ber_int_in(ver, 1, 1, v) || !in.next(comm) || !text(comm, community, 255) || !in.next(pdu) || !in.empty()) {
            return false;
        }
        return pdu_read(pdu, p);
    }

    // ------------------------------------------------------------ USM keys
    size_t usm_hash_size(snmp::auth a) noexcept {
        switch (a) {
            case snmp::auth::sha224: return 28;
            case snmp::auth::sha256: return 32;
            case snmp::auth::sha384: return 48;
            case snmp::auth::sha512: return 64;
            case snmp::auth::sha1: return 20;
            default: return 0;
        }
    }

    size_t usm_mac_size(snmp::auth a) noexcept {
        switch (a) {
            case snmp::auth::sha1: return 12;      // RFC 3414: HMAC-SHA-96
            case snmp::auth::sha224: return 16;    // RFC 7860 §4.2: usmHMAC128SHA224AuthProtocol
            case snmp::auth::sha256: return 24;    // usmHMAC192SHA256AuthProtocol
            case snmp::auth::sha384: return 32;    // usmHMAC256SHA384AuthProtocol
            case snmp::auth::sha512: return 48;    // usmHMAC384SHA512AuthProtocol
            default: return 0;
        }
    }

    size_t usm_priv_key_size(snmp::privacy p) noexcept {
        switch (p) {
            case snmp::privacy::aes128: return 16;
            case snmp::privacy::aes192:
            case snmp::privacy::aes192_cisco: return 24;
            case snmp::privacy::aes256:
            case snmp::privacy::aes256_cisco: return 32;
            default: return 0;
        }
    }

    bool usm_password_key(snmp::auth a, std::string_view password, crypto::secret_bytes& out) {
        if (password.size() < 8) {
            return false;   // RFC 3414 §11.2; and an empty one would divide by its length
        }
        // RFC 3414 A.2: the password repeated to 1 048 576 bytes, hashed 64 bytes at a time from one chunk;
        // the password is read where it lies (the view), never copied but into the chunk, which is zeroed, and
        // the hasher, zeroed by hash_secret
        out = with_hash(a, [&]<class H>(std::type_identity<H>) {
            return hash_secret<H>([&](H& h) {
                uint8_t chunk[64];
                size_t at = 0;
                for (size_t done = 0; done < 1048576; done += 64) {
                    for (size_t i = 0; i < 64; ++i) {
                        chunk[i] = uint8_t(password[at]);
                        at = at + 1 == password.size() ? 0 : at + 1;
                    }
                    h.update(span<const byte>(reinterpret_cast<const byte*>(chunk), 64));
                }
                crypto::detail::secure_zero(chunk, sizeof chunk);
            });
        });
        return true;
    }

    crypto::secret_bytes usm_localize(snmp::auth a, const crypto::secret_bytes& ku, const uint8_t* engine, size_t engine_size) {
        return digest(a, u8(ku), ku.size(), engine, engine_size, u8(ku), ku.size());
    }

    crypto::secret_bytes usm_priv_key(snmp::auth a, snmp::privacy p, const crypto::secret_bytes& priv_ku, const uint8_t* engine, size_t engine_size) {
        const size_t need = usm_priv_key_size(p);
        crypto::secret_bytes key = usm_localize(a, priv_ku, engine, engine_size);
        while (key.size() < need) {
            crypto::secret_bytes more;
            if (p == snmp::privacy::aes192_cisco || p == snmp::privacy::aes256_cisco) {
                // draft-reeder-snmpv3-usm-3desede §2.1: the key so far used as a password (read in place), made a
                // key and localized
                crypto::secret_bytes ku2;
                usm_password_key(a, std::string_view(reinterpret_cast<const char*>(u8(key)), key.size()), ku2);
                more = usm_localize(a, ku2, engine, engine_size);
            } else {
                // draft-blumenthal-aes-usm §3.1.2.1: the hash of the key so far appended
                more = digest(a, u8(key), key.size());
            }
            const size_t had = key.size();
            key.resize(had + more.size());   // the first `had` bytes kept, the tail zero until written
            sgcl::detail::copy_bytes(key.as_span().data() + had, more.as_span().data(), more.size());
        }
        if (key.size() > need) {
            key.resize(need);   // the bytes dropped are zeroed by the shrink
        }
        return key;
    }

    void usm_aes_cfb(const crypto::secret_bytes& key, const uint8_t iv[16], uint8_t* data, size_t n, bool encrypt) {
        crypto::detail::AesEncryptKey k;
        crypto::detail::aes_setup(k, u8(key), key.size());
        uint8_t reg[16], ks[16];
        std::memcpy(reg, iv, 16);
        for (size_t at = 0; at < n; at += 16) {
            crypto::detail::aes_encrypt_block(k, reg, ks);
            const size_t m = n - at < 16 ? n - at : 16;
            for (size_t i = 0; i < m; ++i) {
                const uint8_t c = encrypt ? uint8_t(data[at + i] ^ ks[i]) : data[at + i];
                data[at + i] = uint8_t(data[at + i] ^ ks[i]);
                reg[i] = c;
            }
        }
        crypto::detail::secure_zero_object(k);
        crypto::detail::secure_zero(reg, sizeof reg);
        crypto::detail::secure_zero(ks, sizeof ks);
    }

    // ------------------------------------------------------------ SNMPv3
    std::vector<uint8_t> v3_encode(const SnmpV3& m, const UsmKeys* keys, uint64_t salt) {
        const bool auth = (m.flags & SnmpFlagAuth) && keys && keys->auth != snmp::auth::none;
        const bool priv = auth && (m.flags & SnmpFlagPriv) && keys->privacy != snmp::privacy::none;
        BerWriter w(256 + 32 * m.pdu.bindings.size());
        const size_t whole = w.mark();
        // msgData: the ScopedPDU, or its encryption as an OCTET STRING
        const size_t scoped = w.mark();
        pdu_write(w, m.pdu);
        w.octets(ber::octet_string, m.context_name.data(), m.context_name.size());
        w.octets(ber::octet_string, m.context_engine.data(), m.context_engine.size());
        w.close(ber::sequence, scoped);
        uint8_t salt_bytes[8] = {};
        if (priv) {
            for (int i = 0; i < 8; ++i) {
                salt_bytes[i] = uint8_t(salt >> (56 - 8 * i));
            }
            // RFC 3826 §3.1.2.1: IV = engineBoots || engineTime || salt
            uint8_t iv[16];
            for (int i = 0; i < 4; ++i) {
                iv[i] = uint8_t(m.boots >> (24 - 8 * i));
                iv[4 + i] = uint8_t(m.time >> (24 - 8 * i));
            }
            std::memcpy(iv + 8, salt_bytes, 8);
            usm_aes_cfb(keys->priv_key, iv, w.data(), w.size() - scoped, true);
            w.header(ber::octet_string, w.size() - scoped);
        }
        // msgSecurityParameters: an OCTET STRING of the USM SEQUENCE; the auth parameters zeroed, filled after
        const size_t params = w.mark();
        const size_t usm = w.mark();
        w.octets(ber::octet_string, salt_bytes, priv ? 8 : 0);
        const size_t mac_size = auth ? usm_mac_size(keys->auth) : 0;
        std::vector<uint8_t> zeros(mac_size, 0);
        w.raw(zeros.data(), mac_size);
        const size_t mac_end = w.mark();   // the MAC's last byte counted from the end
        w.header(ber::octet_string, mac_size);
        w.octets(ber::octet_string, m.user.data(), m.user.size());
        w.integer(int64_t(m.time));
        w.integer(int64_t(m.boots));
        w.octets(ber::octet_string, m.engine_id.data(), m.engine_id.size());
        w.close(ber::sequence, usm);
        w.close(ber::octet_string, params);
        // msgGlobalData
        const size_t global = w.mark();
        w.integer(3);   // USM
        const uint8_t flags = uint8_t((m.flags & SnmpFlagReportable) | (auth ? SnmpFlagAuth : 0) | (priv ? SnmpFlagPriv : 0));
        w.octets(ber::octet_string, &flags, 1);
        w.integer(m.max_size);
        w.integer(m.msg_id);
        w.close(ber::sequence, global);
        w.integer(3);
        w.close(ber::sequence, whole);
        std::vector<uint8_t> out = w.take();
        if (auth) {
            uint8_t mac[64];
            mac_of(keys->auth, keys->auth_key, out.data(), out.size(), mac);
            sgcl::detail::copy_bytes(out.data() + out.size() - mac_end, mac, mac_size);
            crypto::detail::secure_zero(mac, sizeof mac);
        }
        return out;
    }

    bool v3_parse(const uint8_t* m, size_t n, SnmpV3Head& out) {
        BerReader r(m, n);
        BerItem whole;
        if (!r.next(ber::sequence, whole) || !r.empty()) {
            return false;
        }
        BerReader in(whole.p, whole.n);
        BerItem x;
        int64_t v = 0;
        if (!in.next(x) || !ber_int_in(x, 3, 3, v)) {
            return false;
        }
        // msgGlobalData
        BerItem global;
        if (!in.next(ber::sequence, global)) {
            return false;
        }
        BerReader g(global.p, global.n);
        if (!g.next(x) || !ber_int_in(x, 0, SnmpMaxInt, v)) {
            return false;
        }
        out.msg_id = int32_t(v);
        if (!g.next(x) || !ber_int_in(x, 484, SnmpMaxInt, v)) {
            return false;
        }
        out.max_size = int32_t(v);
        if (!g.next(ber::octet_string, x) || x.n != 1) {
            return false;
        }
        out.flags = x.p[0];
        if ((out.flags & SnmpFlagPriv) && !(out.flags & SnmpFlagAuth)) {
            return false;   // RFC 3412 §7.2 5): privacy without authentication is invalid
        }
        if (!g.next(x) || !ber_int_in(x, 3, 3, v) || !g.empty()) {
            return false;   // USM alone
        }
        // msgSecurityParameters
        BerItem params;
        if (!in.next(ber::octet_string, params)) {
            return false;
        }
        BerReader pr(params.p, params.n);
        BerItem usm;
        if (!pr.next(ber::sequence, usm) || !pr.empty()) {
            return false;
        }
        BerReader u(usm.p, usm.n);
        if (!u.next(x) || !octets(x, out.engine_id, SnmpMaxEngineId)) {
            return false;
        }
        if (!u.next(x) || !ber_int_in(x, 0, SnmpMaxInt, v)) {
            return false;
        }
        out.boots = uint32_t(v);
        if (!u.next(x) || !ber_int_in(x, 0, SnmpMaxInt, v)) {
            return false;
        }
        out.time = uint32_t(v);
        if (!u.next(x) || !text(x, out.user, SnmpMaxUserName)) {
            return false;
        }
        BerItem auth;
        if (!u.next(ber::octet_string, auth) || auth.n > 64) {
            return false;
        }
        out.auth_at = size_t(auth.p - m);
        out.auth_n = auth.n;
        if (!u.next(x) || !octets(x, out.priv, 32) || !u.empty()) {
            return false;
        }
        // msgData
        BerItem data;
        if (!in.next(data) || !in.empty()) {
            return false;
        }
        if (data.tag == ber::octet_string) {
            out.encrypted = true;
            out.data = data.p;
            out.data_n = data.n;
        } else if (data.tag == ber::sequence) {
            out.encrypted = false;
            out.data = data.p - data.header;
            out.data_n = data.n + data.header;
        } else {
            return false;
        }
        return true;
    }

    bool v3_authentic(const uint8_t* m, size_t n, const SnmpV3Head& h, const UsmKeys& keys) {
        const size_t mac_size = usm_mac_size(keys.auth);
        if (!mac_size || h.auth_n != mac_size || h.auth_at + mac_size > n) {
            return false;
        }
        std::vector<uint8_t> copy(m, m + n);
        sgcl::detail::fill_bytes(copy.data() + h.auth_at, 0, mac_size);
        uint8_t mac[64];
        mac_of(keys.auth, keys.auth_key, copy.data(), copy.size(), mac);
        const bool ok = crypto::detail::equal_bytes(mac, m + h.auth_at, mac_size);
        crypto::detail::secure_zero(mac, sizeof mac);
        return ok;
    }

    bool v3_scoped(const SnmpV3Head& h, const UsmKeys* keys, SnmpV3& out) {
        std::vector<uint8_t> plain;
        const uint8_t* p = h.data;
        size_t n = h.data_n;
        if (h.encrypted) {
            if (!keys || keys->privacy == snmp::privacy::none || h.priv.size() != 8) {
                return false;
            }
            uint8_t iv[16];
            for (int i = 0; i < 4; ++i) {
                iv[i] = uint8_t(h.boots >> (24 - 8 * i));
                iv[4 + i] = uint8_t(h.time >> (24 - 8 * i));
            }
            std::memcpy(iv + 8, h.priv.data(), 8);
            plain.assign(p, p + n);
            usm_aes_cfb(keys->priv_key, iv, plain.data(), plain.size(), false);
            p = plain.data();
            // CFB has no padding: the BER inside says its own length; trailing bytes after it are ignored (RFC
            // 3826 §3.1.4 2), as other implementations pad)
        }
        BerReader r(p, n);
        BerItem scoped;
        if (!r.next(ber::sequence, scoped)) {
            return false;
        }
        BerReader s(scoped.p, scoped.n);
        BerItem x, pdu;
        if (!s.next(x) || !octets(x, out.context_engine, SnmpMaxEngineId) || !s.next(x) || !text(x, out.context_name, 255) || !s.next(pdu) || !s.empty()) {
            return false;
        }
        out.msg_id = h.msg_id;
        out.max_size = h.max_size;
        out.flags = h.flags;
        out.engine_id = h.engine_id;
        out.boots = h.boots;
        out.time = h.time;
        out.user = h.user;
        const bool ok = pdu_read(pdu, out.pdu);   // the PDU read in place, from the plaintext: zeroed after
        if (!plain.empty()) {
            crypto::detail::secure_zero(plain.data(), plain.size());
        }
        return ok;
    }
}
