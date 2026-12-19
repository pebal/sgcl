//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Core's held key order (detail::ValueOps::for_each_entry_in with
// EntryOrder::sorted) over a library map whose value's code re-keys every
// other entry ahead of the walk: each taken out by extract, given a new key
// through the node handle and put back (DESIGN 1563, point 4; the class the
// review of package 1559 found in office's walk, D1). The node stays linked,
// so held_in answers true; the walk gathered the key before the first
// callback. Since DESIGN 1563 the key is read again from its node after
// held_in and compared with what was gathered (a text key by where its
// characters lie and how many, an integer key by its value): a re-keyed
// entry is passed over, as an entry erased and added is, and the entries
// left alone are given under their keys.
//
// What the base 17b7a5f28 does instead, the reason each test is red there:
// a text key is given from the characters gathered by a raw pointer. With
// std::string keys the assignment through the node handle frees them at
// once: after a collection and many new strings of the same size, the text
// given is the freed characters, taken by another string (the test counts
// it as neither the old nor the new key; each such test runs in a process
// of its own, since the read is of freed memory). With sgcl::string keys the
// old characters are still held until a sweep and the entry is given under
// a key the map no longer has. With integer keys the gathered text is a copy:
// the entry is given under its old key, a wrong result.
// Each test walks the sizes at both ends of every room of the order: 2 and 4
// (the frame of 4), 5 and 16 (the frame of 16), 17 and 40 (the big form).
#include <tests/types.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/detail/value_ops.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

using namespace sgcl;

namespace value_ops_rekey_test {
    constexpr size_t KeyLength = 48;   // past any inline characters: a character object of its own
    constexpr int Sizes[] = {2, 4, 5, 16, 17, 40};

    std::string text_of(int i, char fill) {
        std::string s = "k" + std::to_string(100 + i);
        s.resize(KeyLength, fill);
        return s;
    }

    // An integer key: entry i's before the re-keying, and after it
    int64_t int_key(int i, bool rekeyed) {
        return (rekeyed ? 5000 : 1000) + i;
    }

    template<class K>
    K key_of(int i, bool rekeyed) {
        if constexpr (std::is_integral_v<K>) {
            return K(int_key(i, rekeyed));
        } else {
            return K(text_of(i, rekeyed ? 'r' : 'q'));
        }
    }

    template<class K>
    std::string text_key(int i, bool rekeyed) {
        if constexpr (std::is_integral_v<K>) {
            return std::to_string(int_key(i, rekeyed));
        } else {
            return text_of(i, rekeyed ? 'r' : 'q');
        }
    }

    struct val {
        int id = 0;

        void describe(field_list& f) {
            f.add("id", id);
        }
    };

    struct Count {
        int given = 0;        // after the first entry, whose value's code re-keys
        int right = 0;        // an entry left alone, under its key
        int old_text = 0;     // a re-keyed entry under the key gathered: a key the map no longer holds
        int new_text = 0;     // a re-keyed entry under its new key
        int other = 0;        // neither: the freed characters read
    };

    template<class M>
    struct Walk {
        M* m = nullptr;
        int n = 0;
        bool done = false;
        Count c;
        vector<string>* filler = nullptr;
        std::vector<std::string> plain_filler;
    };

