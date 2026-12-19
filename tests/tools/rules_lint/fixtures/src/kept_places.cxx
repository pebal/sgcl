// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// A fixture of the rules lint (tests/tools/rules_lint_test.py): P6 (package 1517), a place inside the program's value
// kept across a call that runs the program's code. The walks read a value through its type's table (ValueOps,
// MapperEntry) by places of no type; a place found inside a container's element is undone by the program's code that
// grows, moves or erases the container. Each line with an "expect:" comment says what the lint must find on it; a
// line without one must give nothing; `expect: none` marks a form the code must not list, or one it cannot see (said
// in the comment above it, and on the page).
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <cstddef>
#include <cstring>
#include <cstdint>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace prog {
    void touch();   // the program's code: a function of no namespace of the library
}

namespace sgcl::fixture {
    using detail::MapperEntry;
    using detail::ValueOps;
    struct P6Mark {
        uintptr_t where;   // the way to a place: kept across the program's code, the place found again from it
    };
    P6Mark p6_mark(const void* p) noexcept { return P6Mark{reinterpret_cast<uintptr_t>(p)}; }
    const void* p6_again(P6Mark m) noexcept { return reinterpret_cast<const void*>(m.where); }
    // a check of entry 1514, decided by its body: it throws std::logic_error when the open element moved
    void p6_check_moved(bool moved) {
        if (moved) throw std::logic_error("the program's code moved the open element");
    }
    // a function named as a check that only reads: no check (the coordinator's answer to part 1)
    bool check_ready(int n) noexcept { return n > 0; }
    struct P6Frame {
        const void* p;   // expect: P2: a void* field, listed by P2 beside P6
        size_t i;
    };
    // the walks' decisions of the closed list (src/encoding/detail/kept_way.h, kept_way.cpp): the walk's own answer
    // whether a step runs the program's code, over a value's table; an answer off the list decides nothing
    enum class ContainerClass : uint8_t { program, library, standard };
    ContainerClass container_class(const ValueOps* ops) noexcept { return ops->in_place ? ContainerClass::library : ContainerClass::program; }
    bool runs_no_code(const ValueOps* ops) noexcept { return ops->kind == detail::ValueKind::boolean; }
    bool p6_cheap(const ValueOps* ops) noexcept { return ops->kind == detail::ValueKind::boolean; }

