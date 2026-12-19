//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ip_set and net::prefix_map<T>: their boundaries (the empty set and
// map, /0 and /32 and /128, IPv4-mapped addresses, zones, empty networks),
// the fewest networks kept (halves merged, a removal splitting what holds
// it), and both held against a plain list of networks scanned in full over
// random networks and addresses (the longest match found by brute force).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <sgcl/net/net.h>

#include <cstdint>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using net::ip_address;
using net::ip_network;
using net::ip_set;
using net::prefix_map;

namespace {
    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    ip_address v4(uint32_t x) {
        return ip_address::v4(uint8_t(x >> 24), uint8_t(x >> 16), uint8_t(x >> 8), uint8_t(x));
    }

    ip_address v6(uint64_t hi, uint64_t lo) {
        array<uint8_t, 16> b;
        for (int i = 0; i < 8; ++i) {
            b[size_t(i)] = uint8_t(hi >> (56 - 8 * i));
            b[size_t(8 + i)] = uint8_t(lo >> (56 - 8 * i));
        }
        return ip_address::v6(b);
    }
}

TEST(NetIpSet_Tests, TheEmptySet) {
    ip_set s;
    EXPECT_TRUE(s.empty());
    EXPECT_FALSE(s.contains(ip_address("10.0.0.1")));
    EXPECT_FALSE(s.contains(ip_address()));
    EXPECT_FALSE(s.contains(ip_network("0.0.0.0/0")));
    EXPECT_FALSE(s.overlaps(ip_network("::/0")));
    EXPECT_TRUE(s.networks().empty());
    EXPECT_EQ(text(s.to_string()), "");
    s.add(ip_network());   // an empty network adds nothing
    s.add(ip_address());
    s.remove(ip_network("10.0.0.0/8"));
    EXPECT_TRUE(s.empty());
    EXPECT_EQ(s, ip_set());
    auto p = ip_set::parse("");
    ASSERT_TRUE(p);
    EXPECT_TRUE(p->empty());
    auto q = ip_set::parse(" , \n\t");
    ASSERT_TRUE(q);
    EXPECT_TRUE(q->empty());
}

TEST(NetIpSet_Tests, TheWholeSpaceAndSingleAddresses) {
    ip_set all("0.0.0.0/0, ::/0");
    EXPECT_TRUE(all.contains(ip_address("255.255.255.255")));
    EXPECT_TRUE(all.contains(ip_address("0.0.0.0")));
    EXPECT_TRUE(all.contains(ip_address("ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff")));
    EXPECT_EQ(text(all.to_string()), "0.0.0.0/0, ::/0");
    all.remove(ip_address("10.0.0.1"));
    EXPECT_FALSE(all.contains(ip_address("10.0.0.1")));
    EXPECT_TRUE(all.contains(ip_address("10.0.0.0")));
    EXPECT_TRUE(all.contains(ip_address("10.0.0.2")));
    EXPECT_EQ(all.networks().size(), 32u + 1u);   // the 32 halves around the address, and ::/0
    all.add(ip_address("10.0.0.1"));
    EXPECT_EQ(text(all.to_string()), "0.0.0.0/0, ::/0");   // merged back whole
    ip_set one;
    one.add(ip_address("::1"));
    EXPECT_TRUE(one.contains(ip_address("::1")));
    EXPECT_FALSE(one.contains(ip_address("::2")));
    EXPECT_EQ(text(one.to_string()), "::1/128");
}

// An IPv4-mapped address is its IPv4 address, a zone is ignored; an
// IPv4-mapped network of 96 bits or more is its IPv4 network, a shorter
// one stays IPv6's
TEST(NetIpSet_Tests, MappedAndZoned) {
    ip_set s("10.0.0.0/8, fe80::/10");
    EXPECT_TRUE(s.contains(ip_address("::ffff:10.1.2.3")));
    EXPECT_TRUE(s.contains(ip_address("fe80::1%en0")));
    s.add(ip_address("::ffff:192.0.2.1"));
    EXPECT_TRUE(s.contains(ip_address("192.0.2.1")));
    ip_set mapped;
    mapped.add(ip_network("::ffff:0:0/96"));
    EXPECT_TRUE(mapped.contains(ip_address("1.2.3.4")));
    EXPECT_TRUE(mapped.contains(ip_network("::ffff:1.2.3.0/120")));
    EXPECT_TRUE(mapped.contains(ip_network("1.2.3.0/24")));
    EXPECT_EQ(text(mapped.to_string()), "0.0.0.0/0");
    ip_set wider;
    wider.add(ip_network("::/80"));   // shorter than /96: IPv6 alone
    EXPECT_FALSE(wider.contains(ip_address("1.2.3.4")));
    EXPECT_TRUE(wider.contains(ip_address("::1")));
}