    template<class M>
    bool fn(void* ctx, std::string_view key, const void* v) {
        auto& w = *static_cast<Walk<M>*>(ctx);
        using K = typename M::key_type;
        const int id = static_cast<const val*>(v)->id;
        if (!w.done) {
            // the value's code: every odd entry still ahead re-keyed
            w.done = true;
            for (int i = id + 1; i < w.n; ++i) {
                if (i % 2 == 0) {
                    continue;
                }
                auto nh = w.m->extract(key_of<K>(i, false));
                if (nh) {
                    nh.key() = key_of<K>(i, true);
                    w.m->insert(std::move(nh));
                }
            }
            collector::force_collect(true);
            collector::force_collect(true);
            if constexpr (!std::is_integral_v<K>) {
                for (int i = 0; i < 20000; ++i) {
                    std::string z = "z" + std::to_string(i);
                    z.resize(KeyLength, 'X');
                    if constexpr (std::is_same_v<K, std::string>) {
                        w.plain_filler.push_back(z);   // the ordinary allocator's blocks of the old keys' size
                    } else {
                        w.filler->push_back(string(z));
                    }
                }
            }
            return true;
        }
        ++w.c.given;
        const std::string k(key);
        const bool odd = id % 2 == 1;
        if (!odd && k == text_key<K>(id, false)) {
            ++w.c.right;
        } else if (odd && k == text_key<K>(id, false)) {
            ++w.c.old_text;
        } else if (odd && k == text_key<K>(id, true)) {
            ++w.c.new_text;
        } else {
            ++w.c.other;
        }
        return true;
    }

    template<class M>
    Count run(int n) {
        tracked_ptr<vector<string>> filler = make_tracked<vector<string>>();
        M m;
        for (int i = 0; i < n; ++i) {
            m.emplace(key_of<typename M::key_type>(i, false), val{i});
        }
        Walk<M> w;
        w.m = &m;
        w.n = n;
        w.filler = filler.get();
        // the entry with id 0 comes first in the keys' text order, whatever the kind
        EXPECT_TRUE(detail::value_ops<M>()->for_each_entry_in(&m, &w, &fn<M>, detail::EntryOrder::sorted));
        return w.c;
    }

    // Every size: the entries left alone given under their keys, every
    // re-keyed one passed over
    template<class M>
    void check_sizes(const char* name) {
        for (int n : Sizes) {
            const Count c = run<M>(n);
            const int left = (n - 1) / 2;   // the even ids past 0
            EXPECT_EQ(c.other, 0) << name << " n=" << n << ": a re-keyed entry's freed characters read";
            EXPECT_EQ(c.old_text, 0) << name << " n=" << n << ": a re-keyed entry given under a key the map no longer holds";
            EXPECT_EQ(c.new_text, 0) << name << " n=" << n << ": a re-keyed entry given (passed over as one erased and added)";
            EXPECT_EQ(c.right, left) << name << " n=" << n;
            EXPECT_EQ(c.given, left) << name << " n=" << n;
        }
    }

    // A walk that may read freed memory on the base runs in a process of its own
    template<class M>
    void check_sizes_apart(const char* name) {
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_EXIT(([name] {
                        check_sizes<M>(name);
                        std::fflush(stdout);
                        std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
                    }()),
                    ::testing::ExitedWithCode(0), "");
    }
}

using namespace value_ops_rekey_test;

TEST(ValueOpsRekey, SortedMapString) {
    check_sizes<sorted_map<string, val>>("sorted_map<string>");
}

TEST(ValueOpsRekey, HashedMapString) {
    check_sizes<map<string, val>>("map<string>");
}

// std::string keys: the assignment through the node handle frees the old
// characters through the ordinary allocator at once
TEST(ValueOpsRekey, SortedMapStdString) {
    check_sizes_apart<sorted_map<std::string, val>>("sorted_map<std::string>");
}

TEST(ValueOpsRekey, HashedMapStdString) {
    check_sizes_apart<map<std::string, val>>("map<std::string>");
}

// Integer keys: the gathered text is a copy, the entry's key read again by value
TEST(ValueOpsRekey, SortedMapInteger) {
    check_sizes<sorted_map<int64_t, val>>("sorted_map<int64_t>");
}

TEST(ValueOpsRekey, HashedMapInteger) {
    check_sizes<map<int64_t, val>>("map<int64_t>");
}

TEST(ValueOpsRekey, HashedMapSmallInteger) {
    check_sizes<map<int32_t, val>>("map<int32_t>");
}
