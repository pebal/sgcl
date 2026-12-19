//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// concurrent::bloom_filter, hyperloglog and count_min_sketch: the shapes
// from their targets (the textbook m and k, e/ε and ln(1/δ)), the rates
// and errors measured against the targets over a million keys, the three
// kinds of key (text, bytes, numbers) and their overloads, merge (the
// union, another shape refused, a sketch with itself), clear, clone,
// to_bytes and from_bytes both ways and every malformed header refused at
// its byte, the hashes pinned to XXH3 (a sketch read by another process),
// and many threads adding at once: nothing lost (every key added found,
// every count summed, the estimate of the distinct as of one thread).
#include <tests/types.h>
#include <sgcl/hash.h>   // hash::xxh3_128 (the sketches' reference hashes)

#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
    slice<const byte> bytes_of(const vector<byte>& v) {
        return v;
    }
}

// The textbook shape: m = -n ln p / ln²2, k = m/n ln 2
TEST(BloomFilter_Test, TheShape) {
    concurrent::bloom_filter f(1'000'000, 0.01);
    double m = std::ceil(-1e6 * std::log(0.01) / (std::log(2.0) * std::log(2.0)));
    EXPECT_EQ(f.bit_count(), size_t((uint64_t(m) + 63) / 64 * 64));
    EXPECT_EQ(f.hash_count(), 7u);
    concurrent::bloom_filter tiny(0);   // zero is one
    EXPECT_GE(tiny.bit_count(), 64u);
    EXPECT_GE(tiny.hash_count(), 1u);
    auto sized = concurrent::bloom_filter::with_size(100, 3);
    EXPECT_EQ(sized.bit_count(), 128u);
    EXPECT_EQ(sized.hash_count(), 3u);
    EXPECT_EQ(concurrent::bloom_filter::with_size(0, 1).bit_count(), 64u);
    EXPECT_THROW(concurrent::bloom_filter(10, 0.0), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter(10, 1.0), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter(10, std::nan("")), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter::with_size(64, 0), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter::with_size(64, 65), std::invalid_argument);
}

