//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The C++23 views and algorithms of sgcl/core/ranges.h (DESIGN 528) on any
// bytes, differential. The input chooses two int sequences (0 to 64
// elements), a pipeline of up to four steps, each a view with its size (1
// to 70), whether the first step reads a single-pass source (a generator),
// and the sinks. What must hold, at every step:
//   - the elements equal the reference: the wording's definition worked
//     out by index arithmetic on the sequence (chunk i is [i n, (i + 1) n),
//     window i is [i, i + n), the product by nested loops, ...);
//   - where the standard library has the view (built by run.sh under
//     SGCL_FUZZ_STD=c++23 with Homebrew's LLVM: libc++ 23), the standard's
//     view on the same input gives the same elements;
//   - a sized view's size is its count; a bidirectional one walked back
//     gives them reversed; a random-access one gives element k at it + k
//     and it[k], and end - begin is the count;
//   - the sinks agree with the elements: ranges::to<vector>, fold_left and
//     fold_right, find_last, contains_subrange and ends_with of a piece.
// The library's own items are forced (SGCL_RANGES_OWN): under C++20 every
// item is its own anyway. Each step's output is capped at 4096 elements, so
// memory does not grow with what the steps multiply (a product).
// Built with libFuzzer (tests/fuzz/run.sh tests/core/fuzz/ranges_fuzz.cpp,
// under C++23 by the line below: Homebrew's LLVM, libc++ 23) or replayed by
// the library's own driver (tests/fuzz/driver.cpp).
// fuzz std: c++23
#define SGCL_RANGES_OWN 1

#include <sgcl/core.h>
#include <sgcl/core/ranges.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <span>
#include <tuple>
#include <vector>

namespace {
    using namespace sgcl;
    using Seq = std::vector<int>;
    using Out = std::vector<unsigned long long>;   // wrapping arithmetic: no signed overflow

    constexpr size_t Cap = 4096;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Reader {
        const uint8_t* p;
        size_t n;

        uint8_t byte() {
            if (!n) {
                return 0;
            }
            --n;
            return *p++;
        }
    };

    // An element as one number: an int as itself, a tuple and a range by
    // their elements (order-dependent), so two walks compare as two Outs
    template<class E>
    unsigned long long norm(E&& e) {
        using D = std::remove_cvref_t<E>;
        if constexpr (std::ranges::input_range<D>) {
            unsigned long long h = 7;
            unsigned long long count = 0;
            for (auto&& x : e) {
                h = h * 1000003 + norm(std::forward<decltype(x)>(x));
                ++count;
            }
            return h * 31 + count;
        } else if constexpr (requires { typename std::tuple_size<D>::type; }) {
            return std::apply([](auto&&... x) {
                unsigned long long h = 11;
                ((h = h * 1000033 + norm(std::forward<decltype(x)>(x))), ...);
                return h;
            }, std::forward<E>(e));
        } else {
            return static_cast<unsigned long long>(static_cast<long long>(e));
        }
    }

    unsigned long long norm_seq(const Seq& s) {
        unsigned long long h = 7;
        for (int x : s) {
            h = h * 1000003 + norm(x);
        }
        return h * 31 + static_cast<unsigned long long>(s.size());
    }

    template<class... T>
    unsigned long long norm_tuple(T... x) {
        unsigned long long h = 11;
        ((h = h * 1000033 + norm(x)), ...);
        return h;
    }

    template<class R>
    Out walk(R&& r) {
        Out out;
        for (auto&& e : r) {
            if (out.size() == Cap) {
                break;
            }
            out.push_back(norm(std::forward<decltype(e)>(e)));
        }
        return out;
    }

    // A walk (capped at Cap elements) equal to the elements: their first
    // Cap when there are more
    bool same(const Out& walked, const Out& expected) {
        if (expected.size() > Cap) {
            return walked.size() == Cap && std::equal(walked.begin(), walked.end(), expected.begin());
        }
        return walked == expected;
    }