// net-conn 12: a list written in the mapped form holds the addresses it
// names, whichever form they come in (neither was found: the network was
// kept as IPv6, the addresses looked up as IPv4), for a deny list too
TEST(NetIpSet_Tests, AMappedNetworkHoldsItsAddresses) {
    ip_set s("::ffff:10.0.0.0/104");
    EXPECT_TRUE(s.contains(ip_address("10.0.0.1")));
    EXPECT_TRUE(s.contains(ip_address("::ffff:10.200.0.1")));
    EXPECT_FALSE(s.contains(ip_address("11.0.0.1")));
    EXPECT_EQ(text(s.to_string()), "10.0.0.0/8");
    EXPECT_EQ(s, ip_set("10.0.0.0/8"));
    s.remove(ip_network("::ffff:10.1.0.0/112"));   // removed in the mapped form too
    EXPECT_FALSE(s.contains(ip_address("10.1.2.3")));
    EXPECT_TRUE(s.contains(ip_address("10.2.0.1")));
    ip_set one;
    one.add(ip_network("::ffff:192.0.2.1/128"));
    EXPECT_TRUE(one.contains(ip_address("192.0.2.1")));
    EXPECT_EQ(text(one.to_string()), "192.0.2.1/32");
    prefix_map<int> m;
    m.insert_or_assign(ip_network("::ffff:10.0.0.0/104"), 7);
    ASSERT_TRUE(m.lookup(ip_address("10.9.9.9")));
    EXPECT_EQ(*m.lookup(ip_address("10.9.9.9")), 7);
    ASSERT_TRUE(m.find(ip_network("10.0.0.0/8")));
    EXPECT_TRUE(m.erase(ip_network("10.0.0.0/8")));
    EXPECT_TRUE(m.empty());
}

namespace {
    // The set read back from its list and from its text is the set, holds
    // no IPv4 address it did not, and lists no network of 96 bits or more
    // inside ::ffff:0:0/96 (an IPv4 network written as IPv6)
    void reads_back(const ip_set& s, const ip_address& four) {
        const bool held = s.contains(four);
        for (auto& n : s.networks()) {
            EXPECT_FALSE(n.address().is_v6() && n.address().is_v4_mapped() && n.bits() >= 96) << text(n.to_string());
        }
        const ip_set listed(s.networks());
        EXPECT_EQ(listed, s);
        EXPECT_EQ(listed.contains(four), held);
        auto back = ip_set::parse(s.to_string());
        ASSERT_TRUE(back);
        EXPECT_EQ(*back, s);
        EXPECT_EQ(back->contains(four), held);
        EXPECT_EQ(text(back->to_string()), text(s.to_string()));
    }
}

