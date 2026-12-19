//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The structural difference of two versions of an immutable container and
// the three-way merge of two versions made from one: diff walks the two
// together and skips every subtree they share (one node address is one
// subtree), so its cost is that of the parts that differ, not of the
// size; merge3 takes the changes one side made to the base and puts them
// into the other side, asking a function where both changed one thing
// differently.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/req.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/immutable/map.h>
#include <sgcl/immutable/set.h>
#include <sgcl/immutable/vector.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>

namespace sgcl::inline v1::immutable {
    namespace detail {
        struct DiffAccess {
            //----------------------------------------------------------
            // map and set: the tries walked together (Hamt::diff)

            template<class Key, class T, class Hash, class KeyEqual, class Added, class Removed, class Changed>
            static void diff(const map<Key, T, Hash, KeyEqual>& old, const map<Key, T, Hash, KeyEqual>& now, Added& added, Removed& removed, Changed& changed) {
                auto same = [](const auto& a, const auto& b) { return a.second == b.second; };
                old._trie.diff(now._trie, same, added, removed, changed);
            }

            template<class Key, class Hash, class KeyEqual, class Added, class Removed>
            static void diff(const set<Key, Hash, KeyEqual>& old, const set<Key, Hash, KeyEqual>& now, Added& added, Removed& removed) {
                auto same = [](const auto&, const auto&) { return true; };
                auto changed = [](const auto&, const auto&) {};
                old._trie.diff(now._trie, same, added, removed, changed);
            }

            //----------------------------------------------------------
            // vector: the two sequences of subtrees aligned by identity

            // The subtrees a vector is made of at the top: its tree and its
            // tail (a leaf), held by the links of the vector and of `tail`
            template<class T>
            static std::vector<VectorSub> top(const vector<T>& v, const tracked_ptr<void>& tail) {
                std::vector<VectorSub> out;
                if (v._root) {
                    out.push_back(v._root_sub());
                }
                if (v._tail) {
                    out.push_back(VectorSub{&tail, v._tail_count(), 0, false});
                }
                return out;
            }

            // Every element of a subtree, in order
            template<class T, class F>
            static void each(const VectorSub& t, F& f) {
                using V = vector<T>;
                if (t.height == 0) {
                    auto& leaf = *static_cast<const typename V::Leaf*>(t.node());
                    for (uint32_t i = 0; i < leaf.count; ++i) {
                        f(leaf.values[i]);
                    }
                    return;
                }
                for (size_t k = 0, n = V::_slots(t); k < n; ++k) {
                    each<T>(V::_child(t, k), f);
                }
            }

            // A part of the sequences that differs, its first element at
            // `a` in the old one and `b` in the new one: the subtrees the
            // two have at its ends that are one subtree stripped; inside,
            // the subtrees of the old one that the new one has too, in the
            // same order (one node, at any position), taken as anchors and
            // the gaps between them aligned on their own; a part without an
            // anchor opened a level (the higher subtrees first) until it is
            // leaves, whose elements are compared. `hunk` receives each part
            // left that differs: old [a, a + na) in place of new [b, b + nb).
            template<class T, class Hunk>
            static void align(std::vector<VectorSub> x, std::vector<VectorSub> y, size_t a, size_t b, Hunk& hunk) {
                using V = vector<T>;
                size_t i = 0;
                while (i < x.size() && i < y.size() && x[i].node() == y[i].node()) {
                    a += x[i].size;
                    b += y[i].size;
                    ++i;
                }
                size_t ex = x.size(), ey = y.size();
                while (ex > i && ey > i && x[ex - 1].node() == y[ey - 1].node()) {
                    --ex;
                    --ey;
                }
                x = std::vector<VectorSub>(x.begin() + std::ptrdiff_t(i), x.begin() + std::ptrdiff_t(ex));
                y = std::vector<VectorSub>(y.begin() + std::ptrdiff_t(i), y.begin() + std::ptrdiff_t(ey));
                if (x.empty() && y.empty()) {
                    return;
                }
                if (x.empty() || y.empty()) {
                    hunk(x, y, a, b);
                    return;
                }
                // anchors: the subtrees both have, in an order both keep
                // (greedy: each old one taken at its first place in the new
                // part after the last anchor)
                std::unordered_map<const void*, size_t> at;   // a node of the new part: its first position
                for (size_t k = y.size(); k-- > 0;) {
                    at[y[k].node()] = k;
                }
                std::vector<pair<size_t, size_t>> anchors;
                size_t next = 0;
                for (size_t k = 0; k < x.size(); ++k) {
                    auto it = at.find(x[k].node());
                    if (it != at.end() && it->second >= next) {
                        anchors.emplace_back(k, it->second);
                        next = it->second + 1;
                    }
                }
                if (!anchors.empty()) {
                    size_t px = 0, py = 0;
                    auto gap = [&](size_t to_x, size_t to_y) {
                        std::vector<VectorSub> gx(x.begin() + std::ptrdiff_t(px), x.begin() + std::ptrdiff_t(to_x));
                        std::vector<VectorSub> gy(y.begin() + std::ptrdiff_t(py), y.begin() + std::ptrdiff_t(to_y));
                        size_t na = 0, nb = 0;
                        for (auto& s : gx) {
                            na += s.size;
                        }
                        for (auto& s : gy) {
                            nb += s.size;
                        }
                        if (!gx.empty() || !gy.empty()) {
                            align<T>(std::move(gx), std::move(gy), a, b, hunk);
                        }
                        a += na;
                        b += nb;
                    };
                    for (auto [kx, ky] : anchors) {
                        gap(kx, ky);
                        a += x[kx].size;   // the anchor itself: the same subtree
                        b += y[ky].size;
                        px = kx + 1;
                        py = ky + 1;
                    }
                    gap(x.size(), y.size());
                    return;
                }
                unsigned high = 0;
                for (auto& s : x) {
                    high = std::max(high, s.height);
                }
                for (auto& s : y) {
                    high = std::max(high, s.height);
                }
                if (high == 0) {
                    hunk(x, y, a, b);
                    return;
                }
                auto open = [&](std::vector<VectorSub>& list) {
                    std::vector<VectorSub> out;
                    for (auto& s : list) {
                        if (s.height == high) {
                            for (size_t k = 0, n = V::_slots(s); k < n; ++k) {
                                out.push_back(V::_child(s, k));
                            }
                        } else {
                            out.push_back(s);
                        }
                    }
                    list = std::move(out);
                };
                open(x);
                open(y);
                align<T>(std::move(x), std::move(y), a, b, hunk);
            }

