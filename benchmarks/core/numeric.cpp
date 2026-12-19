//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The numeric items of core (DESIGN 611) against the standard library's
// where it has them and a hand-written loop. Built in C++26 with
// SGCL_NUMERIC_OWN (benchmarks/CMakeLists.txt): the library's own mdspan and
// saturating arithmetic beside the standard's in one binary.
//   numeric <sgcl|std|loop> <case>
// cases:
//   f16_to_f32, f32_to_f16, bf16_to_f32, f32_to_bf16   convert of 1 M values (sgcl),
//                                                      the scalar conversion in a loop (loop),
//                                                      the compiler's _Float16 / __bf16 cast loop (std)
//   inplace_push_pop16, inplace_push_pop256            fill and empty: inplace_vector<int, N> (sgcl),
//                                                      std::array + a count in one object (loop),
//                                                      sgcl::vector (std); each object seen every round
//   inplace_tracked16                                  the same of tracked_ptr<int> (sgcl, std: vector)
//   inplace_<member>_<kind>                            inplace_vector<E, 16> (sgcl) against std::vector<int>
//                                                      or, for tracked words, sgcl::vector, with a reserve
//                                                      (std); kinds int, tracked (tracked_ptr<int>), item (a
//                                                      tracked word and a constructor that may throw), and
//                                                      the trivially copyable elements kept as bytes, against
//                                                      std::vector of the same: seven (4 bytes), word (8,
//                                                      its slots zeroed), picky4, picky8 (a constructor that
//                                                      may throw; picky8's slots zeroed), mover4, mover8
//                                                      (not trivially copyable: a move constructor of its
//                                                      own; mover8's slots zeroed):
//                                                      pop, clear (seven, word, mover4, mover8), erase,
//                                                      resize (word, mover8), emplace (picky4, picky8),
//                                                      as below;
//                                                      pop, clear, erase, resize (int, tracked: fill 16 and
//                                                      remove them; per element), insert_count (int, tracked:
//                                                      8 copies into 4; per call), emplace,
//                                                      unchecked_emplace (tracked, item; per element),
//                                                      assign_list, assign_vector (int: a sized range of 8
//                                                      and one of 4 in turn; per assignment), erase_value,
//                                                      erase_alias (int: erase(c, value) over 16, value
//                                                      apart or an element; per call), push, emplace (int:
//                                                      16 push_back or emplace_back, then clear; per
//                                                      element); copy1, copy8, copy16, move1, move8, move16
//                                                      (int: a vector of 1, 8 or 16 copied into a new one,
//                                                      or moved there and back; per copy or move),
//                                                      construct (int: the default constructor; per vector)
//   mdspan_sum_right, mdspan_sum_left, mdspan_sum_stride   the sum of 1024 x 1024 doubles by index:
//                                                      the library's mdspan (sgcl), std::mdspan (std),
//                                                      the index arithmetic by hand (loop)
//   mdslice_sum                                        the same through mdslice (sgcl)
//   add_sat_u8                                         saturating_add over 1 M bytes (sgcl), std's
//                                                      (std), a min of the wider sum (loop)
//   stacktrace_capture                                 current() at depth 32 (sgcl)
//   stacktrace_symbolize_cold, stacktrace_symbolize_warm   description and source_line of every frame,
//                                                      the cache emptied by a new process / kept (sgcl)
// Prints `case=... ns/op=...`: the time per element (per call for the
// stacktrace cases), the least of five runs of about 0.2 s each.
#define SGCL_NUMERIC_OWN 1

#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/core/float16.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/core/utility.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <list>
#include <numeric>
#include <type_traits>
#include <vector>
#if defined(__cpp_lib_mdspan)
#include <mdspan>
#endif

namespace {
    using namespace sgcl;

    volatile double sink;
    volatile long long isink;

    template<class F>
    double measure(size_t elements, F work) {
        work();
        double best = 1e300;
        for (int run = 0; run < 5; ++run) {
            size_t calls = 0;
            auto t0 = bench::Clock::now();
            double s = 0;
            do {
                work();
                ++calls;
                s = bench::seconds_since(t0);
            } while (s < 0.2);
            best = std::min(best, s / double(calls) / double(elements) * 1e9);
        }
        return best;
    }