// The fuzz harness ip_set's finding (DESIGN 1633): ::/0 less ::fffe:0:0/96
// split ::fffe:0:0/95 into its two halves, and the right one,
// ::ffff:0:0/96, stayed a held node of the IPv6 trie. No lookup reaches it
// (it is IPv4's 0.0.0.0/0), while networks(), to_string() and == listed it:
// the set made again of its list or read back from its text held every
// IPv4 address. The split now keeps the left half alone, and add counts
// that half as the whole /95 (the /96 is IPv4's, neither held nor free in
// the IPv6 trie): the removal added back gives the set back
TEST(NetIpSet_Tests, ARemovalNextToTheMappedRangeLeavesNoIpv4Network) {
    const ip_address four("1.2.3.4");
    ip_set s("::/0");
    EXPECT_FALSE(s.contains(four));
    s.remove(ip_network("::fffe:0:0/96"));
    EXPECT_FALSE(s.contains(four));
    EXPECT_FALSE(s.contains(ip_address("::ffff:1.2.3.4")));   // looked up as 1.2.3.4
    EXPECT_FALSE(s.contains(ip_address("::fffe:102:304")));
    EXPECT_TRUE(s.contains(ip_address("::fffd:0:1")));
    EXPECT_TRUE(s.contains(ip_address("2001:db8::1")));
    // the halves around the /96 at bits 1 to 96, but for ::ffff:0:0/96 at bit 96 (the old code listed it: 96)
    EXPECT_EQ(s.networks().size(), 95u);
    EXPECT_EQ(text(s.to_string()).find("::ffff:"), std::string::npos) << text(s.to_string());
    reads_back(s, four);
    // the /96 added back: ::/0 whole again (round 0 left 96 networks, not ::/0)
    s.add(ip_network("::fffe:0:0/96"));
    EXPECT_TRUE(s.contains(ip_address("::fffe:102:304")));
    EXPECT_FALSE(s.contains(four));
    EXPECT_TRUE(s.contains(ip_network("::/0")));
    EXPECT_EQ(s.networks().size(), 1u);
    EXPECT_EQ(s, ip_set("::/0"));
    reads_back(s, four);
    // ::ffff:0:0/95 removed is ::fffe:0:0/95: the halves around it, nothing in IPv4
    ip_set t("::/0");
    t.remove(ip_network("::ffff:0:0/95"));
    EXPECT_FALSE(t.contains(ip_address("::fffe:0:1")));
    EXPECT_TRUE(t.contains(ip_address("::fffc:0:1")));
    EXPECT_FALSE(t.contains(four));
    EXPECT_EQ(t.networks().size(), 95u);
    reads_back(t, four);
    // an IPv6 /97 inside the /96 is IPv4's 0.0.0.0/1: removed there, the IPv6 networks untouched
    ip_set u("0.0.0.0/0, ::/0");
    EXPECT_TRUE(u.contains(four));
    u.remove(ip_network("::ffff:0:0/97"));
    EXPECT_FALSE(u.contains(four));
    EXPECT_TRUE(u.contains(ip_address("200.1.2.3")));
    EXPECT_TRUE(u.contains(ip_address("::fffe:0:1")));
    EXPECT_EQ(text(u.to_string()), "128.0.0.0/1, ::/0");
    reads_back(u, four);
    ip_set v("::/0");
    v.remove(ip_network("::ffff:0:0/97"));
    EXPECT_EQ(v, ip_set("::/0"));
    EXPECT_FALSE(v.contains(four));
    reads_back(v, four);
}

// Inside the IPv6 trie ::ffff:0:0/96 is IPv4's and counts as neither held
// nor free (DESIGN 1633, round 1): ::fffe:0:0/95 is held when its left
// half is, so a removal added back gives the set back and two sets of the
// same addresses are equal across the /96. Round 0's code kept the halves
// apart: 96 networks for ::/0 again, and the sets below unequal
TEST(NetIpSet_Tests, TheMappedRangeCountsAsNeitherHeldNorFree) {
    const ip_address four("1.2.3.4");
    const ip_address six("2001:db8::1");
    const ip_address next("::fffe:1:2");   // in ::fffe:0:0/96, the /95's left half
    // a part inside the left half out and back: ::/0 again
    ip_set s("::/0");
    s.remove(ip_network("::fffe:1:0/112"));
    EXPECT_FALSE(s.contains(ip_address("::fffe:1:0")));
    EXPECT_TRUE(s.contains(ip_address("::fffe:2:0")));
    EXPECT_TRUE(s.contains(six));
    EXPECT_FALSE(s.contains(four));
    EXPECT_FALSE(s.contains(ip_network("::/0")));
    reads_back(s, four);
    s.add(ip_network("::fffe:1:0/112"));
    EXPECT_EQ(s, ip_set("::/0"));
    EXPECT_EQ(text(s.to_string()), "::/0");
    EXPECT_TRUE(s.contains(ip_network("::/0")));
    EXPECT_TRUE(s.contains(six));
    EXPECT_FALSE(s.contains(four));
    reads_back(s, four);
    // a /95 and the left half of the next /95 are their /94, in either order
    const ip_set merged("::fffc:0:0/94");
    EXPECT_EQ(ip_set("::fffc:0:0/95, ::fffe:0:0/96"), merged);
    EXPECT_EQ(ip_set("::fffe:0:0/96, ::fffc:0:0/95"), merged);
    EXPECT_EQ(text(ip_set("::fffc:0:0/95, ::fffe:0:0/96").to_string()), "::fffc:0:0/94");
    reads_back(merged, four);
    // the left half alone is listed as its /95: the same addresses
    ip_set half;
    half.add(ip_network("::fffe:0:0/96"));
    EXPECT_EQ(text(half.to_string()), "::fffe:0:0/95");
    ASSERT_EQ(half.networks().size(), 1u);
    EXPECT_EQ(half.networks()[0], ip_network("::fffe:0:0/95"));
    EXPECT_EQ(half, ip_set("::fffe:0:0/95"));
    EXPECT_TRUE(half.contains(next));
    EXPECT_TRUE(half.contains(ip_network("::fffe:0:0/95")));
    EXPECT_FALSE(half.contains(four));   // the /96's addresses are IPv4's, looked up there
    EXPECT_FALSE(half.contains(ip_address("::fffd:ffff:ffff")));
    reads_back(half, four);
    // and out again: nothing left
    half.remove(ip_network("::fffe:0:0/96"));
    EXPECT_TRUE(half.empty());
    EXPECT_EQ(half, ip_set());
    // beside IPv4 addresses held: the IPv4 trie untouched by the merge
    ip_set both("1.2.3.0/24, ::fffe:0:0/96");
    EXPECT_TRUE(both.contains(four));
    EXPECT_EQ(text(both.to_string()), "1.2.3.0/24, ::fffe:0:0/95");
    reads_back(both, four);
}

