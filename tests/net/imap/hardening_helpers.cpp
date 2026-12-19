//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The helpers the repair of net::imap added (DESIGN 540, package P9), at
// their edges: SetIndex against sequence_set's own membership, with "*" at
// either end and a largest of 0; the bounds of a server's sets counted
// before they are expanded (count_numbers, bounded_numbers, COPYUID and
// APPENDUID with a bound); the depth of a THREAD answer at its limit; the
// search text folded once (SearchString) and the needle against it, with
// and without its table of last places, an ASCII-folded needle; the
// Maildir's CRLF size of a text and of a file, its revision around a
// change, its UIDVALIDITY never repeated, a RENAME of a level without mail
// and its 26-keyword limit before any change; the UIDVALIDITY an expunge,
// a store and a copy check; VANISHED (EARLIER) merging the known ranges;
// the reader's CR of a literal and a literal grown as its bytes come; a
// STORE's keywords made distinct and counted; the passwords compared
// through their digests.
#include <tests/net/imap/helpers.h>
#include <tests/common/memory_meter.h>
#include <src/net/imap/client_state.h>
#include <src/net/imap/detail/session.h>
#include <src/net/imap/detail/server_state.h>
#include <src/net/imap/detail/maildir_names.h>
#include <src/net/imap/detail/response.h>
#include <sgcl/net/url.h>
#include <src/net/imap/detail/search.h>

#include <array>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <unistd.h>

using namespace sgcl;
using namespace sgcl_test::imap;
namespace imap = sgcl::net::imap;
namespace d = sgcl::net::imap::detail;

TEST(ImapHardeningHelpers, SetIndexAgreesWithSequenceSet) {
    std::mt19937 rng(540);
    for (int round = 0; round < 3000; ++round) {
        imap::sequence_set s;
        const int ranges = int(rng() % 6) + 1;
        for (int i = 0; i < ranges; ++i) {
            const uint32_t a = rng() % 4 == 0 ? imap::last : rng() % 40 + 1;
            const uint32_t b = rng() % 3 == 0 ? a : rng() % 4 == 0 ? imap::last : rng() % 40 + 1;
            s.add(a, b);
        }
        d::SetIndex index;
        index.build(s.ranges());
        const uint32_t largest = rng() % 45;
        for (uint32_t n = 0; n <= 50; ++n) {
            ASSERT_EQ(index.contains(n, largest), s.contains(n, largest)) << text(s.to_string()) << " n " << n << " largest " << largest;
        }
    }
    d::SetIndex empty;
    empty.build(imap::sequence_set().ranges());
    EXPECT_FALSE(empty.contains(1, 10));
    d::SetIndex top;
    top.build(imap::sequence_set(UINT32_MAX - 1, UINT32_MAX).ranges());   // ranges that touch the end
    EXPECT_TRUE(top.contains(UINT32_MAX, 5));
    EXPECT_FALSE(top.contains(5, 5));
    d::SetIndex adjacent;
    adjacent.build(imap::sequence_set::parse(sgcl::string("1:3,4:6,10"))->ranges());
    ASSERT_EQ(adjacent.fixed.size(), 2u);   // 1:3 and 4:6 joined
    EXPECT_TRUE(adjacent.contains(4, 100));
    EXPECT_FALSE(adjacent.contains(7, 100));
}

TEST(ImapHardeningHelpers, ServerSetsCountedBeforeExpanded) {
    uint64_t n = 0;
    EXPECT_TRUE(d::count_numbers(*imap::sequence_set::parse(sgcl::string("1:3,3,9:7")), n));
    EXPECT_EQ(n, 7u);   // repeats counted again
    EXPECT_FALSE(d::count_numbers(*imap::sequence_set::parse(sgcl::string("1:*")), n));
    sgcl::vector<uint32_t> out;
    EXPECT_TRUE(d::bounded_numbers(*imap::sequence_set::parse(sgcl::string("5:3,4:8,1")), 7, out));
    EXPECT_EQ(std::vector<uint32_t>(out.begin(), out.end()), (std::vector<uint32_t>{1, 3, 4, 5, 6, 7, 8}));
    sgcl::vector<uint32_t> more;
    EXPECT_FALSE(d::bounded_numbers(*imap::sequence_set::parse(sgcl::string("5:3,4:8,1")), 6, more));
    EXPECT_TRUE(more.empty());   // nothing made before the count
    sgcl::vector<uint32_t> huge;
    EXPECT_FALSE(d::bounded_numbers(*imap::sequence_set::parse(sgcl::string("1:4294967295")), 1000000, huge));
    EXPECT_FALSE(d::bounded_numbers(*imap::sequence_set::parse(sgcl::string("2,*")), 10, huge));
    sgcl::vector<uint32_t> edge;
    EXPECT_TRUE(d::bounded_numbers(*imap::sequence_set::parse(sgcl::string("4294967294:4294967295")), 2, edge));
    EXPECT_EQ(edge.size(), 2u);
    // COPYUID and APPENDUID with the bound a client passes
    imap::copy_result r;
    EXPECT_TRUE(d::parse_copyuid("38505 304,319:320 3956:3958", r, 3));
    EXPECT_FALSE(d::parse_copyuid("38505 304,319:320 3956:3958", r, 2));
    EXPECT_TRUE(r.source.empty());
    // a range written descending is the same range (RFC 4315's uid-range:
    // "2:4 and 4:2 are equivalent"): the pairs run ascending
    EXPECT_TRUE(d::parse_copyuid("1 3:1 7:9", r, 3));
    EXPECT_EQ(uids_in_order(r.source), (std::vector<uint32_t>{1, 2, 3}));
    EXPECT_EQ(uids_in_order(r.destination), (std::vector<uint32_t>{7, 8, 9}));
    uint32_t validity = 0;
    sgcl::vector<uint32_t> uids;
    EXPECT_TRUE(d::parse_appenduid("1 7", validity, uids, 1));
    sgcl::vector<uint32_t> two;
    EXPECT_FALSE(d::parse_appenduid("1 7:8", validity, two, 1));
    EXPECT_TRUE(d::parse_appenduid("1 7:8", validity, two, 2));
}

// COPYUID and APPENDUID take the caller's bound, never a default of their
// own: a set's numbers are not backed by its bytes ("1:1000000", 9 bytes,
// 4 MB of UIDs), so a bound the parser chose let a server's few bytes
// allocate megabytes for any caller that left it out (imap-bound,
// 2026-10-16: the default was a million). Each call without a bound must
// not compile: the old code fails here, at compile time.
template<class Data>
constexpr bool copyuid_has_default_bound = requires(Data data, imap::copy_result& r) { d::parse_copyuid(data, r); };
template<class Data>
constexpr bool appenduid_has_default_bound = requires(Data data, uint32_t& v, sgcl::vector<uint32_t>& u) { d::parse_appenduid(data, v, u); };
static_assert(!copyuid_has_default_bound<std::string_view>, "parse_copyuid's bound is the caller's: no default");
static_assert(!appenduid_has_default_bound<std::string_view>, "parse_appenduid's bound is the caller's: no default");

// The edges of the two parsers under the caller's bound: an empty set, a
// "*", a range written descending, ranges that repeat, counts past 32
// bits, exactly at the bound and one past it, and the room they take: the
// numbers counted, an APPENDUID's then made into exactly that room (4
// bytes a UID; the old code grew by doubling and held up to twice that),
// a COPYUID's sets kept as their ranges (DESIGN 596)
TEST(ImapHardeningHelpers, CopyuidAndAppenduidTakeTheCallersBound) {
    imap::copy_result r;
    uint32_t validity = 0;
    sgcl::vector<uint32_t> uids;
    // nothing to read: an empty set, a set with "*" (not a UID), a 0
    EXPECT_FALSE(d::parse_copyuid("1  ", r, 10));
    EXPECT_FALSE(d::parse_appenduid("1 ", validity, uids, 10));
    EXPECT_FALSE(d::parse_copyuid("1 2:* 3:4", r, 10));
    EXPECT_FALSE(d::parse_appenduid("1 *", validity, uids, 10));
    EXPECT_FALSE(d::parse_appenduid("1 0", validity, uids, 10));
    EXPECT_TRUE(uids.empty());
    // a bound of 0 refuses every set
    EXPECT_FALSE(d::parse_appenduid("1 7", validity, uids, 0));
    EXPECT_FALSE(d::parse_copyuid("1 7 8", r, 0));
    // 9 bytes naming a million UIDs, under the bound a client passes for
    // a command that named three: refused before anything is made
    EXPECT_FALSE(d::parse_copyuid("1 1:1000000 1:1000000", r, 3));
    EXPECT_TRUE(r.source.empty());
    EXPECT_TRUE(r.destination.empty());
    sgcl::vector<uint32_t> none;
    EXPECT_FALSE(d::parse_appenduid("1 1:1000000", validity, none, 3));
    EXPECT_EQ(none.capacity(), 0u);
    // counts past 32 bits (two ranges of 2^32 - 1): refused, not wrapped
    EXPECT_FALSE(d::parse_appenduid("1 1:4294967295,4294967295:1", validity, none, 1000));
    EXPECT_FALSE(d::parse_copyuid("1 1:4294967295,1:4294967295 1:4294967295,1:4294967295", r, 1000));
    // at the bound and one past it; repeats counted again (5 + 5 + 1)
    EXPECT_TRUE(d::parse_copyuid("9 1:5,1:5,8 20:30", r, 11));
    EXPECT_EQ(uids_in_order(r.source), (std::vector<uint32_t>{1, 2, 3, 4, 5, 1, 2, 3, 4, 5, 8}));
    EXPECT_EQ(std::string(r.destination.to_string().as_string_view()), "20:30");
    imap::copy_result past;
    EXPECT_FALSE(d::parse_copyuid("9 1:5,1:5,8 20:30", past, 10));
    EXPECT_TRUE(past.source.empty());
    // descending as written, ascending as read (RFC 4315: 2:4 and 4:2 are
    // the same range); the top UID without wrapping
    sgcl::vector<uint32_t> top;
    EXPECT_TRUE(d::parse_appenduid("1 4294967295:4294967293", validity, top, 3));
    EXPECT_EQ(std::vector<uint32_t>(top.begin(), top.end()), (std::vector<uint32_t>{4294967293u, 4294967294u, 4294967295u}));
    // the room: what a reserve of the count gives (the size class of
    // 1100 x 4 bytes holds 1360), never the doubling of a growth by
    // push_back (the old code: 1100 UIDs grown one by one ended in a
    // buffer of 2044); a COPYUID of them is its one range a set
    constexpr uint32_t n = 1100;
    sgcl::vector<uint32_t> exact;
    exact.reserve(n);
    const std::string set = "1:" + std::to_string(n);
    imap::copy_result big;
    ASSERT_TRUE(d::parse_copyuid("1 " + set + " " + set, big, n));
    EXPECT_EQ(big.source.ranges().size(), 1u);
    EXPECT_EQ(big.destination.ranges().size(), 1u);
    sgcl::vector<uint32_t> appended;
    ASSERT_TRUE(d::parse_appenduid("1 " + set, validity, appended, n));
    ASSERT_EQ(appended.size(), n);
    EXPECT_EQ(appended.capacity(), exact.capacity());
}

