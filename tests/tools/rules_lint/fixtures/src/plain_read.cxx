// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): a copy of a shared tracked word made before the
// compare-exchange that claims it (RULES 3.14, DESIGN 1135), code T3 — a thread copies an element of a ring that
// another thread may null or overwrite meanwhile, outside the hazard protocol, and only afterwards makes the
// compare-exchange that would have made it the element's only reader: the copy's barrier may land on a swept object
// (the scheduler's thief, Scheduler::_steal before package 1132). The steal's shape (two rings: decided), the owner's
// own pop (one ring: undecided), and what gives nothing: a copy after the claim, a load through atomic_ref before
// it, a copy with no compare-exchange, a compare-exchange on another object. Each line with an "expect:" comment
// says what the lint must find on it; a line without one must give nothing.
#include <sgcl/core/core.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/vector.h>

#include <atomic>
#include <cstdint>

using namespace sgcl;

namespace {
    struct Job {
        int n = 0;
    };
    using JobPtr = tracked_ptr<Job>;

    struct Ring {
        static constexpr uint32_t Size = 64;
        std::atomic<uint32_t> head = {0};
        std::atomic<uint32_t> tail = {0};
        JobPtr slots[Size];
    };

    // a ring of the library's vector: the element read by operator[]
    struct Queue {
        std::atomic<uint32_t> head = {0};
        vector<JobPtr> cells;
    };

    // the steal: the victim's slots copied before the compare-exchange on its head, the thief's own ring written
    JobPtr steal(Ring& victim, Ring& mine) {
        for (;;) {
            uint32_t h = victim.head.load(std::memory_order_acquire);
            uint32_t t = victim.tail.load(std::memory_order_acquire);
            uint32_t n = (t - h) - (t - h) / 2;
            if (n == 0) {
                return JobPtr();
            }
            uint32_t mt = mine.tail.load(std::memory_order_relaxed);
            JobPtr first = victim.slots[h % Ring::Size];   // expect: T3: copied before the claim of victim.head
            for (uint32_t i = 1; i < n; ++i) {
                mine.slots[(mt + i - 1) % Ring::Size] = victim.slots[(h + i) % Ring::Size];   // expect: T3: assigned from
            }
            if (victim.head.compare_exchange_strong(h, h + n, std::memory_order_acq_rel, std::memory_order_acquire)) {
                mine.tail.store(mt + n - 1, std::memory_order_release);
                return first;
            }
            for (uint32_t i = 1; i < n; ++i) {
                mine.slots[(mt + i - 1) % Ring::Size] = nullptr;
            }
        }
    }

    // the owner's pop: one ring, which only the owner writes; the tool cannot tell (undecided)
    JobPtr pop_own(Ring& local) {
        for (;;) {
            uint32_t h = local.head.load(std::memory_order_acquire);
            uint32_t t = local.tail.load(std::memory_order_relaxed);
            if (h == t) {
                return JobPtr();
            }
            JobPtr f = local.slots[h % Ring::Size];   // expect: T3: undecided, the owner's own ring
            if (local.head.compare_exchange_strong(h, h + 1, std::memory_order_acq_rel, std::memory_order_acquire)) {
                return f;
            }
        }
    }

    // a dereference of the element before the claim, through a pointer to the ring, of a vector member
    int peek_then_claim(Queue* q, Queue* other) {
        uint32_t h = q->head.load(std::memory_order_acquire);
        int n = q->cells[h]->n;   // expect: T3: dereferenced before the claim of q->head
        int m = other->cells.size() ? 1 : 0;
        if (q->head.compare_exchange_weak(h, h + 1)) {
            return n + m;
        }
        return -1;
    }

    // a copy after the claim: the winner of the compare-exchange is the element's only reader
    JobPtr claim_then_copy(Ring& victim, Ring& mine) {
        uint32_t h = victim.head.load(std::memory_order_acquire);
        if (!victim.head.compare_exchange_strong(h, h + 1)) {
            return JobPtr();
        }
        mine.tail.store(0);
        return victim.slots[h % Ring::Size];   // expect: none
    }

    // the hazard protocol before the claim: atomic_ref's load
    JobPtr load_then_claim(Ring& victim, Ring& mine) {
        uint32_t h = victim.head.load(std::memory_order_acquire);
        JobPtr first = atomic_ref<JobPtr>(victim.slots[h % Ring::Size]).load();   // expect: none
        mine.tail.store(0);
        if (victim.head.compare_exchange_strong(h, h + 1)) {
            return first;
        }
        return JobPtr();
    }

    // a copy with no compare-exchange in the function
    JobPtr copy_alone(Ring& victim, Ring& mine) {
        mine.tail.store(0);
        return victim.slots[victim.head.load() % Ring::Size];   // expect: none
    }