// No false negatives; false positives at the target rate; the estimates
TEST(BloomFilter_Test, TheRates) {
    for (double p : {0.01, 0.001}) {
        concurrent::bloom_filter f(200'000, p);
        size_t fresh = 0;
        for (uint64_t i = 0; i < 200'000; ++i) {
            fresh += f.add(i);
        }
        EXPECT_GT(fresh, 199'000u);   // a key that sets no new bit: a collision of all k, rare
        for (uint64_t i = 0; i < 200'000; ++i) {
            ASSERT_TRUE(f.contains(i));
        }
        size_t positives = 0;
        for (uint64_t i = 1'000'000; i < 2'000'000; ++i) {
            positives += f.contains(i);
        }
        double rate = double(positives) / 1e6;
        EXPECT_GT(rate, p * 0.7);
        EXPECT_LT(rate, p * 1.3);
        EXPECT_NEAR(f.approximate_count(), 200'000, 2'000);
        EXPECT_NEAR(f.false_positive_rate(), p, p * 0.3);
    }
    concurrent::bloom_filter empty(100);
    EXPECT_EQ(empty.approximate_count(), 0.0);
    EXPECT_EQ(empty.false_positive_rate(), 0.0);
    auto full = concurrent::bloom_filter::with_size(64, 64);
    for (uint64_t i = 0; i < 1000; ++i) {
        full.add(i);
    }
    EXPECT_TRUE(std::isinf(full.approximate_count()));
    EXPECT_EQ(full.false_positive_rate(), 1.0);
}

// The three kinds of key; a key added once is not new the second time
TEST(BloomFilter_Test, TheKeys) {
    concurrent::bloom_filter f(1000, 0.0001);
    EXPECT_TRUE(f.add("ann"));
    EXPECT_FALSE(f.add("ann"));
    EXPECT_TRUE(f.contains(std::string("ann")));
    EXPECT_TRUE(f.contains(string("ann")));
    EXPECT_TRUE(f.contains(std::string_view("ann")));
    EXPECT_FALSE(f.contains("bob"));
    EXPECT_TRUE(f.add(""));   // the empty key is a key
    EXPECT_TRUE(f.contains(""));
    vector<byte> raw = {byte(1), byte(2), byte(3)};
    EXPECT_TRUE(f.add(raw));
    EXPECT_TRUE(f.contains(bytes_of(raw)));
    EXPECT_TRUE(f.add(uint64_t(0)));
    EXPECT_TRUE(f.contains(0));
    EXPECT_TRUE(f.add(42));
    EXPECT_TRUE(f.contains(uint64_t(42)));
    // a number is its eight bytes, little-endian
    vector<byte> le = {byte(42), byte(0), byte(0), byte(0), byte(0), byte(0), byte(0), byte(0)};
    concurrent::bloom_filter g(1000, 0.0001);
    g.add(le);
    EXPECT_TRUE(g.contains(42));
    // text and its bytes are the same key
    vector<byte> ann = {byte('a'), byte('n'), byte('n')};
    EXPECT_TRUE(f.contains(ann));
}

// DESIGN 1008, D3 (RULES 4, Bytes and elements in): a key's bytes are read
// and kept by nothing, so the byte forms take span<const byte>, which every
// contiguous buffer of bytes converts to; the template over what converts
// to a slice refused a span, a std::vector and a std::array. Text goes to
// the string_view form, a number to the uint64_t one, nothing else to any
namespace {
    template<class S, class K>
    concept Adds = requires(S& s, const K& k) { s.add(k); };

    template<class S, class K>
    concept Asks = requires(const S& s, const K& k) { s.contains(k); };

    template<class S, class K>
    concept Estimates = requires(const S& s, const K& k) { s.estimate(k); };

    template<class S>
    constexpr bool takes_every_buffer = Adds<S, span<const byte>> && Adds<S, std::span<const byte, 4>> && Adds<S, vector<byte>>
        && Adds<S, std::vector<byte>> && Adds<S, std::array<byte, 4>> && Adds<S, slice<const byte>> && Adds<S, dynamic_array<byte>>
        && Adds<S, byte[4]> && Adds<S, span<byte>>
        && Adds<S, const char*> && Adds<S, std::string> && Adds<S, string> && Adds<S, string_view> && Adds<S, string_slice>
        && Adds<S, uint64_t> && Adds<S, int>;

    template<class S>
    constexpr bool refuses_the_rest = !Adds<S, std::vector<int>> && !Adds<S, span<const int>> && !Adds<S, span<const char>>
        && !Adds<S, const int*> && !Adds<S, double*>;

    vector<byte> bytes_of_text(std::string_view t) {
        vector<byte> v;
        for (char c : t) {
            v.push_back(byte(c));
        }
        return v;
    }
}

TEST(Sketches_Test, TheByteFormsTakeASpan) {
    static_assert(takes_every_buffer<concurrent::bloom_filter> && refuses_the_rest<concurrent::bloom_filter>);
    static_assert(takes_every_buffer<concurrent::count_min_sketch> && refuses_the_rest<concurrent::count_min_sketch>);
    static_assert(takes_every_buffer<concurrent::hyperloglog> && refuses_the_rest<concurrent::hyperloglog>);
    static_assert(Asks<concurrent::bloom_filter, std::vector<byte>> && Asks<concurrent::bloom_filter, std::array<byte, 4>> && !Asks<concurrent::bloom_filter, std::vector<int>>);
    static_assert(Estimates<concurrent::count_min_sketch, std::vector<byte>> && Estimates<concurrent::count_min_sketch, span<const byte>> && !Estimates<concurrent::count_min_sketch, std::vector<int>>);
    static_assert(noexcept(std::declval<concurrent::bloom_filter&>().add(span<const byte>())));
    static_assert(noexcept(std::declval<const concurrent::count_min_sketch&>().estimate(span<const byte>())));
    SUCCEED();
}

// The same bytes through every form are the same key: a sketch fed by one
// form writes the bytes of a sketch fed by another
TEST(Sketches_Test, EveryFormOfTheSameBytesIsOneKey) {
    const std::string text = "ann";
    const vector<byte> v = bytes_of_text(text);
    const std::vector<byte> sv(v.begin(), v.end());
    const std::array<byte, 3> a = {byte('a'), byte('n'), byte('n')};
    const slice<const byte> sl = v;
    const span<const byte> sp = v;
    auto bloom = [&](auto&& feed) {
        concurrent::bloom_filter f = concurrent::bloom_filter::with_size(4096, 5);
        feed(f);
        return f.to_bytes();
    };
    auto cms = [&](auto&& feed) {
        concurrent::count_min_sketch c = concurrent::count_min_sketch::with_size(64, 4);
        feed(c);
        return c.to_bytes();
    };
    auto hll = [&](auto&& feed) {
        concurrent::hyperloglog h(6);
        feed(h);
        return h.to_bytes();
    };
    const auto b0 = bloom([&](auto& s) { s.add(text); });
    EXPECT_EQ(bloom([&](auto& s) { s.add(v); }), b0);
    EXPECT_EQ(bloom([&](auto& s) { s.add(sv); }), b0);
    EXPECT_EQ(bloom([&](auto& s) { s.add(a); }), b0);
    EXPECT_EQ(bloom([&](auto& s) { s.add(sl); }), b0);
    EXPECT_EQ(bloom([&](auto& s) { s.add(sp); }), b0);
    EXPECT_NE(bloom([&](auto& s) { s.add("anna"); }), b0);
    const auto c0 = cms([&](auto& s) { s.add(text, 3); });
    EXPECT_EQ(cms([&](auto& s) { s.add(sv, 3); }), c0);
    EXPECT_EQ(cms([&](auto& s) { s.add(a, 3); }), c0);
    EXPECT_EQ(cms([&](auto& s) { s.add(sp, 1); s.add(sl, 2); }), c0);
    const auto h0 = hll([&](auto& s) { s.add(text); });
    EXPECT_EQ(hll([&](auto& s) { s.add(sv); }), h0);
    EXPECT_EQ(hll([&](auto& s) { s.add(a); }), h0);
    EXPECT_EQ(hll([&](auto& s) { s.add(sl); }), h0);
    concurrent::bloom_filter f = concurrent::bloom_filter::with_size(4096, 5);
    f.add(sv);
    EXPECT_TRUE(f.contains(text) && f.contains(a) && f.contains(sl) && f.contains(sp) && f.contains(v));
    concurrent::count_min_sketch c = concurrent::count_min_sketch::with_size(64, 4);
    c.add(a, 5);
    EXPECT_EQ(c.estimate(text), 5u);
    EXPECT_EQ(c.estimate(sv), 5u);
    EXPECT_EQ(c.estimate(sp), 5u);
}

// The empty key is a key, through a span as through the text
TEST(Sketches_Test, AnEmptySpanIsTheEmptyKey) {
    const span<const byte> none;
    const std::vector<byte> empty;
    concurrent::bloom_filter f = concurrent::bloom_filter::with_size(4096, 5);
    EXPECT_FALSE(f.contains(none));
    EXPECT_TRUE(f.add(none));
    EXPECT_FALSE(f.add(""));   // the same key: its bits set
    EXPECT_TRUE(f.contains(empty));
    concurrent::count_min_sketch c = concurrent::count_min_sketch::with_size(64, 4);
    c.add(none, 2);
    c.add(std::string_view());
    EXPECT_EQ(c.estimate(empty), 3u);
    concurrent::hyperloglog h(6);
    concurrent::hyperloglog g(6);
    h.add(none);
    g.add("");
    EXPECT_EQ(h.to_bytes(), g.to_bytes());
    EXPECT_GT(h.estimate(), 0.0);
}

// DESIGN 1008, D4: a shape past 2^47 bits was cut down to 2^47 without a
// word (a filter answering yes far more often than asked, at 16 TiB, which
// no heap gives); a shape past 2^40 bits, count_min_sketch's bound, is
// refused as count_min_sketch refuses its shapes
TEST(BloomFilter_Test, ShapesPastTheBoundAreRefused) {
    const size_t bound = size_t(1) << 40;
    EXPECT_THROW(concurrent::bloom_filter::with_size(SIZE_MAX, 1), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter::with_size(bound + 1, 1), std::invalid_argument);   // rounded up to bound + 64
    EXPECT_THROW(concurrent::bloom_filter::with_size(bound + 64, 7), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter(SIZE_MAX, 1e-300), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter(SIZE_MAX, 0.5), std::invalid_argument);
    // m = ceil(-n ln p / ln²2) just past and just at the bound, p = 1/2: m = ceil(n / ln 2)
    const double ln2 = std::log(2.0);
    const size_t past = size_t(std::ceil(double(bound) * ln2)) + 1024;   // m a little over 2^40
    EXPECT_THROW(concurrent::bloom_filter(past, 0.5), std::invalid_argument);
    EXPECT_THROW(concurrent::bloom_filter::with_size(bound, 65), std::invalid_argument);   // the hashes first
    // below the bound a filter is made as before
    EXPECT_EQ(concurrent::bloom_filter::with_size(bound >> 30, 1).bit_count(), bound >> 30);
    concurrent::bloom_filter smallest(1, std::numeric_limits<double>::denorm_min());   // the rarest rate: m = ceil(744.44 / ln²2) = 1550 bits, far below
    EXPECT_EQ(smallest.bit_count(), 1600u);   // whole words
    EXPECT_EQ(smallest.hash_count(), 64u);   // round(1550 · ln 2) = 1074, at most 64
}

// At the bound itself neither form refuses: the filter's 128 GiB of bits
// are asked of the managed heap, which past its ceiling ends the program as
// every refused managed allocation does. The child sets a ceiling of 1 GiB
// first, so the outcome is the same on every machine (a death test, in a
// child of its own); for the count-and-rate form m = ceil(n / ln 2) for p =
// 1/2, n 1024 under the bound's (m about 1477 bits under 2^40, a margin over
// the rounding of the double arithmetic; the test of the refusals takes n
// 1024 over it)
TEST(BloomFilter_Test, AFilterAtTheBoundIsAllocated) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // a forked child may not allocate managed memory (os.h)
    const size_t bound = size_t(1) << 40;
    auto under_a_ceiling = [](auto make) {
        collector::set_memory_limit(size_t(1) << 30);
        make();
    };
    EXPECT_DEATH(under_a_ceiling([&] { (void)concurrent::bloom_filter::with_size(bound, 1); }), "sgcl: out of managed memory");
    EXPECT_DEATH(under_a_ceiling([&] { (void)concurrent::bloom_filter::with_size(bound - 63, 1); }), "sgcl: out of managed memory");   // rounded up to the bound
    const size_t at = size_t(std::floor(double(bound) * std::log(2.0))) - 1024;   // m = ceil(at / ln 2) < 2^40
    ASSERT_LE(std::ceil(double(at) / std::log(2.0)), double(bound));
    EXPECT_DEATH(under_a_ceiling([&] { (void)concurrent::bloom_filter(at, 0.5); }), "sgcl: out of managed memory");
}

// from_bytes of a header declaring the bound reads on to the length check
// (no bits follow); one declaring a word more is refused at the bits' field
TEST(BloomFilter_Test, AHeaderPastTheBoundIsRefused) {
    auto header = [](uint64_t bits) {
        vector<byte> h(16);
        h[0] = byte('S');
        h[1] = byte('G');
        h[2] = byte('B');
        h[3] = byte('F');
        h[4] = byte(1);   // the format's version
        h[5] = byte(3);   // hashes
        for (size_t i = 0; i < 8; ++i) {
            h[8 + i] = byte(bits >> (8 * i));
        }
        return h;
    };
    const uint64_t bound = uint64_t(1) << 40;
    auto at = concurrent::bloom_filter::from_bytes(header(bound));
    ASSERT_FALSE(at);
    EXPECT_EQ(string(at.error().message()), string("a Bloom filter's size does not match its bits"));
    auto past = concurrent::bloom_filter::from_bytes(header(bound + 64));
    ASSERT_FALSE(past);
    EXPECT_EQ(string(past.error().message()), string("a Bloom filter of more than 2^40 bits"));
    EXPECT_EQ(past.error().offset(), 8u);
    auto far = concurrent::bloom_filter::from_bytes(header(uint64_t(1) << 47));
    ASSERT_FALSE(far);
    EXPECT_EQ(far.error().offset(), 8u);
}

// merge: the union; another shape refused; itself left as it is
TEST(BloomFilter_Test, Merge) {
    concurrent::bloom_filter a(1000, 0.001), b(1000, 0.001);
    for (uint64_t i = 0; i < 500; ++i) {
        a.add(i);
        b.add(i + 500);
    }
    a.merge(b);
    for (uint64_t i = 0; i < 1000; ++i) {
        ASSERT_TRUE(a.contains(i));
    }
    double before = a.approximate_count();
    a.merge(a);
    EXPECT_EQ(a.approximate_count(), before);
    concurrent::bloom_filter other(2000, 0.001);
    EXPECT_THROW(a.merge(other), std::invalid_argument);
    EXPECT_THROW(a.merge(concurrent::bloom_filter::with_size(a.bit_count(), a.hash_count() + 1)), std::invalid_argument);
}

// clear, clone, copies sharing the bits, ==
TEST(BloomFilter_Test, ClearCloneAndCopies) {
    concurrent::bloom_filter a(100, 0.01);
    a.add("x");
    concurrent::bloom_filter shared = a;
    concurrent::bloom_filter own = a.clone();
    EXPECT_TRUE(shared == a);
    EXPECT_FALSE(own == a);
    a.add("y");
    EXPECT_TRUE(shared.contains("y"));
    EXPECT_FALSE(own.contains("y"));
    EXPECT_TRUE(own.contains("x"));
    a.clear();
    EXPECT_FALSE(shared.contains("x"));
    EXPECT_TRUE(own.contains("x"));
    EXPECT_EQ(a.approximate_count(), 0.0);
}

// to_bytes and from_bytes; the format pinned; every bad header refused
TEST(BloomFilter_Test, Bytes) {
    concurrent::bloom_filter a(1000, 0.01);
    for (uint64_t i = 0; i < 100; ++i) {
        a.add(i);
    }
    vector<byte> b = a.to_bytes();
    ASSERT_EQ(b.size(), 16 + a.bit_count() / 8);
    EXPECT_EQ(char(b[0]), 'S');
    EXPECT_EQ(char(b[3]), 'F');
    EXPECT_EQ(int(b[4]), 1);
    EXPECT_EQ(int(b[5]), int(a.hash_count()));
    auto r = concurrent::bloom_filter::from_bytes(b);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->bit_count(), a.bit_count());
    EXPECT_EQ(r->hash_count(), a.hash_count());
    for (uint64_t i = 0; i < 100; ++i) {
        ASSERT_TRUE(r->contains(i));
    }
    EXPECT_EQ(r->to_bytes(), b);
    auto refused = [&](vector<byte> bad, size_t offset) {
        auto e = concurrent::bloom_filter::from_bytes(bad);
        ASSERT_FALSE(e);
        EXPECT_EQ(e.error().offset(), offset) << e.error().message().data();
    };
    refused(vector<byte>(), 0);
    refused(vector<byte>(b.begin(), b.begin() + 15), 15);
    auto bad = b;
    bad[0] = byte('X');
    refused(bad, 0);
    bad = b;
    bad[4] = byte(2);
    refused(bad, 4);
    bad = b;
    bad[5] = byte(0);
    refused(bad, 5);
    bad[5] = byte(65);
    refused(bad, 5);
    bad = b;
    bad[7] = byte(1);
    refused(bad, 7);
    bad = b;
    bad[8] = byte(1);   // m not a multiple of 64
    refused(bad, 8);
    bad = b;
    bad.push_back(byte(0));
    refused(bad, bad.size());
    bad = b;
    bad.resize(b.size() - 8);
    refused(bad, bad.size());
}

