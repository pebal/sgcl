//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The concurrent structures driven by a sequence of operations read from
// the input, on one thread, against std models: what one thread sees of
// them must be what the sequential structure would show. Concurrency itself
// is the TSan runs' and the stress tests' (tests/concurrent); this holds
// the sequential meaning of every operation, the paths a race is never
// needed to reach (a bucket split, a node folded, an empty queue refilled).
//
//   map<int, int>, sorted_map<int, int>, set<int>, sorted_set<int>
//       insert, try_emplace, erase (by key and by iterator), find, value_or,
//       lower_bound, iteration, clear, reserve, a bulk of keys of their
//       own put in and erased (the buckets in use grown and lowered, an
//       iterator taken before the bulk's doublings stepped to the end
//       after them, retiring nothing through the array it holds, the
//       dead dummies of the buckets given up left in the list, every key
//       of the model looked up past them, empty() and begin() after it,
//       the dead dummies taken out and the list's structure checked)
//       against std::map / std::set
//   queue<int>, stack<int>              push, try_pop, clear   against std::deque
//   priority_queue<int>                 push, try_pop, try_top   against std::multiset
//   copy_on_write<std::vector<int>>     store, update, load, compare_exchange;
//       every snapshot taken must keep what it saw
//   intern<string> (the default hash, and one hash for every value)
//       of (the result kept or dropped), find, a kept result dropped, sweep,
//       clear, a collection   against the results the harness keeps: a
//       value's result is its characters, the kept object while the pool
//       has not forgotten it, and found as itself (DESIGN 689: the lookup
//       locks each entry of the hash once, into the handle it hands out)
//   weak_map<Obj, int>, weak_set<Obj> (package 1392: keyed by the weak
//       pointer alone)   insert, find, count, erase by the object and
//       through an iterator, an object let go of, an erasure and a lookup
//       through the table by the harness's own weak pointer of it (an
//       expired one once a collection found it dead), sweep, clear, a
//       collection   against the objects the harness holds: each held
//       object entered has its entry, with its value, found by the object
//       and by a weak pointer of the harness's, a held object not entered
//       has none; an expired weak pointer finds and erases at most one dead
//       entry; the iteration visits each held object entered, and no other
//       held one; the table's structure checked, every key hashing as it
//       was placed. How many inputs reached the deep paths is counted and
//       checked once a run has 1000 inputs of the weak containers (printed
//       at the process's end): a dead entry found and erased by an expired
//       weak pointer, a sweep that erased a dead entry, an erasure through
//       an iterator
//
// The input: the first byte picks the structure (240 to 247 a weak_map,
// 248 to 255 a weak_set, below 240 the others by the byte modulo 10), the
// rest is operations of three bytes (what, a key, a value).
//
// Built with libFuzzer (tests/fuzz/run.sh tests/concurrent/fuzz/concurrent_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/concurrent/copy_on_write.h>
#include <sgcl/concurrent/intern.h>
#include <sgcl/concurrent/map.h>
#include <sgcl/concurrent/priority_queue.h>
#include <sgcl/concurrent/queue.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/sorted_map.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/concurrent/stack.h>
#include <sgcl/concurrent/weak_map.h>
#include <sgcl/concurrent/weak_set.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <tests/concurrent/split_list_check.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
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

    template<class C>
    constexpr bool is_map = requires { typename C::mapped_type; };

    template<class C>
    void same_assoc(C& c, const std::map<int, int>& m, bool sorted) {
        check(c.size() == m.size() && c.empty() == m.empty());
        std::vector<std::pair<int, int>> got;
        for (auto it = c.begin(); it != c.end(); ++it) {
            if constexpr (is_map<C>) {
                got.emplace_back(it->first, it->second);
            } else {
                got.emplace_back(*it, 0);
            }
        }
        if (!sorted) {
            std::sort(got.begin(), got.end());
        }
        check(got.size() == m.size() && std::equal(got.begin(), got.end(), m.begin(), [](const auto& a, const auto& b) {
            return a.first == b.first && a.second == b.second;
        }));
    }

    // The structure of a split list (map, set) against its invariants
    // (tests/concurrent/split_list_check.h: the model check of DESIGN 800
    // and 864), with the threads quiet, as they are here, once the dead
    // dummies left by the lowerings are taken out by retire_now, the
    // same way a pass takes them out (consistent runs it first); nothing
    // for a skip list
    template<class C>
    void consistent(const C& c) {
        if constexpr (requires { concurrent::detail::SplitListCheck::consistent(c); }) {
            check(concurrent::detail::SplitListCheck::consistent(c).empty());
        }
    }

    // Every key of the model found, and found with its value, in a list
    // whose dead dummies still stand (after a bulk: the lookups pass them,
    // a lookup that passes eight of them retires them, DESIGN 864)
    template<class C>
    void every_key_found(const C& c, const std::map<int, int>& m) {
        for (auto& [k, v] : m) {
            auto it = c.find(k);
            check(it != c.end() && c.contains(k));
            if constexpr (is_map<C>) {
                check(it->second == v && c.value_or(k, -1) == v);
            }
        }
    }

    // The keys the bulks of one input put in and erase, in all: what the
    // harness's row of tests/fuzz/memory_bounds.txt allows for
    constexpr int BulkKeys = 8192;

    template<class C>
    void run_assoc(const Op* ops, size_t n, bool sorted) {
        C c;
        std::map<int, int> m;
        int bulk_keys = 0;
        for (size_t i = 0; i < n; ++i) {
            const int k = ops[i].key % 128;
            const int x = is_map<C> ? ops[i].value : 0;
            switch (ops[i].what % 10) {
            case 0:
            case 1: {
                bool added;
                if constexpr (is_map<C>) {
                    added = c.insert({k, x}).second;
                } else {
                    added = c.insert(k).second;
                }
                check(added == m.emplace(k, x).second);
                break;
            }
            case 2:
                if constexpr (is_map<C>) {
                    check(c.try_emplace(k, x).second == m.try_emplace(k, x).second);
                } else {
                    check(c.emplace(k).second == m.emplace(k, 0).second);
                }
                break;
            case 3:
            case 4:
                check(c.erase(k) == m.erase(k));
                break;
            case 5: {
                auto it = c.find(k);
                const bool here = m.count(k) != 0;
                check((it != c.end()) == here && c.contains(k) == here && c.count(k) == size_t(here));
                if constexpr (is_map<C>) {
                    check(c.value_or(k, -1) == (here ? m.at(k) : -1));
                    if (here) {
                        check(it->second == m.at(k));
                    }
                }
                break;
            }
            case 6: {   // erase through an iterator
                auto it = c.find(k);
                if (it != c.end()) {
                    c.erase(it);
                    m.erase(k);
                }
                break;
            }
            case 7:
                if constexpr (requires { c.lower_bound(k); }) {
                    auto it = c.lower_bound(k);
                    auto want = m.lower_bound(k);
                    check((it == c.end()) == (want == m.end()));
                    if (want != m.end()) {
                        if constexpr (is_map<C>) {
                            check(it->first == want->first);
                        } else {
                            check(*it == want->first);
                        }
                    }
                }
                break;
            case 8:
                if (ops[i].value >= 0xE0 && bulk_keys + 128 * (ops[i].value - 0xE0 + 1) <= BulkKeys) {
                    // keys of their own, outside the others' range, put
                    // in and erased in bulk, 128 to 4096 of them: the
                    // buckets in use grow with them (16 to 4096) and fall
                    // as they go, the dummies of the buckets given up left
                    // dead in the list until something passes them
                    // (DESIGN 864); every key of the model is then looked
                    // up past them, begin() and empty() walk from the
                    // start the walks move up and the insertions down
                    // (DESIGN 798), not from the head; then the dead
                    // dummies are taken out and the structure checked
                    const int count = 128 * (ops[i].value - 0xE0 + 1);
                    bulk_keys += count;
                    auto stale = c.begin();   // the array of now: the bulk doubles it
                    for (int j = 0; j < count; ++j) {
                        if constexpr (is_map<C>) {
                            check(c.insert({1000 + j, j}).second);
                        } else {
                            check(c.insert(1000 + j).second);
                        }
                    }
                    for (; stale != c.end(); ++stale) {
                    }
                    consistent(c);   // the stale iterator took no live dummy of the new halves out (DESIGN 864 point 6)
                    for (int j = count; j-- > 0;) {
                        check(c.erase(1000 + j) == 1);
                    }
                    every_key_found(c, m);
                    check(c.empty() == m.empty() && (c.begin() == c.end()) == m.empty());
                    if (!m.empty()) {
                        if constexpr (is_map<C>) {
                            check(m.count(c.begin()->first) == 1);
                        } else {
                            check(m.count(*c.begin()) == 1);
                        }
                    }
                    consistent(c);
                } else if (x < 8 || (!is_map<C> && ops[i].value < 8)) {
                    c.clear();
                    m.clear();
                    consistent(c);
                } else if (ops[i].value < 16) {
                    if constexpr (requires { c.reserve(size_t(1)); c.bucket_count(); }) {   // the hash containers; nothing for a skip list
                        // the buckets in use raised ahead of the elements,
                        // to a count the array is grown to (reserve): up to
                        // 8128 buckets, every one with a dummy, lowered
                        // again by the erasures that follow
                        c.reserve(size_t(ops[i].key) * 64);
                        check(c.bucket_count() >= size_t(ops[i].key) * 64);
                        every_key_found(c, m);
                        consistent(c);
                    }
                }
                break;
            default:
                same_assoc(c, m, sorted);
                break;
            }
            check(c.size() == m.size());
        }
        same_assoc(c, m, sorted);
    }

    template<class C, bool Fifo>
    void run_sequence(const Op* ops, size_t n) {
        C c;
        std::deque<int> m;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            switch (ops[i].what % 5) {
            case 0:
            case 1: {   // push, a burst now and then
                const int times = ops[i].what % 5 == 1 ? ops[i].key % 70 + 1 : 1;
                for (int t = 0; t < times; ++t) {
                    c.push(x + t);
                    m.push_back(x + t);
                }
                break;
            }
            case 2:
            case 3: {
                const int times = ops[i].what % 5 == 3 ? ops[i].key % 70 + 1 : 1;
                for (int t = 0; t < times; ++t) {
                    auto got = c.try_pop();
                    check(bool(got) == !m.empty());
                    if (got) {
                        if (Fifo) {
                            check(*got == m.front());
                            m.pop_front();
                        } else {
                            check(*got == m.back());
                            m.pop_back();
                        }
                    }
                }
                break;
            }
            default:
                if (ops[i].value < 16) {
                    c.clear();
                    m.clear();
                }
                break;
            }
            check(c.size() == m.size() && c.empty() == m.empty());
        }
        while (auto got = c.try_pop()) {
            check(!m.empty() && *got == (Fifo ? m.front() : m.back()));
            Fifo ? m.pop_front() : m.pop_back();
        }
        check(m.empty() && c.empty());
    }

    void run_priority(const Op* ops, size_t n) {
        concurrent::priority_queue<int> c;
        std::multiset<int> m;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | (ops[i].key % 4) << 8;
            switch (ops[i].what % 5) {
            case 0:
            case 1:
                c.push(x);
                m.insert(x);
                break;
            case 2: {
                auto got = c.try_pop();
                check(bool(got) == !m.empty());
                if (got) {
                    check(*got == *m.begin());
                    m.erase(m.begin());
                }
                break;
            }
            case 3: {
                auto top = c.try_top();
                check(bool(top) == !m.empty() && (!top || *top == *m.begin()));
                break;
            }
            default:
                if (ops[i].value < 16) {
                    c.clear();
                    m.clear();
                }
                break;
            }
            check(c.size() == m.size());
        }
        while (auto got = c.try_pop()) {
            check(!m.empty() && *got == *m.begin());
            m.erase(m.begin());
        }
        check(m.empty());
    }

    void run_cow(const Op* ops, size_t n) {
        using V = std::vector<int>;
        concurrent::copy_on_write<V> c;
        V m;
        // every snapshot taken with what it saw; in an sgcl::vector, a
        // snapshot being a tracked word (Rule 1)
        sgcl::vector<concurrent::copy_on_write<V>::snapshot> snaps;
        std::vector<V> seen;
        for (size_t i = 0; i < n; ++i) {
            const int x = ops[i].value | ops[i].key << 8;
            switch (ops[i].what % 5) {
            case 0: {
                V v(size_t(ops[i].key % 9), x);
                c.store(v);
                m = v;
                break;
            }
            case 1: {
                auto after = c.update([x](V& v) {
                    v.push_back(x);
                });
                m.push_back(x);
                check(*after == m);
                break;
            }
            case 2:
                if (snaps.size() < 16) {
                    snaps.push_back(c.load());
                    seen.push_back(m);
                }
                break;
            case 3: {   // compare_exchange: from a stale snapshot it fails, from the current one it succeeds
                auto expected = snaps.empty() ? c.load() : snaps[ops[i].key % snaps.size()];
                const bool current = expected.get() == c.load().get();
                V desired{x};
                const bool done = c.compare_exchange(expected, desired);
                check(done == current);
                if (done) {
                    m = desired;
                } else {
                    check(*expected == m);   // the current value handed back
                }
                break;
            }
            default:
                check(*c.load() == m);
                break;
            }
            check(*c.load() == m);
        }
        for (size_t i = 0; i < snaps.size(); ++i) {
            check(*snaps[i] == seen[i]);
        }
    }
}