    const size_t N = 1 << 20;
    const size_t Side = 1024;

    std::vector<float> floats() {
        std::vector<float> v(N);
        unsigned x = 12345;
        for (auto& f : v) {
            x = x * 1103515245u + 12345u;
            f = std::ldexp(float(x >> 8) / float(1 << 24), int(x % 30) - 15);
        }
        return v;
    }

    SGCL_NOINLINE stacktrace deep(int n) {
        if (n == 0) {
            return stacktrace::current(0, 32);
        }
        stacktrace t = deep(n - 1);
        isink = isink + 1;
        return t;
    }

    // An element with a destructor and tracked words whose constructor is not
    // noexcept: the vector zeroes its slots and makes it inside a try
    struct Item {
        tracked_ptr<int> p;
        int x;

        Item(const tracked_ptr<int>& q, int y)
        : p(q)
        , x(y) {}
    };

    // Trivially copyable elements that the vector keeps as bytes (DESIGN
    // 1289): a default member initializer makes them not trivially default
    // constructible. Word may hold a tracked word by the collector's test (8
    // bytes, aligned to 8), so its slots are zeroed; Picky's constructor may
    // throw (it never does here)
    struct Seven {
        int x = 7;
    };

    struct Word {
        long long x = 7;
    };

    template<class I>
    struct Picky {
        I x = 7;
        Picky() = default;
        explicit Picky(I v)
        : x(v) {
            if (v < 0) {
                throw v;
            }
        }
    };

    // Not trivially copyable (a move constructor of its own) and copied by
    // the vector's defaulted copy assignment as bytes: ended by the size
    // alone (DESIGN 1289)
    template<class I>
    struct Mover {
        I x = 7;
        Mover() = default;
        explicit Mover(I v)
        : x(v) {}
        Mover(const Mover&) = default;
        Mover(Mover&& o) noexcept
        : x(o.x) {}
        Mover& operator=(const Mover&) = default;
        Mover& operator=(Mover&&) = default;
    };

    template<class E>
    constexpr bool Bytes = std::is_same_v<E, Seven> || std::is_same_v<E, Word> || std::is_same_v<E, Picky<int>>
        || std::is_same_v<E, Picky<long long>> || std::is_same_v<E, Mover<int>> || std::is_same_v<E, Mover<long long>>;

    // `rounds` rounds of `work` on one container V, seen after each round:
    // the time per unit of `per_round`
    template<class V, class Work>
    double rounds_of(size_t per_round, Work work) {
        const size_t rounds = 4096;
        return measure(rounds * per_round, [&] {
            V v;
            v.reserve(16);
            for (size_t r = 0; r < rounds; ++r) {
                work(v);
                asm volatile("" : : "r"(&v) : "memory");
            }
        });
    }