    // The walks of a multi-pass view checked against its elements
    template<class R>
    void check_walks(R& r, const Out& expected) {
        if constexpr (std::ranges::forward_range<R>) {
            check(same(walk(r), expected));
        }
        if (expected.size() >= Cap) {
            return;
        }
        if constexpr (std::ranges::sized_range<R>) {
            check(size_t(std::ranges::size(r)) == expected.size());
        }
        if constexpr (std::ranges::bidirectional_range<R>) {
            auto first = std::ranges::begin(r);
            auto it = std::ranges::next(first, std::ranges::end(r));
            size_t k = expected.size();
            while (it != first) {
                --it;
                check(k > 0 && norm(*it) == expected[--k]);
            }
            check(k == 0);
        }
        if constexpr (std::ranges::random_access_range<R>) {
            auto first = std::ranges::begin(r);
            using D = std::ranges::range_difference_t<R>;
            for (size_t k = 0; k < expected.size(); k += 1 + k / 3) {
                check(norm(first[D(k)]) == expected[k]);
                check(norm(*(first + D(k))) == expected[k]);
                check((first + D(k)) - first == D(k));
            }
            if constexpr (std::sized_sentinel_for<std::ranges::sentinel_t<R>, std::ranges::iterator_t<R>>) {
                check(size_t(std::ranges::end(r) - first) == expected.size());
            }
        }
    }

    // The sinks over a view of ints
    template<class R>
    void check_sinks(R& r, const Out& expected, Reader& in) {
        if constexpr (std::ranges::forward_range<R> && std::convertible_to<std::ranges::range_reference_t<R>, int>) {
            if (expected.size() >= Cap) {
                return;
            }
            auto v = r | ranges::to<sgcl::vector<int>>();
            check(v.size() == expected.size());
            unsigned long long left = ranges::fold_left(r, 0ULL, [](unsigned long long a, int b) { return a * 3 + norm(b); });
            unsigned long long want = 0;
            for (unsigned long long x : expected) {
                want = want * 3 + x;
            }
            check(left == want);
            if (!expected.empty()) {
                int needle = int(expected[in.byte() % expected.size()]);
                auto found = ranges::find_last(r, needle);
                size_t at = size_t(std::ranges::distance(std::ranges::begin(r), found.begin()));
                size_t last = expected.size();
                for (size_t k = 0; k < expected.size(); ++k) {
                    if (int(expected[k]) == needle) {
                        last = k;
                    }
                }
                check(at == last);
                size_t from = in.byte() % expected.size();
                size_t len = in.byte() % (expected.size() - from + 1);
                Seq piece;
                for (size_t k = from; k < from + len; ++k) {
                    piece.push_back(int(expected[k]));
                }
                check(ranges::contains_subrange(r, piece));
                Seq tail;
                for (size_t k = expected.size() - len; k < expected.size(); ++k) {
                    tail.push_back(int(expected[k]));
                }
                check(ranges::ends_with(r, tail));
                check(ranges::starts_with(r, Seq(piece.begin(), piece.begin())));
            }
            if constexpr (std::ranges::bidirectional_range<R>) {
                unsigned long long right = ranges::fold_right(r, 0ULL, [](int a, unsigned long long b) { return b * 5 + norm(a); });
                unsigned long long want_right = 0;
                for (size_t k = expected.size(); k > 0; --k) {
                    want_right = want_right * 5 + expected[k - 1];
                }
                check(right == want_right);
            }
        }
    }

    sgcl::generator<int> single_pass(const Seq& s) {
        for (int x : s) {
            co_yield x;
        }
    }

    Seq to_ints(const Out& o) {
        Seq s;
        for (unsigned long long x : o) {
            s.push_back(int(x % 1000));
        }
        return s;
    }

