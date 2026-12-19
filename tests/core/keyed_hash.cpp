//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// detail/keyed_hash.h (DESIGN 540, groups g, c and f1): KeyedHash is the
// process's keyed hash (another seed, other hashes: checked in child
// processes started with SGCL_HASH_SEED), transparent in a std table;
// KeyIndex on both sides of its 16 scanned keys, and linear in the number
// of keys where a scan is quadratic; compose_key tells apart the lists of
// parts that a plain join confuses.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/linearity.h>
#include <sgcl/core/detail/keyed_hash.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using sgcl::detail::compose_key;
using sgcl::detail::KeyedHash;
using sgcl::detail::KeyIndex;

namespace {
    // What a child of this program prints for SGCL_HASH_SEED=seed
    // (DetailKeyedHash.ChildPrint below): the hashes of a text and of an integer
    std::string child_hashes(const char* seed) {
        const std::vector<std::string> argv = ::testing::internal::GetArgvs();   // by value: kept for the loop
        std::string self;   // the path in single quotes, a quote in it as '\''
        for (char c : argv[0]) {
            self += c == '\'' ? std::string("'\\''") : std::string(1, c);
        }
        // the child runs its one test whatever this run's sharding or output file
        const std::string cmd = std::string("env -u GTEST_SHARD_INDEX -u GTEST_TOTAL_SHARDS -u GTEST_OUTPUT SGCL_HASH_SEED=")
                              + seed + " SGCL_TEST_PRINT_KEYED_HASH=1 '" + self
                              + "' --gtest_filter=DetailKeyedHash.ChildPrint";
        // under the tests' time cap (DESIGN 1604): 120 s for one run of a
        // test, a net; a run the cap ended fails the test as a dropped query
        constexpr unsigned Cap = 120;
        const sgcl_test::capped_run r = sgcl_test::run_capped(cmd, Cap);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: " << cmd << " past its cap of " << Cap << " s";
            return "";
        }
        std::string found;
        size_t at = 0;
        while (at < r.out.size()) {
            size_t end = r.out.find('\n', at);
            end = end == std::string::npos ? r.out.size() : end + 1;
            const std::string_view l(r.out.data() + at, end - at);
            if (l.substr(0, 7) == "hashes=") {
                found = std::string(l.substr(7));
            }
            at = end;
        }
        return found;
    }

    std::vector<std::string> distinct_keys(size_t n) {
        std::vector<std::string> keys;
        keys.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            keys.push_back("key-" + std::to_string(i));
        }
        return keys;
    }
}

// Run by the test below in a child process; prints nothing otherwise
TEST(DetailKeyedHash, ChildPrint) {
    if (std::getenv("SGCL_TEST_PRINT_KEYED_HASH")) {
        std::printf("hashes=%zx %zx\n", KeyedHash{}(std::string_view("a header name")), KeyedHash{}(uint64_t(12345)));
    }
}

TEST(DetailKeyedHash, DiffersBetweenSeeds) {
    const std::string one = child_hashes("1");
    const std::string two = child_hashes("2");
    const std::string again = child_hashes("1");
    ASSERT_FALSE(one.empty());
    ASSERT_FALSE(two.empty());
    EXPECT_NE(one, two);     // another key, other hashes (and other buckets)
    EXPECT_EQ(one, again);   // the seed fixes them
}

TEST(DetailKeyedHash, IsTheProcessHash) {
    KeyedHash h;
    const std::string s = "content-type";
    EXPECT_EQ(h(std::string_view(s)), size_t(sgcl::detail::hash_bytes(s.data(), s.size())));
    EXPECT_EQ(h(s), h(std::string_view(s)));
    EXPECT_EQ(h("content-type"), h(std::string_view(s)));
    EXPECT_EQ(h(std::string_view()), h(std::string()));        // empty
    EXPECT_NE(h(std::string_view("a")), h(std::string_view("a\0", 2)));
    // integers of every width hash by value
    EXPECT_EQ(h(int(7)), h(uint64_t(7)));
    EXPECT_EQ(h(short(-1)), h(int64_t(-1)));
    EXPECT_NE(h(uint64_t(1)), h(uint64_t(2)));
    // doubles: -0.0 as 0.0, every NaN as one
    EXPECT_EQ(h(0.0), h(-0.0));
    EXPECT_EQ(h(std::numeric_limits<double>::quiet_NaN()), h(-std::numeric_limits<double>::quiet_NaN()));
    EXPECT_NE(h(1.0), h(2.0));
    static_assert(noexcept(h(std::string_view())));
    static_assert(noexcept(h(1)));
    static_assert(noexcept(h(1.0)));
}