TEST(NetIpSet_Tests, KeptInItsFewestNetworks) {
    ip_set s;
    s.add(ip_network("10.0.0.0/9"));
    s.add(ip_network("10.128.0.0/9"));
    EXPECT_EQ(text(s.to_string()), "10.0.0.0/8");
    s.add(ip_network("10.5.0.0/16"));   // within: nothing changes
    EXPECT_EQ(text(s.to_string()), "10.0.0.0/8");
    s.add(ip_network("10.1.2.3/8"));    // masked
    EXPECT_EQ(s.networks().size(), 1u);
    s.remove(ip_network("10.1.0.0/16"));
    EXPECT_FALSE(s.contains(ip_network("10.0.0.0/8")));
    EXPECT_TRUE(s.contains(ip_network("10.0.0.0/16")));
    EXPECT_TRUE(s.overlaps(ip_network("10.0.0.0/8")));
    EXPECT_FALSE(s.overlaps(ip_network("10.1.0.0/16")));
    EXPECT_FALSE(s.contains(ip_address("10.1.255.255")));
    EXPECT_TRUE(s.contains(ip_address("10.2.0.0")));
    s.add(ip_network("10.1.0.0/16"));
    EXPECT_EQ(text(s.to_string()), "10.0.0.0/8");
    // a network holding networks held takes their place
    ip_set t("192.0.2.1, 192.0.2.7, 192.0.2.0/30");
    t.add(ip_network("192.0.2.0/24"));
    EXPECT_EQ(text(t.to_string()), "192.0.2.0/24");
    EXPECT_EQ(ip_set("10.0.0.0/8"), ip_set("10.0.0.0/9 10.128.0.0/9"));
    EXPECT_NE(ip_set("10.0.0.0/8"), ip_set("10.0.0.0/9"));
    t.clear();
    EXPECT_TRUE(t.empty());
    // a copy is another set
    ip_set u = s;
    u.remove(ip_network("0.0.0.0/0"));
    EXPECT_TRUE(u.empty());
    EXPECT_FALSE(s.empty());
}

TEST(NetIpSet_Tests, ParseAndConstruct) {
    auto p = ip_set::parse("10.0.0.0/8,192.0.2.1\n2001:db8::/32");
    ASSERT_TRUE(p);
    EXPECT_EQ(text(p->to_string()), "10.0.0.0/8, 192.0.2.1/32, 2001:db8::/32");
    EXPECT_EQ(ip_set(p->to_string()), *p);
    for (const char* bad : {"10.0.0.0/33", "nonsense", "10.0.0.0/8,,x", "fe80::1%en0/64"}) {
        auto r = ip_set::parse(bad);
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), make_error_code(net::errc::invalid_address)) << bad;
    }
    EXPECT_THROW(ip_set("10.0.0.0/99"), bad_expected_access<io::error>);
    ip_set from_list({ip_network("10.0.0.0/8"), ip_network()});
    EXPECT_EQ(text(from_list.to_string()), "10.0.0.0/8");
    vector<ip_network> v = {ip_network("::/1"), ip_network("8000::/1")};
    EXPECT_EQ(text(ip_set(v).to_string()), "::/0");
}

