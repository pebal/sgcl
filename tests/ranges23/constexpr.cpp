//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The views and algorithms in constant evaluation (DESIGN 528): whole
// pipelines over std::array in static_assert, so the constant evaluator
// rejects any undefined behaviour of the library's code (an iterator past
// its end, a read of a dead object); the values by hand
#include <tests/ranges23/common.h>

using namespace r23;

namespace {
    constexpr std::array<int, 5> a{1, 2, 3, 4, 5};
    constexpr std::array<int, 3> b{10, 20, 30};

    // 1*10 + 2*20 + 3*30 = 140
    constexpr int dot() {
        return ranges::fold_left(views::zip(a, b) | views::transform([](auto t) { return std::get<0>(t) * std::get<1>(t); }), 0, std::plus<>());
    }

    // the sums of chunks of 2: 3, 7, 5
    constexpr bool chunks() {
        std::array<int, 3> sums{};
        int i = 0;
        for (auto c : a | views::chunk(2)) {
            sums[size_t(i++)] = ranges::fold_left(c, 0, std::plus<>());
        }
        return i == 3 && sums[0] == 3 && sums[1] == 7 && sums[2] == 5;
    }

    // windows of 3 backwards: 3+4+5, 2+3+4, 1+2+3
    constexpr bool windows() {
        int expected[] = {12, 9, 6};
        int i = 0;
        for (int s : a | views::adjacent_transform<3>([](int x, int y, int z) { return x + y + z; }) | views::reverse) {
            if (s != expected[i++]) {
                return false;
            }
        }
        return i == 3;
    }

    constexpr bool product() {
        auto cp = views::cartesian_product(a, b);
        auto it = cp.begin() + 7;   // the 7th of 15: (3, 20)
        return cp.size() == 15 && std::get<0>(*it) == 3 && std::get<1>(*it) == 20 && (cp.end() - it) == 8;
    }

    constexpr bool strided() {
        auto s = a | views::stride(2);
        auto last = s.end();
        --last;
        return *last == 5 && s.size() == 3 && (s.end() - s.begin()) == 3;
    }

    constexpr bool slid() {
        int n = 0;
        for (auto w : a | views::slide(4)) {
            n += int(std::ranges::size(w));
        }
        return n == 8;
    }

    constexpr bool joined() {
        std::array<std::array<int, 2>, 2> rows{{{1, 2}, {3, 4}}};
        std::array<int, 1> zero{0};
        int out[5] = {};
        int i = 0;
        for (int x : rows | views::join_with(zero)) {
            out[i++] = x;
        }
        return i == 5 && out[0] == 1 && out[2] == 0 && out[4] == 4;
    }

    constexpr bool enumerated() {
        long sum = 0;
        for (auto [i, x] : a | views::enumerate) {
            sum += long(i) * x;
        }
        return sum == 0 * 1 + 1 * 2 + 2 * 3 + 3 * 4 + 4 * 5;
    }

    constexpr bool algorithms() {
        std::array<int, 4> out{};
        auto r = ranges::iota(out, 7);
        return r.value == 11 && out[3] == 10 && ranges::contains(a, 4) && ranges::contains_subrange(a, b) == false
            && ranges::starts_with(a, std::array{1, 2}) && ranges::ends_with(a, std::array{4, 5})
            && ranges::find_last(a, 3).begin() == a.begin() + 2 && *ranges::fold_right_last(a, std::minus<>()) == 3;
    }

    constexpr bool runs() {
        std::array<int, 6> v{1, 1, 2, 2, 2, 3};
        int sizes[3] = {};
        int i = 0;
        for (auto r : v | views::chunk_by(std::ranges::equal_to())) {
            sizes[i++] = int(std::ranges::distance(r));
        }
        return i == 3 && sizes[0] == 2 && sizes[1] == 3 && sizes[2] == 1;
    }

    constexpr bool repeated() {
        int n = 0;
        for (int x : views::repeat(3, 4)) {
            n += x;
        }
        return n == 12;
    }
}

static_assert(dot() == 140);
static_assert(chunks());
static_assert(windows());
static_assert(product());
static_assert(strided());
static_assert(slid());
static_assert(joined());
static_assert(enumerated());
static_assert(algorithms());
static_assert(runs());
static_assert(repeated());

// 1 - (2 - (3 - (4 - 5))) = 3: the fold_right_last above
TEST(Ranges23Constexpr, ThePipelinesRunAtRunTimeToo) {
    EXPECT_EQ(dot(), 140);
    EXPECT_TRUE(chunks() && windows() && product() && strided() && slid() && joined() && enumerated() && algorithms() && runs() && repeated());
}