TEST(DetailKeyedHash, Combine) {
    KeyedHash h;
    const uint64_t a = h(std::string_view("a")), b = h(std::string_view("b"));
    EXPECT_NE(KeyedHash::combine(a, b), KeyedHash::combine(b, a));   // the order of key and value counts
    EXPECT_EQ(KeyedHash::combine(a, b), KeyedHash::combine(a, b));
    EXPECT_NE(KeyedHash::combine(a, b), KeyedHash::combine(a, a));
    // {a:1, b:2} and {a:2, b:1}: the sums of the entries differ (31·k + v gives
    // equal sums for k + v alike; here the value is mixed first)
    const uint64_t one = h(uint64_t(1)), two = h(uint64_t(2));
    EXPECT_NE(KeyedHash::combine(a, one) + KeyedHash::combine(b, two), KeyedHash::combine(a, two) + KeyedHash::combine(b, one));
    static_assert(noexcept(KeyedHash::combine(1, 2)));
}

TEST(DetailKeyedHash, TransparentStdTable) {
    std::unordered_map<std::string, int, KeyedHash, std::equal_to<>> table;
    table.emplace("alpha", 1);
    table.emplace(std::string("be\0ta", 5), 2);
    EXPECT_EQ(table.find(std::string_view("alpha"))->second, 1);              // no string made
    EXPECT_EQ(table.find(std::string_view("be\0ta", 5))->second, 2);
    EXPECT_EQ(table.find(std::string_view("be")), table.end());
    std::unordered_set<uint64_t, KeyedHash> ints;
    for (uint64_t i = 0; i < 1000; ++i) {
        ints.insert(i << 32);   // keys that differ only in their high half: spread all the same
    }
    EXPECT_EQ(ints.size(), 1000u);
    size_t largest = 0;
    for (size_t b = 0; b < ints.bucket_count(); ++b) {
        largest = std::max(largest, ints.bucket_size(b));
    }
    EXPECT_LT(largest, 12u);
}

TEST(DetailKeyIndex, Empty) {
    KeyIndex index;
    EXPECT_TRUE(index.empty());
    EXPECT_EQ(index.size(), 0u);
    EXPECT_EQ(index.find(""), nullptr);
    EXPECT_FALSE(index.contains("a"));
    index.clear();
    EXPECT_TRUE(index.empty());
}

TEST(DetailKeyIndex, BothSidesOfTheScan) {
    const auto keys = distinct_keys(201);
    for (size_t n : {size_t(1), size_t(15), size_t(16), size_t(17), size_t(33), size_t(200)}) {
        KeyIndex index;
        for (size_t i = 0; i < n; ++i) {
            auto r = index.insert(keys[i], i);
            ASSERT_TRUE(r.inserted) << n << " " << i;
            ASSERT_EQ(r.value, i);
            // the key given again: the first value kept, nothing added
            auto again = index.insert(keys[i], i + 1000);
            ASSERT_FALSE(again.inserted);
            ASSERT_EQ(again.value, i);
            ASSERT_EQ(index.size(), i + 1);
        }
        for (size_t i = 0; i < n; ++i) {
            const size_t* v = index.find(keys[i]);
            ASSERT_NE(v, nullptr) << n << " " << i;
            ASSERT_EQ(*v, i);
        }
        EXPECT_EQ(index.find("key-x"), nullptr);
        EXPECT_EQ(index.find(keys[n]), nullptr);   // the next key, not put in
        index.clear();
        EXPECT_TRUE(index.empty());
        EXPECT_EQ(index.find(keys[0]), nullptr);
        // used again after clear, across the threshold once more
        for (size_t i = 0; i < n; ++i) {
            ASSERT_TRUE(index.insert(keys[i], i + 1).inserted);
        }
        ASSERT_EQ(*index.find(keys[n - 1]), n);
    }
}