// copy_result::destination_of (DESIGN 596): the new UID of a source UID
// from the ranges, nothing expanded. The pairs by hand from RFC 4315 §3:
// the n-th UID of the source set, ranges in their order and each ascending,
// became the n-th of the destination set (304 -> 3956, 319 -> 3957,
// 320 -> 3958 in the RFC's own example)
TEST(ImapHardeningHelpers, CopyResultDestinationOf) {
    static_assert(noexcept(std::declval<const imap::copy_result&>().destination_of(1u)));
    // an empty result, and UID 0 (no UID)
    const imap::copy_result none;
    EXPECT_FALSE(none.destination_of(1));
    EXPECT_FALSE(none.destination_of(0));
    EXPECT_FALSE(none.destination_of(4294967295u));
    // the first and the last UID of a range, a UID between ranges, UIDs
    // before, after and past every range
    imap::copy_result rfc;
    ASSERT_TRUE(d::parse_copyuid("38505 304,319:320 3956:3958", rfc, 3));
    EXPECT_EQ(rfc.destination_of(304), sgcl::optional<uint32_t>(3956));
    EXPECT_EQ(rfc.destination_of(319), sgcl::optional<uint32_t>(3957));
    EXPECT_EQ(rfc.destination_of(320), sgcl::optional<uint32_t>(3958));
    EXPECT_FALSE(rfc.destination_of(305));
    EXPECT_FALSE(rfc.destination_of(318));
    EXPECT_FALSE(rfc.destination_of(303));
    EXPECT_FALSE(rfc.destination_of(321));
    EXPECT_FALSE(rfc.destination_of(0));
    EXPECT_FALSE(rfc.destination_of(3956));   // a destination UID is not a source UID
    // one huge range each side, shifted by one: its ends and its middle
    imap::copy_result huge;
    ASSERT_TRUE(d::parse_copyuid("7 2:4294967295 1:4294967294", huge, UINT64_MAX));
    EXPECT_EQ(huge.destination_of(2), sgcl::optional<uint32_t>(1));
    EXPECT_EQ(huge.destination_of(4294967295u), sgcl::optional<uint32_t>(4294967294u));
    EXPECT_EQ(huge.destination_of(2147483648u), sgcl::optional<uint32_t>(2147483647u));
    EXPECT_FALSE(huge.destination_of(1));
    imap::copy_result whole;
    ASSERT_TRUE(d::parse_copyuid("7 1:4294967295 1:4294967295", whole, UINT64_MAX));
    EXPECT_EQ(whole.destination_of(1), sgcl::optional<uint32_t>(1));
    EXPECT_EQ(whole.destination_of(4294967295u), sgcl::optional<uint32_t>(4294967295u));
    // several ranges in the server's order, not sorted: 7, 8, 3 -> 1, 2, 10
    imap::copy_result order;
    ASSERT_TRUE(d::parse_copyuid("9 7:8,3 1:2,10", order, 3));
    EXPECT_EQ(order.destination_of(7), sgcl::optional<uint32_t>(1));
    EXPECT_EQ(order.destination_of(8), sgcl::optional<uint32_t>(2));
    EXPECT_EQ(order.destination_of(3), sgcl::optional<uint32_t>(10));
    EXPECT_FALSE(order.destination_of(4));
    // a range written descending is the same range: 1, 2, 3 -> 7, 8, 9
    imap::copy_result down;
    ASSERT_TRUE(d::parse_copyuid("1 3:1 7:9", down, 3));
    EXPECT_EQ(down.destination_of(1), sgcl::optional<uint32_t>(7));
    EXPECT_EQ(down.destination_of(3), sgcl::optional<uint32_t>(9));
    // a UID named twice (a parse without the client's checks): its first place
    imap::copy_result twice;
    ASSERT_TRUE(d::parse_copyuid("9 1:5,1:5,8 20:30", twice, 11));
    EXPECT_EQ(twice.destination_of(1), sgcl::optional<uint32_t>(20));
    EXPECT_EQ(twice.destination_of(8), sgcl::optional<uint32_t>(30));
    // sets a program made: a "*" or "$" has no count, a destination too short
    imap::copy_result star;
    star.source = imap::sequence_set(5, imap::last);
    star.destination = imap::sequence_set(1, 3);
    EXPECT_FALSE(star.destination_of(5));
    imap::copy_result after_star;
    after_star.source = imap::sequence_set(1, 2);
    after_star.source.add(9, imap::last);
    after_star.destination = imap::sequence_set(1, 10);
    EXPECT_EQ(after_star.destination_of(2), sgcl::optional<uint32_t>(2));   // before the "*": its place is known
    imap::copy_result saved;
    saved.source = imap::sequence_set::saved();
    saved.destination = imap::sequence_set(1, 3);
    EXPECT_FALSE(saved.destination_of(1));
    imap::copy_result shorter;
    shorter.source = imap::sequence_set(1, 5);
    shorter.destination = imap::sequence_set(10, 11);
    EXPECT_EQ(shorter.destination_of(2), sgcl::optional<uint32_t>(11));
    EXPECT_FALSE(shorter.destination_of(3));
    imap::copy_result star_after;
    star_after.source = imap::sequence_set(1, 3);
    star_after.destination = imap::sequence_set(4, imap::last);
    EXPECT_FALSE(star_after.destination_of(1));
}

TEST(ImapHardeningHelpers, ThreadDepthAtItsLimit) {
    auto chain = [](size_t n) {
        std::string s = "(";
        for (size_t i = 1; i <= n; ++i) {
            s += std::to_string(i);
            s += i < n ? " " : ")";
        }
        return s;
    };
    auto parse = [](const std::string& data) {
        d::Lexer x(data);
        sgcl::vector<imap::thread> t;
        return d::parse_threads(x, t);
    };
    EXPECT_TRUE(parse(chain(d::MaxThreadDepth)));
    EXPECT_FALSE(parse(chain(d::MaxThreadDepth + 1)));
    // the nested lists count from the chain's last member
    std::string nested = "(";
    for (size_t i = 1; i < d::MaxThreadDepth; ++i) {
        nested += std::to_string(i) + " ";
    }
    EXPECT_TRUE(parse(nested + "(" + std::to_string(d::MaxThreadDepth) + "))"));
    EXPECT_FALSE(parse(nested + std::to_string(d::MaxThreadDepth) + " (" + std::to_string(d::MaxThreadDepth + 1) + "))"));
    // too deep, told apart from malformed: past the depth, past the
    // nesting of 200, and a grammar fault that is neither
    auto too_deep = [](const std::string& data) {
        d::Lexer x(data);
        sgcl::vector<imap::thread> t;
        bool deep = false;
        const bool ok = d::parse_threads(x, t, &deep);
        return !ok && deep;
    };
    EXPECT_TRUE(too_deep(chain(d::MaxThreadDepth + 1)));
    EXPECT_FALSE(too_deep(chain(d::MaxThreadDepth)));
    std::string nest;
    for (int i = 0; i < 202; ++i) {
        nest += "(" + std::to_string(i + 1) + " ";
    }
    nest += std::string(202, ')');
    EXPECT_TRUE(too_deep(nest));
    EXPECT_FALSE(too_deep("(1 2 x)"));
    EXPECT_FALSE(parse("(1 2 x)"));
}

TEST(ImapHardeningHelpers, SearchStringFoldedOnce) {
    d::SearchString ascii(std::string("Hello World"));
    EXPECT_TRUE(ascii.ascii);
    EXPECT_TRUE(d::Needle("WORLD").in(ascii));
    EXPECT_FALSE(ascii.folded_done);   // an ASCII text is not folded
    d::SearchString wide(std::string("Zażółć GĘŚLĄ jaźń"));
    EXPECT_FALSE(wide.ascii);
    EXPECT_TRUE(d::Needle("gęślą").in(wide));
    EXPECT_TRUE(wide.folded_done);
    const std::string once = wide.folded();
    EXPECT_TRUE(d::Needle("JAŹŃ").in(wide));
    EXPECT_FALSE(d::Needle("jazn").in(wide));
    EXPECT_FALSE(d::Needle("x").in(wide));
    EXPECT_EQ(wide.folded(), once);
    EXPECT_TRUE(d::Needle("").in(wide));
    d::SearchString broken(std::string("a\xff" "b"));   // not UTF-8: read as a replacement character
    EXPECT_TRUE(d::Needle("b").in(broken));
    d::SearchString empty;
    EXPECT_FALSE(d::Needle("a").in(empty));
    EXPECT_TRUE(d::Needle("").in(empty));
    // the needle against both forms of the same random texts
    std::mt19937 rng(9);
    const char letters[] = "aAbB";
    for (int round = 0; round < 20000; ++round) {
        std::string text, needle;
        const size_t tn = rng() % 24, nn = rng() % 7;
        for (size_t i = 0; i < tn; ++i) {
            text += letters[rng() % 4];
        }
        for (size_t i = 0; i < nn; ++i) {
            needle += letters[rng() % 4];
        }
        d::SearchString cached(text);
        ASSERT_EQ(d::Needle(needle).in(cached), d::Needle(needle).in(std::string_view(text))) << needle << " in " << text;
    }
}

// From the server review: each needle carried a table of 1 KB (the first
// P9 commits, 46c1391d: fails there), and a SEARCH may hold millions of keys
TEST(ImapHardeningHelpers, ShortNeedlesCarryNoTable) {
    EXPECT_LT(sizeof(d::Needle), 256u);
    EXPECT_EQ(d::Needle("abc").skips, nullptr);
    EXPECT_EQ(d::Needle(std::string(255, 'x')).skips, nullptr);
    EXPECT_NE(d::Needle(std::string(256, 'x')).skips, nullptr);   // 256 entries
}

