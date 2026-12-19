//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A bind's request is written into wiping storage by its own encoders
// (ldap_bind_simple, ldap_bind_sasl, ldap_secret_message: RULES 3.17,
// DESIGN 1017 C3); the asn1 module's encoder (ldap_message over ldap_app)
// writes every other request. Two implementations of one thing, held equal
// (RULES 7, review R4) over the boundaries of what they write: message ids
// across the widths of an INTEGER's content (X.690 8.3.2: 1 to 4 bytes, a
// leading zero where the top bit is set), names and passwords across every
// form of a BER length (X.690 8.1.3: short below 128, then 1, 2 and 3
// bytes of length), SASL with and without credentials. The ldap_fuzz
// harness holds the same equality on any input (its mode 3).
#include <src/net/ldap/detail/protocol.h>
#include <sgcl/crypto/secret.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <string>

using namespace sgcl;
using encoding::asn1;
namespace ld = sgcl::net::ldap::detail;

namespace {
    // 2^23 ± 1 and 2^23 cross the INTEGER's third byte's top bit; 2^31 - 1
    // is RFC 4511's largest message id
    const int32_t Ids[] = {1, 127, 128, 255, 256, 32767, 32768, 8388607, 8388608, 8388609, 2147483647};

    // every BER length form: short (0, 1, 127), one byte (128, 255), two
    // (256, 65535), three (65536)
    const size_t Lengths[] = {0, 1, 127, 128, 255, 256, 65535, 65536};

    bool same(const crypto::secret_bytes& a, const vector<byte>& b) {
        const span<const byte> s = a.as_span();
        return s.size() == b.size() && std::equal(s.begin(), s.end(), b.begin());
    }

    vector<byte> simple_reference(int32_t id, const std::string& dn, const std::string& password) {
        return ld::ldap_message(id, ld::ldap_app(ld::op::bind_request, vector<asn1>{asn1::integer(3), ld::ldap_str(dn),
                                                                                     ld::ldap_prim(asn1::tag_class::context_specific, 0, password)}));
    }

    vector<byte> sasl_reference(int32_t id, const std::string& mechanism, const std::string& credentials, bool with) {
        vector<asn1> sasl{ld::ldap_str(mechanism)};
        if (with) {
            sasl.push_back(ld::ldap_str(credentials));
        }
        return ld::ldap_message(id, ld::ldap_app(ld::op::bind_request, vector<asn1>{asn1::integer(3), ld::ldap_str(std::string_view()),
                                                                                     ld::ldap_cons(asn1::tag_class::context_specific, 3, sasl)}));
    }
}

TEST(LdapBindEncoders, SimpleEqualsTheAsn1Encoder) {
    size_t cases = 0;
    for (int32_t id : Ids) {
        for (size_t dl : Lengths) {
            for (size_t pl : Lengths) {
                const std::string dn(dl, 'd'), password(pl, 'p');
                ASSERT_TRUE(same(ld::ldap_secret_message(id, ld::ldap_bind_simple(dn, password).as_span()), simple_reference(id, dn, password)))
                    << "id " << id << " dn " << dl << " password " << pl;
                ++cases;
            }
        }
    }
    EXPECT_EQ(cases, 11u * 8 * 8);
}

TEST(LdapBindEncoders, SaslEqualsTheAsn1Encoder) {
    for (int32_t id : Ids) {
        for (size_t ml : Lengths) {
            for (size_t cl : Lengths) {
                const std::string mechanism(ml, 'M'), credentials(cl, 'c');
                for (bool with : {false, true}) {
                    ASSERT_TRUE(same(ld::ldap_secret_message(id, ld::ldap_bind_sasl(mechanism, credentials, with).as_span()),
                                     sasl_reference(id, mechanism, credentials, with)))
                        << "id " << id << " mechanism " << ml << " credentials " << cl << " with " << with;
                }
            }
        }
    }
}

// The outer lengths' last forms: a password of 2^24 - 1 and 2^24 bytes
// (the request's and the message's lengths in three and four bytes), at the
// smallest and the largest id
TEST(LdapBindEncoders, TheLongestLengthForms) {
    for (size_t pl : {size_t(16777215), size_t(16777216)}) {
        const std::string password(pl, 'p');
        for (int32_t id : {1, 2147483647}) {
            for (size_t dl : {size_t(0), size_t(128)}) {
                const std::string dn(dl, 'd');
                EXPECT_TRUE(same(ld::ldap_secret_message(id, ld::ldap_bind_simple(dn, password).as_span()), simple_reference(id, dn, password)))
                    << "id " << id << " dn " << dl << " password " << pl;
            }
            for (bool with : {false, true}) {
                EXPECT_TRUE(same(ld::ldap_secret_message(id, ld::ldap_bind_sasl("PLAIN", password, with).as_span()),
                                 sasl_reference(id, "PLAIN", password, with)))
                    << "id " << id << " credentials " << pl << " with " << with;
            }
        }
    }
}

// One request written out by hand from RFC 4511 §4.2 and X.690, so that the
// two encoders do not agree on a wrong form: messageID 1, version 3, name
// "cn=a", simple "pw"
TEST(LdapBindEncoders, AKnownRequest) {
    // the request's content: version 02 01 03 (3), name 04 04 "cn=a" (6),
    // simple [0] 80 02 "pw" (4): 13 (0x0D); the message's: id 02 01 01 (3)
    // and the request 60 0D (2 + 13): 18 (0x12)
    const uint8_t expected_bytes[] = {0x30, 0x12, 0x02, 0x01, 0x01, 0x60, 0x0D, 0x02, 0x01, 0x03,
                                      0x04, 0x04, 'c',  'n',  '=',  'a',  0x80, 0x02, 'p',  'w'};
    const crypto::secret_bytes m = ld::ldap_secret_message(1, ld::ldap_bind_simple("cn=a", "pw").as_span());
    const span<const byte> s = m.as_span();
    ASSERT_EQ(s.size(), 2u + 3 + 2 + 13);
    EXPECT_TRUE(std::equal(s.begin(), s.end(), reinterpret_cast<const byte*>(expected_bytes)));
}