// The hashes are XXH3 of the key's bytes: a filter of a known key has the
// bits XXH3-128 gives (another process, another build reads them alike)
TEST(BloomFilter_Test, PinnedToXxh3) {
    auto f = concurrent::bloom_filter::with_size(1 << 20, 1);
    f.add("pinned");
    auto h = hash::xxh3_128::of("pinned");   // big-endian bytes: high word first
    uint64_t low = 0;
    for (int i = 8; i < 16; ++i) {
        low = low << 8 | uint64_t(h[i]);
    }
    uint64_t bit = uint64_t(((unsigned __int128)low * (1u << 20)) >> 64);
    vector<byte> b = f.to_bytes();
    EXPECT_EQ(int(b[16 + bit / 8]), 1 << (bit % 8));
}

// Threads adding at once: every key found after
TEST(BloomFilter_Test, ManyThreads) {
    concurrent::bloom_filter f(400'000, 0.001);
    std::vector<std::thread> ts;
    std::atomic<long> fresh{0};
    for (int t : range(8)) {
        ts.emplace_back([&, t] {
            concurrent::bloom_filter mine = f;   // the handle on this thread's stack
            long k = 0;
            for (uint64_t i = 0; i < 50'000; ++i) {
                k += mine.add(uint64_t(t) * 1'000'000 + i);
                (void)mine.contains(i);
            }
            fresh += k;
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    for (int t : range(8)) {
        for (uint64_t i = 0; i < 50'000; ++i) {
            ASSERT_TRUE(f.contains(uint64_t(t) * 1'000'000 + i));
        }
    }
    EXPECT_GT(fresh.load(), 399'000);
    EXPECT_NEAR(f.approximate_count(), 400'000, 4'000);
}

// The precision's range; the error at every precision within 3.5 sigma
TEST(HyperLogLog_Test, TheEstimates) {
    EXPECT_THROW(concurrent::hyperloglog(3), std::invalid_argument);
    EXPECT_THROW(concurrent::hyperloglog(19), std::invalid_argument);
    for (unsigned p : {4u, 10u, 14u, 18u}) {
        concurrent::hyperloglog h(p);
        EXPECT_EQ(h.precision(), p);
        EXPECT_EQ(h.estimate(), 0.0);
        double sigma = 1.04 / std::sqrt(double(1u << p));
        uint64_t added = 0;
        for (uint64_t n : {1ull, 10ull, 1000ull, 100'000ull, 2'000'000ull}) {
            for (; added < n; ++added) {
                h.add(added * 0x9E3779B97F4A7C15ull);
            }
            double e = h.estimate();
            EXPECT_NEAR(e / double(n), 1.0, 3.5 * sigma + (n < 100 ? 0.05 : 0)) << "p " << p << " n " << n;
        }
        for (uint64_t i = 0; i < 1000; ++i) {   // the same keys again change nothing
            h.add(i * 0x9E3779B97F4A7C15ull);
        }
        EXPECT_NEAR(h.estimate() / 2e6, 1.0, 3.5 * sigma);
    }
}

// The keys; merge, clear, clone; copies
TEST(HyperLogLog_Test, KeysMergeClearClone) {
    concurrent::hyperloglog a, b;
    a.add("x");
    a.add(std::string("x"));
    a.add(string("x"));
    vector<byte> x = {byte('x')};
    a.add(x);
    EXPECT_NEAR(a.estimate(), 1.0, 0.01);
    a.add(uint64_t(1));
    a.add(1);
    EXPECT_NEAR(a.estimate(), 2.0, 0.02);
    for (uint64_t i = 0; i < 50'000; ++i) {
        a.add(i);
        b.add(i + 25'000);
    }
    concurrent::hyperloglog both = a.clone();
    both.merge(b);
    EXPECT_NEAR(both.estimate() / 75'001, 1.0, 0.03);
    double before = both.estimate();
    both.merge(both);
    EXPECT_EQ(both.estimate(), before);
    EXPECT_THROW(a.merge(concurrent::hyperloglog(12)), std::invalid_argument);
    concurrent::hyperloglog shared = a;
    EXPECT_TRUE(shared == a);
    EXPECT_FALSE(both == a);
    a.clear();
    EXPECT_EQ(shared.estimate(), 0.0);
    EXPECT_GT(both.estimate(), 70'000);
}

// to_bytes and from_bytes; bad headers and registers refused
TEST(HyperLogLog_Test, Bytes) {
    concurrent::hyperloglog a(10);
    for (uint64_t i = 0; i < 5000; ++i) {
        a.add(i);
    }
    vector<byte> b = a.to_bytes();
    ASSERT_EQ(b.size(), 8u + 1024);
    auto r = concurrent::hyperloglog::from_bytes(b);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->estimate(), a.estimate());
    EXPECT_EQ(r->to_bytes(), b);
    auto refused = [&](vector<byte> bad, size_t offset) {
        auto e = concurrent::hyperloglog::from_bytes(bad);
        ASSERT_FALSE(e);
        EXPECT_EQ(e.error().offset(), offset) << e.error().message().data();
    };
    refused(vector<byte>(3), 3);
    auto bad = b;
    bad[2] = byte('X');
    refused(bad, 0);
    bad = b;
    bad[5] = byte(3);
    refused(bad, 5);
    bad[5] = byte(19);
    refused(bad, 5);
    bad = b;
    bad[6] = byte(1);
    refused(bad, 6);
    bad = b;
    bad.pop_back();
    refused(bad, bad.size());
    bad = b;
    bad[8 + 7] = byte(56);   // 64 - 10 + 1 = 55 at most
    refused(bad, 15);
}

// Threads adding at once: the estimate of one thread's adds
TEST(HyperLogLog_Test, ManyThreads) {
    concurrent::hyperloglog h;
    concurrent::hyperloglog alone;
    for (uint64_t i = 0; i < 400'000; ++i) {
        alone.add(i);
    }
    std::vector<std::thread> ts;
    for (int t : range(8)) {
        ts.emplace_back([&, t] {
            concurrent::hyperloglog mine = h;
            for (uint64_t i = 0; i < 100'000; ++i) {
                mine.add(uint64_t(t % 4) * 100'000 + i);   // each key by two threads
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(h.estimate(), alone.estimate());   // the same registers whatever the order
}

// The shape from ε and δ; with_size; bad arguments
TEST(CountMinSketch_Test, TheShape) {
    concurrent::count_min_sketch c(0.001, 0.01);
    EXPECT_EQ(c.width(), 2719u);   // ceil(e / 0.001)
    EXPECT_EQ(c.depth(), 5u);      // ceil(ln 100)
    auto s = concurrent::count_min_sketch::with_size(100, 3);
    EXPECT_EQ(s.width(), 100u);
    EXPECT_EQ(s.depth(), 3u);
    EXPECT_THROW(concurrent::count_min_sketch(0, 0.5), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch(0.5, 1), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch::with_size(0, 1), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch::with_size(1, 0), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch::with_size(1, 65), std::invalid_argument);
}

// ε and δ past the shapes with_size takes are refused, not converted: an ε
// under e/2^64 made the width's conversion undefined, one near e/2^62
// with depth 4 wrapped width × depth to a few counters, which add then
// wrote past (audit conc-imm 3: a heap overflow under ASan); a δ under
// e^-64 was clamped to 64 rows silently
TEST(CountMinSketch_Test, ShapesPastTheBoundsAreRefused) {
    const double e = 2.718281828459045;
    EXPECT_THROW(concurrent::count_min_sketch(e / 4611686018427387904.0, 0.03), std::invalid_argument);   // e/2^62
    EXPECT_THROW(concurrent::count_min_sketch(e / 18446744073709551616.0 / 4, 0.5), std::invalid_argument);   // under e/2^64
    EXPECT_THROW(concurrent::count_min_sketch(1e-300, 0.5), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch(std::numeric_limits<double>::denorm_min(), 0.5), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch(e / 1099511627776.0 / 2, 0.5), std::invalid_argument);   // 2^41 counters, one row
    EXPECT_THROW(concurrent::count_min_sketch(0.01, 1e-30), std::invalid_argument);   // 70 rows
    EXPECT_THROW(concurrent::count_min_sketch(0.01, std::numeric_limits<double>::denorm_min()), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch(std::nan(""), 0.5), std::invalid_argument);
    EXPECT_THROW(concurrent::count_min_sketch(0.5, std::nan("")), std::invalid_argument);
    concurrent::count_min_sketch deepest(0.5, 2e-28);   // ceil(ln 5·10^27) = ceil(63.78) = 64 rows, the most
    EXPECT_EQ(deepest.depth(), 64u);
    EXPECT_EQ(deepest.width(), 6u);
    EXPECT_THROW(concurrent::count_min_sketch(0.5, 1e-28), std::invalid_argument);   // ceil(64.47) = 65 rows
    concurrent::count_min_sketch deep(0.01, 1e-27);   // ceil(ln 10^27) = 63 rows
    EXPECT_EQ(deep.depth(), 63u);
    EXPECT_EQ(deep.width(), 272u);
    deep.add("x", 3);
    EXPECT_EQ(deep.estimate("x"), 3u);
    concurrent::count_min_sketch wide(1e-6, 0.5);   // ceil(e * 10^6) a row, one row
    EXPECT_EQ(wide.width(), 2718282u);
    EXPECT_EQ(wide.depth(), 1u);
}

// Never under the truth; over it by more than εN rarely
TEST(CountMinSketch_Test, TheBounds) {
    concurrent::count_min_sketch plain(0.001, 0.01);
    std::vector<uint64_t> truth(10'000);
    uint64_t z = 1;
    for (int i : range(200'000)) {
        (void)i;
        z = z * 6364136223846793005ull + 1442695040888963407ull;
        uint64_t key = (z >> 33) % 10'000;
        key = key * key / 10'000;   // skewed: the small keys frequent
        ++truth[key];
        plain.add(key);
    }
    EXPECT_EQ(plain.total(), 200'000u);
    size_t over = 0;
    for (uint64_t k = 0; k < 10'000; ++k) {
        uint64_t e = plain.estimate(k);
        ASSERT_GE(e, truth[k]);
        over += e - truth[k] > uint64_t(0.001 * 200'000);
    }
    EXPECT_LT(over, 10'000u / 100 * 2);
    plain.add("ann", 7);
    plain.add(std::string("ann"), 3);
    vector<byte> ann = {byte('a'), byte('n'), byte('n')};
    EXPECT_GE(plain.estimate(ann), 10u);
    plain.add(ann, 0);
    EXPECT_GE(plain.estimate("ann"), 10u);
}

// merge, clear, clone, copies
TEST(CountMinSketch_Test, MergeClearClone) {
    auto a = concurrent::count_min_sketch::with_size(64, 4);
    auto b = concurrent::count_min_sketch::with_size(64, 4);
    a.add("x", 3);
    b.add("x", 4);
    b.add("y", 1);
    auto c = a.clone();
    c.merge(b);
    EXPECT_GE(c.estimate("x"), 7u);
    EXPECT_EQ(c.total(), 8u);
    EXPECT_EQ(a.total(), 3u);
    c.merge(c);   // itself: everything twice
    EXPECT_EQ(c.total(), 16u);
    EXPECT_THROW(a.merge(concurrent::count_min_sketch::with_size(64, 3)), std::invalid_argument);
    auto shared = a;
    EXPECT_TRUE(shared == a);
    a.clear();
    EXPECT_EQ(shared.estimate("x"), 0u);
    EXPECT_EQ(shared.total(), 0u);
}

// to_bytes and from_bytes; bad headers refused
TEST(CountMinSketch_Test, Bytes) {
    auto a = concurrent::count_min_sketch::with_size(10, 2);
    a.add("x", 5);
    vector<byte> b = a.to_bytes();
    ASSERT_EQ(b.size(), 32u + 8 * 20);
    auto r = concurrent::count_min_sketch::from_bytes(b);
    ASSERT_TRUE(r);
    EXPECT_EQ(r->estimate("x"), 5u);
    EXPECT_EQ(r->total(), 5u);
    EXPECT_EQ(r->to_bytes(), b);
    auto refused = [&](vector<byte> bad, size_t offset) {
        auto e = concurrent::count_min_sketch::from_bytes(bad);
        ASSERT_FALSE(e);
        EXPECT_EQ(e.error().offset(), offset) << e.error().message().data();
    };
    refused(vector<byte>(31), 31);
    auto bad = b;
    bad[1] = byte('X');
    refused(bad, 0);
    bad = b;
    bad[6] = byte(1);
    refused(bad, 6);
    bad = b;
    bad[8] = byte(0);   // width 0
    refused(bad, 8);
    bad = b;
    bad[16] = byte(65);
    refused(bad, 16);
    bad = b;
    bad[16] = byte(3);   // the size of 2 rows
    refused(bad, bad.size());
}

// Threads adding at once: every count summed, none lost
TEST(CountMinSketch_Test, ManyThreads) {
    auto c = concurrent::count_min_sketch::with_size(1000, 4);
    std::vector<std::thread> ts;
    for (int t : range(8)) {
        ts.emplace_back([&, t] {
            concurrent::count_min_sketch mine = c;
            for (int i : range(10'000)) {
                (void)i;
                mine.add("hot", uint64_t(t % 2 + 1));
                mine.add(uint64_t(i));
            }
        });
    }
    for (auto& t : ts) {
        t.join();
    }
    EXPECT_EQ(c.total(), 120'000u + 80'000u);
    EXPECT_GE(c.estimate("hot"), 120'000u);   // never below; above by the collisions with the numbers
    for (uint64_t i = 0; i < 10'000; ++i) {
        ASSERT_GE(c.estimate(i), 8u);
    }
}