namespace {
    // One hash for every value: each lookup walks the entries of the other
    // values, locked and compared, before or past the one it seeks
    struct OneHash {
        using is_transparent = void;

        template<class V>
        size_t operator()(const V&) const noexcept {
            return 7;
        }
    };

    // The characters of value k of 32: short, a few of them longer (the
    // longest 40 characters: each new object costs less than the bytes of
    // the operations that make it, so the parsers' memory bound holds)
    std::string intern_text(int k) {
        std::string t = "v" + std::to_string(k);
        if (k % 8 == 7) {
            t.resize(40, char('a' + k % 26));
        }
        return t;
    }

    template<class Hash>
    void run_intern(const Op* ops, size_t n) {
        constexpr int Values = 32;
        concurrent::intern<string, Hash> pool;
        vector<string> kept(Values);          // a result the harness holds, or empty
        std::vector<bool> canonical(Values);   // kept[k] is the pool's object for k (until a clear)
        int collections = 0;
        for (size_t i = 0; i < n; ++i) {
            const int k = ops[i].key % Values;
            const std::string text = intern_text(k);
            const bool held = !kept[size_t(k)].empty() && canonical[size_t(k)];
            switch (ops[i].what % 8) {
            case 0:
            case 1:
            case 2: {
                string r = pool.of(std::string_view(text));
                check(r == text);
                if (held) {
                    check(r.object() == kept[size_t(k)].object());
                }
                if (ops[i].value % 2 == 0) {
                    kept[size_t(k)] = r;
                    canonical[size_t(k)] = true;
                }
                break;
            }
            case 3:
            case 4: {
                string r = pool.find(std::string_view(text));
                if (!r.empty()) {
                    check(r == text);
                }
                if (held) {
                    check(r.object() == kept[size_t(k)].object());
                }
                break;
            }
            case 5:
                kept[size_t(k)] = string();
                break;
            case 6:
                if (ops[i].value < 16) {
                    pool.clear();
                    check(pool.empty());
                    for (int v = 0; v < Values; ++v) {
                        canonical[size_t(v)] = false;
                        check(pool.find(std::string_view(intern_text(v))).empty());   // forgotten, the kept ones too
                    }
                } else {
                    pool.sweep();
                }
                break;
            default:
                if (collections < 4 && ops[i].value < 32) {   // a full collection takes milliseconds
                    ++collections;
                    collector::force_collect(true);
                }
                break;
            }
        }
        size_t live = 0;
        for (int v = 0; v < Values; ++v) {
            if (!kept[size_t(v)].empty() && canonical[size_t(v)]) {
                ++live;
                check(pool.find(std::string_view(intern_text(v))).object() == kept[size_t(v)].object());
            }
        }
        pool.sweep();
        check(pool.size() >= live);
    }
    // The weak containers: how many inputs reached each deep path; a run of
    // 1000 inputs of them or more that misses one fails at its end
    struct WeakReach {
        size_t inputs = 0;
        size_t expired_erased = 0;   // a dead entry found and erased through the table by an expired weak pointer
        size_t swept = 0;            // a sweep that erased a dead entry
        size_t by_iterator = 0;      // an erasure through an iterator
        size_t beside_dead = 0;      // an object entered beside a dead entry of its split key (SplitListCheck::beside)
        size_t ties = 0;             // entries of one split key in the table at the end (SplitListCheck::ties)
    };
    WeakReach weak_reach;
    constexpr size_t WeakReachInputs = 1000;

