//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ldap on any bytes; the first byte picks what the rest is:
//   0  a filter's text (RFC 4515): one that reads is a BER element that
//      reads back as DER, a context-specific tag of 0 to 9; the parser's
//      loop (package 1213) gives the element, or the refusal, the calls a
//      level gave (OldParser below, copied from 7a884e739)
//   1  a value: filter_escape of it inside "(cn=...)" reads, and its
//      equality's value is the value itself
//   2  a server's bytes to the client's reader: framed, parsed, each
//      operation read as a result, an entry or a reference as its tag says
//   3  a bind's request: four bytes of its message id, one of its kind
//      (simple, SASL with credentials, SASL without), two of where the rest
//      is cut into the name (or mechanism) and the password (or
//      credentials); the client's encoder into wiping storage gives the
//      bytes the asn1 module's encoder gives (DESIGN 1017, review R4)
// Every parse reads a malloc'd block of exactly its bytes, never a managed
// copy, so a read past the end is ASan's to see.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/ldap_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/ldap.h>
#include <src/net/ldap/detail/protocol.h>
#include <src/net/ldap/detail/filter.h>
#include <sgcl/crypto/secret.h>
#include <tests/fuzz/input.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using encoding::asn1;
    namespace ld = sgcl::net::ldap::detail;

    // The bytes in a malloc'd block of exactly their size, never a managed
    // or a std::string's copy: a read past their end is ASan's to see; their
    // slice through tests/fuzz/input.h, the harnesses' one form (DESIGN 832)
    using Exact = sgcl_fuzz::exact;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    expected<asn1, encoding::error> parse(const Exact& b) {
        return asn1::parse(b.bytes(), asn1::ber);
    }

    // The parser's filter and component as they were before package 1213:
    // one call a level, 64 levels
    struct OldParser : ld::LdapFilterParser {
        int old_depth = 0;

        bool old_filter(std::string& out) {
            if (bad || at >= s.size() || s[at] != '(' || ++old_depth > 64) {
                bad = true;
                return false;
            }
            ++at;
            if (!old_component(out) || at >= s.size() || s[at] != ')') {
                bad = true;
                return false;
            }
            ++at;
            --old_depth;
            return true;
        }

        bool old_component(std::string& out) {
            if (at >= s.size()) {
                return false;
            }
            char c = s[at];
            if (c == '&' || c == '|') {
                ++at;
                size_t open = ld::ldap_open(out, c == '&' ? 0xA0 : 0xA1);
                while (at < s.size() && s[at] == '(') {
                    if (!old_filter(out)) {
                        return false;
                    }
                }
                ld::ldap_close(out, open);
                return true;
            }
            if (c == '!') {
                ++at;
                size_t open = ld::ldap_open(out, 0xA2);
                if (!old_filter(out)) {
                    return false;
                }
                ld::ldap_close(out, open);
                return true;
            }
            return item(out);
        }
    };

    asn1 old_ldap_filter(std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
            text.remove_prefix(1);
        }
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
            text.remove_suffix(1);
        }
        std::string wrapped;
        if (text.empty() || text.front() != '(') {
            wrapped = "(" + std::string(text) + ")";
            text = wrapped;
        }
        OldParser p;
        p.s = text;
        std::string bytes;
        if (!p.old_filter(bytes) || p.bad || p.at != text.size()) {
            return asn1();
        }
        vector<byte> v(reinterpret_cast<const byte*>(bytes.data()), reinterpret_cast<const byte*>(bytes.data()) + bytes.size());
        auto f = asn1::parse(v);
        return f ? *f : asn1();
    }

    void filter(std::string_view text) {
        asn1 f = ld::ldap_filter(text);
        asn1 old = old_ldap_filter(text);
        check(bool(f) == bool(old) && (!f || f == old));
        if (!f) {
            return;
        }
        check(f.cls() == asn1::tag_class::context_specific && f.tag() <= 9);
        auto b = f.bytes();
        Exact der(std::string_view(reinterpret_cast<const char*>(b.data()), b.size()));
        auto again = asn1::parse(der.bytes());
        check(again && *again == f);
    }

    void escape(std::string_view value) {
        string escaped = net::ldap::filter_escape(string(value));
        asn1 f = ld::ldap_filter(std::string("(cn=") + std::string(escaped.as_string_view()) + ")");
        check(bool(f));
        if (value.empty()) {
            return;
        }
        check(f.tag() == 3 && ld::ldap_text(f[1]) == value);
    }

    void messages(std::string_view bytes) {
        for (int i = 0; i < 64; ++i) {
            size_t total = 0;
            int r = ld::ldap_frame(bytes, total);
            if (r <= 0 || total > bytes.size()) {
                return;
            }
            Exact one(bytes.substr(0, total));   // the element alone, as the client's reader cuts it
            bytes.remove_prefix(total);
            if (!ld::ldap_definite(reinterpret_cast<const uint8_t*>(one.view().data()), total)) {
                continue;
            }
            auto m = parse(one);
            if (!m || !m->is(asn1::type::sequence) || m->size() < 2) {
                continue;
            }
            asn1 op = (*m)[1];
            net::ldap::result res;
            net::ldap::entry e;
            if (op.tag() == ld::op::search_entry) {
                (void)ld::ldap_read_entry(op, e);
            } else if (op.tag() == ld::op::search_reference) {
                for (auto u : op) {
                    (void)ld::ldap_text(u);
                }
            } else {
                (void)ld::ldap_read_result(op, res);
            }
            if (m->size() > 2) {
                for (auto c : (*m)[2]) {
                    auto v = c[c.size() - 1].as_bytes();
                    if (v && ld::ldap_definite(reinterpret_cast<const uint8_t*>(v->data()), v->size())) {
                        Exact value(std::string_view(reinterpret_cast<const char*>(v->data()), v->size()));
                        (void)parse(value);
                    }
                }
            }
        }
    }

    void binds(std::string_view bytes) {
        if (bytes.size() < 7) {
            return;
        }
        const uint32_t raw = uint32_t(uint8_t(bytes[0])) << 24 | uint32_t(uint8_t(bytes[1])) << 16 | uint32_t(uint8_t(bytes[2])) << 8 |
                             uint8_t(bytes[3]);
        const int32_t id = int32_t(raw % 0x7FFFFFFFu) + 1;   // 1 .. 2^31 - 1, RFC 4511's message ids
        const int kind = uint8_t(bytes[4]) % 3;
        const size_t share = size_t(uint8_t(bytes[5])) << 8 | uint8_t(bytes[6]);
        const std::string_view rest = bytes.substr(7);
        const size_t cut = size_t(uint64_t(rest.size()) * share / 65535);
        const std::string_view first = rest.substr(0, cut), second = rest.substr(cut);
        crypto::secret_bytes mine;
        vector<byte> reference;
        if (kind == 0) {
            mine = ld::ldap_secret_message(id, ld::ldap_bind_simple(first, second).as_span());
            reference = ld::ldap_message(id, ld::ldap_app(ld::op::bind_request, vector<asn1>{asn1::integer(3), ld::ldap_str(first),
                                                                                              ld::ldap_prim(asn1::tag_class::context_specific, 0, second)}));
        } else {
            const bool with = kind == 1;
            mine = ld::ldap_secret_message(id, ld::ldap_bind_sasl(first, second, with).as_span());
            vector<asn1> sasl{ld::ldap_str(first)};
            if (with) {
                sasl.push_back(ld::ldap_str(second));
            }
            reference = ld::ldap_message(id, ld::ldap_app(ld::op::bind_request, vector<asn1>{asn1::integer(3), ld::ldap_str(std::string_view()),
                                                                                              ld::ldap_cons(asn1::tag_class::context_specific, 3, sasl)}));
        }
        const span<const byte> m = mine.as_span();
        check(m.size() == reference.size() && std::equal(m.begin(), m.end(), reference.begin()));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 4) {
        case 0: filter(text); break;
        case 1: escape(text); break;
        case 2: messages(text); break;
        case 3: binds(text); break;
    }
    return 0;
}