    // The members of inplace_vector<E, 16> that remove elements, make them
    // at the end, insert a count, assign a range and erase a value (DESIGN
    // 1287), E an int (the plain kind), a tracked_ptr<int> (a kind with a
    // destructor, zeroed) or an Item (zeroed, a constructor that may throw);
    // std: std::vector<int> with a reserve, sgcl::vector for the kinds with
    // tracked words (which no std container may hold)
    bool inplace_case(const char* name, bool own, bool st, double& ns) {
        auto is = [&](const char* c) { return !std::strcmp(name, c); };
        std::vector<int> src(16);
        for (size_t i = 0; i < src.size(); ++i) src[i] = int(i * 2654435761u >> 20) % 4;
        const int* in = src.data();
        asm volatile("" : : "r"(in) : "memory");
        tracked_ptr<int> p = make_tracked<int>(7);
        auto put = [&](auto& v, size_t i) {
            using E = typename std::remove_cvref_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<E, int>) v.emplace_back(in[i]);
            else if constexpr (std::is_same_v<E, Seven> || std::is_same_v<E, Word>) v.push_back(E{in[i]});
            else if constexpr (Bytes<E>) v.emplace_back(in[i]);
            else if constexpr (std::is_same_v<E, Item>) v.emplace_back(p, int(i));
            else v.emplace_back(p);
        };
        auto put_unchecked = [&](auto& v, size_t i) {
            using E = typename std::remove_cvref_t<decltype(v)>::value_type;
            if constexpr (requires { v.unchecked_emplace_back(p); }) {
                if constexpr (std::is_same_v<E, Item>) v.unchecked_emplace_back(p, int(i));
                else v.unchecked_emplace_back(p);
            } else {
                put(v, i);
            }
        };
        auto one = [&](auto& v) {
            using E = typename std::remove_cvref_t<decltype(v)>::value_type;
            if constexpr (std::is_same_v<E, int>) return in[3];
            else if constexpr (std::is_same_v<E, Seven> || std::is_same_v<E, Word>) return E{in[3]};
            else if constexpr (Bytes<E>) return E(in[3]);
            else if constexpr (std::is_same_v<E, Item>) return Item(p, 3);
            else return p;
        };
        auto fill = [&](auto& v, size_t n) {
            for (size_t i = 0; i < n; ++i) put(v, i);
        };
        auto kind = [&]<class E>(std::type_identity<E>, size_t per_round, auto work) {
            using Std = std::conditional_t<std::is_same_v<E, int> || Bytes<E>, std::vector<E>, vector<E>>;
            if (own) ns = rounds_of<inplace_vector<E, 16>>(per_round, work);
            if (st) ns = rounds_of<Std>(per_round, work);
        };
        auto pop = [&](auto& v) { fill(v, 16); asm volatile("" : : "r"(&v) : "memory"); while (!v.empty()) v.pop_back(); };
        auto clear = [&](auto& v) { fill(v, 16); asm volatile("" : : "r"(&v) : "memory"); v.clear(); };
        auto erase_range = [&](auto& v) {
            fill(v, 16);
            asm volatile("" : : "r"(&v) : "memory");
            v.erase(v.begin() + 4, v.begin() + 12);
            asm volatile("" : : "r"(&v) : "memory");
            v.erase(v.begin());
            v.erase(v.begin(), v.end());
        };
        auto resize = [&](auto& v) {
            v.resize(16, one(v));
            asm volatile("" : : "r"(&v) : "memory");
            v.resize(8);
            asm volatile("" : : "r"(&v) : "memory");
            v.resize(0);
        };
        auto insert_count = [&](auto& v) {
            fill(v, 4);
            v.insert(v.begin() + 1, 8, one(v));
            asm volatile("" : : "r"(&v) : "memory");
            v.clear();
        };
        auto emplace = [&](auto& v) { fill(v, 16); asm volatile("" : : "r"(&v) : "memory"); v.clear(); };
        auto emplace_unchecked = [&](auto& v) {
            for (size_t i = 0; i < 16; ++i) put_unchecked(v, i);
            asm volatile("" : : "r"(&v) : "memory");
            v.clear();
        };
        auto push = [&](auto& v) {
            for (size_t i = 0; i < 16; ++i) v.push_back(in[i]);
            asm volatile("" : : "r"(&v) : "memory");
            v.clear();
        };
        // The plain kind's copy and move (DESIGN 1289): a vector of k ints
        // copied into a new one, or moved there and back (two moves a round),
        // the source and the result seen every round; per copy or move
        auto copies = [&]<class V>(std::type_identity<V>, size_t k, bool move) {
            const size_t rounds = 4096;
            V src;
            fill(src, k);
            return measure(move ? 2 * rounds : rounds, [&] {
                V from = src;
                for (size_t r = 0; r < rounds; ++r) {
                    asm volatile("" : : "r"(&src), "r"(&from) : "memory");
                    if (move) {
                        V to = std::move(from);
                        asm volatile("" : : "r"(&to) : "memory");
                        from = std::move(to);
                        asm volatile("" : : "r"(&to) : "memory");
                    } else {
                        V to = src;
                        asm volatile("" : : "r"(&to) : "memory");
                    }
                }
            });
        };
        auto copy_case = [&](size_t k, bool move) {
            if (own) ns = copies(std::type_identity<inplace_vector<int, 16>>(), k, move);
            if (st) ns = copies(std::type_identity<std::vector<int>>(), k, move);
        };
        if (is("inplace_copy1_int")) copy_case(1, false);
        else if (is("inplace_copy8_int")) copy_case(8, false);
        else if (is("inplace_copy16_int")) copy_case(16, false);
        else if (is("inplace_move1_int")) copy_case(1, true);
        else if (is("inplace_move8_int")) copy_case(8, true);
        else if (is("inplace_move16_int")) copy_case(16, true);
        else if (is("inplace_construct_int")) {
            // the default constructor: a vector made and seen, per vector
            auto made = [&]<class V>(std::type_identity<V>) {
                const size_t rounds = 4096;
                return measure(rounds, [&] {
                    for (size_t r = 0; r < rounds; ++r) {
                        V v;
                        asm volatile("" : : "r"(&v) : "memory");
                    }
                });
            };
            if (own) ns = made(std::type_identity<inplace_vector<int, 16>>());
            if (st) ns = made(std::type_identity<std::vector<int>>());
        } else if (is("inplace_push_int")) kind(std::type_identity<int>(), 16, push);
        else if (is("inplace_emplace_int")) kind(std::type_identity<int>(), 16, emplace);
        else if (is("inplace_pop_int")) kind(std::type_identity<int>(), 16, pop);
        else if (is("inplace_pop_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, pop);
        else if (is("inplace_clear_int")) kind(std::type_identity<int>(), 16, clear);
        else if (is("inplace_clear_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, clear);
        else if (is("inplace_erase_int")) kind(std::type_identity<int>(), 16, erase_range);
        else if (is("inplace_erase_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, erase_range);
        else if (is("inplace_resize_int")) kind(std::type_identity<int>(), 16, resize);
        else if (is("inplace_resize_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, resize);
        else if (is("inplace_pop_seven")) kind(std::type_identity<Seven>(), 16, pop);
        else if (is("inplace_clear_seven")) kind(std::type_identity<Seven>(), 16, clear);
        else if (is("inplace_pop_word")) kind(std::type_identity<Word>(), 16, pop);
        else if (is("inplace_clear_word")) kind(std::type_identity<Word>(), 16, clear);
        else if (is("inplace_erase_word")) kind(std::type_identity<Word>(), 16, erase_range);
        else if (is("inplace_resize_word")) kind(std::type_identity<Word>(), 16, resize);
        else if (is("inplace_pop_mover4")) kind(std::type_identity<Mover<int>>(), 16, pop);
        else if (is("inplace_clear_mover4")) kind(std::type_identity<Mover<int>>(), 16, clear);
        else if (is("inplace_pop_mover8")) kind(std::type_identity<Mover<long long>>(), 16, pop);
        else if (is("inplace_clear_mover8")) kind(std::type_identity<Mover<long long>>(), 16, clear);
        else if (is("inplace_erase_mover8")) kind(std::type_identity<Mover<long long>>(), 16, erase_range);
        else if (is("inplace_resize_mover8")) kind(std::type_identity<Mover<long long>>(), 16, resize);
        else if (is("inplace_emplace_picky4")) kind(std::type_identity<Picky<int>>(), 16, emplace);
        else if (is("inplace_emplace_picky8")) kind(std::type_identity<Picky<long long>>(), 16, emplace);
        else if (is("inplace_insert_count_int")) kind(std::type_identity<int>(), 1, insert_count);
        else if (is("inplace_insert_count_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 1, insert_count);
        else if (is("inplace_emplace_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, emplace);
        else if (is("inplace_emplace_item")) kind(std::type_identity<Item>(), 16, emplace);
        else if (is("inplace_unchecked_emplace_tracked")) kind(std::type_identity<tracked_ptr<int>>(), 16, emplace_unchecked);
        else if (is("inplace_unchecked_emplace_item")) kind(std::type_identity<Item>(), 16, emplace_unchecked);
        else if (is("inplace_assign_list_int") || is("inplace_assign_vector_int")) {
            // a sized range of 8 and one of 4 in turn: what is held assigned over, the rest made or destroyed
            const std::list<int> l8(in, in + 8), l4(in, in + 4);
            const std::vector<int> v8(in, in + 8), v4(in, in + 4);
            auto assign = [&](auto& v, const auto& r) {
                if constexpr (requires { v.assign_range(r); }) v.assign_range(r);
                else v.assign(r.begin(), r.end());
            };
            auto work = [&](auto& v) {
                if (is("inplace_assign_list_int")) { assign(v, l8); asm volatile("" : : "r"(&v) : "memory"); assign(v, l4); }
                else { assign(v, v8); asm volatile("" : : "r"(&v) : "memory"); assign(v, v4); }
            };
            kind(std::type_identity<int>(), 2, work);
        } else if (is("inplace_erase_value_int") || is("inplace_erase_alias_int")) {
            // 16 values over 0..3, those equal to 2 (a value apart, or the element v[2]) removed
            const bool alias = is("inplace_erase_alias_int");
            const int two = 2;
            auto work = [&](auto& v) {
                fill(v, 16);
                asm volatile("" : : "r"(&v) : "memory");
                const int& x = alias ? v[2] : two;
                if constexpr (requires { std::erase(v, x); }) isink = isink + long(std::erase(v, x));
                else isink = isink + long(erase(v, x));
                v.clear();
            };
            kind(std::type_identity<int>(), 1, work);
        } else {
            return false;
        }
        return true;
    }

    bool run(const char* variant, const char* name) {
        const bool own = !std::strcmp(variant, "sgcl");
        const bool st = !std::strcmp(variant, "std");
        const bool loop = !std::strcmp(variant, "loop");
        auto is = [&](const char* c) { return !std::strcmp(name, c); };
        double ns = -1;
        if (is("f16_to_f32") || is("f32_to_f16") || is("bf16_to_f32") || is("f32_to_bf16")) {
            const auto f = floats();
            vector<float> fl(f.begin(), f.end());
            vector<float16> h(N);
            vector<bfloat16> b(N);
            convert(fl, h);
            convert(fl, b);
            vector<float> out(N);
            if (is("f16_to_f32")) {
                if (own) ns = measure(N, [&] { convert(h, out); sink = out[N - 1]; });
                if (loop) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = h[i]; sink = out[N - 1]; });
#if defined(__aarch64__)
                if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = float(std::bit_cast<_Float16>(h[i].bits())); sink = out[N - 1]; });
#endif
            } else if (is("f32_to_f16")) {
                if (own) ns = measure(N, [&] { convert(fl, h); sink = h[N - 1]; });
                if (loop) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) h[i] = float16(fl[i]); sink = h[N - 1]; });
#if defined(__aarch64__)
                if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) h[i] = float16::from_bits(std::bit_cast<uint16_t>(_Float16(fl[i]))); sink = h[N - 1]; });
#endif
            } else if (is("bf16_to_f32")) {
                if (own) ns = measure(N, [&] { convert(b, out); sink = out[N - 1]; });
                if (loop) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = b[i]; sink = out[N - 1]; });
                if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = float(std::bit_cast<__bf16>(b[i].bits())); sink = out[N - 1]; });
            } else {
                if (own) ns = measure(N, [&] { convert(fl, b); sink = b[N - 1]; });
                if (loop) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) b[i] = bfloat16(fl[i]); sink = b[N - 1]; });
                if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) b[i] = bfloat16::from_bits(std::bit_cast<uint16_t>(__bf16(fl[i]))); sink = b[N - 1]; });
            }
        } else if (is("inplace_push_pop16") || is("inplace_push_pop256")) {
            const bool small = is("inplace_push_pop16");
            const size_t rounds = small ? 4096 : 256;
            std::vector<int> src(256);
            for (size_t i = 0; i < src.size(); ++i) src[i] = int(i * 2654435761u >> 20);
            const int* in = src.data();
            asm volatile("" : : "r"(in) : "memory");   // the values opaque: no closed form of the sums
            auto body = [&]<size_t Cap>(std::integral_constant<size_t, Cap>) {
                if (own) ns = measure(rounds * Cap, [&] {
                    inplace_vector<int, Cap> v;
                    long long s = 0;
                    for (size_t r = 0; r < rounds; ++r) {
                        for (size_t i = 0; i < Cap; ++i) v.push_back(in[i]);
                        asm volatile("" : : "r"(&v) : "memory");   // the object seen, its elements and its count, every round
                        while (!v.empty()) { s += v.back(); v.pop_back(); }
                    }
                    isink = s;
                });
                if (loop) ns = measure(rounds * Cap, [&] {
                    // the array and its count in one object, seen as the
                    // others are (a count in a register alone would let the
                    // loops be vectorized, which no container's can)
                    struct {
                        std::array<int, Cap> a;
                        size_t n = 0;
                    } b;
                    long long s = 0;
                    for (size_t r = 0; r < rounds; ++r) {
                        for (size_t i = 0; i < Cap; ++i) b.a[b.n++] = in[i];
                        asm volatile("" : : "r"(&b) : "memory");
                        while (b.n) { s += b.a[--b.n]; }
                    }
                    isink = s;
                });
                if (st) ns = measure(rounds * Cap, [&] {
                    vector<int> v;
                    v.reserve(Cap);
                    long long s = 0;
                    for (size_t r = 0; r < rounds; ++r) {
                        for (size_t i = 0; i < Cap; ++i) v.push_back(in[i]);
                        asm volatile("" : : "r"(&v), "r"(v.data()) : "memory");   // the object and its elements seen
                        while (!v.empty()) { s += v.back(); v.pop_back(); }
                    }
                    isink = s;
                });
            };
            if (small) body(std::integral_constant<size_t, 16>()); else body(std::integral_constant<size_t, 256>());
        } else if (is("inplace_tracked16")) {
            tracked_ptr<int> p = make_tracked<int>(7);
            const size_t rounds = 4096;
            if (own) ns = measure(rounds * 16, [&] {
                inplace_vector<tracked_ptr<int>, 16> v;
                for (size_t r = 0; r < rounds; ++r) {
                    for (size_t i = 0; i < 16; ++i) v.push_back(p);
                    while (!v.empty()) v.pop_back();
                }
            });
            if (st) ns = measure(rounds * 16, [&] {
                vector<tracked_ptr<int>> v;
                v.reserve(16);
                for (size_t r = 0; r < rounds; ++r) {
                    for (size_t i = 0; i < 16; ++i) v.push_back(p);
                    while (!v.empty()) v.pop_back();
                }
            });
        } else if (is("mdspan_sum_right") || is("mdspan_sum_left") || is("mdspan_sum_stride") || is("mdslice_sum")) {
            vector<double> data(Side * Side * 2);
            for (size_t i = 0; i < data.size(); ++i) data[i] = double(i % 7);
            double* p = data.data();
            const bool left = is("mdspan_sum_left");
            const bool stride = is("mdspan_sum_stride");
            const size_t row = stride ? 2 * Side : Side;   // padded rows for the strided case
            if (is("mdslice_sum")) {
                mdslice<double> m(data.as_slice(0, Side * Side), {Side, Side});
                if (own) ns = measure(Side * Side, [&] {
                    double s = 0;
                    for (size_t i = 0; i < Side; ++i) for (size_t j = 0; j < Side; ++j) s += m(i, j);
                    sink = s;
                });
            } else if (left) {
                mdspan<double, dims<2>, layout_left> m(p, Side, Side);
                if (own) ns = measure(Side * Side, [&] { double s = 0; for (size_t j = 0; j < Side; ++j) for (size_t i = 0; i < Side; ++i) s += m[std::array{i, j}]; sink = s; });
#if defined(__cpp_lib_mdspan)
                std::mdspan<double, std::dextents<size_t, 2>, std::layout_left> sm(p, Side, Side);
                if (st) ns = measure(Side * Side, [&] { double s = 0; for (size_t j = 0; j < Side; ++j) for (size_t i = 0; i < Side; ++i) s += sm[std::array{i, j}]; sink = s; });
#endif
                if (loop) ns = measure(Side * Side, [&] { double s = 0; for (size_t j = 0; j < Side; ++j) for (size_t i = 0; i < Side; ++i) s += p[i + j * Side]; sink = s; });
            } else {
                using M = layout_stride::mapping<dims<2>>;
                mdspan<double, dims<2>, layout_stride> m(p, M(dims<2>(Side, Side), std::array<size_t, 2>{row, 1}));
                if (own) ns = measure(Side * Side, [&] { double s = 0; for (size_t i = 0; i < Side; ++i) for (size_t j = 0; j < Side; ++j) s += m[std::array{i, j}]; sink = s; });
#if defined(__cpp_lib_mdspan)
                using SM = std::layout_stride::mapping<std::dextents<size_t, 2>>;
                std::mdspan<double, std::dextents<size_t, 2>, std::layout_stride> sm(p, SM(std::dextents<size_t, 2>(Side, Side), std::array<size_t, 2>{row, 1}));
                if (st) ns = measure(Side * Side, [&] { double s = 0; for (size_t i = 0; i < Side; ++i) for (size_t j = 0; j < Side; ++j) s += sm[std::array{i, j}]; sink = s; });
#endif
                if (loop) ns = measure(Side * Side, [&] { double s = 0; for (size_t i = 0; i < Side; ++i) for (size_t j = 0; j < Side; ++j) s += p[i * row + j]; sink = s; });
            }
        } else if (is("add_sat_u8")) {
            std::vector<uint8_t> a(N), b(N), out(N);
            for (size_t i = 0; i < N; ++i) { a[i] = uint8_t(i * 7); b[i] = uint8_t(i * 13); }
            if (own) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = saturating_add(a[i], b[i]); isink = out[N - 1]; });