            // The elements of the subtrees of a part, in order
            template<class T>
            static std::vector<const T*> elements(const std::vector<VectorSub>& list) {
                std::vector<const T*> out;   // pointers into the leaves of the two versions, which the caller holds
                auto put = [&](const T& v) { out.push_back(&v); };
                for (auto& s : list) {
                    each<T>(s, put);
                }
                return out;
            }

            // The parts of two vectors that differ, as hunks of positions
            // (old [a, a + na) in place of new [b, b + nb)), each trimmed
            // of the equal elements at its ends; the elements of a hunk
            // given to `inside` (the old and the new ones), when wanted
            template<class T, class Hunk>
            static void hunks(const vector<T>& old, const vector<T>& now, Hunk&& emit) {
                if (old._root == now._root && old._tail == now._tail && old._size == now._size) {
                    return;
                }
                tracked_ptr<void> old_tail = old._tail;
                tracked_ptr<void> now_tail = now._tail;
                auto part = [&](const std::vector<VectorSub>& x, const std::vector<VectorSub>& y, size_t a, size_t b) {
                    auto ex = elements<T>(x);
                    auto ey = elements<T>(y);
                    size_t p = 0;
                    while (p < ex.size() && p < ey.size() && *ex[p] == *ey[p]) {
                        ++p;
                    }
                    size_t s = 0;
                    while (s < ex.size() - p && s < ey.size() - p && *ex[ex.size() - 1 - s] == *ey[ey.size() - 1 - s]) {
                        ++s;
                    }
                    if (p + s == ex.size() && p + s == ey.size()) {
                        return;
                    }
                    emit(a + p, ex.size() - p - s, b + p, ey.size() - p - s, ex.data() + p, ey.data() + p);
                };
                align<T>(top(old, old_tail), top(now, now_tail), 0, 0, part);
            }

            template<class T, class Added, class Removed, class Changed>
            static void diff(const vector<T>& old, const vector<T>& now, Added& added, Removed& removed, Changed& changed) {
                hunks(old, now, [&](size_t a, size_t na, size_t b, size_t nb, const T* const* x, const T* const* y) {
                    size_t common = std::min(na, nb);
                    for (size_t k = 0; k < common; ++k) {
                        if (!(*x[k] == *y[k])) {
                            changed(b + k, *x[k], *y[k]);
                        }
                    }
                    for (size_t k = common; k < na; ++k) {
                        removed(a + k, *x[k]);
                    }
                    for (size_t k = common; k < nb; ++k) {
                        added(b + k, *y[k]);
                    }
                });
            }

            // A hunk of one side against the base: base [from, to) became
            // the side's [side_from, side_to)
            struct Hunk {
                size_t from, to, side_from, side_to;
            };