// The two-way search against a plain one: every needle of up to 5 letters
// of "aAbB" in every 5th text of up to 6 (the periodic needles and the
// borders the search turns on), with no table; then long needles, with the
// table of last places (256 bytes and more)
TEST(ImapHardeningHelpers, SubstringSearchAnswers) {
    auto lowered = [](std::string s) {
        for (auto& ch : s) {
            ch = char(std::tolower(static_cast<unsigned char>(ch)));
        }
        return s;
    };
    const char letters[] = "abAB";
    std::vector<std::string> words = {""};
    for (size_t len = 1; len <= 6; ++len) {
        const size_t from = words.size();
        for (size_t i = 0; i < from; ++i) {
            if (words[i].size() == len - 1) {
                for (char ch : std::string(letters)) {
                    words.push_back(words[i] + ch);
                }
            }
        }
    }
    std::vector<std::string> low;
    for (const auto& w : words) {
        low.push_back(lowered(w));
    }
    size_t checked = 0;
    for (size_t i = 0; i < words.size(); ++i) {
        if (words[i].size() > 5) {
            continue;
        }
        const d::Needle n(words[i]);
        ASSERT_EQ(n.skips, nullptr);
        for (size_t t = 0; t < words.size(); t += 5) {
            ASSERT_EQ(n.in(words[t]), low[t].find(low[i]) != std::string::npos) << "'" << words[i] << "' in '" << words[t] << "'";
            ++checked;
        }
    }
    EXPECT_GT(checked, 1000000u);
    // long needles: periodic ones and random ones, in texts that hold them
    // or hold them with one byte changed
    std::mt19937 rng(14);
    for (int round = 0; round < 300; ++round) {
        const size_t nl = 256 + rng() % 200;
        std::string needle;
        const size_t period = 1 + rng() % 7;
        for (size_t i = 0; i < nl; ++i) {
            needle += round % 2 ? letters[rng() % 4] : letters[(i % period) % 4];
        }
        std::string text;
        const size_t before = rng() % 600, after = rng() % 600;
        for (size_t i = 0; i < before; ++i) {
            text += letters[rng() % 4];
        }
        std::string inside = needle;
        if (round % 3 == 0) {
            const size_t at = rng() % nl;
            inside[at] = inside[at] == 'a' || inside[at] == 'A' ? 'b' : 'a';
        }
        text += inside;
        for (size_t i = 0; i < after; ++i) {
            text += letters[rng() % 4];
        }
        const d::Needle n(needle);
        ASSERT_NE(n.skips, nullptr);
        ASSERT_EQ(n.in(text), lowered(text).find(lowered(needle)) != std::string::npos) << round;
    }
    // past ASCII: Unicode's folding on both sides
    EXPECT_TRUE(d::Needle("STRASSE").in("die straße"));
    EXPECT_TRUE(d::Needle("ŁÓDŹ").in("w łódź"));
    EXPECT_FALSE(d::Needle("żółw").in("zolw"));
    EXPECT_TRUE(d::Needle("").in("anything"));
    EXPECT_FALSE(d::Needle("x").in(""));
}

TEST(ImapHardeningHelpers, MaildirCrlfSize) {
    EXPECT_EQ(d::crlf_size(""), 0u);
    EXPECT_EQ(d::crlf_size("\n"), 2u);
    EXPECT_EQ(d::crlf_size("a\r\nb\nc"), 7u);
    EXPECT_EQ(d::crlf_size("\r\n\r\n"), 4u);
    EXPECT_EQ(d::crlf_size("a\n\nb"), 6u);
    EXPECT_EQ(d::crlf_size("\r"), 1u);
    EXPECT_EQ(d::crlf_size("x\r\n\n"), 5u);
}

// The CRLF size of a file counted in pieces of 64 KB: equal to crlf_size
// of its bytes, a CR at the end of one piece and its LF the first of the
// next included; and ",W=" taken from a name only when it can be the size
TEST(ImapHardeningHelpers, MaildirCrlfSizeOfFile) {
    const std::string dir = scratch_dir("md-crlf");
    std::mt19937 rng(42);
    const char bytes[] = "ab\r\n";
    for (size_t n : {size_t(0), size_t(1), size_t(65535), size_t(65536), size_t(65537), size_t(200000)}) {
        std::string data;
        for (size_t i = 0; i < n; ++i) {
            data += bytes[rng() % 4];
        }
        if (n > 65536) {
            data[65535] = '\r';
            data[65536] = '\n';
        }
        const std::string path = dir + "/m" + std::to_string(n);
        {
            std::ofstream out(path, std::ios::binary);
            out << data;
        }
        uint64_t size = 0;
        ASSERT_TRUE(d::crlf_size_of_file(path, size)) << n;
        EXPECT_EQ(size, d::crlf_size(data)) << n;
    }
    {
        std::ofstream out(dir + "/lf", std::ios::binary);
        out << "\n\n";
    }
    uint64_t size = 0;
    ASSERT_TRUE(d::crlf_size_of_file(dir + "/lf", size));
    EXPECT_EQ(size, 4u);
    EXPECT_FALSE(d::crlf_size_of_file(dir + "/none", size));
    uint64_t w = 0;
    EXPECT_TRUE(d::crlf_size_in_name("1.M1P1.h,S=10,W=12", 10, w));
    EXPECT_EQ(w, 12u);
    EXPECT_TRUE(d::crlf_size_in_name("1.M1P1.h,W=20", 10, w));
    EXPECT_FALSE(d::crlf_size_in_name("1.M1P1.h,W=21", 10, w));   // more than every byte a LF
    EXPECT_FALSE(d::crlf_size_in_name("1.M1P1.h,W=9", 10, w));    // less than the file
    EXPECT_FALSE(d::crlf_size_in_name("1.M1P1.h,W=,S=10", 10, w));
    EXPECT_FALSE(d::crlf_size_in_name("1.M1P1.h,S=10", 10, w));
    EXPECT_FALSE(d::crlf_size_in_name("1.M1P1.h,W=999999999999999999", 10, w));
    std::filesystem::remove_all(dir);
}

// Race 2 of P9: the revision a Maildir change gives around itself is 0
// ("read again") when anything else moved the folder: its sync took in a
// delivery, or a delivery landed in new/ during it (and then the folder's
// cache reads the folder again: its stamp may have taken the delivery in)
TEST(ImapHardeningHelpers, MaildirRevisionAroundAChange) {
    const std::string root = scratch_dir("md-span");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    ASSERT_TRUE(md.append("alice", "INBOX", "Subject: one\r\n\r\nx\r\n"));
    const std::string dir(md.path("alice", "INBOX").as_string_view());
    auto deliver = [&](const std::string& name) {
        std::ofstream out(dir + "/new/" + name, std::ios::binary);
        out << "Subject: outside\n\ny\n";
    };
    // nothing else: the revision after is the folder's
    {
        d::MdSpan span(dir);
        span.synced(dir);
        d::MdFolder f;
        const uint64_t after = span.after(dir, f);
        EXPECT_NE(after, 0u);
        EXPECT_EQ(after, md.revision("alice", "INBOX"));
    }
    // a delivery during the change
    {
        d::MdSpan span(dir);
        span.synced(dir);
        deliver("1700000000.M1P1.outside");
        d::MdFolder f;
        EXPECT_EQ(span.after(dir, f), 0u);
        EXPECT_EQ(f.stamp.fresh, -2);   // the next sync reads the folder
    }
    // a store whose sync takes that delivery in
    imap::flag_update u;
    u.uid = 1;
    u.flags.push_back(sgcl::string("\\Seen"));
    auto r = md.store("alice", "INBOX", {u});
    ASSERT_TRUE(r);
    EXPECT_NE(r->revision_before, 0u);
    EXPECT_EQ(r->revision_after, 0u);
    // and the next store, nothing else coming: the revision chains
    auto r2 = md.store("alice", "INBOX", {u});
    ASSERT_TRUE(r2);
    EXPECT_NE(r2->revision_after, 0u);
    EXPECT_EQ(r2->revision_after, md.revision("alice", "INBOX"));
    std::filesystem::remove_all(root);
}

// The backends' expunge with a UIDVALIDITY: refused for a mailbox made
// again (errc::validity_changed), nothing taken; 0 asks for no check
TEST(ImapHardeningHelpers, ExpungeChecksUidValidity) {
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", "Subject: a\r\n\r\nx\r\n"));
    const uint32_t old_validity = mail.uid_validity("alice", "X").value();
    ASSERT_TRUE(mail.remove("alice", "X"));
    ASSERT_TRUE(mail.create("alice", "X", ""));
    ASSERT_TRUE(mail.append("alice", "X", "Subject: b\r\n\r\ny\r\n"));
    ASSERT_NE(mail.uid_validity("alice", "X").value(), old_validity);
    auto refused = mail.expunge("alice", "X", {1}, old_validity);
    ASSERT_FALSE(refused);
    EXPECT_EQ(refused.error().code(), imap::errc::validity_changed);
    EXPECT_EQ(mail.open("alice", "X")->messages.size(), 1u);
    EXPECT_TRUE(mail.expunge("alice", "X", {1}, mail.uid_validity("alice", "X").value()));
    EXPECT_EQ(mail.open("alice", "X")->messages.size(), 0u);
    EXPECT_TRUE(mail.expunge("alice", "X", {1}, 0));   // no check
    // Maildir the same
    const std::string root = scratch_dir("md-validity");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    ASSERT_TRUE(md.create("alice", "X", ""));
    ASSERT_TRUE(md.append("alice", "X", "Subject: a\r\n\r\nx\r\n"));
    const uint32_t md_old = md.uid_validity("alice", "X").value();
    ASSERT_TRUE(md.remove("alice", "X"));
    ASSERT_TRUE(md.create("alice", "X", ""));
    ASSERT_TRUE(md.append("alice", "X", "Subject: b\r\n\r\ny\r\n"));
    ASSERT_NE(md.uid_validity("alice", "X").value(), md_old);
    auto md_refused = md.expunge("alice", "X", {1}, md_old);
    ASSERT_FALSE(md_refused);
    EXPECT_EQ(md_refused.error().code(), imap::errc::validity_changed);
    EXPECT_EQ(md.open("alice", "X")->messages.size(), 1u);
    std::filesystem::remove_all(root);
}