    // the compare-exchange on another object of the record: not the claim of what was read
    JobPtr claim_other(Ring& a, Ring& b) {
        uint32_t h = b.head.load();
        JobPtr x = a.slots[0];   // expect: none
        if (b.head.compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
}

namespace {
    // review round 1 (D1, D2, D3): the claim through an atomic_ref made of a member, in every spelling, read before
    struct Plain {
        static constexpr uint32_t Size = 64;
        uint32_t head = 0;
        uint32_t top_index = 0;
        JobPtr slots[Size];
    };
    JobPtr steal_paren(Plain& v, Plain& mine) {
        uint32_t h = std::atomic_ref<uint32_t>(v.head).load();
        JobPtr x = v.slots[h % Plain::Size];   // expect: T3: a claim through atomic_ref(...), parentheses
        mine.top_index = 0;
        if (std::atomic_ref<uint32_t>(v.head).compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr steal_brace(Plain& v, Plain& mine) {
        uint32_t h = std::atomic_ref<uint32_t>{v.head}.load();
        JobPtr x = v.slots[h % Plain::Size];   // expect: T3: a claim through atomic_ref{...}, braces
        mine.top_index = 0;
        if (std::atomic_ref<uint32_t>{v.head}.compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr steal_named(Plain& v, Plain& mine) {
        std::atomic_ref<uint32_t> hr(v.head);
        uint32_t h = hr.load();
        JobPtr x = v.slots[h % Plain::Size];   // expect: T3: a claim through a named atomic_ref of the member
        mine.top_index = 0;
        if (hr.compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr steal_ctad(Plain& v, Plain& mine) {
        uint32_t h = std::atomic_ref(v.head).load();
        JobPtr x = v.slots[h % Plain::Size];   // expect: T3: a claim through atomic_ref(...), its argument deduced
        mine.top_index = 0;
        if (std::atomic_ref(v.head).compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr claim_paren_then_copy(Plain& v, Plain& mine) {
        uint32_t h = std::atomic_ref<uint32_t>(v.head).load();
        mine.top_index = 0;
        if (!std::atomic_ref<uint32_t>(v.head).compare_exchange_strong(h, h + 1)) {
            return JobPtr();
        }
        return v.slots[h % Plain::Size];   // expect: none
    }

    // a lambda is a body of its own: the steal inside one, and a copy after the claim inside one
    JobPtr steal_in_lambda(Ring& victim, Ring& mine) {
        auto take = [&]() -> JobPtr {
            uint32_t h = victim.head.load();
            JobPtr x = victim.slots[h % Ring::Size];   // expect: T3: a steal in a lambda
            mine.tail.store(0);
            if (victim.head.compare_exchange_strong(h, h + 1)) {
                return x;
            }
            return JobPtr();
        };
        return take();
    }
    JobPtr claim_in_lambda(Ring& victim, Ring& mine) {
        auto take = [&](auto& from) -> JobPtr {
            uint32_t h = from.head.load();
            mine.tail.store(0);
            if (!from.head.compare_exchange_strong(h, h + 1)) {
                return JobPtr();
            }
            return from.slots[h % Ring::Size];   // expect: none
        };
        return take(victim);
    }

    // the cell of a Vyukov ring: a member of an element, through a reference bound to the element too
    struct Cell {
        std::atomic<uint32_t> seq = {0};
        JobPtr value;
    };
    struct Cells {
        std::atomic<uint32_t> head = {0};
        Cell cells[16];
    };
    JobPtr cell_before(Cells& q, Cells& other) {
        uint32_t h = q.head.load();
        JobPtr x = q.cells[h % 16].value;   // expect: T3: a member of an element
        other.head.store(0);
        if (q.head.compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr cell_by_reference(Cells& q) {
        uint32_t h = q.head.load();
        Cell& slot = q.cells[h % 16];
        JobPtr x = slot.value;   // expect: T3: undecided, a reference bound to the element
        if (q.head.compare_exchange_strong(h, h + 1)) {
            return x;
        }
        return JobPtr();
    }
    JobPtr cell_after(Cells& q, Cells& other) {
        uint32_t h = q.head.load();
        other.head.store(0);
        if (!q.head.compare_exchange_strong(h, h + 1)) {
            return JobPtr();
        }
        Cell& slot = q.cells[h % 16];
        return slot.value;   // expect: none
    }

    // an element of an element: a two-dimensional array, a vector of vectors
    struct Grid {
        std::atomic<uint32_t> head = {0};
        JobPtr grid[2][8];
        vector<vector<JobPtr>> rows;
    };
    JobPtr grid_before(Grid& g, Grid& other) {
        uint32_t h = g.head.load();
        JobPtr x = g.grid[1][h % 8];   // expect: T3: an element of a plain array's element
        JobPtr y = g.rows[0][h];   // expect: T3: an element of a vector's element
        other.head.store(0);
        if (g.head.compare_exchange_weak(h, h + 1)) {
            return x ? x : y;
        }
        return JobPtr();
    }
    JobPtr grid_after(Grid& g, Grid& other) {
        uint32_t h = g.head.load();
        other.head.store(0);
        if (!g.head.compare_exchange_weak(h, h + 1)) {
            return JobPtr();
        }
        return g.grid[1][h % 8];   // expect: none
    }
}

int fixture_plain_read() {
    Ring a, b;
    Queue q, r;
    int s = steal(a, b) ? 1 : 0;
    s += pop_own(a) ? 1 : 0;
    s += peek_then_claim(&q, &r);
    s += claim_then_copy(a, b) ? 1 : 0;
    s += load_then_claim(a, b) ? 1 : 0;
    s += copy_alone(a, b) ? 1 : 0;
    s += claim_other(a, b) ? 1 : 0;
    Plain p, p2;
    s += steal_paren(p, p2) ? 1 : 0;
    s += steal_brace(p, p2) ? 1 : 0;
    s += steal_named(p, p2) ? 1 : 0;
    s += steal_ctad(p, p2) ? 1 : 0;
    s += claim_paren_then_copy(p, p2) ? 1 : 0;
    s += steal_in_lambda(a, b) ? 1 : 0;
    s += claim_in_lambda(a, b) ? 1 : 0;
    Cells c, c2;
    s += cell_before(c, c2) ? 1 : 0;
    s += cell_by_reference(c) ? 1 : 0;
    s += cell_after(c, c2) ? 1 : 0;
    Grid g, g2;
    s += grid_before(g, g2) ? 1 : 0;
    s += grid_after(g, g2) ? 1 : 0;
    return s;
}