            template<class T>
            static std::vector<Hunk> hunk_list(const vector<T>& base, const vector<T>& side) {
                std::vector<Hunk> out;
                hunks(base, side, [&](size_t a, size_t na, size_t b, size_t nb, const T* const*, const T* const*) {
                    out.push_back(Hunk{a, a + na, b, b + nb});
                });
                return out;
            }

            // The position in the side of a base position x that none of
            // the side's hunks covers, the first `count` hunks being those
            // before it: x moved by what the last of them added or took away
            SGCL_API static size_t mapped(const std::vector<Hunk>& hunks, size_t count, size_t x) noexcept;

            // The three-way merge as diff3 makes it: the hunks of the two
            // sides against the base taken in the order of the base, a
            // region grown while a hunk of either side overlaps it (or
            // starts where it starts); a region one side changed alone is
            // that side's, one both changed the same is either's, one both
            // changed differently the conflict's answer; the base between
            // the regions, and every part, are subranges: their subtrees
            // shared, the parts joined by concat
            template<class T, class Conflict>
            static vector<T> merge3(const vector<T>& base, const vector<T>& ours, const vector<T>& theirs, Conflict& conflict) {
                auto mine = hunk_list(base, ours);
                auto other = hunk_list(base, theirs);
                if (other.empty()) {
                    return ours;
                }
                if (mine.empty()) {
                    return theirs;
                }
                auto part = [](const vector<T>& v, size_t from, size_t to) { return v.subrange(from, to - from); };
                vector<T> out;
                size_t at = 0;   // the base position the output has reached
                size_t i = 0, j = 0;
                while (i < mine.size() || j < other.size()) {
                    size_t i0 = i, j0 = j;
                    bool first_mine = j == other.size() || (i < mine.size() && mine[i].from <= other[j].from);
                    size_t lo = first_mine ? mine[i].from : other[j].from;
                    size_t hi = lo;
                    for (bool grew = true; grew;) {
                        grew = false;
                        while (i < mine.size() && (mine[i].from < hi || mine[i].from == lo)) {
                            hi = std::max(hi, mine[i++].to);
                            grew = true;
                        }
                        while (j < other.size() && (other[j].from < hi || other[j].from == lo)) {
                            hi = std::max(hi, other[j++].to);
                            grew = true;
                        }
                    }
                    out = out.concat(part(base, at, lo));
                    bool by_mine = i > i0, by_other = j > j0;
                    vector<T> a = by_mine ? part(ours, mapped(mine, i0, lo), mapped(mine, i, hi)) : vector<T>();
                    vector<T> b = by_other ? part(theirs, mapped(other, j0, lo), mapped(other, j, hi)) : vector<T>();
                    if (!by_other) {
                        out = out.concat(a);
                    } else if (!by_mine || a == b) {   // theirs alone, or the two made one change
                        out = out.concat(b);
                    } else {
                        vector<T> resolved = conflict(part(base, lo, hi), a, b);
                        out = out.concat(resolved);
                    }
                    at = hi;
                }
                return out.concat(part(base, at, base.size()));
            }

            //----------------------------------------------------------
            // map and set: theirs' changes to the base put into ours

            template<class Key, class T, class Hash, class KeyEqual, class Conflict>
            static map<Key, T, Hash, KeyEqual> merge3(const map<Key, T, Hash, KeyEqual>& base, const map<Key, T, Hash, KeyEqual>& ours, const map<Key, T, Hash, KeyEqual>& theirs, Conflict& conflict) {
                using M = map<Key, T, Hash, KeyEqual>;
                using V = typename M::value_type;
                if (base._trie.same_root(theirs._trie)) {
                    return ours;
                }
                if (base._trie.same_root(ours._trie)) {
                    return theirs;
                }
                auto b = ours.thaw();
                auto equal = [](const T* x, const T* y) { return x == y || (x && y && *x == *y); };
                // theirs changed key from `was` (in the base) to `now`: taken
                // when ours left it as it was, nothing when ours made the
                // same change, the conflict's answer otherwise
                auto take = [&](const Key& key, const T* was, const T* now) {
                    const T* mine = ours.try_get(key);
                    if (equal(mine, was)) {
                        if (now) {
                            b.set(key, *now);
                        } else {
                            b.erase(key);
                        }
                    } else if (!equal(mine, now)) {
                        optional<T> r = conflict(key, was, mine, now);
                        if (r) {
                            b.set(key, std::move(*r));
                        } else {
                            b.erase(key);
                        }
                    }
                };
                auto added = [&](const V& v) { take(v.first, nullptr, &v.second); };
                auto removed = [&](const V& v) { take(v.first, &v.second, nullptr); };
                auto changed = [&](const V& was, const V& now) { take(was.first, &was.second, &now.second); };
                diff(base, theirs, added, removed, changed);
                return b.freeze();
            }