// The backends' store and copy with a UIDVALIDITY (the copy's: of its
// source): refused for a mailbox made again (errc::validity_changed),
// nothing changed or copied; 0 asks for no check. Append and copy give the
// UIDVALIDITY of the mailbox the message went into
TEST(ImapHardeningHelpers, StoreAndCopyCheckUidValidity) {
    imap::flag_update seen;
    seen.uid = 1;
    seen.flags.push_back(sgcl::string("\\Seen"));
    auto has_seen = [](const auto& contents) {
        for (const auto& f : contents->messages[0].flags) {
            if (f == sgcl::string("\\Seen")) {
                return true;
            }
        }
        return false;
    };
    auto check = [&](const auto& mail) {
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.create("alice", "T", ""));
        auto first = mail.append("alice", "X", "Subject: a\r\n\r\nx\r\n");
        ASSERT_TRUE(first);
        const uint32_t old_validity = mail.uid_validity("alice", "X").value();
        EXPECT_EQ(first->uid_validity, old_validity);
        ASSERT_TRUE(mail.remove("alice", "X"));
        ASSERT_TRUE(mail.create("alice", "X", ""));
        ASSERT_TRUE(mail.append("alice", "X", "Subject: b\r\n\r\ny\r\n"));
        const uint32_t validity = mail.uid_validity("alice", "X").value();
        ASSERT_NE(validity, old_validity);
        // store
        auto refused = mail.store("alice", "X", {seen}, old_validity);
        ASSERT_FALSE(refused);
        EXPECT_EQ(refused.error().code(), imap::errc::validity_changed);
        EXPECT_FALSE(has_seen(mail.open("alice", "X")));
        EXPECT_TRUE(mail.store("alice", "X", {seen}, validity));
        EXPECT_TRUE(has_seen(mail.open("alice", "X")));
        EXPECT_TRUE(mail.store("alice", "X", {seen}, 0));   // no check
        // copy
        auto not_copied = mail.copy("alice", "X", {1}, "T", old_validity);
        ASSERT_FALSE(not_copied);
        EXPECT_EQ(not_copied.error().code(), imap::errc::validity_changed);
        EXPECT_EQ(mail.open("alice", "T")->messages.size(), 0u);
        auto copied = mail.copy("alice", "X", {1}, "T", validity);
        ASSERT_TRUE(copied);
        ASSERT_EQ(copied->size(), 1u);
        EXPECT_EQ((*copied)[0].uid_validity, mail.uid_validity("alice", "T").value());   // the target's
        auto unchecked = mail.copy("alice", "X", {1}, "T", 0);
        ASSERT_TRUE(unchecked);
        EXPECT_EQ(unchecked->size(), 1u);
        EXPECT_EQ(mail.open("alice", "T")->messages.size(), 2u);
        // a mailbox that does not exist: as before, whatever the UIDVALIDITY
        EXPECT_EQ(mail.store("alice", "Nope", {seen}, validity).error().code(), imap::errc::nonexistent);
        EXPECT_EQ(mail.copy("alice", "Nope", {1}, "T", validity).error().code(), imap::errc::nonexistent);
    };
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    check(mail);
    const std::string root = scratch_dir("md-store-copy-validity");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    check(md);
    std::filesystem::remove_all(root);
}

// A Maildir's UIDVALIDITY never repeats for a folder name: each is
// max(now, last + 1), last kept in the user's sgcl-uidvalidity under its
// own lock, so two processes remaking a folder in the same second give
// two values (a process-wide counter alone gave the same one); past 32
// bits it is refused
TEST(ImapHardeningHelpers, MaildirUidValidityNeverRepeats) {
    const std::string root = scratch_dir("md-uidvalidity");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    // two creates of one name in the same second
    ASSERT_TRUE(md.create("alice", "X", ""));
    const uint32_t first = md.uid_validity("alice", "X").value();
    ASSERT_TRUE(md.remove("alice", "X"));
    ASSERT_TRUE(md.create("alice", "X", ""));
    const uint32_t second = md.uid_validity("alice", "X").value();
    EXPECT_GT(second, first);
    // another process gave values ahead of the clock (its record on disk):
    // the next is past them, not the clock's
    const uint64_t ahead = uint64_t(std::time(nullptr)) + 100000;
    {
        std::ofstream out(root + "/alice/sgcl-uidvalidity", std::ios::binary | std::ios::trunc);
        out << ahead << "\n";
    }
    ASSERT_TRUE(md.remove("alice", "X"));
    ASSERT_TRUE(md.create("alice", "X", ""));
    EXPECT_EQ(uint64_t(md.uid_validity("alice", "X").value()), ahead + 1);
    // a second handle (as another process would) continues from the record
    imap::maildir_backend other{sgcl::string(root)};
    ASSERT_TRUE(other.create("alice", "Y", ""));
    EXPECT_EQ(uint64_t(other.uid_validity("alice", "Y").value()), ahead + 2);
    // a rename takes its new one from the record too
    ASSERT_TRUE(md.rename("alice", "Y", "Y2"));
    EXPECT_EQ(uint64_t(md.uid_validity("alice", "Y2").value()), ahead + 3);
    auto write_record = [&](const std::string& text) {
        std::ofstream out(root + "/alice/sgcl-uidvalidity", std::ios::binary | std::ios::trunc);
        out << text;
    };
    auto read_record = [&] {
        std::ifstream in(root + "/alice/sgcl-uidvalidity", std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    };
    // a folder's list there but not read (here a link to itself, which no
    // open follows, ELOOP): refused, not rebuilt under a new UIDVALIDITY
    // (none taken from the record); a second handle, as another process,
    // reads it from the disk
    ASSERT_TRUE(md.create("alice", "L", ""));
    ASSERT_TRUE(md.uid_validity("alice", "L"));
    std::filesystem::remove(root + "/alice/.L/sgcl-uidlist");
    std::filesystem::create_symlink("sgcl-uidlist", root + "/alice/.L/sgcl-uidlist");
    const std::string record = read_record();
    imap::maildir_backend reader{sgcl::string(root)};
    EXPECT_FALSE(reader.uid_validity("alice", "L"));
    EXPECT_EQ(read_record(), record);
    // a rename whose new UIDVALIDITY is refused leaves the folder where it
    // was, with the one it had (fe1054327 moved it first)
    write_record("garbage\n");
    auto moved = md.rename("alice", "Y2", "Y3");
    ASSERT_FALSE(moved);
    EXPECT_EQ(moved.error().code(), imap::errc::cannot);
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Y2/cur"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.Y3"));
    EXPECT_EQ(uint64_t(md.uid_validity("alice", "Y2").value()), ahead + 3);
    // a rename whose list cannot be written (a directory where its
    // temporary file goes) leaves the folder where it was, with the
    // UIDVALIDITY it had on the disk too (78e129d8c moved it first and wrote
    // the list after, unchecked)
    write_record(std::to_string(ahead + 10) + "\n");
    const std::string blocker = root + "/alice/.Y2/sgcl-uidlist.tmp." + std::to_string(::getpid());
    std::filesystem::create_directory(blocker);
    EXPECT_FALSE(md.rename("alice", "Y2", "Y3"));
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Y2/cur"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.Y3"));
    std::filesystem::remove(blocker);
    {
        imap::maildir_backend fresh{sgcl::string(root)};
        auto kept = fresh.uid_validity("alice", "Y2");
        ASSERT_TRUE(kept);
        EXPECT_EQ(uint64_t(*kept), ahead + 3);
    }
    // a file of the new name: refused before a new UIDVALIDITY is taken and
    // written (3a81659ae^ wrote it, then failed the move: ENOTDIR)
    {
        std::ofstream(root + "/alice/.Y3") << "x";
    }
    const std::string record_before = read_record();
    auto onto_file = md.rename("alice", "Y2", "Y3");
    ASSERT_FALSE(onto_file);
    EXPECT_EQ(onto_file.error().code(), imap::errc::already_exists);
    EXPECT_EQ(read_record(), record_before);   // no value taken
    std::filesystem::remove(root + "/alice/.Y3");
    {
        imap::maildir_backend fresh{sgcl::string(root)};
        auto kept = fresh.uid_validity("alice", "Y2");
        ASSERT_TRUE(kept);
        EXPECT_EQ(uint64_t(*kept), ahead + 3);
    }
    // a folder under it whose new name would pass 255 bytes: refused before
    // anything moves (the move of the one above it could come first)
    const std::string child(60, 'c');
    ASSERT_TRUE(md.create("alice", sgcl::string("Y2/" + child), ""));
    auto too_long = md.rename("alice", "Y2", sgcl::string(std::string(200, 'T')));
    ASSERT_FALSE(too_long);
    EXPECT_EQ(too_long.error().code(), imap::errc::cannot);
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Y2/cur"));
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Y2." + child + "/cur"));
    // a record that does not read as a number: refused, not the clock's guess
    write_record("garbage\n");
    ASSERT_TRUE(md.create("alice", "G", ""));
    auto g = md.uid_validity("alice", "G");
    ASSERT_FALSE(g);
    EXPECT_EQ(g.error().code(), imap::errc::cannot);
    // nor anything else but the digits of one number and a line feed (a
    // folder of its own each: a refused one stays without a list)
    const char* garbled[] = {"", "12x\n", " 12\n", "+12\n", "12\n\n", "12\r\n", "123456789012\n"};
    int k = 0;
    for (const char* text : garbled) {
        write_record(text);
        const sgcl::string name("G" + std::to_string(k++));
        ASSERT_TRUE(md.create("alice", name, ""));
        auto r = md.uid_validity("alice", name);
        ASSERT_FALSE(r) << '"' << text << '"';
        EXPECT_EQ(r.error().code(), imap::errc::cannot) << '"' << text << '"';
    }
    write_record("99999999999\n");   // eleven digits, past 32 bits
    ASSERT_TRUE(md.create("alice", "H", ""));
    auto h = md.uid_validity("alice", "H");
    ASSERT_FALSE(h);
    EXPECT_EQ(h.error().code(), imap::errc::limit);
    // the last 32-bit value given, then refused
    write_record("4294967294\n");
    ASSERT_TRUE(md.create("alice", "Z", ""));
    EXPECT_EQ(md.uid_validity("alice", "Z").value(), 4294967295u);
    ASSERT_TRUE(md.create("alice", "W", ""));
    auto w = md.uid_validity("alice", "W");
    ASSERT_FALSE(w);
    EXPECT_EQ(w.error().code(), imap::errc::limit);
    // a record that cannot be read (a link to itself): refused
    std::filesystem::remove(root + "/alice/sgcl-uidvalidity");
    std::filesystem::create_symlink("sgcl-uidvalidity", root + "/alice/sgcl-uidvalidity");
    ASSERT_TRUE(md.create("alice", "R", ""));
    EXPECT_FALSE(md.uid_validity("alice", "R"));
    std::filesystem::remove_all(root);
}

