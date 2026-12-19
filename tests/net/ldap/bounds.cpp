//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ldap's search bounded by default and its schemes (DESIGN 1017): a
// search keeps 100 000 entries and references at most (max_entries, 0 no
// cap) and 256 MiB of their messages (max_bytes, 0 no cap) over every page;
// past either the rest is dropped and the result truncated, as the paged
// form did at max_entries before. On b47e0c8d2 max_entries was 0 by
// default and max_bytes did not exist: a server's paged search grew the
// result without bound. A URL's scheme is ldap or ldaps in any case (RFC
// 3986 3.1); another is unsupported_scheme before any dial (on b47e0c8d2
// "LDAP://" and "ldapi://" were dialed as host names).
#include <tests/net/ldap/server.h>
#include <tests/common/memory_meter.h>

#include <string>

using namespace ldap_test;
namespace ldap = sgcl::net::ldap;

namespace {
    ldap::client::options plain() {
        ldap::client::options o;
        o.security = ldap::security::none;
        return o;
    }

    // n entries under ou=<unit>,dc=example,dc=com, each with a value of
    // `size` bytes, replacing any there were
    void fill(Directory& d, const std::string& unit, size_t n, size_t size = 8) {
        const std::string base = "ou=" + unit + ",dc=example,dc=com";
        std::lock_guard g(d.m);
        const std::string key = norm(base);
        for (auto it = d.entries.begin(); it != d.entries.end();) {
            it = it->first.size() > key.size() && it->first.ends_with("," + key) ? d.entries.erase(it) : std::next(it);
        }
        d.entries[key] = Entry{base, {{"objectClass", {"organizationalUnit"}}, {"ou", {unit}}}};
        for (size_t i = 0; i < n; ++i) {
            const std::string uid = "u" + std::to_string(i);
            const std::string dn = "uid=" + uid + "," + base;
            d.entries[norm(dn)] = Entry{dn, {{"objectClass", {"account"}}, {"uid", {uid}}, {"description", {std::string(size, 'x')}}}};
        }
    }

    ldap::search_request under(const char* unit) {
        ldap::search_request r;
        r.base = sgcl::string(std::string("ou=") + unit + ",dc=example,dc=com");
        r.scope = ldap::scope::one;
        return r;
    }
}

TEST(LdapBounds, TheDefaults) {
    EXPECT_EQ(ldap::search_request().max_entries, 100000u);
    EXPECT_EQ(ldap::search_request().max_bytes, size_t(256) * 1024 * 1024);
}

// max_entries + 1 entries over pages: max_entries kept, truncated, the
// paged search ended on the server; max_entries 0 keeps them all
TEST(LdapBounds, MaxEntriesByDefaultAndZeroAsNoCap) {
    Server s;
    fill(s.dir, "many", 100001);
    auto c = ldap::client::connect(s.url(), plain()).value();
    auto r = under("many");
    r.page_size = 50000;
    auto capped = c.search(r);
    ASSERT_TRUE(capped) << str(capped.error().message());
    EXPECT_EQ(capped->entries.size(), 100000u);
    EXPECT_TRUE(capped->truncated);
    EXPECT_EQ(s.dir.last_page.load(), 0);   // RFC 2696's end of the paged search sent
    r.max_entries = 0;
    auto all = c.search(r);
    ASSERT_TRUE(all) << str(all.error().message());
    EXPECT_EQ(all->entries.size(), 100001u);
    EXPECT_FALSE(all->truncated);
    // without pages: the server's size limit is max_entries (its result 4)
    auto one = under("many");
    one.max_entries = 3;
    auto o = c.search(one);
    ASSERT_TRUE(o);
    EXPECT_EQ(o->entries.size(), 3u);
    EXPECT_TRUE(o->truncated);
    (void)c.close();
}

