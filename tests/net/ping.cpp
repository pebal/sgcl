//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ping's reader of what an ICMP socket receives, on messages built
// here from RFC 792 and RFC 4443 (no ICMP socket needed): an echo reply of
// ours and of another's, and the errors (destination unreachable, time
// exceeded) taken as ours only when the datagram they quote is an echo
// request of ours to our target (net-conn 9: the sequence alone was
// compared, so another process's ping or an off-path guess of 16 bits
// turned a working ping into EHOSTUNREACH); IPv6 extension headers before
// the quoted ICMPv6 head walked.
#include <tests/types.h>
#include <sgcl/net/ping.h>

#include <cstdint>
#include <vector>

using namespace sgcl;
namespace nd = sgcl::net::detail;

namespace {
    using bytes_t = std::vector<uint8_t>;

    const uint8_t Cookie[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    const uint16_t Id = 0x1234;
    const uint16_t Seq = 7;

    bytes_t echo(bool v4, uint8_t type, uint16_t id, uint16_t seq, bool with_cookie = true) {
        bytes_t b = {type, 0, 0, 0, uint8_t(id >> 8), uint8_t(id), uint8_t(seq >> 8), uint8_t(seq)};
        if (with_cookie) {
            b.insert(b.end(), Cookie, Cookie + 8);
        }
        (void)v4;
        return b;
    }

    bytes_t ipv4_head(uint8_t proto, const uint8_t (&src)[4], const uint8_t (&dst)[4], size_t payload) {
        const size_t total = 20 + payload;
        return {0x45, 0, uint8_t(total >> 8), uint8_t(total), 0, 0, 0, 0, 64, proto, 0, 0,
                src[0], src[1], src[2], src[3], dst[0], dst[1], dst[2], dst[3]};
    }

    // An ICMPv4 error quoting `quoted` (IP head + ICMP), behind the IP head the socket shows
    bytes_t v4_error(uint8_t type, const bytes_t& quoted) {
        bytes_t icmp = {type, 1, 0, 0, 0, 0, 0, 0};
        icmp.insert(icmp.end(), quoted.begin(), quoted.end());
        const uint8_t router[4] = {198, 51, 100, 1}, us[4] = {10, 0, 0, 2};
        bytes_t out = ipv4_head(1, router, us, icmp.size());
        out.insert(out.end(), icmp.begin(), icmp.end());
        return out;
    }

    bytes_t v4_quote(const uint8_t (&dst)[4], const bytes_t& inner, uint8_t proto = 1) {
        const uint8_t us[4] = {10, 0, 0, 2};
        bytes_t q = ipv4_head(proto, us, dst, inner.size());
        q.insert(q.end(), inner.begin(), inner.end());
        return q;
    }

    bytes_t v6_addr(uint8_t last) {
        return {0x20, 0x01, 0x0d, 0xb8, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, last};
    }

    // An ICMPv6 error quoting an IPv6 head to `dst`, the extension headers, then `inner`
    bytes_t v6_error(uint8_t type, const bytes_t& dst, uint8_t first_next, const bytes_t& extensions, const bytes_t& inner) {
        bytes_t icmp = {type, 0, 0, 0, 0, 0, 0, 0};
        const size_t payload = extensions.size() + inner.size();
        bytes_t head = {0x60, 0, 0, 0, uint8_t(payload >> 8), uint8_t(payload), first_next, 64};
        bytes_t src = v6_addr(2);
        head.insert(head.end(), src.begin(), src.end());
        head.insert(head.end(), dst.begin(), dst.end());
        icmp.insert(icmp.end(), head.begin(), head.end());
        icmp.insert(icmp.end(), extensions.begin(), extensions.end());
        icmp.insert(icmp.end(), inner.begin(), inner.end());
        return icmp;
    }

    // the enumeration's own name is hidden by the member of the same name
    // (only a nested-name-specifier, `PingSeen::kind::reply`, still finds it)
    decltype(nd::PingSeen::kind) kind_of(const bytes_t& b, bool v4, bool raw, const net::ip_address& target) {
        return nd::ping_parse(b.data(), b.size(), v4, raw, Id, Seq, Cookie, target).kind;
    }

    const net::ip_address Target4 = net::ip_address::v4(192, 0, 2, 1);
}

TEST(NetPing_Tests, RepliesOfOursAndOfOthers) {
    const uint8_t from[4] = {192, 0, 2, 1}, us[4] = {10, 0, 0, 2};
    bytes_t reply = echo(true, 0, Id, Seq);
    bytes_t datagram = ipv4_head(1, from, us, reply.size());
    datagram.insert(datagram.end(), reply.begin(), reply.end());
    auto seen = nd::ping_parse(datagram.data(), datagram.size(), true, true, Id, Seq, Cookie, Target4);
    EXPECT_EQ(seen.kind, nd::PingSeen::kind::reply);
    EXPECT_EQ(seen.bytes, reply.size());
    EXPECT_EQ(seen.ttl, 64);
    bytes_t other = echo(true, 0, Id, Seq + 1);
    EXPECT_EQ(kind_of(other, true, false, Target4), nd::PingSeen::kind::other);
}

// An unreachable that quotes our echo request to our target is ours; one
// that quotes another's (a reply, another identifier on a raw socket,
// another cookie, another destination, another protocol) is not
TEST(NetPing_Tests, AnErrorIsOursOnlyWhenItQuotesOurEcho) {
    const uint8_t target[4] = {192, 0, 2, 1}, elsewhere[4] = {192, 0, 2, 99};
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 8, Id, Seq))), true, true, Target4), nd::PingSeen::kind::unreachable);
    EXPECT_EQ(kind_of(v4_error(11, v4_quote(target, echo(true, 8, Id, Seq))), true, false, Target4), nd::PingSeen::kind::exceeded);
    // 8 bytes of the original quoted (RFC 792's least): no cookie to compare
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 8, Id, Seq, false))), true, true, Target4), nd::PingSeen::kind::unreachable);
    // the same sequence, but not our request
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 0, Id, Seq))), true, true, Target4), nd::PingSeen::kind::other);
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 8, Id + 1, Seq))), true, true, Target4), nd::PingSeen::kind::other);
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(elsewhere, echo(true, 8, Id, Seq))), true, true, Target4), nd::PingSeen::kind::other);
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 8, Id, Seq), 17)), true, true, Target4), nd::PingSeen::kind::other);
    bytes_t wrong_cookie = echo(true, 8, Id, Seq);
    wrong_cookie[12] ^= 0xFF;
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, wrong_cookie)), true, true, Target4), nd::PingSeen::kind::other);
    // a datagram socket's identifier is the system's: not compared there
    EXPECT_EQ(kind_of(v4_error(3, v4_quote(target, echo(true, 8, Id + 1, Seq))), true, false, Target4), nd::PingSeen::kind::unreachable);
    // no IP head quoted, or one cut short
    EXPECT_EQ(kind_of(v4_error(3, echo(true, 8, Id, Seq)), true, true, Target4), nd::PingSeen::kind::other);
    bytes_t cut = v4_quote(target, echo(true, 8, Id, Seq));
    cut.resize(24);
    EXPECT_EQ(kind_of(v4_error(3, cut), true, true, Target4), nd::PingSeen::kind::other);
    // the first fragment quoted (more fragments, offset 0) is ours; a later
    // one carries no ICMP head, whatever its bytes look like (it was read as one)
    bytes_t first = v4_quote(target, echo(true, 8, Id, Seq));
    first[6] = 0x20;
    EXPECT_EQ(kind_of(v4_error(3, first), true, true, Target4), nd::PingSeen::kind::unreachable);
    bytes_t later = v4_quote(target, echo(true, 8, Id, Seq));
    later[7] = 2;   // offset 2 (16 bytes)
    EXPECT_EQ(kind_of(v4_error(3, later), true, true, Target4), nd::PingSeen::kind::other);
}