// A level of the hierarchy without mail of its own (a directory with no
// cur/, folders under it) renamed with them: e4a6a0c8b^ read it as a folder
// for its new UIDVALIDITY and refused it (errc::nonexistent), the folders
// under it maybe moved already
TEST(ImapHardeningHelpers, MaildirRenameMovesALevelWithoutMail) {
    const std::string root = scratch_dir("md-rename-level");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    ASSERT_TRUE(md.create("alice", "P/c", ""));
    std::filesystem::create_directories(root + "/alice/.P");   // no cur/: not a folder
    ASSERT_FALSE(std::filesystem::exists(root + "/alice/.P/cur"));
    // a read of it, a copy from it: no such mailbox, no lock file made in it
    EXPECT_EQ(md.read("alice", "P", 1).error().code(), imap::errc::nonexistent);
    EXPECT_EQ(md.copy("alice", "P", {1}, "INBOX").error().code(), imap::errc::nonexistent);
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.P/sgcl-uidlist.lock"));
    auto r = md.rename("alice", "P", "Q");
    ASSERT_TRUE(r) << sgcl_test::imap::text(r.error().message());
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Q"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.Q/cur"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.Q/sgcl-uidlist.lock"));   // no folder: no lock made in it
    EXPECT_TRUE(std::filesystem::is_directory(root + "/alice/.Q.c/cur"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.P"));
    EXPECT_FALSE(std::filesystem::exists(root + "/alice/.P.c"));
    std::filesystem::remove_all(root);
}

// A needle that folds to ASCII (the Kelvin sign to "k", sharp s to "ss")
// was taken as one that is not and never matched an ASCII text, which full
// case folding matches
TEST(ImapHardeningHelpers, NeedleFoldedToAsciiMatchesAsciiText) {
    d::SearchString ascii(std::string("OK STRASSE"));
    EXPECT_TRUE(d::Needle("\xE2\x84\xAA").in(ascii));   // U+212A KELVIN SIGN
    EXPECT_TRUE(d::Needle("stra\xC3\x9F" "e").in(ascii));    // strasse with sharp s
    EXPECT_TRUE(d::Needle("\xE2\x84\xAA").in(std::string_view("ok")));
    EXPECT_FALSE(d::Needle("\xE2\x84\xAA").in(std::string_view("no")));
}

// The server's VANISHED of a set as the client wrote it: its index built
// (before the hub's lock, as the session does), then the hub walked
static std::vector<sgcl::pair<uint32_t, uint32_t>> vanished_of(const d::Hub& hub, const imap::sequence_set* set, uint32_t star) {
    if (!set) {
        return d::Session::vanished_since(hub, nullptr, star);
    }
    d::SetIndex index;
    index.build(set->ranges());
    return d::Session::vanished_since(hub, &index, star);
}

// The UIDs a QRESYNC SELECT (and a UID FETCH's VANISHED) gives as
// VANISHED: its known set's ranges merged first, each UID once, whatever
// the ranges (the server walked the mailbox once per range, and
// overlapping ranges gave a UID again and again); the gaps as ranges
TEST(ImapHardeningHelpers, VanishedSinceMergesTheKnownRanges) {
    using Ranges = std::vector<sgcl::pair<uint32_t, uint32_t>>;
    imap::mailbox_contents c;
    c.uid_next = 8;
    for (uint32_t uid : {1u, 3u, 5u}) {
        imap::stored_message m;
        m.uid = uid;
        c.messages.push_back(m);
    }
    sgcl::tracked_ptr hub = sgcl::make_tracked<d::Hub>(imap::backend());
    hub->load(c);
    const uint32_t star = 5;   // "*": the last message's UID (RFC 9051 §9)
    const Ranges all{{2, 2}, {4, 4}, {6, 7}};   // every UID below UIDNEXT 8: 2, 4, 6:7
    EXPECT_EQ(vanished_of(*hub, nullptr, star), all);
    // 1:5, 1:5, 2:4, 2:5, 6 and 9:12 past UIDNEXT: 1:6
    auto known = imap::sequence_set::parse(sgcl::string("1:*,1:*,2:4,*:2,6,9:12"));
    ASSERT_TRUE(known);
    EXPECT_EQ(vanished_of(*hub, &*known, star), (Ranges{{2, 2}, {4, 4}, {6, 6}}));
    auto narrow = imap::sequence_set::parse(sgcl::string("4:2,2"));
    ASSERT_TRUE(narrow);
    EXPECT_EQ(vanished_of(*hub, &*narrow, star), (Ranges{{2, 2}, {4, 4}}));
    // many copies of one range: the mailbox looked at once
    std::string many;
    for (int i = 0; i < 2000; ++i) {
        many += i ? ",1:*" : "1:*";
    }
    auto copies = imap::sequence_set::parse(sgcl::string(many));
    ASSERT_TRUE(copies);
    EXPECT_EQ(vanished_of(*hub, &*copies, star), (Ranges{{2, 2}, {4, 4}}));
    // the edges: an empty set, a set past UIDNEXT, "*" alone (the last
    // message, there), "6:*" (5:6), a mailbox that never had a UID
    const imap::sequence_set past(sgcl::string("9:4294967295"));
    EXPECT_TRUE(vanished_of(*hub, &past, star).empty());
    const imap::sequence_set last(sgcl::string("*"));
    EXPECT_TRUE(vanished_of(*hub, &last, star).empty());
    const imap::sequence_set beyond(sgcl::string("6:*"));
    EXPECT_EQ(vanished_of(*hub, &beyond, star), (Ranges{{6, 6}}));
    // the "*" ranges as one span (4:5 here) put in its place among the
    // others: before 7, after 1:2; and walked first when it starts first
    // and overlaps the next (1:5, then 3:6 only from 6)
    const imap::sequence_set between(sgcl::string("1:2,7,*:4"));
    EXPECT_EQ(vanished_of(*hub, &between, star), (Ranges{{2, 2}, {4, 4}, {7, 7}}));
    const imap::sequence_set overlap(sgcl::string("3:6,*:1"));
    EXPECT_EQ(vanished_of(*hub, &overlap, star), (Ranges{{2, 2}, {4, 4}, {6, 6}}));
    const imap::sequence_set nothing;
    EXPECT_TRUE(vanished_of(*hub, &nothing, star).empty());
    sgcl::tracked_ptr fresh = sgcl::make_tracked<d::Hub>(imap::backend());
    fresh->load(imap::mailbox_contents());
    EXPECT_TRUE(vanished_of(*fresh, nullptr, fresh->uid_next).empty());
    EXPECT_TRUE(vanished_of(*fresh, &*copies, fresh->uid_next).empty());
}

// "*" in the set of a UID FETCH's VANISHED (and of a QRESYNC's known
// UIDs) is the UID of the last message, UIDNEXT only in an empty mailbox
// (RFC 9051 §9, seq-number; review imap-bound O1): UIDs 1 and 2, UIDNEXT
// 10, "5:*" is 2:5, and the UIDs of it gone are 3:5. The old code took
// "*" for UIDNEXT - 1: 5:9, so 3 and 4 were never reported and 6:9, outside
// the client's set, were. Fails on the old code
TEST(ImapHardeningHelpers, VanishedStarIsTheLastMessage) {
    using Ranges = std::vector<sgcl::pair<uint32_t, uint32_t>>;
    imap::mailbox_contents c;
    c.uid_next = 10;
    for (uint32_t uid : {1u, 2u}) {
        imap::stored_message m;
        m.uid = uid;
        c.messages.push_back(m);
    }
    sgcl::tracked_ptr hub = sgcl::make_tracked<d::Hub>(imap::backend());
    hub->load(c);
    const imap::sequence_set from5(sgcl::string("5:*"));
    EXPECT_EQ(vanished_of(*hub, &from5, 2), (Ranges{{3, 5}}));
    // an empty mailbox: "*" is UIDNEXT, past every UID given: 5:9
    imap::mailbox_contents none;
    none.uid_next = 10;
    sgcl::tracked_ptr empty = sgcl::make_tracked<d::Hub>(imap::backend());
    empty->load(none);
    EXPECT_EQ(vanished_of(*empty, &from5, 10), (Ranges{{5, 9}}));
}

// A wide span of UIDs without messages is one range, not a number for
// each UID (imap-bound, 2026-10-16): UIDs 1 and 3 000 000 gave 2 000 000
// numbers of 4 bytes (the cap; the rest never reported), 8 MB for one
// SELECT, whatever the client's set. Fails on the old code: the count of
// UIDs given and the peak memory
TEST(ImapHardeningHelpers, VanishedSpanIsOneRange) {
    imap::mailbox_contents c;
    c.uid_next = 3000001;
    for (uint32_t uid : {1u, 3000000u}) {
        imap::stored_message m;
        m.uid = uid;
        c.messages.push_back(m);
    }
    sgcl::tracked_ptr hub = sgcl::make_tracked<d::Hub>(imap::backend());
    hub->load(c);
    auto known = imap::sequence_set::parse(sgcl::string("1:*,2:2999999,1:4294967295"));
    ASSERT_TRUE(known);
    // both forms once before the meter, as EXPECT_MEMORY_LINEAR does: a
    // block the process makes on its first use of a path (past the 4 KB
    // bound when this test runs first) is the process's, not the call's
    (void)vanished_of(*hub, nullptr, 3000000);
    (void)vanished_of(*hub, &*known, 3000000);
    memory_meter m;
    auto gone = vanished_of(*hub, nullptr, 3000000);
    auto gone_known = vanished_of(*hub, &*known, 3000000);
    m.stop();
    using Ranges = std::vector<sgcl::pair<uint32_t, uint32_t>>;
    EXPECT_EQ(gone, (Ranges{{2, 2999999}}));
    EXPECT_EQ(gone_known, (Ranges{{2, 2999999}}));
    if (memory_meter::unmanaged_counted()) {
        // two vectors of one range and the merged spans of three: a few
        // hundred bytes (the old code: a peak of 20 971 552 bytes)
        EXPECT_LE(m.unmanaged().peak_bytes, size_t(4) << 10) << m.unmanaged().peak_bytes;
    }
}

// The bytes per message of the mailbox: each message after a gap adds one
// range of 8 bytes, at most 24 held and 16 allocated with the vector's
// doubling (measured: 12.3 B peak, 16.4 B allocated per message; the bound
// 32), never the gap's UIDs (here 999 of 4 bytes before every message:
// the old code's 2097 B peak and 2796 B allocated per message, cut at two
// million UIDs)
TEST(ImapHardeningHelpers, VanishedBytesPerMessage) {
    auto gen = [](size_t n) {
        imap::mailbox_contents c;
        c.uid_next = uint32_t(1000 * n + 1);
        for (size_t i = 1; i <= n; ++i) {
            imap::stored_message m;
            m.uid = uint32_t(1000 * i);
            c.messages.push_back(m);
        }
        sgcl::tracked_ptr hub = sgcl::make_tracked<d::Hub>(imap::backend());
        hub->load(c);
        return hub;
    };
    EXPECT_MEMORY_LINEAR(gen, [](const sgcl::tracked_ptr<d::Hub>& hub) { return vanished_of(*hub, nullptr, hub->msgs.back().uid); },
                         memory_linearity::Options{.peak_per_unit = 32, .allocated_per_unit = 32, .which = memory_linearity::memory::unmanaged});
}

// The plain bytes per message of a mailbox read whole, each message with a
// keyword of its own of 30 characters (review D7): the message's own list
// of its keywords stays plain, its vector's block (one 24-byte string, 32 B
// in malloc's 16-byte steps) and the string past its inline room (32 B):
// measured 64.0 B peak, 96.0 B allocated a message; the mailbox's list of
// the keywords in use and its lowered index are managed and count for
// nothing here. The bounds 80 and 120 leave a quarter of slack. The old
// code kept both lists plain (the keyword twice more past its inline room,
// a node of the index, the vector's doubling): 217.6 B peak and 256.6 B
// allocated a message
TEST(ImapHardeningHelpers, KeywordsInUsePlainBytesPerMessage) {
    auto gen = [](size_t n) {
        imap::mailbox_contents c;
        c.uid_next = uint32_t(n + 1);
        for (size_t i = 1; i <= n; ++i) {
            imap::stored_message m;
            m.uid = uint32_t(i);
            char k[31];
            std::snprintf(k, sizeof k, "keyword-%022zu", i);
            m.flags.push_back(sgcl::string(std::string_view(k, 30)));
            c.messages.push_back(m);
        }
        return c;
    };
    auto load = [](const imap::mailbox_contents& c) {
        sgcl::tracked_ptr hub = sgcl::make_tracked<d::Hub>(imap::backend());
        hub->load(c);
        return hub;
    };
    EXPECT_MEMORY_LINEAR(gen, load, memory_linearity::Options{.peak_per_unit = 80, .allocated_per_unit = 120, .which = memory_linearity::memory::unmanaged});
}

// A VANISHED a server pushes lowers the client's EXISTS by the UIDs it
// names, counted in 64 bits: the old code summed them in 32, and two
// ranges of 2^32 - 1 UIDs and 2 wrapped to 1 (EXISTS 5 became 4, not 0)
TEST(ImapHardeningHelpers, VanishedPushCountedWithoutWrap) {
    auto impl = sgcl::make_tracked<d::ClientImpl>();
    impl->has_mailbox = true;
    auto take = [&](const std::string& raw) {
        d::Response r;
        ASSERT_TRUE(d::parse_response(raw, r)) << raw;
        d::take_untagged(*impl, raw, r);
    };
    impl->mailbox.exists = 5;
    take("* VANISHED 1:4294967295,1:2");
    EXPECT_EQ(impl->mailbox.exists, 0u);
    impl->mailbox.exists = 5;
    take("* VANISHED 7,9:8");   // three UIDs, a range written descending
    EXPECT_EQ(impl->mailbox.exists, 2u);
    take("* VANISHED 1:2");     // exactly what is left
    EXPECT_EQ(impl->mailbox.exists, 0u);
    take("* VANISHED 3");       // none left: stays 0
    EXPECT_EQ(impl->mailbox.exists, 0u);
    impl->mailbox.exists = 5;
    take("* VANISHED (EARLIER) 1:3");   // UIDs gone before, not now: no count
    EXPECT_EQ(impl->mailbox.exists, 5u);
}

// later-net L3: the UIDs a set can name in the selected mailbox, from what
// the client knows (UIDNEXT told, messages come since), each value derived
// by hand: the messages below UIDNEXT u are at most u - 1, those come since
// (k) are the only ones at or past it, "*" the highest UID
TEST(ImapHardeningHelpers, UidsThatCanExist) {
    auto set = [](const char* t) { return imap::sequence_set(sgcl::string(t)); };
    auto bound = [&](const char* t, uint32_t u, uint64_t k) { return d::uids_that_can_exist(set(t), u, k); };
    EXPECT_EQ(bound("1:*", 0, 0), UINT64_MAX);          // no UIDNEXT told: nothing known
    EXPECT_EQ(bound("1:*", 101, 0), 100u);              // UIDs 1..100
    EXPECT_EQ(bound("1:*", 101, 10), 110u);             // and ten come since
    EXPECT_EQ(bound("95:*", 101, 0), 6u);               // 95..100
    EXPECT_EQ(bound("*:95", 101, 0), 6u);               // written the other way
    EXPECT_EQ(bound("200:*", 101, 0), 1u);              // the last message alone
    EXPECT_EQ(bound("200:*", 101, 3), 4u);              // it, or up to three come since
    EXPECT_EQ(bound("*", 101, 0), 1u);
    EXPECT_EQ(bound("1:*", 1, 0), 0u);                  // UIDNEXT 1: an empty mailbox
    EXPECT_EQ(bound("1:*", 1, 2), 2u);
    EXPECT_EQ(bound("*", 1, 0), 0u);
    EXPECT_EQ(bound("100:95", 101, 0), 6u);             // a range written descending
    EXPECT_EQ(bound("1:50,40:100,1:*", 101, 0), 100u);  // repeats: never past UIDNEXT - 1
    EXPECT_EQ(bound("5,7,9", 101, 0), 3u);
    EXPECT_EQ(bound("150:160", 101, 0), 0u);            // past UIDNEXT and nothing come
    EXPECT_EQ(bound("150:160", 101, 4), 4u);
    EXPECT_EQ(bound("150:160", 101, 40), 11u);
    EXPECT_EQ(bound("1:4294967295", 4294967295u, 7), 4294967294u + 1u);   // the whole space: one past it (UID 4294967295)
    EXPECT_EQ(d::uids_that_can_exist(imap::sequence_set::saved(), 101, 2), 102u);   // "$" as "1:*"
    EXPECT_EQ(d::uids_that_can_exist(imap::sequence_set(), 101, 2), 0u);
}

// fix-imap-m: a set a server sent held to what the client knows of the
// UIDs (within_known): the UIDs the command named ("*" or "$": any), of
// those at or past UIDNEXT u at most the k messages come since (their UIDs
// may skip), a repeat refused only for COPYUID's source; each value
// derived by hand
TEST(ImapHardeningHelpers, WithinKnown) {
    auto set = [](const char* t) { return imap::sequence_set(sgcl::string(t)); };
    auto fits = [&](const char* answer, const char* named, uint32_t u, uint64_t k, bool distinct = false) {
        const imap::sequence_set n = named ? set(named) : imap::sequence_set();
        return d::within_known(set(answer), d::KnownUids{named ? &n : nullptr, u, k, distinct});
    };
    EXPECT_TRUE(fits("1:100", nullptr, 101, 0));            // every UID below UIDNEXT
    EXPECT_FALSE(fits("101", nullptr, 101, 0));             // at UIDNEXT, and nothing came
    EXPECT_TRUE(fits("1:100,500", nullptr, 101, 1));        // one came: its UID may skip
    EXPECT_FALSE(fits("500:501", nullptr, 101, 1));         // two past UIDNEXT for one come
    EXPECT_TRUE(fits("500,500,500", nullptr, 101, 1));      // a repeat counted once
    EXPECT_FALSE(fits("500,500", nullptr, 101, 1, true));   // and refused when distinct
    EXPECT_TRUE(fits("1:2,3", nullptr, 101, 0, true));      // adjacent ranges: no repeat
    EXPECT_FALSE(fits("1:3,3:4", nullptr, 101, 0, true));
    EXPECT_TRUE(fits("4294967295", nullptr, 0, 0));         // no UIDNEXT told: no bound
    EXPECT_TRUE(fits("3,7:8", "1:10", 101, 0));
    EXPECT_FALSE(fits("3,11", "1:10", 101, 0));             // 11 not named
    EXPECT_TRUE(fits("4:6", "6,1:3,4:5", 101, 0));          // named across adjacent ranges
    EXPECT_FALSE(fits("4:7", "1:3,4:5,7", 101, 0));         // 6 not named
    EXPECT_TRUE(fits("5,100", "5,90:*", 101, 0));           // "*": any UID
    EXPECT_FALSE(fits("5,101", "5,90:*", 101, 0));          // but none at UIDNEXT with nothing come
    EXPECT_TRUE(fits("200", "200", 101, 1));
    EXPECT_FALSE(fits("200,300", "200,300", 101, 1));       // named, but two past UIDNEXT for one come
    EXPECT_FALSE(fits("*", nullptr, 0, 0));                 // a server's set names no "*"
    const imap::sequence_set saved = imap::sequence_set::saved(), none;
    EXPECT_TRUE(d::within_known(set("3,9"), d::KnownUids{&saved, 101, 0, false}));   // "$": any UID
    EXPECT_FALSE(d::within_known(set("3,101"), d::KnownUids{&saved, 101, 0, false}));
    EXPECT_TRUE(d::within_known(none, d::KnownUids{&saved, 101, 0, true}));
    EXPECT_FALSE(d::within_known(set("3"), d::KnownUids{&none, 101, 0, false}));     // the command named none
}

// fix-imap-m M3: a UID FETCH's list is reserved up to the messages it can
// return, which was the set's count or the server's EXISTS alone: UIDNEXT
// 101 told before EXISTS 100 000 (every message below it), "1:*" can
// return 100 (the old bound 100 000, so the first reservation was 1024
// messages, FetchReserveFirst, for the 100); "1:10" 10; "$" as "1:*"; ten
// come since: 110; without a UIDNEXT, EXISTS. Each value derived by hand.
// Fails on the old bound (the UIDs that can exist left out): 100 000 for
// "1:*" and "$", 100 010 after the arrivals
TEST(ImapHardeningHelpers, FetchBoundHeldToTheUidsThatCanExist) {
    auto impl = sgcl::make_tracked<d::ClientImpl>();
    impl->has_mailbox = true;
    auto take = [&](const std::string& raw) {
        d::Response r;
        ASSERT_TRUE(d::parse_response(raw, r)) << raw;
        d::take_untagged(*impl, raw, r);
    };
    take("* OK [UIDNEXT 101] n");
    take("* 100000 EXISTS");
    EXPECT_EQ(d::fetch_bound(*impl, imap::sequence_set::all()), 100u);
    EXPECT_EQ(d::fetch_bound(*impl, imap::sequence_set(1, 10)), 10u);
    EXPECT_EQ(d::fetch_bound(*impl, imap::sequence_set::saved()), 100u);
    take("* 100010 EXISTS");
    EXPECT_EQ(d::fetch_bound(*impl, imap::sequence_set::all()), 110u);
    auto other = sgcl::make_tracked<d::ClientImpl>();
    other->has_mailbox = true;
    d::Response r;
    const std::string raw = "* 5000 EXISTS";
    ASSERT_TRUE(d::parse_response(raw, r));
    d::take_untagged(*other, raw, r);
    EXPECT_EQ(d::fetch_bound(*other, imap::sequence_set::all()), 5000u);   // no UIDNEXT: EXISTS
}

// later-net review O1: an untagged UIDVALIDITY of another value while a
// mailbox is selected numbers the UIDs again: the UIDNEXT told before is of
// the old ones and bounds nothing until another is told (the same value
// changes nothing)
TEST(ImapHardeningHelpers, UidvalidityChangeForgetsTheUidnext) {
    auto impl = sgcl::make_tracked<d::ClientImpl>();
    impl->has_mailbox = true;
    auto take = [&](const std::string& raw) {
        d::Response r;
        ASSERT_TRUE(d::parse_response(raw, r)) << raw;
        d::take_untagged(*impl, raw, r);
    };
    const imap::sequence_set all = imap::sequence_set::all();
    take("* 100 EXISTS");
    take("* OK [UIDVALIDITY 7] v");
    take("* OK [UIDNEXT 101] n");
    EXPECT_EQ(d::existing_uids_bound(*impl, all), 100u);   // the first EXISTS is the count, not arrivals
    take("* 102 EXISTS");
    EXPECT_EQ(d::existing_uids_bound(*impl, all), 102u);   // two come since
    take("* OK [UIDVALIDITY 7] v");
    EXPECT_EQ(d::existing_uids_bound(*impl, all), 102u);
    take("* OK [UIDVALIDITY 8] v");
    EXPECT_EQ(impl->mailbox.uid_next, 0u);
    EXPECT_EQ(d::existing_uids_bound(*impl, all), UINT64_MAX);
    take("* OK [UIDNEXT 40] n");
    EXPECT_EQ(d::existing_uids_bound(*impl, all), 39u);
}

// The memory of a COPYUID per UID the client knows can exist (later-net
// L3): UIDNEXT n + 1 and EXISTS 4n; a COPYUID of n pairs is taken, one of
// 4n pairs, which EXISTS allows, is refused before anything is made. The
// old bound (EXISTS and the budget) took both: 41.0 bytes a unit; then two
// vectors of the n taken, 8.2 bytes a unit; since DESIGN 596 the sets are
// ranges, 0 bytes a unit measured (Debug; the bound 1, as in
// CopyuidCostsItsRangesNotItsPairs). Managed memory: counted in Debug
TEST(ImapHardeningHelpers, CopyuidBytesPerKnownUid) {
    struct Input {
        sgcl::tracked_ptr<d::ClientImpl> c;
        d::Done fits, over;
    };
    auto gen = [](size_t n) {
        Input in;
        in.c = sgcl::make_tracked<d::ClientImpl>();
        in.c->has_mailbox = true;
        auto take = [&](const std::string& raw) {
            d::Response r;
            if (d::parse_response(raw, r)) {
                d::take_untagged(*in.c, raw, r);
            }
        };
        take("* " + std::to_string(4 * n) + " EXISTS");
        take("* OK [UIDNEXT " + std::to_string(n + 1) + "] n");   // after EXISTS: every message below it
        in.fits.status = in.over.status = d::Status::ok;
        in.fits.code = in.over.code = "COPYUID";
        in.fits.code_data = "9 1:" + std::to_string(n) + " 1:" + std::to_string(n);
        in.over.code_data = "9 1:" + std::to_string(4 * n) + " 1:" + std::to_string(4 * n);
        return in;
    };
    // what gen makes, checked once
    {
        Input in = gen(1000);
        EXPECT_EQ(uids_in_order(d::copyuid_of(*in.c, in.fits, imap::sequence_set::all(), 0).source).size(), 1000u);
        EXPECT_TRUE(d::copyuid_of(*in.c, in.over, imap::sequence_set::all(), 0).source.empty());
    }
    auto f = [](const Input& in) {
        auto a = d::copyuid_of(*in.c, in.fits, imap::sequence_set::all(), 0);
        auto b = d::copyuid_of(*in.c, in.over, imap::sequence_set::all(), 0);
        return a.source.ranges().size() + b.source.ranges().size();
    };
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1, .allocated_per_unit = 1});
}