// More bytes than max_bytes across pages of 5 entries of about 1.1 KB each:
// the entries until the bound kept whole, more than one page of them, the
// rest dropped and the result truncated; a bound below one entry keeps
// none; 0 keeps them all
TEST(LdapBounds, MaxBytesAcrossPages) {
    Server s;
    fill(s.dir, "big", 20, 1000);
    auto c = ldap::client::connect(s.url(), plain()).value();
    auto r = under("big");
    r.page_size = 5;
    r.max_bytes = 11500;
    auto capped = c.search(r);
    ASSERT_TRUE(capped) << str(capped.error().message());
    EXPECT_GT(capped->entries.size(), 5u);    // past the first page
    EXPECT_LT(capped->entries.size(), 11u);   // each message holds more than 1000 bytes of value
    EXPECT_TRUE(capped->truncated);
    for (auto& e : capped->entries) {
        EXPECT_EQ(e.get("description").size(), 1000u);   // kept whole
    }
    EXPECT_EQ(s.dir.last_page.load(), 0);
    r.max_bytes = 500;
    auto none = c.search(r);
    ASSERT_TRUE(none);
    EXPECT_TRUE(none->entries.empty());
    EXPECT_TRUE(none->truncated);
    r.max_bytes = 0;
    auto all = c.search(r);
    ASSERT_TRUE(all);
    EXPECT_EQ(all->entries.size(), 20u);
    EXPECT_FALSE(all->truncated);
    // at the limit (DESIGN 1040): the least max_bytes that keeps all 20 is
    // their bytes exactly, found by bisection; one byte less drops the last
    size_t lo = 1, hi = 64 * 1024;   // all 20 fit in 64 KiB
    while (lo < hi) {
        r.max_bytes = lo + (hi - lo) / 2;
        auto x = c.search(r);
        ASSERT_TRUE(x);
        if (x->truncated) {
            lo = r.max_bytes + 1;
        } else {
            hi = r.max_bytes;
        }
    }
    r.max_bytes = lo;
    auto at = c.search(r);
    ASSERT_TRUE(at);
    EXPECT_EQ(at->entries.size(), 20u);
    EXPECT_FALSE(at->truncated);
    r.max_bytes = lo - 1;
    auto below = c.search(r);
    ASSERT_TRUE(below);
    EXPECT_EQ(below->entries.size(), 19u);
    EXPECT_TRUE(below->truncated);
    EXPECT_GT(lo, 20u * 1000);   // each message holds its value of 1000 bytes
    // without pages, one answer: the same bound
    auto one = under("big");
    one.max_bytes = 11500;
    auto o = c.search(one);
    ASSERT_TRUE(o);
    EXPECT_GT(o->entries.size(), 5u);
    EXPECT_LT(o->entries.size(), 11u);
    EXPECT_TRUE(o->truncated);
    (void)c.close();
}

// A search's result grows linearly with its entries (managed memory, the
// whole process's: the client's reader and the test server's encoder run on
// the workers, both counted). Measured 2026-11-06 (agent-debug): 4 713 B an
// entry of about 90 bytes on the wire, x3.97 for 4 times the entries; the
// server's share is its ASN.1 tree of the entry (a managed node per
// element), the client's the message as read and the entry read from it
// (its DN, attributes and values). The bound is that figure with 30 %
// slack; what it guards is the growth per entry, the totals being bounded
// by max_entries and max_bytes (the tests above)
TEST(LdapBounds, SearchMemoryPerEntry) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    EXPECT_MEMORY_LINEAR([&](size_t n) {
                             fill(s.dir, "mem", n);
                             return under("mem");
                         },
                         [&](const ldap::search_request& r) { return c.search(r); },
                         memory_linearity::Options{.n = 500, .peak_per_unit = 6144, .allocated_per_unit = 6144,
                                                   .which = memory_linearity::memory::managed, .process_wide = true});
    (void)c.close();
}

// The scheme of a URL in any case; another scheme refused before a dial
TEST(LdapBounds, SchemesAreCaseInsensitiveAndOthersRefused) {
    Server s;
    auto upper = ldap::client::connect(sgcl::string("LDAP://127.0.0.1:" + std::to_string(s.port())), plain());
    ASSERT_TRUE(upper) << str(upper.error().message());
    EXPECT_TRUE(bool(upper->who_am_i()));
    (void)upper->close();
    ASSERT_TRUE(test_wait::eventually([&] { return s.dir.connections.load() == 0; }));   // its end seen by the server
    const int before = s.dir.connections.load();
    for (const char* scheme : {"ldapi", "http", "ldapx"}) {
        auto other = ldap::client::connect(s.url(scheme), plain());
        ASSERT_FALSE(other);
        EXPECT_EQ(other.error().code(), net::errc::unsupported_scheme) << scheme;
    }
    auto bare = ldap::client::connect(sgcl::string("ldapi://x"), plain());
    ASSERT_FALSE(bare);
    EXPECT_EQ(bare.error().code(), net::errc::unsupported_scheme);
    EXPECT_EQ(s.dir.connections.load(), before);   // nothing dialed
}