    void report_weak_reach() {
        std::fprintf(stderr, "concurrent weak containers: %zu inputs; a dead entry erased by an expired weak pointer in %zu, a sweep that erased in %zu, an erasure through an iterator in %zu, an object entered beside a dead entry of its split key in %zu, entries of one split key at the end in %zu\n",
                     weak_reach.inputs, weak_reach.expired_erased, weak_reach.swept, weak_reach.by_iterator, weak_reach.beside_dead, weak_reach.ties);
        check(weak_reach.inputs < WeakReachInputs || (weak_reach.expired_erased > 0 && weak_reach.swept > 0 && weak_reach.by_iterator > 0));
    }

    // The hash of a weak pointer leaves out the address's low four bits
    // (weak_cell.h: weak_hash), so two entries share a split key when their
    // objects lie under 16 bytes apart, or when a dead entry's object's slot
    // was handed out again and the new object entered before a sweep; the
    // table tells them apart by equality, and the structure's check
    // (consistent) holds the elements of one split key to it, two dead keys of
    // one address aside. Under the address sanitizer, which the harness is
    // built with, a pool object's slot is the object rounded to 8 bytes and a
    // redzone of 16 bytes or more (core/detail/page_info.h: SlotSize), so here
    // only a slot handed out again makes such entries: a page's turn of
    // allocations after the death, an input of tens of KB (the seed
    // large-weak-map-address-reuse). weak_reach counts the inputs that entered
    // an object beside a dead entry of its split key and those whose table
    // held entries of one split key at the end, neither required of a run (the
    // default length cannot reach them)
    struct Obj {
        int k;
    };