// Against a list scanned in full: random networks added and removed, random
// addresses looked up
TEST(NetIpSet_Tests, AgainstBruteForce) {
    std::mt19937_64 rng(20261006);
    for (int round = 0; round < 50; ++round) {
        ip_set s;
        std::vector<std::pair<bool, ip_network>> ops;   // true: add
        for (int k = 0; k < 40; ++k) {
            const bool four = rng() & 1;
            ip_network n = four ? ip_network(v4(uint32_t(rng()) & 0xFF0000FF), int(rng() % 33)).masked()
                                : ip_network(v6(rng() & 0xFFFF0000000000FFull, rng() & 0xFF), int(rng() % 129)).masked();
            const bool add = (rng() % 3) != 0;
            ops.push_back({add, n});
            add ? s.add(n) : s.remove(n);
        }
        auto in = [&](const ip_address& a) {
            bool r = false;
            for (auto& [add, n] : ops) {
                if (n.contains(a)) {
                    r = add;
                }
            }
            return r;
        };
        for (int k = 0; k < 300; ++k) {
            ip_address a;
            if (k % 3 == 0) {
                // an address at a network's edge
                auto& n = ops[size_t(rng() % ops.size())].second;
                a = n.address();
            } else if (rng() & 1) {
                a = v4(uint32_t(rng()) & 0xFF0000FF);
            } else {
                a = v6(rng() & 0xFFFF0000000000FFull, rng() & 0xFF);
            }
            ASSERT_EQ(s.contains(a), in(a)) << text(a.to_string()) << " round " << round;
        }
        // the networks listed hold exactly the set
        ip_set again(s.networks());
        EXPECT_EQ(again, s);
        auto list = s.networks();
        for (size_t i = 1; i < list.size(); ++i) {
            EXPECT_FALSE(list[i - 1].overlaps(list[i]));
        }
    }
}

namespace {
    // What == and to_string were before the trie was walked (later-net
    // L8), the oracle: the two lists of networks compared, the networks'
    // texts joined by ", "
    bool listed_equal(const ip_set& a, const ip_set& b) {
        return a.networks() == b.networks();
    }

    std::string listed_text(const ip_set& s) {
        std::string out;
        for (auto& n : s.networks()) {
            if (!out.empty()) {
                out += ", ";
            }
            out += n.to_string().as_string_view();
        }
        return out;
    }

    // n networks of IPv4 /32 none of which merge (every other address)
    ip_set spaced(size_t n) {
        ip_set s;
        for (size_t i = 0; i < n; ++i) {
            s.add(v4(0x0A000000u + uint32_t(2 * i)));
        }
        return s;
    }
}