// fix-reports-net O1 (DESIGN 596): a COPYUID's two sets were expanded into
// two vectors of UIDs, so a server telling n messages (EXISTS, nothing else
// bounding a "*" copy) made 8 bytes a pair from ~40 bytes of its line, up
// to the budget of max_literal_bytes (256 MiB by default). The sets are now
// kept as the ranges the server wrote: a COPYUID of n pairs in one range
// costs nothing more as n grows (0 bytes a pair measured; the bound, 1, is
// below the old code's 8, two UIDs of 4 bytes), and "1:4294967295" under
// an EXISTS of 4294967295 is taken as its one range (272 bytes measured,
// the bound 4096), where the old code refused it (past the budget) and a
// lift of the budget would have made 32 GiB. Fails on the old code: 8.2
// bytes a pair (Debug), and the large one refused. Managed memory:
// counted in Debug
TEST(ImapHardeningHelpers, CopyuidCostsItsRangesNotItsPairs) {
    struct Input {
        sgcl::tracked_ptr<d::ClientImpl> c;
        d::Done done;
    };
    auto gen = [](size_t n) {
        Input in;
        in.c = sgcl::make_tracked<d::ClientImpl>();
        in.c->has_mailbox = true;
        const std::string exists = "* " + std::to_string(n) + " EXISTS";
        d::Response r;
        if (d::parse_response(exists, r)) {
            d::take_untagged(*in.c, exists, r);
        }
        in.done.status = d::Status::ok;
        in.done.code = "COPYUID";
        in.done.code_data = "9 1:" + std::to_string(n) + " 1:" + std::to_string(n);
        return in;
    };
    const imap::sequence_set all = imap::sequence_set::all();
    {
        Input in = gen(1000);   // what gen makes, checked once: taken
        EXPECT_FALSE(d::copyuid_of(*in.c, in.done, all, 0).source.empty());
    }
    auto f = [&](const Input& in) {
        auto r = d::copyuid_of(*in.c, in.done, all, 0);
        return r.source.empty() ? 0 : 1;
    };
    {
        Input in = gen(4294967295u);
        memory_meter m;
        auto r = d::copyuid_of(*in.c, in.done, all, 0);
        m.stop();
        EXPECT_FALSE(r.source.empty()) << "a COPYUID of 1:4294967295 under EXISTS 4294967295 refused";
        EXPECT_LT(m.allocated_bytes(), size_t(4096)) << m.describe();
    }
    EXPECT_MEMORY_LINEAR(gen, f, memory_linearity::Options{.peak_per_unit = 1, .allocated_per_unit = 1});
}