    template<bool Map>
    void run_weak(const Op* ops, size_t n) {
        using C = std::conditional_t<Map, concurrent::weak_map<Obj, int>, concurrent::weak_set<Obj>>;
        using Check = concurrent::detail::SplitListCheck;
        constexpr int Objects = 32;
        C c;
        vector<tracked_ptr<Obj>> held(Objects);   // the objects the harness holds, or null
        vector<weak_ptr<Obj>> weak(Objects);      // the harness's weak pointer of the slot's last object: a cell of its own
        std::vector<bool> entered(Objects);       // the held object has its entry
        std::vector<int> value(Objects);          // and its value, in a map
        int collections = 0;
        bool expired_erased = false, swept = false, by_iterator = false, beside_dead = false;
        auto& table = Check::table(c);
        for (size_t i = 0; i < n; ++i) {
            const size_t k = ops[i].key % Objects;
            const int x = ops[i].value;
            switch (ops[i].what % 8) {
            case 0:
            case 1: {
                if (!held[k]) {
                    held[k] = make_tracked<Obj>(int(k));
                    weak[k] = weak_ptr<Obj>(held[k]);
                    entered[k] = false;
                }
                bool added;
                if constexpr (Map) {
                    added = c.try_emplace(held[k], x).second;
                } else {
                    added = c.insert(held[k]).second;
                }
                check(added == !entered[k]);
                if (added) {
                    entered[k] = true;
                    value[k] = x;
                    beside_dead |= Check::beside(table, held[k], true) > 0;
                }
                break;
            }
            case 2:
                if (held[k]) {
                    auto it = c.find(held[k]);
                    check((it != c.end()) == entered[k] && c.count(held[k]) == size_t(entered[k]) && c.contains(held[k]) == entered[k]);
                    check(table.count(weak[k]) == size_t(entered[k]));   // a live weak pointer of another cell equals the entry's key
                    if constexpr (Map) {
                        if (entered[k]) {
                            check(it->key == held[k] && it->value == value[k]);
                        }
                    }
                }
                break;
            case 3:
                if (held[k]) {
                    check(c.erase(held[k]) == size_t(entered[k]));
                    entered[k] = false;
                }
                break;
            case 4:
                if (held[k]) {
                    auto it = c.find(held[k]);
                    if (it != c.end()) {
                        c.erase(it);
                        by_iterator = true;
                    }
                    entered[k] = false;
                    check(!c.contains(held[k]));
                }
                break;
            case 5:
                held[k] = nullptr;   // its entry, if any, dies with it; the weak pointer stays
                entered[k] = false;
                break;
            case 6:
                if (!held[k] && weak[k].expired() && !(weak[k] == nullptr)) {
                    const size_t found = table.count(weak[k]);
                    const size_t erased = table.erase(weak[k]);
                    // a cycle may expire the entry's cell between the two
                    // calls (the settling decides cells one after another):
                    // a count's miss may meet an erasure's hit, never the
                    // other way, nothing else erasing between them
                    check(erased <= 1 && found <= erased);
                    expired_erased |= erased == 1;
                } else if (x < 64) {
                    swept |= c.sweep() > 0;
                } else if (x < 72) {
                    c.clear();
                    std::fill(entered.begin(), entered.end(), false);
                }
                break;
            default:
                if (collections < 4 && x < 32) {   // a full collection takes milliseconds
                    ++collections;
                    collector::force_collect(true);
                }
                break;
            }
            size_t live = 0;
            for (int j = 0; j < Objects; ++j) {
                live += entered[size_t(j)];
            }
            check(c.size() >= live);
        }
        size_t live = 0, visited = 0;
        for (int j = 0; j < Objects; ++j) {
            live += entered[size_t(j)];
        }
        for (auto it = c.begin(); it != c.end(); ++it) {
            tracked_ptr<Obj> o;
            if constexpr (Map) {
                o = it->key;
            } else {
                o = *it;
            }
            const size_t j = size_t(o->k);
            if (held[j] == o) {
                check(entered[j]);
                ++visited;
            }
        }
        check(visited == live);
        check(Check::placed_hashes_agree(table));
        weak_reach.ties += Check::ties(table) > 0;
        check(Check::consistent(table).empty());
        weak_reach.inputs += 1;
        weak_reach.expired_erased += expired_erased;
        weak_reach.swept += swept;
        weak_reach.by_iterator += by_iterator;
        weak_reach.beside_dead += beside_dead;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    static_assert(sizeof(Op) == 3);
    static const bool reported = std::atexit(report_weak_reach) == 0;
    (void)reported;
    const Op* ops = reinterpret_cast<const Op*>(data + 1);
    const size_t n = (size - 1) / 3;
    if (data[0] >= 240) {
        if (data[0] < 248) {
            run_weak<true>(ops, n);
        } else {
            run_weak<false>(ops, n);
        }
        return 0;
    }
    switch (data[0] % 10) {
    case 0: run_assoc<concurrent::map<int, int>>(ops, n, false); break;
    case 1: run_assoc<concurrent::sorted_map<int, int>>(ops, n, true); break;
    case 2: run_assoc<concurrent::set<int>>(ops, n, false); break;
    case 3: run_assoc<concurrent::sorted_set<int>>(ops, n, true); break;
    case 4: run_sequence<concurrent::queue<int>, true>(ops, n); break;
    case 5: run_sequence<concurrent::stack<int>, false>(ops, n); break;
    case 6: run_priority(ops, n); break;
    case 7: run_cow(ops, n); break;
    case 8: run_intern<std::hash<string>>(ops, n); break;
    default: run_intern<OneHash>(ops, n); break;
    }
    return 0;
}