TEST(DetailKeyIndex, DuplicateAtTheThreshold) {
    // the 17th insert a key already in: the table made, nothing added, and
    // inserts and finds after it right
    const auto keys = distinct_keys(20);
    KeyIndex index;
    for (size_t i = 0; i < 16; ++i) {
        index.insert(keys[i], i);
    }
    for (int round = 0; round < 3; ++round) {
        auto r = index.insert(keys[3], 99);
        EXPECT_FALSE(r.inserted);
        EXPECT_EQ(r.value, 3u);
        EXPECT_EQ(index.size(), 16u);
    }
    EXPECT_TRUE(index.insert(keys[16], 16).inserted);
    EXPECT_EQ(index.size(), 17u);
    for (size_t i = 0; i < 17; ++i) {
        ASSERT_EQ(*index.find(keys[i]), i);
    }
}

TEST(DetailKeyIndex, KeysWithZerosAndEmpty) {
    KeyIndex index;
    EXPECT_TRUE(index.insert("", 1).inserted);
    EXPECT_TRUE(index.insert(std::string_view("\0", 1), 2).inserted);
    EXPECT_TRUE(index.insert(std::string_view("a\0b", 3), 3).inserted);
    EXPECT_TRUE(index.insert("a", 4).inserted);
    EXPECT_EQ(*index.find(""), 1u);
    EXPECT_EQ(*index.find(std::string_view("\0", 1)), 2u);
    EXPECT_EQ(*index.find(std::string_view("a\0b", 3)), 3u);
    EXPECT_EQ(*index.find("a"), 4u);
}

TEST(DetailKeyIndex, CopyAndMove) {
    const auto keys = distinct_keys(40);
    for (size_t n : {size_t(5), size_t(40)}) {
        KeyIndex a;
        for (size_t i = 0; i < n; ++i) {
            a.insert(keys[i], i);
        }
        KeyIndex b = a;
        EXPECT_EQ(b.size(), n);
        EXPECT_EQ(*b.find(keys[n - 1]), n - 1);
        b.insert("only in b", 7);
        EXPECT_FALSE(a.contains("only in b"));
        KeyIndex c = std::move(b);
        EXPECT_EQ(c.size(), n + 1);
        EXPECT_EQ(*c.find("only in b"), 7u);
        // the moved-from index is empty and usable
        EXPECT_TRUE(b.empty());
        EXPECT_EQ(b.find(keys[0]), nullptr);
        EXPECT_EQ(b.find("only in b"), nullptr);
        EXPECT_TRUE(b.insert(keys[1], 1).inserted);
        EXPECT_EQ(*b.find(keys[1]), 1u);
        KeyIndex d;
        d = c;
        EXPECT_EQ(d.size(), n + 1);
        d = std::move(c);
        EXPECT_EQ(*d.find(keys[0]), 0u);
        EXPECT_TRUE(c.empty());
        EXPECT_EQ(c.find(keys[0]), nullptr);
        KeyIndex& same = d;
        d = same;                                                    // self-assignment keeps it
        EXPECT_EQ(d.size(), n + 1);
    }
}