// A Maildir store or copy past 26 keywords half-way: the messages before
// the refused one were renamed with the letters of keywords never saved
// (the same handle then showed them, another process a letter of nothing).
// Every change's letters are checked first: a refusal changes nothing
TEST(ImapHardeningHelpers, MaildirKeywordLimitRefusesBeforeAnyChange) {
    const std::string root = scratch_dir("md-keywords");
    imap::maildir_backend md{sgcl::string(root)};
    ASSERT_TRUE(md.add_user("alice", "secret"));
    ASSERT_TRUE(md.append("alice", "INBOX", "Subject: a\r\n\r\nx\r\n"));
    ASSERT_TRUE(md.append("alice", "INBOX", "Subject: b\r\n\r\ny\r\n"));
    imap::flag_update many;
    many.uid = 1;
    for (int i = 0; i < 25; ++i) {
        many.flags.push_back(sgcl::string("$k" + std::to_string(i)));
    }
    ASSERT_TRUE(md.store("alice", "INBOX", {many}));
    imap::flag_update first = many;
    first.flags.push_back(sgcl::string("$x"));   // the 26th: fits
    imap::flag_update second;
    second.uid = 2;
    second.flags.push_back(sgcl::string("$y"));   // the 27th: refused
    auto r = md.store("alice", "INBOX", {first, second});
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), imap::errc::limit);
    auto has = [&](const imap::maildir_backend& b, const char* flag) {
        // the contents held by a name: a range-for over a member of the
        // temporary open() gives dangles once the loop starts (C++20)
        auto box = b.open("alice", "INBOX");
        if (!box || box->messages.empty()) {
            ADD_FAILURE() << "INBOX not read";
            return false;
        }
        for (const auto& f : box->messages[0].flags) {
            if (f == sgcl::string(flag)) {
                return true;
            }
        }
        return false;
    };
    EXPECT_FALSE(has(md, "$x"));
    {
        imap::maildir_backend fresh{sgcl::string(root)};
        EXPECT_FALSE(has(fresh, "$x"));
        EXPECT_TRUE(has(fresh, "$k24"));
    }
    // a copy into a folder that would pass 26: nothing linked
    ASSERT_TRUE(md.create("alice", "T", ""));
    ASSERT_TRUE(md.append("alice", "T", "Subject: t\r\n\r\nz\r\n", {sgcl::string("$t"), sgcl::string("$u")}));   // 2 + 25 = 27
    auto c = md.copy("alice", "INBOX", {1, 2}, "T");
    ASSERT_FALSE(c);
    EXPECT_EQ(c.error().code(), imap::errc::limit);
    EXPECT_EQ(md.open("alice", "T")->messages.size(), 1u);
    std::filesystem::remove_all(root);
}