// IPv6: the quoted destination compared, the extension headers before the
// ICMPv6 head walked (a fixed 40-byte skip misread them), a later fragment
// (no ICMP head in it) not ours
TEST(NetPing_Tests, Ipv6ErrorsAndExtensionHeaders) {
    const net::ip_address target("2001:db8::1");
    const bytes_t req = echo(false, 128, Id, Seq);
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(1), 58, {}, req), false, true, target), nd::PingSeen::kind::unreachable);
    EXPECT_EQ(kind_of(v6_error(3, v6_addr(1), 58, {}, req), false, true, target), nd::PingSeen::kind::exceeded);
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(9), 58, {}, req), false, true, target), nd::PingSeen::kind::other);
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(1), 58, {}, echo(false, 129, Id, Seq)), false, true, target), nd::PingSeen::kind::other);
    const bytes_t hop_by_hop = {60, 0, 1, 4, 0, 0, 0, 0};   // next: destination options; padding
    const bytes_t destination = {58, 1, 1, 12, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};   // 16 bytes, next: ICMPv6
    bytes_t both = hop_by_hop;
    both.insert(both.end(), destination.begin(), destination.end());
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(1), 0, both, req), false, true, target), nd::PingSeen::kind::unreachable);
    const bytes_t first_fragment = {58, 0, 0, 1, 0, 0, 0, 9};    // offset 0, more fragments
    const bytes_t later_fragment = {58, 0, 0, 0x11, 0, 0, 0, 9};   // offset 2
    EXPECT_EQ(kind_of(v6_error(3, v6_addr(1), 44, first_fragment, req), false, true, target), nd::PingSeen::kind::exceeded);
    EXPECT_EQ(kind_of(v6_error(3, v6_addr(1), 44, later_fragment, req), false, true, target), nd::PingSeen::kind::other);
    const bytes_t unknown = {58, 0, 0, 0, 0, 0, 0, 0};   // a header of no meaning here (next header 6: TCP)
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(1), 6, unknown, req), false, true, target), nd::PingSeen::kind::other);
    // an extension header longer than the bytes: nothing read past them
    const bytes_t too_long = {58, 200, 0, 0, 0, 0, 0, 0};
    EXPECT_EQ(kind_of(v6_error(1, v6_addr(1), 60, too_long, req), false, true, target), nd::PingSeen::kind::other);
}