// Assignment between the two forms (scanned: at most 16 keys; table: more),
// both ways, by copy and by move; a move out of the table form once read
// and wrote the 16 scanned entries up to the moved count
TEST(DetailKeyIndex, AssignAcrossForms) {
    const auto keys = distinct_keys(40);
    auto filled = [&](size_t n) {
        KeyIndex index;
        for (size_t i = 0; i < n; ++i) {
            index.insert(keys[i], i);
        }
        return index;
    };
    auto holds = [&](const KeyIndex& index, size_t n) {
        EXPECT_EQ(index.size(), n);
        for (size_t i = 0; i < n; ++i) {
            const size_t* v = index.find(keys[i]);
            ASSERT_NE(v, nullptr) << i;
            EXPECT_EQ(*v, i);
        }
        for (size_t i = n; i < keys.size(); ++i) {
            EXPECT_FALSE(index.contains(keys[i])) << i;
        }
    };
    const size_t sizes[] = {0, 5, KeyIndex::Inline, KeyIndex::Inline + 1, 40};
    for (size_t from : sizes) {
        for (size_t to : sizes) {
            SCOPED_TRACE(testing::Message() << from << " -> " << to);
            KeyIndex source = filled(from);
            KeyIndex copied = filled(to);
            copied = source;
            holds(copied, from);
            holds(source, from);
            KeyIndex moved = filled(to);
            moved = std::move(source);
            holds(moved, from);
            EXPECT_TRUE(source.empty());
            EXPECT_EQ(source.find(keys[0]), nullptr);
            KeyIndex constructed(std::move(moved));
            holds(constructed, from);
            EXPECT_TRUE(moved.empty());
            // both moved-from indexes take keys again, past the 16 too
            for (KeyIndex* index : {&source, &moved}) {
                for (size_t i = 0; i < 20; ++i) {
                    EXPECT_TRUE(index->insert(keys[i], i).inserted);
                }
                holds(*index, 20);
            }
        }
    }
}

// n keys cost O(n) through the index; a scan of the keys before each one
// (the code the index replaces) is quadratic, and the measure says so
TEST(DetailKeyIndex, Linear) {
    auto gen = [](size_t n) { return distinct_keys(n); };
    EXPECT_LINEAR(gen, [](const std::vector<std::string>& keys) {
        KeyIndex index;
        for (size_t i = 0; i < keys.size(); ++i) {
            index.insert(keys[i], i);
        }
        return index.size();
    }, linearity::Options{.n = 2000, .max_n = size_t(1) << 16});   // a table that stays in the caches: the
                                                                  // ratio is of the work, not of RAM
    const auto scan = linearity::measure(gen, [](const std::vector<std::string>& keys) {
        size_t duplicates = 0;
        for (size_t i = 0; i < keys.size(); ++i) {
            for (size_t j = 0; j < i; ++j) {
                duplicates += keys[i] == keys[j];
            }
        }
        return duplicates;
    }, linearity::Options{.n = 500, .attempts = 1});
    EXPECT_FALSE(scan.linear) << scan.describe();
}

TEST(DetailComposeKey, PartsTold) {
    // what a plain join with a NUL between confuses (time 3: from_tzif's key)
    EXPECT_NE(compose_key({std::string_view("A\0P", 3), "Q"}), compose_key({"A", std::string_view("P\0Q", 3)}));
    EXPECT_NE(compose_key({"ab", "c"}), compose_key({"a", "bc"}));
    EXPECT_NE(compose_key({"", "a"}), compose_key({"a", ""}));
    EXPECT_NE(compose_key({"a"}), compose_key({"a", ""}));
    EXPECT_NE(compose_key({"1:a"}), compose_key({"a"}));
    EXPECT_NE(compose_key({"1:a1:b"}), compose_key({"a", "b"}));
    EXPECT_EQ(compose_key({"a", "b"}), compose_key({"a", "b"}));
    EXPECT_EQ(compose_key({}), "");
    EXPECT_EQ(compose_key({""}), "0:");
    EXPECT_EQ(compose_key({"T", "Europe/Warsaw"}), "1:T13:Europe/Warsaw");
    const std::string big(1234567, 'z');
    const std::string k = compose_key({big, "x"});
    EXPECT_EQ(k.substr(0, 8), "1234567:");
    EXPECT_EQ(k.size(), 8 + big.size() + 3);
    std::string appended = "P";
    sgcl::detail::append_key_part(appended, "rule");
    EXPECT_EQ(appended, "P4:rule");
}
