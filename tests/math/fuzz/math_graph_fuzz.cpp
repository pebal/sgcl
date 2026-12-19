//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::graph and topological_sorter on any graph: the input's bytes in
// pairs, each an edge between two of 48 nodes (a % 48 -> b % 48; a node
// named alone when the pair is equal and its first byte's top bit set).
// order() must keep every edge, or its cycle must be a cycle of the
// graph's edges; components() must hold every node once, every edge between
// two of them forward, and be all of one node each exactly when there is an
// order; the sorter, driven to its end in an order the input picks, must
// hand out every node once, after its predecessors, and refuse a done() of
// a node it did not hand out (a trap otherwise).
#include <sgcl/math/math.h>

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    sgcl::string name(int i) {
        return sgcl::string("n" + std::to_string(i));
    }

    int index_of(const sgcl::string& s) {
        return std::stoi(std::string(s.as_string_view()).substr(1));
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    if (size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    constexpr int N = 48;
    math::graph g;
    std::set<std::pair<int, int>> edges;
    for (size_t i = 0; i + 1 < size; i += 2) {
        const int a = data[i] % N, b = data[i + 1] % N;
        if (a == b && (data[i] & 0x80)) {
            g.add(name(a));
            continue;
        }
        g.add(name(b), {name(a)});
        edges.insert({a, b});
    }
    const size_t n = g.size();
    auto order = g.order();
    if (order) {
        check(order->size() == n);
        std::vector<int> at(N, -1);
        for (size_t i = 0; i < order->size(); ++i) {
            const int v = index_of((*order)[i]);
            check(at[v] == -1);
            at[v] = int(i);
        }
        for (auto [a, b] : edges) {
            check(at[a] < at[b]);
        }
    } else {
        const auto& c = order.error().cycle;
        check(!c.empty());
        for (size_t i = 0; i < c.size(); ++i) {
            check(edges.count({index_of(c[i]), index_of(c[(i + 1) % c.size()])}) == 1);
        }
        (void)order.error().message();
    }
    auto comps = g.components();
    std::vector<int> comp(N, -1);
    size_t total = 0;
    bool singletons = true;
    for (size_t k = 0; k < comps.size(); ++k) {
        singletons = singletons && comps[k].size() == 1;
        for (const auto& s : comps[k]) {
            const int v = index_of(s);
            check(comp[v] == -1);
            comp[v] = int(k);
            ++total;
        }
    }
    check(total == n);
    bool self_loop = false;
    for (auto [a, b] : edges) {
        check(comp[a] <= comp[b]);
        self_loop = self_loop || a == b;
    }
    check(bool(order) == (singletons && !self_loop));
    auto sorter = math::topological_sorter::of(g);
    check(bool(sorter) == bool(order));
    if (!sorter) {
        return 0;
    }
    std::vector<int> running;
    std::vector<bool> done(N, false);
    size_t handed = 0, pick = 0;
    while (sorter->active()) {
        for (const auto& s : sorter->ready()) {
            running.push_back(index_of(s));
            ++handed;
        }
        check(!running.empty());
        const size_t i = (size ? data[pick++ % size] : 0) % running.size();
        const int v = running[i];
        running.erase(running.begin() + std::ptrdiff_t(i));
        for (const auto& p : g.predecessors(name(v))) {
            check(done[size_t(index_of(p))]);
        }
        sorter->done(name(v));
        done[size_t(v)] = true;
        bool refused = false;
        try {
            sorter->done(name(v));
        } catch (const std::invalid_argument&) {
            refused = true;
        }
        check(refused);
    }
    check(handed == n);
    return 0;
}
