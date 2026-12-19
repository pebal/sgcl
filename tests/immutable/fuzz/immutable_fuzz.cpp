//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The immutable containers driven by a sequence of operations read from the
// input, against std models: every operation makes a new version, which
// must hold what the model says; the versions kept on the way (up to eight,
// each with a copy of its model) must hold exactly what they held when
// they were made, after every later operation: one of them compared whole
// after each operation, all of them at the end. The builders (thaw,
// changes in place, freeze) go through the same model, and the version
// thawed must not change under them.
//
//   vector<int>                    push_back, pop_back, set, at, iteration
//   map<int, int>, set<int>        insert, set, erase, find, try_get, the builder;
//                                  also with a hash of seven values, so that
//                                  keys meet in one entry and in chains
//   list<int>                      push_front, pop_front, reverse; filter, update_if
//   vector<int> as an RRB tree     take, drop, concat (with itself, with a kept
//                                  version), insert and erase (one, a range),
//                                  push_front, filter, update_if, set, pop_back;
//                                  after each, diff of the two versions held to
//                                  the models, and merge3's identities
//   map<int, int>, set<int> pairs  two containers changed apart (one made from
//                                  the other now and then, so they share
//                                  subtries): merge, merge_with, intersect,
//                                  subtract, filter, update_if, diff and merge3
//                                  against std models; also with the hash of seven
//
// The input: the first byte picks the container, the rest is operations of
// three bytes (what, a key or position, a value).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/immutable/fuzz/immutable_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/core/vector.h>
#include <sgcl/immutable/immutable.h>
#include <sgcl/core/string.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    struct Op {
        uint8_t what, key, value;
    };

    // A hash of seven values: most keys share an entry, and those whose
    // hashes agree to the last bit hang in a chain
    struct Weak {
        size_t operator()(int k) const noexcept {
            return size_t(k % 7);
        }
    };

    // Up to eight versions kept with their models; the oldest replaced. In
    // an sgcl::vector: a version holds tracked words, which a std
    // container's memory would hide from the collector (Rule 1); the models
    // beside them are unmanaged data inside a managed element
    template<class V, class M>
    struct Kept {
        sgcl::vector<std::pair<V, M>> all;
        size_t next = 0;
        size_t turn = 0;

        // the model's copy is the harness's memory, not the library's: kept
        // out of the memory mode's count (tests/fuzz/memory.h); the version's
        // handle costs nothing to copy
        void keep(const V& v, const M& m) {
            sgcl_fuzz::unmetered off;
            if (all.size() < 8) {
                all.emplace_back(v, m);
            } else {
                all[next++ % 8] = {v, m};
            }
        }

        template<class Same>
        void one(Same same) {
            if (!all.empty()) {
                auto& [v, m] = all[turn++ % all.size()];
                same(v, m);
            }
        }

        template<class Same>
        void every(Same same) {
            for (auto& [v, m] : all) {
                same(v, m);
            }
        }
    };

    // --- vector ---------------------------------------------------------------------

    void same_vector(const immutable::vector<int>& v, const std::vector<int>& m) {
        check(v.size() == m.size() && v.empty() == m.empty());
        size_t i = 0;
        for (int x : v) {
            check(x == m[i++]);
        }
        check(i == m.size());
        if (!m.empty()) {
            check(v.front() == m.front() && v.back() == m.back());
            check(v[m.size() / 2] == m[m.size() / 2] && v.at(m.size() - 1) == m.back());
        }
    }

    void run_vector(const Op* ops, size_t n) {
        immutable::vector<int> v;
        std::vector<int> m;
        Kept<immutable::vector<int>, std::vector<int>> kept;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            switch (ops[i].what % 7) {
            case 0:
            case 1:
            case 2: {   // push_back, many at once now and then (the trie grows a level)
                const int times = ops[i].what % 7 == 2 ? int(ops[i].key) * 4 + 1 : 1;
                for (int t = 0; t < times; ++t) {
                    v = v.push_back(x + t);
                    m.push_back(x + t);
                }
                break;
            }
            case 3:
                if (!m.empty()) {
                    const int times = std::min<int>(int(ops[i].key % 40) + 1, int(m.size()));
                    for (int t = 0; t < times; ++t) {
                        v = v.pop_back();
                        m.pop_back();
                    }
                }
                break;
            case 4:
                if (!m.empty()) {
                    const size_t at = (size_t(ops[i].key) * 131 + ops[i].value) % m.size();
                    v = v.set(at, x);
                    m[at] = x;
                }
                break;
            case 5:
                kept.keep(v, m);
                break;
            default:
                same_vector(v, m);
                break;
            }
            check(v.size() == m.size());
            kept.one(same_vector);
        }
        same_vector(v, m);
        kept.every(same_vector);
    }

    // --- map and set -----------------------------------------------------------------

    template<class C>
    constexpr bool is_map = requires { typename C::mapped_type; };

    template<class C>
    void same_assoc(const C& c, const std::map<int, int>& m) {
        check(c.size() == m.size() && c.empty() == m.empty());
        std::vector<std::pair<int, int>> got;
        for (const auto& e : c) {
            if constexpr (is_map<C>) {
                got.emplace_back(e.first, e.second);
            } else {
                got.emplace_back(e, 0);
            }
        }
        std::sort(got.begin(), got.end());
        check(got.size() == m.size() && std::equal(got.begin(), got.end(), m.begin(), [](const auto& a, const auto& b) {
            return a.first == b.first && a.second == b.second;
        }));
    }

    template<class C>
    void run_assoc(const Op* ops, size_t n) {
        C c;
        std::map<int, int> m;
        Kept<C, std::map<int, int>> kept;
        for (size_t i = 0; i < n; ++i) {
            const int k = ops[i].key % 64;
            const int x = is_map<C> ? ops[i].value : 0;
            switch (ops[i].what % 8) {
            case 0:
            case 1:     // insert: keeps what it finds
                if constexpr (is_map<C>) {
                    c = c.insert(k, x);
                } else {
                    c = c.insert(k);
                }
                m.emplace(k, x);
                break;
            case 2:     // set (a set: insert again)
                if constexpr (is_map<C>) {
                    c = c.set(k, x);
                    m[k] = x;
                } else {
                    c = c.insert(k);
                    m.emplace(k, 0);
                }
                break;
            case 3:
                c = c.erase(k);
                m.erase(k);
                break;
            case 4: {   // find, contains, count, try_get
                const bool here = m.count(k) != 0;
                auto it = c.find(k);
                check((it != c.end()) == here && c.contains(k) == here && c.count(k) == size_t(here));
                if constexpr (is_map<C>) {
                    const int* p = c.try_get(k);
                    check((p != nullptr) == here);
                    if (here) {
                        check(*p == m.at(k) && it->second == m.at(k) && c.at(k) == m.at(k));
                    }
                }
                break;
            }
            case 5: {   // the builder: a few changes in place, then frozen
                auto before = c;
                auto before_model = m;
                auto b = c.thaw();
                const int count = ops[i].value % 16 + 1;
                for (int t = 0; t < count; ++t) {
                    const int kk = (k + t * 5) % 64;
                    if ((t + ops[i].value) % 3 == 2) {
                        check(b.erase(kk) == (m.erase(kk) != 0));
                    } else if constexpr (is_map<C>) {
                        const bool added = b.set(kk, x + t);
                        check(added == (m.count(kk) == 0));
                        m[kk] = x + t;
                    } else {
                        check(b.insert(kk) == m.emplace(kk, 0).second);
                    }
                    check(b.size() == m.size() && b.contains(kk) == (m.count(kk) != 0));
                }
                c = b.freeze();
                same_assoc(before, before_model);   // the version thawed is unchanged
                break;
            }
            case 6:
                kept.keep(c, m);
                break;
            default:
                same_assoc(c, m);
                break;
            }
            check(c.size() == m.size());
            kept.one(same_assoc<C>);
        }
        same_assoc(c, m);
        kept.every(same_assoc<C>);
    }

    // --- list ------------------------------------------------------------------------

    void same_list(const immutable::list<int>& l, const std::deque<int>& m) {
        check(l.size() == m.size() && l.empty() == m.empty());
        size_t i = 0;
        for (int x : l) {
            check(x == m[i++]);
        }
        check(i == m.size());
        if (!m.empty()) {
            check(l.front() == m.front());
        }
    }

    void run_list(const Op* ops, size_t n) {
        immutable::list<int> l;
        std::deque<int> m;
        Kept<immutable::list<int>, std::deque<int>> kept;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            switch (ops[i].what % 6) {
            case 0:
            case 1:
                l = l.push_front(x);
                m.push_front(x);
                break;
            case 2:
                if (!m.empty()) {
                    l = l.pop_front();
                    m.pop_front();
                }
                break;
            case 3:
                l = l.reverse();
                std::reverse(m.begin(), m.end());
                break;
            case 4:
                kept.keep(l, m);
                break;
            default:
                same_list(l, m);
                break;
            }
            check(l.size() == m.size());
            kept.one(same_list);
        }
        same_list(l, m);
        kept.every(same_list);
    }

    // --- vector as an RRB tree -------------------------------------------------------

    // diff(old, now) held to the two models: the counts add up, every
    // element reported is where the callback says it is
    void diff_vector(const immutable::vector<int>& old, const std::vector<int>& mo, const immutable::vector<int>& now, const std::vector<int>& mn) {
        ptrdiff_t added = 0, removed = 0;
        size_t last_new = 0;
        bool first = true;
        immutable::diff(old, now,
            [&](size_t i, int x) { check(i < mn.size() && mn[i] == x); ++added; check(first || i >= last_new); last_new = i; first = false; },
            [&](size_t i, int x) { check(i < mo.size() && mo[i] == x); ++removed; },
            [&](size_t i, int was, int x) { check(i < mn.size() && mn[i] == x && was != x); check(first || i >= last_new); last_new = i; first = false; });
        check(ptrdiff_t(mo.size()) + added - removed == ptrdiff_t(mn.size()));
    }

    void run_rrb(const Op* ops, size_t n) {
        immutable::vector<int> v;
        std::vector<int> m;
        Kept<immutable::vector<int>, std::vector<int>> kept;
        auto no_conflict = [](const auto&, const auto&, const auto&) -> immutable::vector<int> {
            __builtin_trap();
        };
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            const size_t at = m.empty() ? 0 : (size_t(ops[i].key) * 257 + ops[i].value) % (m.size() + 1);
            auto before = v;
            auto before_model = m;
            switch (ops[i].what % 13) {
            case 0:
            case 1: {   // push_back, many at once now and then
                const int times = ops[i].what % 13 == 1 ? int(ops[i].key) * 3 + 1 : 1;
                for (int t = 0; t < times; ++t) {
                    v = v.push_back(x + t);
                    m.push_back(x + t);
                }
                break;
            }
            case 2:
                v = v.take(at);
                m.resize(std::min(at, m.size()));
                break;
            case 3:
                v = v.drop(at);
                m.erase(m.begin(), m.begin() + std::ptrdiff_t(std::min(at, m.size())));
                break;
            case 4:     // with itself, or with a kept version
                if (ops[i].value & 1 || kept.all.empty()) {
                    v = v.concat(v);
                    auto copy = m;
                    m.insert(m.end(), copy.begin(), copy.end());
                } else {
                    auto& [w, mw] = kept.all[ops[i].value % kept.all.size()];
                    v = v.concat(w);
                    m.insert(m.end(), mw.begin(), mw.end());
                }
                break;
            case 5:
                v = v.insert(at, x);
                m.insert(m.begin() + std::ptrdiff_t(at), x);
                break;
            case 6:
                if (!m.empty()) {
                    const size_t p = at % m.size();
                    if (ops[i].value & 1) {
                        v = v.erase(p);
                        m.erase(m.begin() + std::ptrdiff_t(p));
                    } else {
                        const size_t q = std::min(m.size(), p + ops[i].value % 70);
                        v = v.erase(p, q);
                        m.erase(m.begin() + std::ptrdiff_t(p), m.begin() + std::ptrdiff_t(q));
                    }
                }
                break;
            case 7:
                v = v.push_front(x);
                m.insert(m.begin(), x);
                break;
            case 8: {   // filter
                const int d = ops[i].key % 5 + 2;
                v = v.filter([d](int e) { return e % d != 0; });
                std::erase_if(m, [d](int e) { return e % d == 0; });
                break;
            }
            case 9: {   // update_if
                const int d = ops[i].key % 7 + 2;
                v = v.update_if([d](int e) { return e % d == 1; }, [](int e) { return e + 1; });
                for (auto& e : m) {
                    if (e % d == 1) {
                        e += 1;
                    }
                }
                break;
            }
            case 10:
                if (!m.empty()) {
                    const size_t p = at % m.size();
                    v = v.set(p, -x);
                    m[p] = -x;
                    for (int t = ops[i].value % 40; t > 0 && !m.empty(); --t) {
                        v = v.pop_back();
                        m.pop_back();
                    }
                }
                break;
            case 11:
                kept.keep(v, m);
                break;
            default:
                same_vector(v, m);
                break;
            }
            if (m.size() > 20000) {
                v = v.take(5000);
                m.resize(5000);
            }
            check(v.size() == m.size());
            diff_vector(before, before_model, v, m);
            if (ops[i].what & 16) {   // merge3's identities: one side as the base, both sides the same
                same_vector(immutable::merge3(before, v, before, no_conflict), m);
                same_vector(immutable::merge3(before, before, v, no_conflict), m);
                same_vector(immutable::merge3(before, v, v, no_conflict), m);
            }
            kept.one(same_vector);
        }
        same_vector(v, m);
        kept.every(same_vector);
    }

    // --- map and set algebra -----------------------------------------------------------

    using Model = std::map<int, int>;

    // Two containers and their models, changed apart; the operations of
    // two checked against what the models say
    template<class C>
    void run_algebra(const Op* ops, size_t n) {
        C a, b, base;
        Model ma, mb, mbase;
        auto put = [](C& c, Model& m, int k, int x) {
            if constexpr (is_map<C>) {
                c = c.set(k, x);
                m[k] = x;
            } else {
                c = c.insert(k);
                m.emplace(k, 0);
            }
        };
        for (size_t i = 0; i < n; ++i) {
            const int k = ops[i].key % 96;
            const int x = is_map<C> ? ops[i].value % 8 : 0;
            C& c = ops[i].what & 32 ? b : a;
            Model& m = ops[i].what & 32 ? mb : ma;
            switch (ops[i].what % 12) {
            case 0:
            case 1:
            case 2:
                put(c, m, k, x);
                break;
            case 3:
                c = c.erase(k);
                m.erase(k);
                break;
            case 4:     // one made from the other: they share subtries
                if (ops[i].what & 32) {
                    b = a;
                    mb = ma;
                } else {
                    base = a;
                    mbase = ma;
                }
                break;
            case 5: {   // filter
                const int d = ops[i].value % 5 + 2;
                c = c.filter([d](const auto& e) {
                    if constexpr (is_map<C>) {
                        return e.first % d != 0;
                    } else {
                        return e % d != 0;
                    }
                });
                std::erase_if(m, [d](const auto& e) { return e.first % d == 0; });
                break;
            }
            case 6:     // update_if (a map)
                if constexpr (is_map<C>) {
                    const int d = ops[i].value % 3 + 2;
                    c = c.update_if([d](const auto& e) { return e.first % d == 0; }, [](int v) { return v + 1; });
                    for (auto& [kk, v] : m) {
                        if (kk % d == 0) {
                            v += 1;
                        }
                    }
                }
                break;
            case 7: {   // merge: a's values kept
                Model want = ma;
                want.insert(mb.begin(), mb.end());
                same_assoc(a.merge(b), want);
                if constexpr (is_map<C>) {
                    Model sum = mb;
                    for (auto& [kk, v] : ma) {
                        auto it = sum.find(kk);
                        sum[kk] = it == sum.end() ? v : v * 10 + it->second;
                    }
                    same_assoc(a.merge_with(b, [](int mine, int theirs) { return mine * 10 + theirs; }), sum);
                }
                break;
            }
            case 8: {   // intersect and subtract
                Model both, only;
                for (auto& e : ma) {
                    (mb.count(e.first) ? both : only).insert(e);
                }
                same_assoc(a.intersect(b), both);
                same_assoc(a.subtract(b), only);
                break;
            }
            case 9: {   // diff
                Model added, removed, changed;
                auto key_of = [](const auto& e) {
                    if constexpr (is_map<C>) {
                        return e.first;
                    } else {
                        return e;
                    }
                };
                if constexpr (is_map<C>) {
                    immutable::diff(a, b,
                        [&](const auto& e) { check(added.emplace(key_of(e), e.second).second); },
                        [&](const auto& e) { check(removed.emplace(key_of(e), e.second).second); },
                        [&](const auto& was, const auto& now) { check(was.first == now.first && was.second != now.second); check(changed.emplace(now.first, now.second).second); });
                } else {
                    immutable::diff(a, b,
                        [&](int e) { check(added.emplace(e, 0).second); },
                        [&](int e) { check(removed.emplace(e, 0).second); });
                }
                for (auto& [kk, v] : mb) {
                    auto it = ma.find(kk);
                    if (it == ma.end()) {
                        check(added.count(kk) && added[kk] == v);
                    } else if (it->second != v) {
                        check(changed.count(kk) && changed[kk] == v);
                    } else {
                        check(!changed.count(kk));
                    }
                }
                for (auto& [kk, v] : ma) {
                    check(mb.count(kk) ? !removed.count(kk) : removed.count(kk) == 1);
                }
                check(added.size() + removed.size() + changed.size() <= ma.size() + mb.size());
                break;
            }
            case 10: {  // merge3: a ours, b theirs, `base` the base
                Model want = ma;
                std::set<int> keys;
                for (auto& e : mbase) {
                    keys.insert(e.first);
                }
                for (auto& e : mb) {
                    keys.insert(e.first);
                }
                auto value = [](const Model& mm, int kk) -> const int* {
                    auto it = mm.find(kk);
                    return it == mm.end() ? nullptr : &it->second;
                };
                auto same = [](const int* p, const int* q) { return p == q || (p && q && *p == *q); };
                for (int kk : keys) {
                    const int* was = value(mbase, kk);
                    const int* their = value(mb, kk);
                    const int* mine = value(ma, kk);
                    if (same(was, their)) {
                        continue;
                    }
                    if (same(mine, was)) {
                        if (their) {
                            want[kk] = *their;
                        } else {
                            want.erase(kk);
                        }
                    } else if (!same(mine, their)) {
                        if constexpr (is_map<C>) {   // the resolver: ours when present, else theirs, else absent
                            if (mine) {
                                want[kk] = *mine;
                            } else if (their) {
                                want[kk] = *their;
                            } else {
                                want.erase(kk);
                            }
                        }
                    }
                }
                if constexpr (is_map<C>) {
                    same_assoc(immutable::merge3(base, a, b, [](int, const int*, const int* mine, const int* their) {
                        return mine ? optional<int>(*mine) : their ? optional<int>(*their) : optional<int>();
                    }), want);
                } else {
                    same_assoc(immutable::merge3(base, a, b), want);
                }
                break;
            }
            default:
                same_assoc(a, ma);
                same_assoc(b, mb);
                break;
            }
            check(a.size() == ma.size() && b.size() == mb.size());
        }
        same_assoc(a, ma);
        same_assoc(b, mb);
        same_assoc(base, mbase);
    }

    // --- list filter and update_if -------------------------------------------------

    void run_list_derived(const Op* ops, size_t n) {
        immutable::list<int> l;
        std::deque<int> m;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            switch (ops[i].what % 4) {
            case 0:
            case 1:
                l = l.push_front(x);
                m.push_front(x);
                break;
            case 2: {
                const int d = ops[i].key % 5 + 2;
                auto before = l;
                l = l.filter([d](int e) { return e % d != 0; });
                std::erase_if(m, [d](int e) { return e % d == 0; });
                break;
            }
            default: {
                const int d = ops[i].key % 5 + 2;
                l = l.update_if([d](int e) { return e % d == 0; }, [](int e) { return e + 1; });
                for (auto& e : m) {
                    if (e % d == 0) {
                        e += 1;
                    }
                }
                break;
            }
            }
            same_list(l, m);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    static_assert(sizeof(Op) == 3);
    const Op* ops = reinterpret_cast<const Op*>(data + 1);
    const size_t n = (size - 1) / 3;
    switch (data[0] % 12) {
    case 0: run_vector(ops, n); break;
    case 1: run_assoc<immutable::map<int, int>>(ops, n); break;
    case 2: run_assoc<immutable::set<int>>(ops, n); break;
    case 3: run_assoc<immutable::map<int, int, Weak>>(ops, n); break;
    case 4: run_assoc<immutable::set<int, Weak>>(ops, n); break;
    case 5: run_list(ops, n); break;
    case 6: run_rrb(ops, n); break;
    case 7: run_algebra<immutable::map<int, int>>(ops, n); break;
    case 8: run_algebra<immutable::set<int>>(ops, n); break;
    case 9: run_algebra<immutable::map<int, int, Weak>>(ops, n); break;
    case 10: run_algebra<immutable::set<int, Weak>>(ops, n); break;
    default: run_list_derived(ops, n); break;
    }
    return 0;
}