// The reader's CR carried over a read boundary (a CR at the end of one
// read, its LF first in the next) belongs to the line read in that call:
// a literal ending in CR already in out lost that CR when the LF after it
// came in the next read (16 KB boundaries of a server's reader), the
// command shrank under the session's offsets and the session's coroutine
// ended on an exception, never closing the connection (imap_command fuzz,
// regress_literal_cr_at_read_boundary)
TEST(ImapHardeningHelpers, ReaderKeepsALiteralsLastCr) {
    auto [client, server] = net::connection::in_memory();
    d::Reader reader;
    reader.reset(server);
    std::string out = "A1 X {4}\r\nlit\r";   // a command whose literal ends in CR, read before
    const size_t before = out.size();
    auto writer = async::spawn([](net::connection c) -> async::task<void> {
        (void)co_await c.async_write(string("\n"));   // the line's end, alone in a read
        (void)c.close_write();
    }(client));
    auto line = async::spawn(reader.read_line(out, 1000));
    auto end = line.wait();
    writer.wait();
    ASSERT_TRUE(end);
    EXPECT_EQ(*end, d::LineEnd::ok);
    EXPECT_EQ(out.size(), before);   // the literal's CR kept, nothing appended
    EXPECT_EQ(out.back(), '\r');
    // a CR this call appended still goes with the LF of the next read
    auto [c2, s2] = net::connection::in_memory();
    d::Reader r2;
    r2.reset(s2);
    std::string line2;
    auto w2 = async::spawn([](net::connection c) -> async::task<void> {
        (void)co_await c.async_write(string("A2 NOOP\r"));
        (void)co_await c.async_write(string("\n"));
        (void)c.close_write();
    }(c2));
    auto got2 = async::spawn(r2.read_line(line2, 1000));
    auto end2 = got2.wait();
    w2.wait();
    ASSERT_TRUE(end2);
    EXPECT_EQ(*end2, d::LineEnd::ok);
    EXPECT_EQ(line2, "A2 NOOP");
}

// From the final review: read_exact made out the literal's whole
// announced size (zero-filled) before a byte of it came, so a client that
// announced {67108864} and sent nothing held 64 MiB of the server's per
// connection until its idle timeout. out grows as the bytes come; a
// literal that comes whole in many reads is read exactly, and nothing past
// it
TEST(ImapHardeningHelpers, ReaderGrowsALiteralAsItsBytesCome) {
    auto [client, server] = net::connection::in_memory();
    d::Reader reader;
    reader.reset(server);
    std::string out = "A1 APPEND X {67108864}\r\n";
    const size_t before = out.size();
    auto writer = async::spawn([](net::connection c) -> async::task<void> {
        (void)co_await c.async_write(string("0123456789"));
        (void)c.close_write();
    }(client));
    auto got = async::spawn(reader.read_exact(out, size_t(64) << 20));
    auto r = got.wait();
    writer.wait();
    ASSERT_TRUE(r);
    EXPECT_FALSE(*r);   // the stream ended first
    EXPECT_EQ(out.size(), before + 10);
    EXPECT_EQ(out.substr(before), "0123456789");
    EXPECT_LT(out.capacity(), size_t(1) << 20);   // the code before: 64 MiB
    // whole, past several of the reader's blocks, then a line after it
    auto [c2, s2] = net::connection::in_memory();
    d::Reader r2;
    r2.reset(s2);
    std::string data;
    for (size_t i = 0; i < 100000; ++i) {
        data += char('a' + i % 26);
    }
    auto w2 = async::spawn([](net::connection c, sgcl::string text) -> async::task<void> {
        (void)co_await c.async_write(text);
        (void)co_await c.async_write(string(" tail\r\n"));
        (void)c.close_write();
    }(c2, sgcl::string(data)));
    std::string lit = "x";
    auto got2 = async::spawn(r2.read_exact(lit, data.size()));
    auto e2 = got2.wait();
    ASSERT_TRUE(e2);
    EXPECT_TRUE(*e2);
    EXPECT_EQ(lit.size(), data.size() + 1);
    EXPECT_TRUE(lit.substr(1) == data);
    std::string line;
    auto rest = async::spawn(r2.read_line(line, 1000));
    auto e3 = rest.wait();
    w2.wait();
    ASSERT_TRUE(e3);
    EXPECT_EQ(*e3, d::LineEnd::ok);
    EXPECT_EQ(line, " tail");
}

// The reader's line mask kept between read_line calls (64 bytes of '\n'
// bits from the buffer as it is): random streams of lines of every length
// around the mask's width and past a small reader's room (its bytes moved
// to the front, the buffer refilled mid-line, a CR and its LF in two
// reads), written in pieces of every size; read_line mixed with
// read_exact and skip (a literal), each answer checked against the text
TEST(ImapHardeningHelpers, ReaderLineMaskAtEveryBoundary) {
    std::mt19937 rng(20261015);
    for (int round = 0; round < 120; ++round) {
        std::string text;
        for (size_t k = 1 + rng() % 60; k > 0; --k) {
            const size_t len = rng() % 4 == 0 ? 62 + rng() % 4 : rng() % 3 == 0 ? rng() % 400 : rng() % 90;
            for (size_t i = 0; i < len; ++i) {
                text += char('a' + rng() % 26);
            }
            text += rng() % 4 ? "\r\n" : "\n";
        }
        const size_t piece = std::array<size_t, 6>{1, 13, 63, 64, 65, 5000}[rng() % 6];
        const size_t room = std::array<size_t, 3>{128, 300, size_t(16) << 10}[rng() % 3];
        auto [client, server] = net::connection::in_memory();
        auto writer = async::spawn([](net::connection c, sgcl::string t, size_t piece) -> async::task<void> {
            std::string_view v = t.as_string_view();
            for (size_t at = 0; at < v.size(); at += piece) {
                (void)co_await c.async_write(string(v.substr(at, piece)));
            }
            (void)c.close_write();
        }(client, sgcl::string(text), piece));
        const uint64_t seed = rng();
        auto reading = async::spawn([](net::connection c, std::string text, size_t room, uint64_t seed) -> async::task<std::string> {
            std::mt19937_64 r(seed);
            d::Reader reader(room);
            reader.reset(c);
            size_t pos = 0;
            while (pos < text.size()) {
                const unsigned op = r() % 6;
                if (op == 4) {   // a literal of the next bytes
                    const size_t n = std::min<size_t>(r() % 150, text.size() - pos);
                    std::string out = "x";
                    auto got = co_await reader.read_exact(out, n);
                    if (!got || !*got || out.substr(1) != text.substr(pos, n)) {
                        co_return "read_exact at " + std::to_string(pos);
                    }
                    pos += n;
                } else if (op == 5) {
                    const size_t n = std::min<size_t>(r() % 150, text.size() - pos);
                    auto got = co_await reader.skip(n);
                    if (!got || !*got) {
                        co_return "skip at " + std::to_string(pos);
                    }
                    pos += n;
                } else {
                    std::string out;
                    auto end = co_await reader.read_line(out, size_t(1) << 20);
                    const size_t lf = text.find('\n', pos);
                    if (lf == std::string::npos) {
                        co_return (end && *end == d::LineEnd::eof) ? std::string() : "eof expected at " + std::to_string(pos);
                    }
                    std::string expected = text.substr(pos, lf - pos);
                    if (!expected.empty() && expected.back() == '\r') {
                        expected.pop_back();
                    }
                    if (!end || *end != d::LineEnd::ok || out != expected) {
                        co_return "read_line at " + std::to_string(pos);
                    }
                    pos = lf + 1;
                }
            }
            std::string out;
            auto end = co_await reader.read_line(out, 1000);
            co_return (end && *end == d::LineEnd::eof) ? std::string() : std::string("no eof at the end");
        }(server, text, room, seed));
        const std::string failure = reading.wait();
        (void)server.close();   // a reader that stopped early must not leave the writer waiting
        writer.wait();
        ASSERT_EQ(failure, "") << "round " << round << " piece " << piece << " room " << room;
    }
}

// The keywords of a STORE each once whatever their case, the first
// spelling kept, in their order; 128 distinct at most (more: false). An
// APPEND message's flags counted the same, system flags not among them
TEST(ImapHardeningHelpers, DistinctKeywords) {
    std::vector<std::string> kw = {"a", "B", "A", "b", "c", "a"};
    ASSERT_TRUE(d::Session::distinct_keywords(kw));
    EXPECT_EQ(kw, (std::vector<std::string>{"a", "B", "c"}));
    std::vector<std::string> none;
    EXPECT_TRUE(d::Session::distinct_keywords(none));
    EXPECT_TRUE(none.empty());
    std::vector<std::string> many;
    for (size_t i = 0; i < d::Session::max_keywords; ++i) {
        many.push_back("k" + std::to_string(i));
        many.push_back("K" + std::to_string(i));   // the same, another case
    }
    ASSERT_TRUE(d::Session::distinct_keywords(many));
    EXPECT_EQ(many.size(), d::Session::max_keywords);
    many.push_back("one-more");
    EXPECT_FALSE(d::Session::distinct_keywords(many));
    sgcl::vector<sgcl::string> flags;
    for (size_t i = 0; i < d::Session::max_keywords; ++i) {
        flags.push_back(sgcl::string("k" + std::to_string(i)));
        flags.push_back(sgcl::string("K" + std::to_string(i)));
    }
    flags.push_back(sgcl::string("\\Seen"));
    EXPECT_TRUE(d::Session::keywords_within(flags));
    flags.push_back(sgcl::string("one-more"));
    EXPECT_FALSE(d::Session::keywords_within(flags));
}

TEST(ImapHardeningHelpers, PasswordEqual) {
    EXPECT_TRUE(d::password_equal("", ""));
    EXPECT_TRUE(d::password_equal("secret", "secret"));
    EXPECT_FALSE(d::password_equal("secret", "secreT"));
    EXPECT_FALSE(d::password_equal(std::string_view("secret\0", 7), "secret"));
    EXPECT_FALSE(d::password_equal("", "x"));
    const std::string big(100000, 'p');
    EXPECT_TRUE(d::password_equal(big, big));
    EXPECT_FALSE(d::password_equal(big, big + "p"));
}
