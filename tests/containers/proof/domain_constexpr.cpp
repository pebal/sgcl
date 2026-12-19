//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// inplace_vector's proof, part 2 in constant expressions (DESIGN 1297, 1298):
// the contracts of tests/containers/inplace_vector_contracts.h over
// inplace_vector<int, N>, the plain kind, the only one constant evaluation
// takes, N = 0 to 4: from the empty vector and from a full one, every
// sequence of 0 to 2 members of an alphabet of 28 (each with arguments that do
// not throw; a member whose precondition or room does not hold in the state
// is left out), then, or not, the observers: a copy, a move, both
// assignments, both swaps, ==, <=>, each through the contracts. A violated
// clause calls a function that is not constexpr and the compiler names it;
// an undefined operation (a read of an object outside its lifetime, past an
// array) is refused by the evaluator itself; the invariant's I4 copies the
// vector after every member. One static_assert per N and start (each loops
// over its 29 x 29 x 2 sequences: 16,820 sequences in all); the same
// sequences run again at run time, each failing clause named with its case.
#include <tests/containers/inplace_vector_contracts.h>

#include <gtest/gtest.h>

#include <array>
#include <compare>
#include <map>
#include <string>
#include <utility>

namespace {
    constexpr int Alphabet = 28;

    template<size_t N>
    using C = sgcl_contract::checked<int, N>;

    // false: not admissible in this state
    template<size_t N>
    constexpr bool op(C<N>& v, C<N>& o, int code) {
        const size_t n = v.size();
        switch (code) {
        case 0: if (n == N) { return false; } v.push_back(7); return true;
        case 1: if (n == 0) { return false; } v.pop_back(); return true;
        case 2: v.clear(); return true;
        case 3: if (N < 1) { return false; } v.resize(1); return true;
        case 4: v.resize(0); return true;
        case 5: if (n == 0) { return false; } v.erase(v.raw().cbegin()); return true;
        case 6: v.erase(v.raw().cbegin(), v.raw().cend()); return true;
        case 7: if (n == 0) { return false; } erase(v, v.raw()[0]); return true;
        case 8: if (n == 0) { return false; } erase(v, v.raw()[n - 1]); return true;
        case 9: erase(v, 1); return true;
        case 10: erase_if(v, [](int x) { return x == 2; }); return true;
        case 11: if (n == N) { return false; } v.insert(v.raw().cbegin(), 9); return true;
        case 12: if (n == N || n == 0) { return false; } v.insert(v.raw().cend(), 1, v.raw()[0]); return true;
        case 13: if (N < 1) { return false; } v.assign(1, 3); return true;
        case 14: if (N < 2) { return false; } v.assign({4, 5}); return true;
        case 15: v.swap(o); return true;
        case 16: v = o; return true;
        case 17: v = std::move(o); return true;
        case 18: if (n == 0 || n == N) { return false; } v.emplace(v.raw().cbegin() + 1, 6); return true;
        case 19: { if (n == N) { return false; } const std::array<int, 1> a = {3}; v.append_range(a); return true; }
        case 20: { const std::array<int, 3> a = {1, 2, 3}; (void)v.try_append_range(a); return true; }
        case 21: { if (N < 2) { return false; } const std::array<int, 2> a = {8, 9}; v.assign_range(a); return true; }
        case 22: { if (n == N) { return false; } const std::array<int, 1> a = {4}; v.insert_range(v.raw().cbegin(), a); return true; }
        case 23: if (n == N) { return false; } v.unchecked_push_back(8); return true;
        case 24: (void)v.try_push_back(8); return true;
        case 25: v.resize(N, 4); return true;
        case 26: if (n == 0) { return false; } v.erase(v.raw().cbegin() + 1, v.raw().cend()); return true;
        case 27: if (n + 2 > N) { return false; } v.insert(v.raw().cbegin(), {1, 2}); return true;
        default: return false;
        }
    }

    template<size_t N>
    constexpr void start(C<N>& v, C<N>& o, int init) {
        if (init == 1) {
            for (size_t i = 0; i < N; ++i) {
                v.raw().push_back(int(i % 2 + 1));
            }
        }
        if (N >= 1) {
            o.raw().push_back(2);
        }
    }

    // the observers after a sequence, each through the contracts
    template<size_t N>
    constexpr void observe(C<N>& v) {
        C<N> copy(v);
        C<N> moved(std::move(copy));
        C<N> a;
        a = v;
        C<N> b;
        b = std::move(a);
        b.swap(moved);
        swap(b, moved);
        (void)(b == v);
        (void)(b <=> v);
        (void)v.size();
        (void)v.empty();
        (void)v.begin();
        (void)v.end();
    }

    // one sequence: a and b the members (-1: none), with: the observers after it
    template<size_t N>
    constexpr bool seq(int init, int a, int b, bool with) {
        C<N> v;
        C<N> o;
        start(v, o, init);
        if (a >= 0 && !op(v, o, a)) {
            return true;
        }
        if (b >= 0 && !op(v, o, b)) {
            return true;
        }
        if (with) {
            observe(v);
        }
        return true;
    }

    // every sequence from one start
    template<size_t N>
    constexpr bool every(int init) {
        for (int a = -1; a < Alphabet; ++a) {
            for (int b = -1; b < Alphabet; ++b) {
                seq<N>(init, a, b, false);
                seq<N>(init, a, b, true);
            }
        }
        return true;
    }

    static_assert(every<0>(0) && every<0>(1));
    static_assert(every<1>(0));
    static_assert(every<1>(1));
    static_assert(every<2>(0));
    static_assert(every<2>(1));
    static_assert(every<3>(0));
    static_assert(every<3>(1));
    static_assert(every<4>(0));
    static_assert(every<4>(1));

    std::map<std::string, std::pair<long, std::string>> reported;
    std::string current;

    void on_violation(const char* member, const char* clause) {
        auto& r = reported[std::string(member) + ": " + clause];
        if (r.first++ == 0) {
            r.second = current;
        }
    }

    template<size_t N>
    long every_at_run_time() {
        long count = 0;
        for (int init = 0; init < 2; ++init) {
            for (int a = -1; a < Alphabet; ++a) {
                for (int b = -1; b < Alphabet; ++b) {
                    for (bool with : {false, true}) {
                        current = "N=" + std::to_string(N) + " from " + (init ? "full" : "empty") + ": " + std::to_string(a) + ", "
                            + std::to_string(b) + (with ? ", observers" : "");
                        seq<N>(init, a, b, with);
                        ++count;
                    }
                }
            }
        }
        return count;
    }
}

// The same sequences at run time: the clauses a constant evaluation cannot
// reach (none here but the invariant's I4, which runs only there) and every
// failing one named with its case
TEST(InplaceVectorProof, ConstantDomainAtRunTime) {
    reported.clear();
    sgcl_contract::on_violation = on_violation;
    const long n = every_at_run_time<0>() + every_at_run_time<1>() + every_at_run_time<2>() + every_at_run_time<3>() + every_at_run_time<4>();
    sgcl_contract::on_violation = nullptr;
    std::printf("[ domain   ] int in constant expressions, N = 0..4: sequences %ld (and as static_asserts)\n", n);
    EXPECT_EQ(n, 16820);
    std::string listed;
    for (const auto& [what, r] : reported) {
        listed += "  " + std::to_string(r.first) + "  " + what + "\n      first: " + r.second + "\n";
    }
    EXPECT_TRUE(reported.empty()) << listed;
}