#if defined(__cpp_lib_saturation_arithmetic)
#if __cpp_lib_saturation_arithmetic >= 202603L
            if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = std::saturating_add(a[i], b[i]); isink = out[N - 1]; });
#else
            if (st) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = std::add_sat(a[i], b[i]); isink = out[N - 1]; });
#endif
#endif
            if (loop) ns = measure(N, [&] { for (size_t i = 0; i < N; ++i) out[i] = uint8_t(std::min(255, a[i] + b[i])); isink = out[N - 1]; });
        } else if (is("stacktrace_capture")) {
            if (own) ns = measure(1, [&] { isink = isink + long(deep(28).size()); });
        } else if (is("stacktrace_symbolize_cold") || is("stacktrace_symbolize_warm")) {
            const stacktrace t = deep(8);
            auto all = [&] {
                long long s = 0;
                for (const auto e : t) s += long(e.description().size()) + e.source_line();
                isink = s;
            };
            if (is("stacktrace_symbolize_cold")) {
                // the first reading of the images: one run, its time
                if (own) {
                    auto t0 = bench::Clock::now();
                    all();
                    ns = bench::seconds_since(t0) * 1e9;
                }
            } else if (own) {
                ns = measure(1, all);
            }
        } else if (inplace_case(name, own, st, ns)) {
        } else {
            return false;
        }
        if (ns < 0) {
            std::fprintf(stderr, "numeric: no %s variant of %s\n", variant, name);
            return true;
        }
        std::printf("case=%s variant=%s ns/op=%.3f\n", name, variant, ns);
        return true;
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || !bench::has_variant(argv[1], {"sgcl", "std", "loop"})) {
        std::fprintf(stderr, "usage: numeric <sgcl|std|loop> <case>\n");
        return 2;
    }
    if (!run(argv[1], argv[2])) {
        std::fprintf(stderr, "numeric: no case %s\n", argv[2]);
        return 2;
    }
    return 0;
}