// == and to_string walk the tries: on many sets (random adds and removes of
// both families, the boundaries /0, /32, /128, the empty set) they give what
// the lists gave. Pairs equal by construction (a copy, the set made again of
// its list) and pairs one operation apart, which may or may not differ
TEST(NetIpSet_Tests, EqualityAndTextAsTheListsGave) {
    std::mt19937_64 rng(20261016);
    size_t equal = 0, unequal = 0;
    for (int round = 0; round < 400; ++round) {
        ip_set s;
        const int ops = int(rng() % 30);
        for (int k = 0; k < ops; ++k) {
            const bool four = rng() & 1;
            const int bits = rng() % 8 == 0 ? (four ? int(rng() % 2) * 32 : int(rng() % 2) * 128) : int(rng() % (four ? 33 : 129));
            ip_network n = four ? ip_network(v4(uint32_t(rng()) & 0xFF0300FF), bits).masked()
                                : ip_network(v6(rng() & 0xFF03000000000000ull, rng() & 0x3), bits).masked();
            (rng() % 3) ? s.add(n) : s.remove(n);
        }
        ASSERT_EQ(text(s.to_string()), listed_text(s)) << "round " << round;
        const ip_set again(s.networks());
        const ip_set copy = s;
        ip_set other = s;
        const ip_network n = (rng() & 1) ? ip_network(v4(uint32_t(rng()) & 0xFF0300FF), int(rng() % 33)).masked()
                                         : ip_network(v6(rng() & 0xFF03000000000000ull, rng() & 0x3), int(rng() % 129)).masked();
        (rng() & 1) ? other.add(n) : other.remove(n);
        for (const ip_set* t : {&again, &copy, static_cast<const ip_set*>(&other), static_cast<const ip_set*>(&s)}) {
            ASSERT_EQ(*t == s, listed_equal(*t, s)) << text(s.to_string()) << " | " << text(t->to_string());
            ASSERT_EQ(s == *t, listed_equal(s, *t));
            ASSERT_EQ(text(t->to_string()), listed_text(*t));
        }
        (other == s ? equal : unequal) += 1;
        EXPECT_TRUE(again == s);
        EXPECT_TRUE(copy == s);
    }
    EXPECT_GT(unequal, 100u);   // both outcomes reached
    EXPECT_GT(equal, 10u);
    // the empty set, and a set against the empty one in both orders
    EXPECT_EQ(ip_set(), ip_set());
    EXPECT_NE(ip_set("::/0"), ip_set());
    EXPECT_NE(ip_set(), ip_set("0.0.0.0/0"));
    EXPECT_NE(ip_set("0.0.0.0/0"), ip_set("::/0"));      // the families apart
    EXPECT_NE(ip_set("10.0.0.0/8"), ip_set("10.0.0.0/8, ::/128"));   // one more in the second family
    EXPECT_EQ(text(ip_set().to_string()), "");
    EXPECT_EQ(text(ip_set("0.0.0.0/0, ::/0").to_string()), "0.0.0.0/0, ::/0");
    EXPECT_EQ(text(ip_set("255.255.255.255, ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff").to_string()),
              "255.255.255.255/32, ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff/128");
}

// Memory per network (DESIGN 554). to_string makes the string alone: its
// characters, at most 20 a network here ("10.0.31.254/32" and ", ": 16), in
// one managed object. The unmanaged memory is none: the walk's stack is the
// frame's own (measured 0; the bound 1 is the least the meter takes). Fails
// on the old code, whose std::string of the whole text (unmanaged, grown by
// doubling) cost 36.9 bytes a network of peak and 49.2 allocated in Release
TEST(NetIpSet_Tests, TextMakesOnlyTheString) {
    auto gen = [](size_t n) { return spaced(n); };
    auto f = [](const ip_set& s) { return s.to_string(); };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1, .allocated_per_unit = 1, .which = memory_linearity::memory::unmanaged});
}

TEST(NetIpSet_Tests, TextMakesOnlyTheStringManaged) {
    auto gen = [](size_t n) { return spaced(n); };
    auto f = [](const ip_set& s) { return s.to_string(); };
    // the text, at most 20 characters a network (measured 16.9 bytes: 14.6
    // characters on average, the larger string's object rounded to whole
    // pages); the old code's list of networks, string of each and std::string
    // made 208.8 bytes of peak and 221.1 allocated a network in Debug
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 20, .allocated_per_unit = 20});
}

// == allocates nothing (measured 0; the bound 1 is the least the meter
// takes): the old one made the lists of networks of both sets, 262.1 bytes
// a network (managed: counted in Debug, where it fails on the old code)
TEST(NetIpSet_Tests, EqualityAllocatesNothing) {
    auto gen = [](size_t n) { return std::pair<ip_set, ip_set>(spaced(n), spaced(n)); };
    auto f = [](const std::pair<ip_set, ip_set>& p) { return p.first == p.second; };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1, .allocated_per_unit = 1});
}