            template<class Key, class Hash, class KeyEqual>
            static set<Key, Hash, KeyEqual> merge3(const set<Key, Hash, KeyEqual>& base, const set<Key, Hash, KeyEqual>& ours, const set<Key, Hash, KeyEqual>& theirs) {
                if (base._trie.same_root(theirs._trie)) {
                    return ours;
                }
                if (base._trie.same_root(ours._trie)) {
                    return theirs;
                }
                auto b = ours.thaw();
                auto added = [&](const Key& k) { b.insert(k); };
                auto removed = [&](const Key& k) { b.erase(k); };
                diff(base, theirs, added, removed);
                return b.freeze();
            }
        };
    }

    // What changed from `old` to `now`, two versions of one vector: for
    // each element of `now` that is new, on_added(position in now,
    // element); for each of `old` that is gone, on_removed(position in old,
    // element); for each that stands in the place of another,
    // on_changed(position in now, old element, new element). Subtrees the
    // two share (one node) are skipped and their ends aligned, so an
    // insertion or an erasure in the middle reports itself alone and the
    // cost is that of the parts that differ; within a part the elements
    // are compared with ==, the equal ones at its ends stripped, the rest
    // paired by position.
    template<class T, class Added, class Removed, class Changed>
    requires req::equatable<T>
    void diff(const vector<T>& old, const vector<T>& now, Added on_added, Removed on_removed, Changed on_changed) {
        detail::DiffAccess::diff(old, now, on_added, on_removed, on_changed);
    }

    // What changed from `old` to `now`, two versions of one map:
    // on_added(element) for a key now has and old has not,
    // on_removed(element) for one old has and now has not,
    // on_changed(old element, new element) for a key under which the value
    // differs (by ==). Subtries the two share are skipped.
    template<class Key, class T, class Hash, class KeyEqual, class Added, class Removed, class Changed>
    requires req::equatable<T>
    void diff(const map<Key, T, Hash, KeyEqual>& old, const map<Key, T, Hash, KeyEqual>& now, Added on_added, Removed on_removed, Changed on_changed) {
        detail::DiffAccess::diff(old, now, on_added, on_removed, on_changed);
    }

    // What changed from `old` to `now`, two versions of one set:
    // on_added(key), on_removed(key)
    template<class Key, class Hash, class KeyEqual, class Added, class Removed>
    void diff(const set<Key, Hash, KeyEqual>& old, const set<Key, Hash, KeyEqual>& now, Added on_added, Removed on_removed) {
        detail::DiffAccess::diff(old, now, on_added, on_removed);
    }

    // The three-way merge of two versions made from `base`: ours with the
    // changes theirs made to the base. Where both changed one region of
    // the base differently, conflict(base region, ours, theirs), three
    // vectors, gives what stands there; the regions that did not change
    // are shared with the base, the changed ones with their side.
    template<class T, class Conflict>
    requires req::equatable<T>
    vector<T> merge3(const vector<T>& base, const vector<T>& ours, const vector<T>& theirs, Conflict conflict) {
        return detail::DiffAccess::merge3(base, ours, theirs, conflict);
    }

    // The three-way merge of two versions of a map made from `base`: ours
    // with theirs' changes to the base (an added, a removed or a changed
    // key), each taken where ours left the key as the base had it. Where
    // both changed one key differently, conflict(key, base value, ours,
    // theirs), each a pointer, null where the key is absent, gives an
    // optional<T>: the value, or nullopt for the key absent. The cost is
    // theirs' changes: the subtries theirs shares with the base are
    // skipped.
    template<class Key, class T, class Hash, class KeyEqual, class Conflict>
    requires req::equatable<T>
    map<Key, T, Hash, KeyEqual> merge3(const map<Key, T, Hash, KeyEqual>& base, const map<Key, T, Hash, KeyEqual>& ours, const map<Key, T, Hash, KeyEqual>& theirs, Conflict conflict) {
        return detail::DiffAccess::merge3(base, ours, theirs, conflict);
    }

    // The three-way merge of a set: ours with the keys theirs added to
    // the base and without those it removed (a set has no conflict: two
    // sides that add or remove one key agree)
    template<class Key, class Hash, class KeyEqual>
    set<Key, Hash, KeyEqual> merge3(const set<Key, Hash, KeyEqual>& base, const set<Key, Hash, KeyEqual>& ours, const set<Key, Hash, KeyEqual>& theirs) {
        return detail::DiffAccess::merge3(base, ours, theirs);
    }
}