    // One step: the view of `op` over a (and b), its elements checked
    // against the reference and the standard's, its walks and sinks;
    // returns the elements, for the next step
    Out step(unsigned op, const Seq& a, const Seq& b, std::ptrdiff_t n, bool input, Reader& in) {
        Out ref;
        switch (op) {
        case 0: {   // enumerate
            for (size_t i = 0; i < a.size(); ++i) {
                ref.push_back(norm_tuple(std::ptrdiff_t(i), a[i]));
            }
            if (input) {
                check(same(walk(single_pass(a) | views::enumerate), ref));
            }
            auto v = a | views::enumerate;
            check_walks(v, ref);
#if defined(__cpp_lib_ranges_enumerate)
            check(same(walk(a | std::views::enumerate), ref));
#endif
            break;
        }
        case 1: {   // zip
            for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
                ref.push_back(norm_tuple(a[i], b[i]));
            }
            if (input) {
                check(same(walk(views::zip(single_pass(a), b)), ref));
            }
            auto v = views::zip(a, b);
            check_walks(v, ref);
#if defined(__cpp_lib_ranges_zip)
            check(same(walk(std::views::zip(a, b)), ref));
#endif
            break;
        }
        case 2: {   // zip_transform
            for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) {
                ref.push_back(a[i] - b[i]);
            }
            auto v = views::zip_transform(std::minus<>(), a, b);
            check_walks(v, ref);
            check_sinks(v, ref, in);
#if defined(__cpp_lib_ranges_zip)
            check(same(walk(std::views::zip_transform(std::minus<>(), a, b)), ref));
#endif
            break;
        }
        case 3: {   // adjacent<2>
            for (size_t i = 0; i + 1 < a.size(); ++i) {
                ref.push_back(norm_tuple(a[i], a[i + 1]));
            }
            auto v = a | views::pairwise;
            check_walks(v, ref);
#if defined(__cpp_lib_ranges_zip)
            check(same(walk(a | std::views::pairwise), ref));
#endif
            break;
        }
        case 4: {   // adjacent<3> over a list
            for (size_t i = 0; i + 2 < a.size(); ++i) {
                ref.push_back(norm_tuple(a[i], a[i + 1], a[i + 2]));
            }
            std::list<int> l(a.begin(), a.end());
            auto v = l | views::adjacent<3>;
            check_walks(v, ref);
#if defined(__cpp_lib_ranges_zip)
            check(same(walk(l | std::views::adjacent<3>), ref));
#endif
            break;
        }
        case 5: {   // adjacent_transform
            for (size_t i = 0; i + 1 < a.size(); ++i) {
                ref.push_back(a[i + 1] - a[i]);
            }
            auto v = a | views::pairwise_transform([](int x, int y) { return y - x; });
            check_walks(v, ref);
            check_sinks(v, ref, in);
#if defined(__cpp_lib_ranges_zip)
            check(same(walk(a | std::views::pairwise_transform([](int x, int y) { return y - x; })), ref));
#endif
            break;
        }
        case 6: {   // chunk: over a vector, a list, and the single-pass form
            for (size_t i = 0; i < a.size(); i += size_t(n)) {
                ref.push_back(norm_seq(Seq(a.begin() + std::ptrdiff_t(i), a.begin() + std::ptrdiff_t(std::min(a.size(), i + size_t(n))))));
            }
            auto v = a | views::chunk(n);
            check_walks(v, ref);
            std::list<int> l(a.begin(), a.end());
            auto lv = l | views::chunk(n);
            check_walks(lv, ref);
            if (input) {
                Out got;
                for (auto c : single_pass(a) | views::chunk(n)) {
                    got.push_back(norm(c));
                }
                check(got == ref);
            }
#if defined(__cpp_lib_ranges_chunk)
            check(same(walk(a | std::views::chunk(n)), ref));
#endif
            break;
        }
        case 7: {   // slide over a vector and a forward_list
            for (size_t i = 0; i + size_t(n) <= a.size(); ++i) {
                ref.push_back(norm_seq(Seq(a.begin() + std::ptrdiff_t(i), a.begin() + std::ptrdiff_t(i) + n)));
            }
            auto v = a | views::slide(n);
            check_walks(v, ref);
            std::forward_list<int> f(a.begin(), a.end());
            auto fv = f | views::slide(n);
            check_walks(fv, ref);
#if defined(__cpp_lib_ranges_slide)
            check(same(walk(a | std::views::slide(n)), ref));
#endif
            break;
        }
        case 8: {   // chunk_by(less)
            size_t start = 0;
            for (size_t i = 1; i <= a.size(); ++i) {
                if (i == a.size() || !(a[i - 1] < a[i])) {
                    ref.push_back(norm_seq(Seq(a.begin() + std::ptrdiff_t(start), a.begin() + std::ptrdiff_t(i))));
                    start = i;
                }
            }
            auto v = a | views::chunk_by(std::ranges::less());
            check_walks(v, ref);
#if defined(__cpp_lib_ranges_chunk_by)
            check(same(walk(a | std::views::chunk_by(std::ranges::less())), ref));
#endif
            break;
        }
        case 9: {   // stride over a vector, a list, the single-pass form
            for (size_t i = 0; i < a.size(); i += size_t(n)) {
                ref.push_back(a[i]);
            }
            auto v = a | views::stride(n);
            check_walks(v, ref);
            check_sinks(v, ref, in);
            std::list<int> l(a.begin(), a.end());
            auto lv = l | views::stride(n);
            check_walks(lv, ref);
            if (input) {
                check(same(walk(single_pass(a) | views::stride(n)), ref));
            }
#if defined(__cpp_lib_ranges_stride)
            check(same(walk(l | std::views::stride(n)), ref));
#endif
            break;
        }
        case 10: {   // join_with: the chunks of a joined with b
            std::vector<Seq> parts;
            for (size_t i = 0; i < a.size(); i += size_t(n)) {
                parts.emplace_back(a.begin() + std::ptrdiff_t(i), a.begin() + std::ptrdiff_t(std::min(a.size(), i + size_t(n))));
            }
            for (size_t i = 0; i < parts.size(); ++i) {
                if (i) {
                    for (int x : b) {
                        ref.push_back(x);
                    }
                }
                for (int x : parts[i]) {
                    ref.push_back(x);
                }
            }
            auto v = parts | views::join_with(b);
            check_walks(v, ref);
            check_sinks(v, ref, in);
#if defined(__cpp_lib_ranges_join_with)
            check(same(walk(parts | std::views::join_with(b)), ref));
#endif
            break;
        }
        case 11: {   // cartesian_product of the first 24 of each
            Seq x(a.begin(), a.begin() + std::ptrdiff_t(std::min<size_t>(a.size(), 24)));
            Seq y(b.begin(), b.begin() + std::ptrdiff_t(std::min<size_t>(b.size(), 24)));
            for (int p : x) {
                for (int q : y) {
                    ref.push_back(norm_tuple(p, q));
                }
            }
            auto v = views::cartesian_product(x, y);
            check_walks(v, ref);
            auto it = v.begin();
            for (size_t k = 0; k < ref.size(); k += 1 + k / 2) {
                check(norm(*(it + std::ptrdiff_t(k))) == ref[k]);
                check(std::ranges::end(v) - (it + std::ptrdiff_t(k)) == std::ptrdiff_t(ref.size() - k));
                check((it + std::ptrdiff_t(k)) - std::default_sentinel == std::ptrdiff_t(k) - std::ptrdiff_t(ref.size()));
            }
            if (input) {
                check(same(walk(views::cartesian_product(single_pass(x), y)), ref));
            }
            break;
        }
        case 12: {   // repeat | take
            int value = a.empty() ? 1 : a[0];
            for (std::ptrdiff_t i = 0; i < n; ++i) {
                ref.push_back(value);
            }
            auto v = views::repeat(value, n);
            check_walks(v, ref);
            check_sinks(v, ref, in);
            check(same(walk(views::repeat(value) | views::take(n)), ref));
#if defined(__cpp_lib_ranges_repeat)
            check(same(walk(std::views::repeat(value, n)), ref));
#endif
            break;
        }
        case 13: {   // as_const, as_rvalue
            for (int x : a) {
                ref.push_back(x);
            }
            auto c = a | views::filter([](int) { return true; }) | views::as_const;
            check_walks(c, ref);
            auto r = a | views::as_rvalue;
            check_walks(r, ref);
            check_sinks(r, ref, in);
            if (input) {
                check(same(walk(single_pass(a) | views::as_rvalue), ref));
                check(same(walk(single_pass(a) | views::as_const), ref));
            }
#if defined(__cpp_lib_ranges_as_rvalue)
            check(same(walk(a | std::views::as_rvalue), ref));
#endif
            break;
        }
        default: {   // the standard's views between: filter, reverse, drop
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i] % 3 != 0) {
                    ref.push_back(a[i]);
                }
            }
            auto f = a | views::filter([](int x) { return x % 3 != 0; });
            check_walks(f, ref);
            check_sinks(f, ref, in);
            break;
        }
        }
        if (ref.size() > Cap) {
            ref.resize(Cap);
        }
        return ref;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Reader in{data, size};
    Seq a(in.byte() % 65);
    for (int& x : a) {
        x = int(in.byte() % 16) - 4;   // small values: runs and repeats
    }
    Seq b(in.byte() % 65);
    for (int& x : b) {
        x = int(in.byte()) - 128;
    }
    bool input = in.byte() & 1;
    unsigned steps = 1 + in.byte() % 4;
    for (unsigned s = 0; s < steps; ++s) {
        unsigned op = in.byte() % 15;
        std::ptrdiff_t n = 1 + in.byte() % 70;
        Out out = step(op, a, b, n, input && s == 0, in);
        a = to_ints(out);
        if (a.size() > 256) {
            a.resize(256);
        }
    }
    return 0;
}