TEST(NetPrefixMap_Tests, LongestPrefixMatch) {
    prefix_map<string> m = {{ip_network("0.0.0.0/0"), "default"},
                            {ip_network("10.0.0.0/8"), "ten"},
                            {ip_network("10.1.0.0/16"), "ten-one"},
                            {ip_network("2001:db8::/32"), "doc"}};
    EXPECT_EQ(m.size(), 4u);
    EXPECT_EQ(text(*m.lookup(ip_address("10.1.2.3"))), "ten-one");
    EXPECT_EQ(text(*m.lookup(ip_address("10.2.0.0"))), "ten");
    EXPECT_EQ(text(*m.lookup(ip_address("8.8.8.8"))), "default");
    EXPECT_EQ(text(*m.lookup(ip_address("::ffff:10.1.0.1"))), "ten-one");
    EXPECT_EQ(text(*m.lookup(ip_address("2001:db8::1%en0"))), "doc");
    EXPECT_EQ(m.lookup(ip_address("::1")), nullptr);
    EXPECT_EQ(m.lookup(ip_address()), nullptr);
    auto hit = m.lookup_prefix(ip_address("10.1.200.1"));
    ASSERT_TRUE(hit);
    EXPECT_EQ(hit->first, ip_network("10.1.0.0/16"));
    EXPECT_FALSE(m.lookup_prefix(ip_address("::1")));
    EXPECT_TRUE(m.contains(ip_address("1.1.1.1")));
    EXPECT_EQ(m.find(ip_network("10.1.0.0/17")), nullptr);   // find is the key itself
    EXPECT_EQ(text(*m.find(ip_network("10.1.9.9/16"))), "ten-one");   // masked
    *m.find(ip_network("10.0.0.0/8")) = "TEN";
    EXPECT_EQ(text(*m.lookup(ip_address("10.9.0.0"))), "TEN");
    m.insert_or_assign(ip_network("10.0.0.0/8"), "ten again");
    EXPECT_EQ(m.size(), 4u);
    EXPECT_TRUE(m.erase(ip_network("10.1.0.0/16")));
    EXPECT_FALSE(m.erase(ip_network("10.1.0.0/16")));
    EXPECT_FALSE(m.erase(ip_network("10.9.0.0/16")));
    EXPECT_FALSE(m.erase(ip_network()));
    EXPECT_EQ(text(*m.lookup(ip_address("10.1.2.3"))), "ten again");
    EXPECT_EQ(m.size(), 3u);
    m.insert_or_assign(ip_network(), "nothing");
    EXPECT_EQ(m.size(), 3u);
    auto e = m.entries();
    ASSERT_EQ(e.size(), 3u);
    EXPECT_EQ(e[0].first, ip_network("0.0.0.0/0"));
    EXPECT_EQ(e[1].first, ip_network("10.0.0.0/8"));
    EXPECT_EQ(e[2].first, ip_network("2001:db8::/32"));
    prefix_map<string> copy = m;
    copy.clear();
    EXPECT_TRUE(copy.empty());
    EXPECT_EQ(m.size(), 3u);
    // an erased slot reused
    m.insert_or_assign(ip_network("192.0.2.0/24"), "lab");
    EXPECT_EQ(text(*m.lookup(ip_address("192.0.2.9"))), "lab");
}

TEST(NetPrefixMap_Tests, AgainstBruteForce) {
    std::mt19937_64 rng(522);
    for (int round = 0; round < 50; ++round) {
        prefix_map<int> m;
        std::vector<std::pair<ip_network, int>> list;
        for (int k = 0; k < 60; ++k) {
            const bool four = rng() & 1;
            ip_network n = four ? ip_network(v4(uint32_t(rng()) & 0xFF0F00FF), int(rng() % 33)).masked()
                                : ip_network(v6(rng() & 0xFF0F0000000000FFull, rng() & 0xFF), int(rng() % 129)).masked();
            if (rng() % 4 == 0 && !list.empty()) {
                auto victim = list[size_t(rng() % list.size())].first;
                m.erase(victim);
                std::erase_if(list, [&](auto& x) { return x.first == victim; });
                continue;
            }
            const int v = int(rng() % 1000);
            m.insert_or_assign(n, v);
            bool replaced = false;
            for (auto& x : list) {
                if (x.first == n) {
                    x.second = v;
                    replaced = true;
                }
            }
            if (!replaced) {
                list.push_back({n, v});
            }
        }
        ASSERT_EQ(m.size(), list.size());
        for (int k = 0; k < 300; ++k) {
            ip_address a = (rng() & 1) ? v4(uint32_t(rng()) & 0xFF0F00FF) : v6(rng() & 0xFF0F0000000000FFull, rng() & 0xFF);
            const std::pair<ip_network, int>* best = nullptr;
            for (auto& x : list) {
                if (x.first.contains(a) && (!best || x.first.bits() > best->first.bits())) {
                    best = &x;
                }
            }
            const int* got = m.lookup(a);
            if (!best) {
                ASSERT_EQ(got, nullptr) << text(a.to_string());
            } else {
                ASSERT_NE(got, nullptr) << text(a.to_string());
                ASSERT_EQ(*got, best->second) << text(a.to_string());
                ASSERT_EQ(m.lookup_prefix(a)->first, best->first);
            }
        }
    }
}