    namespace {
        // a place given by the caller: the record's place, read field by field across the type's own text form
        bool p6_fields(const void* p, const ValueOps* ops) {
            if (ops->get_text(p).empty()) return false;
            return ops->has_value(p);   // expect: P6: a place given by the caller, a call of the unit gives an element
        }
        // the same helper reached only with the program's root object: no row
        bool p6_root_fields(const void* p, const ValueOps* ops) {
            if (ops->get_text(p).empty()) return false;
            return ops->has_value(p);   // expect: none: every call of the unit gives the root object
        }
        // a call of the unit that runs the program's code (its body calls the table's get_text)
        bool p6_runs(const void* x, const ValueOps* ops) { return ops->get_text(x).empty(); }
        // what a frame keeps, read in the step and left for the next step's call: the event and the next use lie
        // in two calls of the step (a place parked in a frame of an explicit stack), which P6 cannot see
        bool p6_step(P6Frame& f, const ValueOps* ops) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(f.p, f.i, &eo);
            ++f.i;
            return eo->get_text(e).empty();   // expect: none: the next use is in the next call of the step
        }
    }

    // a place found here, used after the element's own text form
    bool p6_found(const int& r, const ValueOps* ops) {
        const void* p = &r;
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(p, 0, &eo);
        bool empty = eo->get_text(e).empty();
        return empty && eo->has_value(e);   // expect: P6: a place found here
    }
    // the same statement's later operand (graph's R1-1): the first value's text form runs before the second's place
    bool p6_operands(const int& a, const int& b, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* x = ops->element_of(&a, 0, &eo);
        const void* y = ops->element_of(&b, 0, &eo);
        return eo->get_text(x).empty() == eo->get_text(y).empty();   // expect: P6: the second operand
    }
    // the loop's next turn: the place found once, before the loop
    void p6_turns(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        for (int i = 0; i < 4; ++i) {
            eo->get_text(e).empty();   // expect: P6: the next turn
        }
    }
    // the mark taken after the program's code (protobuf's R2-1, json's D3): the mark itself reads the place
    bool p6_late_mark(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        P6Mark here = p6_mark(e);   // expect: P6: the mark taken too late
        e = p6_again(here);
        return eo->has_value(e);
    }
    // held: the mark before, the place found again after
    bool p6_found_again(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        P6Mark here = p6_mark(e);
        eo->get_text(e).empty();
        e = p6_again(here);
        return eo->has_value(e);   // expect: none: found again
    }
    // held: the element found again by its index, the count read again
    void p6_by_index(const int& r, const ValueOps* ops) {
        const void* p = &r;
        for (size_t i = 0; i < ops->count(p); ++i) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(p, i, &eo);
            eo->get_text(e).empty();   // expect: none: found again each turn, the count read again
        }
    }
    // a place given by the caller, through a helper of the unit
    bool p6_caller(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        return p6_fields(e, eo) && p6_root_fields(&r, ops);
    }
    // a parameter no call of the unit reaches, of a function another unit may call: undecided, the gap counted
    bool p6_entry(const void* p, const ValueOps* ops) {
        ops->get_text(p).empty();
        return ops->has_value(p);   // expect: P6: a place a caller of another unit gives
    }
    // a frame's field set from a place
    bool p6_frame(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        eo->get_text(fr.p).empty();
        return eo->has_value(fr.p);   // expect: P6: a frame's field
    }
    bool p6_frames(const int& r, const ValueOps* ops) {
        P6Frame fr{&r, 0};
        return p6_step(fr, ops);
    }
    // a count read before the event guards the element operation (cbor's N2, xml's D1 by index)
    void p6_count(const int& r, const ValueOps* ops) {
        const void* p = &r;
        const size_t n = ops->count(p);
        for (size_t i = 0; i < n; ++i) {   // expect: P6: a count read before the event
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(p, i, &eo);
            eo->get_text(e).empty();
        }
    }
    // held: the count read again before the element operation
    void p6_count_again(const int& r, const ValueOps* ops) {
        const void* p = &r;
        const size_t n = ops->count(p);
        for (size_t i = 0; i < n; ++i) {   // expect: none: the count read again before the element
            if (i >= ops->count(p)) break;
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(p, i, &eo);
            eo->get_text(e).empty();
        }
    }
    // a count read after the event that guards no element operation (a statistic): none
    size_t p6_count_stat(const int& r, const ValueOps* ops) {
        const void* p = &r;
        const size_t n = ops->count(p);
        ops->get_text(p).empty();
        return n > 4 ? n : 4;   // expect: none: no element operation follows
    }
    // a check by its body between the event and the use
    bool p6_checked(const int& r, const ValueOps* ops, bool moved) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        p6_check_moved(moved);
        return eo->has_value(e);   // expect: none: checked
    }
    // a function named as a check whose body only reads: still the row
    bool p6_named_check(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        if (!check_ready(1)) return false;
        return eo->has_value(e);   // expect: P6: a name is no check
    }
    // a check that throws for other places stands between the event and the use of a place it does not cover (the
    // graph tools' R2-1: a leaf's holder never opened): a check is taken to cover every place, so P6 cannot see it
    bool p6_check_other(const int& a, const int& b, const ValueOps* ops, bool moved) {
        if (container_class(ops) == ContainerClass::program) return false;   // the second element_of runs nothing of the program
        const ValueOps* eo = nullptr;
        const void* x = ops->element_of(&a, 0, &eo);
        const void* y = ops->element_of(&b, 0, &eo);
        eo->get_text(x).empty();
        p6_check_moved(moved);
        return eo->get_text(y).empty();   // expect: none: a check is taken to cover every place
    }
    // the guarded re-find: found again under a flag the path set after the program's code
    void p6_guarded(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* p = ops->element_of(&r, 0, &eo);
        const P6Mark here = p6_mark(p);
        bool moved = false;
        for (int i = 0; i < 4; ++i) {
            if (moved) p = p6_again(here);
            bool has = eo->has_value(p);   // expect: none: found again under the flag
            moved = eo->get_text(p).empty() || has;
        }
    }
    // the same with the loop's index as the flag (`if (i)`), set by `++i` after the program's code
    void p6_guarded_index(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* p = ops->element_of(&r, 0, &eo);
        const P6Mark here = p6_mark(p);
        for (int i = 0; i < 4; ++i) {
            if (i) p = p6_again(here);
            eo->get_text(p).empty();   // expect: none: found again from the second turn on
        }
    }
    // json's D1, xml's X2: the emptiness test runs the program's code and `continue`s without setting the flag
    void p6_guard_skipped(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* p = ops->element_of(&r, 0, &eo);
        const P6Mark here = p6_mark(p);
        bool moved = false;
        for (int i = 0; i < 4; ++i) {
            if (moved) p = p6_again(here);
            if (eo->get_text(p).empty()) continue;   // expect: P6: the flag not set on this path
            moved = true;
        }
    }
    // the guard's limit: any assignment of the flag arms it, a wrong one too (`moved = i > 8` after the program's code)
    void p6_guard_wrong(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* p = ops->element_of(&r, 0, &eo);
        const P6Mark here = p6_mark(p);
        bool moved = false;
        for (int i = 0; i < 4; ++i) {
            if (moved) p = p6_again(here);
            eo->get_text(p).empty();   // expect: none: a flag set wrongly arms the guard all the same
            moved = i > 8;
        }
    }
    // held with its owner: the place made from a tracked word the walk holds
    bool p6_held(const int& r, const ValueOps* ops) {
        tracked_ptr<const void> h = ops->pointer_of(&r);
        const void* v = h.get();
        ops->get_text(v).empty();
        return ops->has_value(v);   // expect: none: held
    }
    // the observers of an optional and a variant run nothing of the program (a container's count does where the
    // container is the program's own range: p6_count_program below)
    bool p6_observers(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        size_t n = eo->index(e) + (eo->has_value(e) ? 1 : 0);
        return n && eo->has_value(e);   // expect: none: observers alone
    }
    // the other events: a callable given, the program's function, a call of the unit that runs the program's code
    bool p6_callable(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        hook(1);
        return eo->has_value(e);   // expect: P6: a callable given
    }
    bool p6_program(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        prog::touch();
        return eo->has_value(e);   // expect: P6: the program's function
    }
    bool p6_through(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const void* f = ops->element_of(&r, 1, &eo);
        p6_runs(f, eo);
        return eo->has_value(e);   // expect: P6: a call of the unit that runs the program's code
    }
    // a reader's construction of the program's value (the table's emplace) is the program's code, its row named
    // apart from a getter's (the readers' stated limit, entry 1510's class)
    bool p6_construct(int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        void* e = ops->element(&r, 0, &eo);
        void* f = ops->element(&r, 1, &eo);
        eo->emplace(f);
        return eo->has_value(e);   // expect: P6: a construction, named so
    }
    // a member's place (MapperEntry::at) of a place found here
    bool p6_member(const int& r, const ValueOps* ops, const MapperEntry& f) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const void* m = f.at(e);
        eo->get_text(e).empty();
        return eo->has_value(m);   // expect: P6: a member's place
    }
    // places gathered in a container across the program's code (protobuf's D2, json's typed readers): by index and by
    // a range-for, whose loop variable reads it each turn
    void p6_gathered(const int& r, const ValueOps* ops) {
        std::vector<const void*> places;
        const ValueOps* eo = nullptr;
        for (size_t i = 0; i < 4; ++i) places.push_back(ops->element_of(&r, i, &eo));
        for (size_t i = 0; i < 4; ++i) eo->get_text(places[i]).empty();   // expect: P6: places gathered, by index
    }
    void p6_gathered_loop(const int& r, const ValueOps* ops) {
        std::vector<const void*> places;
        const ValueOps* eo = nullptr;
        for (size_t i = 0; i < 4; ++i) places.push_back(ops->element_of(&r, i, &eo));
        for (const void* e : places) {   // expect: P6: places gathered, a range-for
            eo->get_text(e).empty();
        }
    }
    // core's iteration in key order holds, finds again or copies each entry (DESIGN 1511): none (core's fallback for a
    // program's own map type with no find whose key or value cannot be copied gathers the places, unseen: the P6 row); the map's own order (false) keeps core's iterator across the callback, listed as
    // for_each is (the review of package 1517, D1)
    void p6_sorted(const int& r, const ValueOps* ops) {
        ops->for_each_entry(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: none: in key order core holds each entry
            return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
        }, true);
        // the map's own order gathers nothing and keeps core's iterator across the callback, as for_each does
        ops->for_each_entry(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: P6: core's iterator kept, the map's own order
            return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
        }, false);
    }
    // a value handed to a callback (a getter's value, which may lie inside the element: xml's X1, json's D5) is a
    // place, whatever its position among the callback's parameters
    template<class F> bool p6_emit(const void* v, F f) { return f(v); }
    bool p6_lambda_value(const int& r, const ValueOps* ops) {
        return p6_emit(&r, [&](const void* v) { ops->get_text(v).empty(); return ops->has_value(v); });   // expect: P6: a callback's value
    }
    // core's for_each keeps its position across a callback that runs the program's code (json's D2: a vector a getter
    // grows); a callback that runs nothing of the program gives none
    void p6_each(const int& r, const ValueOps* ops) {
        ops->for_each(&r, const_cast<ValueOps*>(ops), [](void* x, const void* e) -> bool {   // expect: P6: an element core's iteration hands out
            return static_cast<const ValueOps*>(x)->inner()->get_text(e).empty();
        });
        ops->for_each(&r, const_cast<ValueOps*>(ops), [](void* x, const void* e) -> bool {
            return static_cast<const ValueOps*>(x)->inner()->has_value(e);
        });
    }

    // the type's own is_empty is a const query trusted as count and has_value are (the coordinator's word, package
    // 1517): no event
    bool p6_is_empty(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool empty = eo->is_empty(e);
        return empty && eo->has_value(e);   // expect: none: is_empty is an observer
    }
    // the engine runs nothing of the program while the walk waits: make_tracked of a library type is no event; a
    // call of the program's after it is one
    bool p6_made(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        auto made = make_tracked<int>(1);
        return made.get() != nullptr && eo->has_value(e);   // expect: none: the engine's calls are no event
    }
    bool p6_made_then(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        auto made = make_tracked<int>(1);
        prog::touch();
        return made.get() != nullptr && eo->has_value(e);   // expect: P6: the program's call after the engine's
    }
    // a re-find of the closed list (protobuf's `p = _again(p, where)`) reads the stale place as a value, never
    // through it: no use; a function off the list in its place reads it
    struct PbWriter {
        const void* _again(const void* p, int where) const noexcept { return where ? nullptr : p; }
    };
    const void* p6_seek(const void* p, int where) noexcept { return where ? nullptr : p; }
    bool p6_refind(const int& r, const ValueOps* ops, const PbWriter& w, int where) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        e = w._again(e, where);   // expect: none: the closed list's re-find
        return e && eo->has_value(e);
    }
    bool p6_refind_other(const int& r, const ValueOps* ops, int where) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        e = p6_seek(e, where);   // expect: P6: a function off the list reads the place
        return e && eo->has_value(e);
    }
    // a local lambda that assigns the place it captured by reference finds it again where it is called (protobuf's
    // `again()`); one that only reads it finds nothing
    bool p6_again_lambda(const int& r, const ValueOps* ops, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        auto again = [&] { e = p6_again(here); };
        eo->get_text(e).empty();
        again();
        return eo->has_value(e);   // expect: none: the lambda finds the place again
    }
    bool p6_lambda_reads(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        auto look = [&] { return p6_mark(e).where != 0; };
        eo->get_text(e).empty();
        look();
        return eo->has_value(e);   // expect: P6: a lambda that only reads the place
    }
    // a local record handed by a reference the callee may write (protobuf's `Tail tail` filled by _open_message): its
    // fields are written there; by a const reference they are not
    void p6_fill(P6Frame& f, const void* p) noexcept { f.p = p; }
    bool p6_look(const P6Frame& f) noexcept { return f.p != nullptr; }
    bool p6_out_record(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        eo->get_text(fr.p).empty();
        p6_fill(fr, ops->element_of(&r, 0, &eo));
        return eo->has_value(fr.p);   // expect: none: the record handed by reference is written there
    }
    bool p6_const_record(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        eo->get_text(fr.p).empty();
        p6_look(fr);
        return eo->has_value(fr.p);   // expect: P6: by a const reference nothing is written
    }
    // a record declared again in each turn is another record (its fields with it); one declared before the loop
    // keeps the last turn's place
    void p6_record_again(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        for (size_t i = 0; i < 4; ++i) {
            P6Frame fr{nullptr, i};
            if (i > 1) eo->has_value(fr.p);   // expect: none: the turn's own record
            fr.p = ops->element_of(&r, i, &eo);
            eo->get_text(fr.p).empty();
        }
    }
    void p6_record_kept(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        P6Frame fr{nullptr, 0};
        for (size_t i = 0; i < 4; ++i) {
            if (i > 1) eo->has_value(fr.p);   // expect: P6: the last turn's place
            fr.p = ops->element_of(&r, i, &eo);
            eo->get_text(fr.p).empty();
        }
    }
    // a mark of another code on the line leaves the P6 row listed (P6 came after the tree's marks); a mark naming P6
    // covers it
    void p6_other_mark(const int& r, const ValueOps* ops, char* to, size_t n) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        std::memcpy(to, e, n);   // rules-lint: ok G2: a mark of another code (a fixture). expect: B1/marked, P6
    }
    bool p6_own_mark(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        return eo->has_value(e);   // rules-lint: ok P6: a fixture of P6's own mark. expect: P6/marked
    }
    // one row a holder and function: its detail names the uses after the events of the other branches (a switch's
    // other kinds: arrow's add, stencil's viewed), so a fix of the first use leaves the row while the others stand
    bool p6_branches(const int& r, const ValueOps* ops, int kind) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        if (kind == 0) {
            eo->get_text(e).empty();
            return eo->has_value(e);   // expect: P6: the row, at the first use
        }
        prog::touch();
        return eo->get_int(e) != 0;   // expect: none: named in the row's detail (the other branch's use)
    }
    // the program's code that also writes the record it is handed (protobuf's `_open_message(..., tail, ...)`): the
    // event leaves the record fresh, by a reference or by a pointer; handed by a const one it writes nothing
    bool p6_open(P6Frame& f, const ValueOps* ops) { prog::touch(); f.p = ops; return true; }
    bool p6_open_at(P6Frame* f, const ValueOps* ops) { prog::touch(); f->p = ops; return true; }
    bool p6_open_seen(const P6Frame& f) { prog::touch(); return f.i != 0; }
    void p6_peek(const P6Frame* f) noexcept { (void)f; }
    bool p6_filled_by_event(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        p6_open(fr, ops);
        return eo->has_value(fr.p);   // expect: none: the event wrote the record
    }
    bool p6_filled_at(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        p6_open_at(&fr, ops);
        return eo->has_value(fr.p);   // expect: none: the event wrote the record through a pointer
    }
    bool p6_seen_by_event(const int& r, const ValueOps* ops) {
        P6Frame fr{nullptr, 0};
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        p6_open_seen(fr);
        p6_peek(&fr);
        return eo->has_value(fr.p);   // expect: P6: handed by const reference and const pointer, nothing written
    }
    // a record the caller hands by reference, written by a call that takes it by reference
    bool p6_param_record(const int& r, const ValueOps* ops, P6Frame& fr) {
        const ValueOps* eo = nullptr;
        fr.p = ops->element_of(&r, 0, &eo);
        eo->get_text(fr.p).empty();
        p6_fill(fr, ops->element_of(&r, 0, &eo));
        return eo->has_value(fr.p);   // expect: none: the parameter's record written by reference
    }

    // ---- the held forms of the landed walks and the program's code of DESIGN 1536 (package 1517, its last round) ----
    // an epoch of the closed list (xml's XmlMapper::_epoch, avro's OpenSteps::code), a count of the program's code
    // the walk ran: comparing it asks whether code ran since the place was found; a counter off the list asks nothing
    struct XmlMapper {
        uint32_t _epoch = 0;
        bool p6_epoch(const int& r, const ValueOps* ops) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(&r, 0, &eo);
            const uint32_t seen = _epoch;
            eo->get_text(e).empty();
            if (_epoch != seen) p6_check_moved(true);
            return eo->has_value(e);   // expect: none: the epoch compared
        }
        // a stated limit: an epoch compared stops every path that reaches it, whatever step it answers for (here
        // nothing acts on the answer)
        bool p6_epoch_other(const int& r, const ValueOps* ops) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(&r, 0, &eo);
            const uint32_t seen = _epoch;
            eo->get_text(e).empty();
            const bool stale = _epoch != seen;
            (void)stale;
            return eo->has_value(e);   // expect: none: an epoch compared, whatever it answers for (a stated limit)
        }
    };
    struct P6Counter {
        uint32_t ran = 0;
        bool p6_counter(const int& r, const ValueOps* ops) {
            const ValueOps* eo = nullptr;
            const void* e = ops->element_of(&r, 0, &eo);
            const uint32_t seen = ran;
            eo->get_text(e).empty();
            if (ran != seen) p6_check_moved(true);
            return eo->has_value(e);   // expect: P6: a counter off the list asks nothing
        }
    };
    // the walk's decision after the program's code (json's `if (!runs_no_code(...)) p = again(...)`), and a flag set
    // from it before (json's `moved`, avro's `foreign`); an answer off the list decides nothing
    bool p6_decided(const int& r, const ValueOps* ops, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        if (!runs_no_code(eo)) e = p6_again(here);
        return eo->has_value(e);   // expect: none: the walk's decision
    }
    bool p6_decided_flag(const int& r, const ValueOps* ops, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const bool quiet = runs_no_code(eo);
        eo->get_text(e).empty();
        if (!quiet) e = p6_again(here);
        return eo->has_value(e);   // expect: none: a flag set from the walk's decision
    }
    bool p6_undecided(const int& r, const ValueOps* ops, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        if (!p6_cheap(eo)) e = p6_again(here);
        return eo->has_value(e);   // expect: P6: an answer off the list decides nothing
    }
    // the way a writer keeps to its places (KeptWay, its _step): its operations run nothing of the program; a class
    // off the list whose operation runs the program's code is an event
    struct KeptWay {
        bool pass(const void* p, const ValueOps* ops) { return ops->get_text(p).empty(); }
    };
    struct P6Way {
        bool pass(const void* p, const ValueOps* ops) { return ops->get_text(p).empty(); }
    };
    bool p6_way(const int& r, const ValueOps* ops, KeptWay& w) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        w.pass(e, eo);
        return eo->has_value(e);   // expect: none: the way's operations run nothing of the program
    }
    bool p6_way_other(const int& r, const ValueOps* ops, P6Way& w) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        w.pass(e, eo);
        return eo->has_value(e);   // expect: P6: a class off the list runs the program's code
    }
    // a copy the walk holds (the graph tools' keep of a getter's value, json's held): its place stays; a member's
    // place a pointer names (get_place) lies in the element
    struct GraphViews {
        const void* keep(tracked_ptr<const void> v) { return v.get(); }
    };
    bool p6_graph_kept(const int& r, const ValueOps* ops, GraphViews& gv) {
        const void* v = gv.keep(ops->pointer_of(&r));
        ops->get_text(v).empty();
        return ops->has_value(v);   // expect: none: a copy the walk holds
    }
    bool p6_graph_place(const int& r, const ValueOps* ops, const detail::MapperAccessor& a) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const void* v = a.get_place(a.get_fn, e);
        eo->get_text(v).empty();
        return eo->has_value(v);   // expect: P6: a member's place in the element
    }
    // DESIGN 1536, case 2: a program's own range runs its size(), begin() and iterator in the count, the element by
    // index and the iteration; a container decision of the closed list over the same table decides its class
    bool p6_count_program(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const size_t n = eo->count(e);
        return n && eo->has_value(e);   // expect: P6: a container's count, the program's size()
    }
    bool p6_count_library(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        if (container_class(eo) == ContainerClass::program) return false;
        const size_t n = eo->count(e);
        return n && eo->has_value(e);   // expect: none: the container's class decided
    }
    // DESIGN 1536, cases 1 and 2: core's iteration runs the program's code before it calls back (a key's to_text, a
    // program's range's iterator); a place the callback's context carries, read before any held form; after a check,
    // none
    void p6_entry_each(const int& r, const ValueOps* ops) {
        P6Frame ctx{&r, 0};
        ops->for_each(&r, &ctx, [](void* c, const void* e) -> bool {
            auto& x = *static_cast<P6Frame*>(c);
            return x.p != e;   // expect: P6: a place the callback's context carries
        });
    }
    void p6_entry_key(const int& r, const ValueOps* ops) {
        P6Frame ctx{&r, 0};
        ops->for_each_entry(&r, &ctx, [](void* c, std::string_view, const void* v) -> bool {
            auto* x = static_cast<P6Frame*>(c);
            return x->p != v;   // expect: P6: a key's to_text ran before the entry
        }, false);
    }
    void p6_entry_checked(const int& r, const ValueOps* ops) {
        P6Frame ctx{&r, 0};
        ops->for_each_entry(&r, &ctx, [](void* c, std::string_view, const void* v) -> bool {
            auto& x = *static_cast<P6Frame*>(c);
            p6_check_moved(x.i != 0);
            return x.p != v;   // expect: none: checked first
        }, false);
    }
    // DESIGN 1536, case 3: the end of a getter's entry, whose value dies after the callback (its destructor the
    // program's code); a place a callback reads after the getter ran, captured by reference; a check first, none
    bool p6_getter_end(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        detail::emit_entry(t, en, &r, [](const void*, const ValueOps*) { return true; });
        return eo->has_value(e);   // expect: P6: used after the getter's entry ends
    }
    bool p6_getter_end_again(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        detail::emit_entry(t, en, &r, [](const void*, const ValueOps*) { return true; });
        e = p6_again(here);
        return eo->has_value(e);   // expect: none: found again after the entry
    }
    bool p6_getter_reads(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool same = false;
        detail::emit_entry(t, en, &r, [&](const void* v, const ValueOps*) {
            same = v == e;   // expect: P6: read by a callback entered after the getter
            return true;
        });
        return same;
    }
    bool p6_getter_checked(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool same = false;
        detail::emit_entry(t, en, &r, [&](const void* v, const ValueOps*) {
            p6_check_moved(v == nullptr);
            same = v == e;   // expect: none: checked first
            return true;
        });
        return same;
    }
    // a check under a flag the event sets through a callback that captures it by reference (records' `ran`, set by
    // value_of inside emit's call); a flag nothing sets after the event guards nothing
    bool p6_ran_flag(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool ran = false;
        for (int i = 0; i < 2; ++i) {
            if (ran) {
                p6_check_moved(true);
                ran = false;
            }
            eo->has_value(e);   // expect: none: checked under the flag the getter's callback sets
            detail::emit_entry(t, en, &r, [&](const void*, const ValueOps*) {
                ran = true;
                return true;
            });
        }
        return true;
    }
    bool p6_ran_unset(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool ran = false;
        for (int i = 0; i < 2; ++i) {
            if (ran) {
                p6_check_moved(true);
                ran = false;
            }
            eo->has_value(e);   // expect: P6: the flag nothing sets after the getter
            detail::emit_entry(t, en, &r, [](const void*, const ValueOps*) { return true; });
        }
        return true;
    }
    // core's EntryOrder (DESIGN 1511): sorted_plain gathers the places of a map of the library's keys first, for a
    // callback that runs nothing of the program: one that runs the program's code is listed, one that runs nothing
    // and one under the walk's decision are not; unsorted keeps core's iterator, as for_each; sorted holds each entry;
    // the map's own order with a callback that runs nothing, none, as for_each's (a key's to_text with core's
    // iterator on its own entry is not listed: a stated limit)
    void p6_sorted_plain(const int& r, const ValueOps* ops) {
        ops->for_each_entry_in(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: P6: an entry core gathers in key order
            return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
        }, detail::EntryOrder::sorted_plain);
        ops->for_each_entry_in(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: P6: core's iterator kept, the map's own order
            return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
        }, detail::EntryOrder::unsorted);
        ops->for_each_entry_in(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: none: held by core
            return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
        }, detail::EntryOrder::sorted);
    }
    void p6_sorted_quiet(const int& r, const ValueOps* ops) {
        ops->for_each_entry_in(&r, nullptr, [](void*, std::string_view, const void*) -> bool { return true; }, detail::EntryOrder::sorted_plain);   // expect: none: a callback that runs nothing
        ops->for_each_entry(&r, nullptr, [](void*, std::string_view, const void*) -> bool { return true; }, false);   // expect: none: the map's own order, a callback that runs nothing
    }
    void p6_sorted_decided(const int& r, const ValueOps* ops) {
        if (runs_no_code(ops->key())) {
            ops->for_each_entry_in(&r, const_cast<ValueOps*>(ops), [](void* x, std::string_view, const void* v) -> bool {   // expect: none: under the walk's decision
                return static_cast<const ValueOps*>(x)->inner()->get_text(v).empty();
            }, detail::EntryOrder::sorted_plain);
        }
    }
    // a check's answer is never kept from a reading cut by the depth (three calls down): the check met first under
    // three other calls (arrow's Places::again, found by the reading of package 1517) still checks where it is
    // called directly
    void p6_deep_thrower(bool moved) { p6_check_moved(moved); }
    void p6_deep_check(bool moved) { p6_deep_thrower(moved); }
    void p6_deep_2(bool moved) { p6_deep_check(moved); }
    void p6_deep_1(bool moved) { p6_deep_2(moved); }
    bool p6_deep_first(const void* p, const ValueOps* ops, bool moved) {
        p6_deep_1(moved);
        return ops->has_value(p);
    }
    bool p6_deep_checked(const int& r, const ValueOps* ops, bool moved) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        p6_deep_check(moved);
        return eo->has_value(e);   // expect: none: a check met first too deep to tell
    }
    // a place handed by a reference that is not const is found again and written there (json's `_container_stays`,
    // `written_representation`); handed by value it is read (p6_refind_other)
    bool p6_refind_ref(const void*& p, P6Mark here) noexcept {
        p = p6_again(here);
        return p != nullptr;
    }
    bool p6_by_ref(const int& r, const ValueOps* ops, P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        p6_refind_ref(e, here);
        return eo->has_value(e);   // expect: none: found again through the reference
    }

    // keptRuns keeps no answer read while a caller of it is busy, nor one the depth cut (the review of package 1517,
    // D2, its probe's rv_a and rv_b): rv_a runs the program's code (a callable it is given) after a call of rv_b,
    // which calls rv_a back. rv_first asks of rv_a first, so rv_b is read while rv_a is busy; rv_kept then asks of
    // rv_b. rv_c and rv_d are the same pair asked the other way round
    void rv_b(bool (*hook)(int), int n);
    void rv_a(bool (*hook)(int), int n) {
        rv_b(hook, n);
        if (n) hook(n);
    }
    void rv_b(bool (*hook)(int), int n) {
        if (n > 1) rv_a(hook, n - 1);
    }
    bool rv_first(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        rv_a(hook, 1);
        return eo->has_value(e);   // expect: P6: rv_a runs the program's code
    }
    bool rv_kept(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        rv_b(hook, 2);
        return eo->has_value(e);   // expect: P6: rv_b runs the program's code through rv_a
    }
    void rv_d(bool (*hook)(int), int n);
    void rv_c(bool (*hook)(int), int n) {
        rv_d(hook, n);
        if (n) hook(n);
    }
    void rv_d(bool (*hook)(int), int n) {
        if (n > 1) rv_c(hook, n - 1);
    }
    bool rv_control(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        rv_d(hook, 2);
        return eo->has_value(e);   // expect: P6: rv_d asked first, read whole
    }
    // the depth: a callable called 18 calls down lies past keptRuns' 16 (a stated limit); asked from nearer, the
    // same chain's middle is read whole, whichever walk asks first (dc: the far walk first; ec: the near walk first,
    // whose yes is kept and serves the far walk after it)
    void dc18(bool (*hook)(int)) { hook(1); }
    void dc17(bool (*hook)(int)) { dc18(hook); }
    void dc16(bool (*hook)(int)) { dc17(hook); }
    void dc15(bool (*hook)(int)) { dc16(hook); }
    void dc14(bool (*hook)(int)) { dc15(hook); }
    void dc13(bool (*hook)(int)) { dc14(hook); }
    void dc12(bool (*hook)(int)) { dc13(hook); }
    void dc11(bool (*hook)(int)) { dc12(hook); }
    void dc10(bool (*hook)(int)) { dc11(hook); }
    void dc9(bool (*hook)(int)) { dc10(hook); }
    void dc8(bool (*hook)(int)) { dc9(hook); }
    void dc7(bool (*hook)(int)) { dc8(hook); }
    void dc6(bool (*hook)(int)) { dc7(hook); }
    void dc5(bool (*hook)(int)) { dc6(hook); }
    void dc4(bool (*hook)(int)) { dc5(hook); }
    void dc3(bool (*hook)(int)) { dc4(hook); }
    void dc2(bool (*hook)(int)) { dc3(hook); }
    void dc1(bool (*hook)(int)) { dc2(hook); }
    bool p6_depth_far(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        dc1(hook);
        return eo->has_value(e);   // expect: none: the callable lies past keptRuns' depth
    }
    bool p6_depth_near(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        dc10(hook);
        return eo->has_value(e);   // expect: P6: the chain's middle asked from nearer, its cut answer not kept
    }
    void ec18(bool (*hook)(int)) { hook(1); }
    void ec17(bool (*hook)(int)) { ec18(hook); }
    void ec16(bool (*hook)(int)) { ec17(hook); }
    void ec15(bool (*hook)(int)) { ec16(hook); }
    void ec14(bool (*hook)(int)) { ec15(hook); }
    void ec13(bool (*hook)(int)) { ec14(hook); }
    void ec12(bool (*hook)(int)) { ec13(hook); }
    void ec11(bool (*hook)(int)) { ec12(hook); }
    void ec10(bool (*hook)(int)) { ec11(hook); }
    void ec9(bool (*hook)(int)) { ec10(hook); }
    void ec8(bool (*hook)(int)) { ec9(hook); }
    void ec7(bool (*hook)(int)) { ec8(hook); }
    void ec6(bool (*hook)(int)) { ec7(hook); }
    void ec5(bool (*hook)(int)) { ec6(hook); }
    void ec4(bool (*hook)(int)) { ec5(hook); }
    void ec3(bool (*hook)(int)) { ec4(hook); }
    void ec2(bool (*hook)(int)) { ec3(hook); }
    void ec1(bool (*hook)(int)) { ec2(hook); }
    bool p6_depth_near_first(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        ec10(hook);
        return eo->has_value(e);   // expect: P6: the chain's middle asked first
    }
    bool p6_depth_far_after(const int& r, const ValueOps* ops, bool (*hook)(int)) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        ec1(hook);
        return eo->has_value(e);   // expect: P6: the middle's yes kept, right wherever it was read
    }

    // ---- the limits the page states, each asserted as a row P6 does not give (the review of package 1517, D3) ----
    // a decision of the closed list stops every path that reaches it, whatever step it answers for (here another
    // table's)
    bool p6_decision_other(const int& r, const ValueOps* ops, const ValueOps* other) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        eo->get_text(e).empty();
        if (runs_no_code(other)) return false;
        return eo->has_value(e);   // expect: none: a decision for another table (a stated limit)
    }
    // a callback's read is followed in the order of the source, not by its paths: an assignment on one branch is taken
    // for the place found again on the other
    bool p6_callback_order(const int& r, const ValueOps* ops, const detail::MapperTable& t, const MapperEntry& en,
                           P6Mark here) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        bool same = false;
        detail::emit_entry(t, en, &r, [&](const void* v, const ValueOps*) {
            if (v == nullptr)
                e = p6_again(here);
            else
                same = v == e;   // expect: none: the other branch's assignment read first (a stated limit)
            return true;
        });
        return same;
    }
    // a place reached under a second name, and one in a field of `this`
    bool p6_two_names(const int& r, const ValueOps* ops) {
        const ValueOps* eo = nullptr;
        const void* e = ops->element_of(&r, 0, &eo);
        const void* const* name = &e;
        eo->get_text(e).empty();
        return eo->has_value(*name);   // expect: none: the place under a second name (a stated limit)
    }
    struct P6Self {
        const void* _p = nullptr;   // expect: P2: a void* field, listed by P2 beside P6
        bool p6_self(const int& r, const ValueOps* ops) {
            const ValueOps* eo = nullptr;
            _p = ops->element_of(&r, 0, &eo);
            eo->get_text(_p).empty();
            return eo->has_value(_p);   // expect: none: a place in a field of this (a stated limit)
        }
    };
    // a count handed in as a parameter is no count of the table: kept across the program's code unseen
    bool p6_count_param(const int& r, const ValueOps* ops, size_t n) {
        const ValueOps* eo = nullptr;
        for (size_t i = 0; i < n; ++i) {   // expect: none: a count handed in as a parameter (a stated limit)
            const void* e = ops->element_of(&r, i, &eo);
            eo->get_text(e).empty();
        }
        return true;
    }
    // a place handed to core's filling operation, which runs the program's code (an element's setter, a key's
    // from_text, a comparison) before it writes through the place (the readers' views D1, the open values D1)
    bool p6_core_fill(int& r, const ValueOps* ops, detail::MoreFn more, detail::ReadFn read) {
        const ValueOps* eo = nullptr;
        void* m = ops->element(&r, 0, &eo);
        return eo->read_elements(m, nullptr, more, read, nullptr);   // expect: none: core writes through the place inside the call (a stated limit)
    }
}
