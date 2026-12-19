//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The filter's reader, a loop over the sets and negations open since package
// 1213 (DESIGN 545, 1213; the rules lint's G2 rows of filter.cpp): 64 filters
// deep read on a thread of exactly 128 KB (tests/common/small_stack.h), 65
// refused, a program's text far deeper refused as well. The bytes expected
// are RFC 4511 §4.5.1's Filter in BER (X.690 §8.1: a tag, the length, short
// below 128 and 0x81 n below 256, the content), built below from the item's
// own nine bytes (tests/net/ldap/client.cpp's "(cn=a)").
#include <tests/types.h>
#include <tests/common/small_stack.h>
#include <src/net/ldap/detail/filter.h>

#include <string>

namespace {
    namespace ld = sgcl::net::ldap::detail;

    std::string rep(const std::string& s, size_t n) {
        std::string o;
        for (size_t i = 0; i < n; ++i) {
            o += s;
        }
        return o;
    }

    // tag, length, content
    std::string tlv(unsigned char tag, const std::string& content) {
        std::string o(1, char(tag));
        const size_t n = content.size();
        if (n < 128) {
            o += char(n);
        } else if (n < 256) {
            o += char(0x81);
            o += char(n);
        } else {
            o += char(0x82);
            o += char(n >> 8);
            o += char(n);
        }
        return o + content;
    }

    const std::string Item = std::string("\xa3\x07\x04\x02" "cn" "\x04\x01" "a", 9);   // (cn=a): a3070402636e040161

    // The filter's bytes, or empty when it does not read
    std::string bytes(const std::string& text) {
        auto f = ld::ldap_filter(text);
        if (!f) {
            return std::string();
        }
        auto b = f.bytes();
        return std::string(reinterpret_cast<const char*>(b.data()), b.size());
    }
}

TEST(LdapRecursionRows, FiltersAtTheLimitOnASmallStack) {
    std::string not63, and63, or_mixed, not64, far;
    small_stack::on_stack([&] {
        not63 = bytes(rep("(!", 63) + "(cn=a)" + rep(")", 63));
        and63 = bytes(rep("(&", 63) + "(cn=a)" + rep(")", 63));
        or_mixed = bytes("(|(cn=a)(&)(!(cn=a))(&(cn=a)(|)))");
        not64 = bytes(rep("(!", 64) + "(cn=a)" + rep(")", 64));
        far = bytes(rep("(&", 100000));
    }, 128 * 1024);
    std::string want_not = Item, want_and = Item;
    for (int i = 0; i < 63; ++i) {
        want_not = tlv(0xA2, want_not);
        want_and = tlv(0xA0, want_and);
    }
    EXPECT_TRUE(not63 == want_not);
    EXPECT_TRUE(and63 == want_and);
    // a set's filters in order, the empty sets RFC 4526's absolute true and false
    EXPECT_TRUE(or_mixed == tlv(0xA1, Item + tlv(0xA0, "") + tlv(0xA2, Item) + tlv(0xA0, Item + tlv(0xA1, ""))));
    EXPECT_TRUE(not64.empty());
    EXPECT_TRUE(far.empty());
}

// What does not read, at every depth: a negation of none or of two, a set
// or a negation not closed, text after the filter
TEST(LdapRecursionRows, BrokenNestsAreRefused) {
    for (const char* bad : {"(!)", "(!(cn=a)(cn=b))", "(&(cn=a)", "(!(cn=a)", "(&(cn=a)))", "(&(cn=a)x)", "(|(!(cn=a))(&(cn=b)(cn=c)()))", "(&(", "((cn=a))"}) {
        EXPECT_TRUE(bytes(bad).empty()) << bad;
    }
    EXPECT_FALSE(bytes("(&(cn=a)(!(|(cn=b)(cn=c))))").empty());
}
