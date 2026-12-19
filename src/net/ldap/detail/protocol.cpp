//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/ldap/detail/protocol.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/ldap/error.h>
#include <sgcl/net/ldap/types.h>
#include <src/net/ldap/detail/filter.h>
#include <src/net/ldap/detail/protocol.h>
#include <sgcl/core/detail/bytes.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::ldap::detail {
    int ldap_frame(std::string_view b, size_t& total) noexcept {
        if (b.size() < 2) {
            return 0;
        }
        size_t at = 1;
        if ((uint8_t(b[0]) & 0x1F) == 0x1F) {
            return -1;   // a tag of high number: no message has one
        }
        uint8_t l = uint8_t(b[at++]);
        uint64_t length = 0;
        if (l < 0x80) {
            length = l;
        } else {
            size_t n = l & 0x7F;
            if (n == 0 || n > 4) {
                return -1;
            }
            if (b.size() < at + n) {
                return 0;
            }
            for (size_t i = 0; i < n; ++i) {
                length = length << 8 | uint8_t(b[at++]);
            }
        }
        total = at + size_t(length);
        return 1;
    }

    bool ldap_definite(const uint8_t* p, size_t n) noexcept {
        size_t ends[64];
        size_t depth = 0;
        size_t at = 0;
        size_t limit = n;   // the end of the innermost element open
        while (at < n) {
            while (depth && at == ends[depth - 1]) {
                limit = --depth ? ends[depth - 1] : n;
            }
            uint8_t t = p[at++];
            if ((t & 0x1F) == 0x1F) {   // a tag of high number: its bytes until one below 0x80
                size_t k = 0;
                do {
                    if (at >= limit || ++k > 5) {
                        return false;
                    }
                } while (p[at++] & 0x80);
            }
            if (at >= limit) {
                return false;
            }
            uint8_t l = p[at++];
            uint64_t length = l;
            if (l >= 0x80) {
                size_t k = l & 0x7F;
                if (k == 0 || k > 4 || limit - at < k) {
                    return false;   // the indefinite form, or a length past 4 bytes
                }
                length = 0;
                for (size_t i = 0; i < k; ++i) {
                    length = length << 8 | p[at++];
                }
            }
            if (length > limit - at) {
                return false;
            }
            if (t & 0x20) {
                if (depth == 64) {
                    return false;
                }
                ends[depth++] = at + size_t(length);
                limit = at + size_t(length);
            } else {
                at += size_t(length);
            }
        }
        while (depth && ends[depth - 1] == at) {
            --depth;
        }
        return at == n && depth == 0;
    }

    std::string ldap_text(const asn1& e) {
        auto b = e.as_bytes();
        if (!b) {
            return std::string();
        }
        return std::string(reinterpret_cast<const char*>(b->data()), b->size());
    }

    vector<byte> ldap_message(int32_t id, const asn1& operation, const vector<asn1>& controls) {
        vector<asn1> parts{asn1::integer(id), operation};
        if (!controls.empty()) {
            parts.push_back(ldap_cons(asn1::tag_class::context_specific, 0, controls));
        }
        auto b = ldap_cons(asn1::tag_class::universal, 16, parts).bytes();
        return vector<byte>(b.begin(), b.end());
    }

    namespace {
        // BER's definite length (X.690 8.1.3): one byte below 128, else 0x80
        // with the count of the big-endian bytes that follow
        size_t ber_length_size(size_t n) noexcept {
            return n < 0x80 ? 1 : n <= 0xFF ? 2 : n <= 0xFFFF ? 3 : n <= 0xFFFFFF ? 4 : 5;
        }

        size_t ber_size(size_t content) noexcept {
            return 1 + ber_length_size(content) + content;
        }

        byte* ber_head(byte* at, uint8_t tag, size_t n) noexcept {
            *at++ = byte(tag);
            const size_t k = ber_length_size(n) - 1;
            if (k == 0) {
                *at++ = byte(n);
                return at;
            }
            *at++ = byte(0x80 | k);
            for (size_t i = k; i-- > 0;) {
                *at++ = byte(uint8_t(n >> (8 * i)));
            }
            return at;
        }

        byte* ber_put(byte* at, uint8_t tag, std::string_view v) noexcept {
            at = ber_head(at, tag, v.size());
            sgcl::detail::copy_bytes(at, v.data(), v.size());
            return at + v.size();
        }

        // An INTEGER's content octets, two's complement and minimal
        // (X.690 8.3.2): a non-negative value with a leading zero where its
        // top bit is set
        size_t ber_int_size(int32_t v) noexcept {
            size_t n = 1;
            while (n < 4 && (v >> (8 * n - 1)) != 0 && (v >> (8 * n - 1)) != -1) {
                ++n;
            }
            return n;
        }
    }

    crypto::secret_bytes ldap_bind_simple(std::string_view dn, std::string_view password) {
        const size_t content = 3 + ber_size(dn.size()) + ber_size(password.size());   // version 3, the name, simple [0]
        crypto::secret_bytes out(ber_size(content));
        byte* at = ber_head(out.as_span().data(), 0x60, content);   // [APPLICATION 0], constructed
        at = ber_put(at, 0x02, std::string_view("\x03", 1));
        at = ber_put(at, 0x04, dn);
        ber_put(at, 0x80, password);   // [0], primitive
        return out;
    }

    crypto::secret_bytes ldap_bind_sasl(std::string_view mechanism, std::string_view credentials, bool with_credentials) {
        const size_t sasl = ber_size(mechanism.size()) + (with_credentials ? ber_size(credentials.size()) : 0);
        const size_t content = 3 + ber_size(0) + ber_size(sasl);   // version 3, an empty name, sasl [3]
        crypto::secret_bytes out(ber_size(content));
        byte* at = ber_head(out.as_span().data(), 0x60, content);
        at = ber_put(at, 0x02, std::string_view("\x03", 1));
        at = ber_put(at, 0x04, std::string_view());
        at = ber_head(at, 0xA3, sasl);   // [3], constructed
        at = ber_put(at, 0x04, mechanism);
        if (with_credentials) {
            ber_put(at, 0x04, credentials);
        }
        return out;
    }

    crypto::secret_bytes ldap_secret_message(int32_t id, span<const byte> operation) {
        const size_t idn = ber_int_size(id);
        const size_t content = ber_size(idn) + operation.size();
        crypto::secret_bytes out(ber_size(content));
        byte* at = ber_head(out.as_span().data(), 0x30, content);   // SEQUENCE
        at = ber_head(at, 0x02, idn);
        for (size_t i = idn; i-- > 0;) {
            *at++ = byte(uint8_t(uint32_t(id) >> (8 * i)));
        }
        sgcl::detail::copy_bytes(at, operation.data(), operation.size());
        return out;
    }

    asn1 ldap_control(std::string_view oid, bool critical, const asn1& value) {
        vector<asn1> parts{ldap_str(oid)};
        if (critical) {
            parts.push_back(asn1::boolean(true));
        }
        if (value) {
            auto b = value.bytes();
            parts.push_back(asn1::octet_string(b));
        }
        return asn1::sequence(parts);
    }

    bool ldap_read_result(const asn1& op, result& r) {
        asn1 code = op[0], matched = op[1], message = op[2];
        auto c = code.as_int();
        if (!c || !matched.is(asn1::type::octet_string) || !message.is(asn1::type::octet_string)) {
            return false;
        }
        // a server's code past 0..999 (the library's own begin at 1000) is
        // other (80), so that it is never taken for one of the library's
        r.code = *c >= 0 && *c <= 999 ? int(*c) : 80;
        r.matched_dn = string(ldap_text(matched));
        r.message = string(ldap_text(message));
        for (size_t i = 3; i < op.size(); ++i) {
            asn1 e = op[i];
            if (e.is_context(3) && e.constructed()) {
                for (auto u : e) {
                    r.referrals.push_back(string(ldap_text(u)));
                }
            }
        }
        return true;
    }

    bool ldap_read_entry(const asn1& op, entry& out) {
        asn1 name = op[0], attrs = op[1];
        if (!name.is(asn1::type::octet_string) || !attrs.is(asn1::type::sequence)) {
            return false;
        }
        out.dn = string(ldap_text(name));
        for (auto a : attrs) {
            if (!a.is(asn1::type::sequence) || !a[0].is(asn1::type::octet_string) || !a[1].is(asn1::type::set)) {
                return false;
            }
            attribute at;
            at.name = string(ldap_text(a[0]));
            for (auto v : a[1]) {
                at.values.push_back(string(ldap_text(v)));
            }
            out.attributes.push_back(std::move(at));
        }
        return true;
    }

    asn1 ldap_attributes(const vector<attribute>& attrs) {
        vector<asn1> list;
        for (auto& a : attrs) {
            vector<asn1> vals;
            for (auto& v : a.values) {
                vals.push_back(ldap_str(v.as_string_view()));
            }
            list.push_back(asn1::sequence({ldap_str(a.name.as_string_view()), ldap_cons(asn1::tag_class::universal, 17, vals)}));
        }
        return asn1::sequence(list);
    }
}
