//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/string.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// The attributes written as the two handlers write them. The text handler
// (slog's TextHandler): ` key=value`, a group's name before its keys with a
// dot (`req.id=5`), a value quoted when it has to be. The JSON handler
// (JSONHandler): `,"key":value`, a group an object. A type described by
// its fields is a group of them; a field that is a container, a variant
// or a json is Go's KindAny: %+v in text ([a b], map[k:v], {f:v}), what
// json.Marshal writes in JSON.
namespace sgcl::inline v1::slog::detail {
    struct Redact;

    using sgcl::detail::FieldAccess;
    using sgcl::detail::MapperEntry;
    using sgcl::detail::MapperTable;
    using sgcl::detail::ValueKind;
    using sgcl::detail::ViewLink;

    // How deep a value of the program is followed (a cycle of pointers):
    // the rest is written as "..." in text and fails in JSON, as a cycle
    // fails json.Marshal; a described type (a Record) under MaxDepth
    // others is left out, as an empty group is. A group of the program's
    // own (slog::group, a logger's group) is finite and followed whole:
    // the depth counts the Records above a value, not the groups
    inline constexpr int MaxDepth = 64;

    // The described values (Records) on the way from an attribute down to
    // the one being written, and in go_text and json_any the targets of
    // the pointers being followed: their addresses and their types (a
    // Record held by value at its parent's address is another type). One
    // node on the stack of each level. A value already on the way is a
    // cycle of pointers (a list's prev and next, a tree's parent): written
    // as "..." in text and as the cycle's error in JSON, so that the work
    // is linear in what is written. The depth alone bounded the length of
    // a path, not their number: two ways back at every level were 2^64
    // paths (audit io-rest 2). A shared DAG is followed as Go's
    // json.Marshal follows it. A value a getter returned is on the way by
    // the place the getter gave (DESIGN 1522, the re-review's N1): a value
    // walked from the walk's copy of it (with_held) is a node of the copy's
    // address and of that place (alt), so that a getter handing out a place
    // on the way again is seen before anything is copied
    struct RecordPath {
        const void* p = nullptr;
        const void* ops = nullptr;
        const RecordPath* up = nullptr;
        const void* alt = nullptr;
        const void* alt_ops = nullptr;

        SGCL_API bool holds(const void* q, const void* o) const noexcept;
    };

    // The attributes of the call, where a logger's own kept as a tree
    // have a Splice for them (a record handed to a handler of the program);
    // and the logger's redaction (options::redact), which a value read by
    // a handler (text(), json(), as_group(), as_string()) looks into: a
    // container's keys, a described type's fields in it, a document's
    // member names (DESIGN 1005). Set only in a record the logging call
    // hands out, valid for the call as the record is (the logger's state
    // keeps the list); a copy (clone()) is made with the look done and
    // keeps none
    struct Tail {
        const Attr* a = nullptr;
        size_t n = 0;
        const Redact* redact = nullptr;
    };

    // The characters of a string field without a copy (string,
    // std::string), or its text made (a type with to_text), into keep
    SGCL_API std::string_view chars_of(const void* p, const ValueOps* ops, string& keep);

    // The name of an enum's value, when the field gives names and the
    // value has one
    SGCL_INLINE_HOT bool enum_name(const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, std::string_view& name) {
        if (!l || !f || !f->names_count) {
            return false;
        }
        int64_t i = ops->get_int(p);
        if (i < 0 || uint64_t(i) >= f->names_count) {
            return false;
        }
        name = FieldAccess::name(*l, *f, size_t(i));
        return true;
    }

    // The value of a field as an attribute's: the kinds that are data
    // become the value's own, a described type a Record (a group), the
    // rest Any; views the views in force (the call's, the entries' above):
    // a value a view gives a value form is its text, a scalar a view gives
    // representations a Record of them. A Record or an Any found through
    // an optional held by value (after the last pointer on the way: a
    // pointer's object stays while a frame names it) is kept at that
    // optional, which the program's code may empty while the value is
    // written (DESIGN 1522): an Any's walk follows the optional itself, a
    // Record is marked KeptThrough and found again through it
    SGCL_API void field_value(Value& v, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, string& keep,
                              const ViewLink* views = nullptr);

    //--------------------------------------------------------------------
    // The program's code changing the value while it is written (DESIGN
    // 1522). A Record's count, which a Record does not use otherwise,
    // tells how it is reached: KeptThrough, kept at the optional holding
    // it (field_value); KeptBelow, under a Record so kept. Only such a
    // Record's walk looks at the optionals on its way, a thread's chain of
    // them (KeptNode, one on the stack of each Record kept at one); every
    // other Record's walk reads nothing more. The walks of go_text and
    // json_any look at the chain only after the program's code ran in them
    //--------------------------------------------------------------------
    inline constexpr uint32_t KeptThrough = 1;
    inline constexpr uint32_t KeptBelow = 2;
    inline constexpr uint32_t Kept = KeptThrough | KeptBelow;
    // Two more marks of a Record's count (DESIGN 1522, the re-review's N1):
    // Held, a Record walked from the walk's copy of a getter's value, the
    // place the getter gave on the thread's chain of copies (HeldNode),
    // which path_below puts on the way beside the copy; Cycle, a Record
    // whose place a getter gave while it was on the way down, which every
    // writer writes as a cycle (on_path)
    inline constexpr uint32_t Held = 4;
    inline constexpr uint32_t Cycle = 8;

    // An optional on the way to a Record being written: the optional (its
    // operations), and the value it held when the walk came to it
    struct KeptNode {
        const void* holder = nullptr;
        const ValueOps* ops = nullptr;
        const void* data = nullptr;
        const KeptNode* up = nullptr;
    };

    // The value an optional (of optionals) holds now, and its operations;
    // false: one of them is empty
    SGCL_API bool kept_value(const void* holder, const ValueOps* ops, const void*& p, const ValueOps*& o) noexcept;

    // The thread's chain: a node put on it and taken off (the walk of a
    // Record kept at an optional, around it), and whether every optional
    // on it still holds the value it held
    SGCL_API void kept_push(KeptNode& n) noexcept;
    SGCL_API void kept_pop(const KeptNode& n) noexcept;
    SGCL_API bool kept_intact() noexcept;

    // What a Record's walk gives in place of the rest of its fields when
    // it finds the value changed (DESIGN 1522, 1529): an attribute keyed
    // by ChangedKey itself, its value the error's text (changed_value);
    // the writers and the copy of the group put the text in the group's
    // place, from where its value begins (changed_mark); a handler's
    // as_group() of a value changed at its top gets that one attribute
    SGCL_API extern constinit const char ChangedKey[7];
    SGCL_API void changed_value(Value& v) noexcept;
    SGCL_API void changed_attr(Attr& a) noexcept;

    SGCL_INLINE_HOT bool changed_mark(const Attr& a) noexcept {
        return a.key == ChangedKey;
    }

    // Whether a value of o is written as one datum without the program's
    // code: a number, a truth, a string, an enum, a document, each a kind
    // core marks as running none of it whatever the type (ValueOps::
    // calls_program false in every branch of make_value_ops that gives the
    // kind, DESIGN 1511: no load of the mark per field), no view in force
    // for its type. What holds elements or fields answers by writes_plain
    // (src/slog/detail/render.cpp)
    SGCL_INLINE_HOT bool plain_value(const ValueOps* o, const ViewLink* views) noexcept {
        switch (o->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::string:
            case ValueKind::enumeration:
            case ValueKind::json:
                return !views || !sgcl::detail::find_view(views, o);
            default:
                return false;
        }
    }

    // Whether reading v (a Record, a value of kind any) runs none of the
    // program's code, by core's marks (writes_plain, src/slog/detail/
    // render.cpp): a hook's scan of a record holding nothing else needs no
    // copy first (src/slog/redact.cpp)
    SGCL_API bool reads_plain(const Value& v);

    // What attributes hold at any depth of their groups, the tail (a
    // logger's own, kept as a tree) looked at once: values, a Record or a
    // value of kind any, whose walks read the thread's chains (WalkChains);
    // code, a value whose reading runs the program's code (a Record or an
    // Any that is not reads_plain, a value that writes itself), asked only
    // with code_too. One look at each attribute where it lies; a group
    // inside a group on an explicit stack (src/slog/detail/render.cpp)
    struct AttrsHold {
        bool values = false;
        bool code = false;
    };

    SGCL_API AttrsHold attrs_hold(const Attr* a, size_t n, const Tail& t, bool code_too);

    // Whether a value's emptiness test (omit_empty, core's
    // ValueOps::is_empty) runs none of the program's code: a truth, an
    // integer and a float compare with T{} by the language's own == (no
    // operator of the program takes only built-in types), a string asks
    // its own empty(), an optional and a pointer their own test of
    // holding, a fixed array its count (a constant), the library's and
    // std's containers (own_iteration) their own empty(), an enum its
    // underlying value, never an operator== the program declares for it
    // (core's is_empty since DESIGN 1650, #64; before it an enum's test
    // was the program's code to every walk, DESIGN 1544); every other
    // kind asks the type's own empty() or its == T{}
    SGCL_INLINE_HOT bool empty_plain(const ValueOps* o) noexcept {
        switch (o->kind) {
            case ValueKind::boolean:
            case ValueKind::signed_integer:
            case ValueKind::unsigned_integer:
            case ValueKind::floating:
            case ValueKind::enumeration:
            case ValueKind::string:
            case ValueKind::optional:
            case ValueKind::pointer:
            case ValueKind::fixed:
                return true;
            case ValueKind::sequence:
            case ValueKind::set:
            case ValueKind::map:
                return o->own_iteration;
            default:
                return false;
        }
    }

    // The described value a Record writes, and its operations: false when
    // an optional on its way no longer holds what it held (the thread's
    // chain looked at first, the outermost first; then the Record's own)
    SGCL_INLINE_HOT bool record_of(const Value& v, const void*& p, const ValueOps*& o) noexcept {
        if (!(v.count & Kept)) [[likely]] {
            p = v.obj.p;
            o = v.obj.ops;
            return true;
        }
        if (!kept_intact()) {
            return false;
        }
        if (!(v.count & KeptThrough)) {
            p = v.obj.p;
            o = v.obj.ops;
            return true;
        }
        return kept_value(v.obj.p, v.obj.ops, p, o);
    }

    // A getter's value that runs the program's code (not plain): the
    // getter may return a reference to a place below a holder the walk
    // never stood in (an element of a vector member, an optional member's
    // value), which that code may change (the review of package 1522, D1),
    // or to a place already on the way down (a cycle; the re-review's N1).
    // with_held calls the getter for the place it gives and hands f the
    // value, f(v, o, from, place):
    //   - Temporary: a value the getter made, a local of the getter's call
    //     (it lies between the stack pointer read before the call and the
    //     one read in the callback): nothing of the program reaches it, and
    //     it is walked where it lies, inside the call, alive for the walk;
    //   - Cycle: a place on the way (path), written as a cycle, nothing
    //     copied;
    //   - Copy: a place the program keeps, copied into a managed object the
    //     walk holds while f writes it (MapperAccessor::hold, which calls
    //     the getter a second time), v the copy, place the getter's place;
    //     ready() first, false ending the entry (a kept walk's look at its
    //     optionals: the record the getter is called on again);
    //   - Place: a place the program keeps whose value cannot be copied,
    //     walked where it lies (the stated limit; core's mark of a getter
    //     that returns a reference would lift it, package 1511).
    // Out of line: a tracked_ptr in a walk's own frame would cost every
    // record its construction and destruction, a getter or not
    enum class HeldFrom : uint8_t { Temporary, Cycle, Copy, Place };

    SGCL_INLINE_HOT bool held_entry(const MapperEntry& e, const ViewLink* views) noexcept {
        return !plain_value(e.ops, views);
    }

    // Whether a place a getter's callback is given lies in the frames of
    // the getter's call: below the stack pointer the caller read before it
    // and above the callback's own (the stack grows down on every target;
    // a local on a sanitizer's fake stack is read as a place the program
    // keeps, which costs a copy and changes nothing written)
    SGCL_INLINE_HOT bool getter_made(const void* v, uintptr_t outer) noexcept {
        const uintptr_t here = sgcl::detail::os::stack_pointer();
        return uintptr_t(v) > here && uintptr_t(v) < outer;
    }

    template<class Ready, class F>
    SGCL_NOINLINE bool with_held(const MapperTable& t, const MapperEntry& e, const void* p, const RecordPath* path, Ready&& ready, F&& f) {
        const uintptr_t outer = sgcl::detail::os::stack_pointer();
        auto emit = [&](const void* v, const ValueOps* o) -> bool {
            if (getter_made(v, outer)) {
                return f(v, o, HeldFrom::Temporary, v);
            }
            if (path && path->holds(v, o)) {
                return f(v, o, HeldFrom::Cycle, v);
            }
            const sgcl::detail::MapperAccessor& a = t.accessors[e.accessor - 1];
            if (!a.hold) {
                return f(v, o, HeldFrom::Place, v);
            }
            if (!ready()) {
                return false;
            }
            const tracked_ptr<const void> h = a.hold(a.get_fn, p);
            return f(h.get(), o, HeldFrom::Copy, v);
        };
        return sgcl::detail::emit_entry(t, e, p, emit);
    }

    // The thread's chain of the copies being written by the Record walk: a
    // copy's address and the place its getter gave, put on it while the
    // copy's attribute is handed on (held_push, held_pop: the writer below
    // takes the place onto the way, held_alias)
    struct HeldNode {
        const void* copy = nullptr;
        const void* place = nullptr;
        const ValueOps* ops = nullptr;
        const HeldNode* up = nullptr;
    };

    SGCL_API void held_push(HeldNode& n) noexcept;
    SGCL_API void held_pop(const HeldNode& n) noexcept;
    SGCL_API void held_alias(const void* copy, RecordPath& here) noexcept;

    class HeldScope {
    public:
        SGCL_INLINE_HOT HeldScope(const void* copy, const void* place, const ValueOps* ops) noexcept
        : _n{copy, place, ops, nullptr} {
            held_push(_n);
        }

        HeldScope(const HeldScope&) = delete;
        HeldScope& operator=(const HeldScope&) = delete;

        SGCL_INLINE_HOT ~HeldScope() {
            held_pop(_n);
        }

    private:
        HeldNode _n;
    };

    // The attribute of an entry whose getter gave a place on the way: a
    // Record marked Cycle, which the writers write as a cycle
    SGCL_INLINE_HOT void cycle_value(Value& v, const void* p, const ValueOps* o) noexcept {
        v.kind = Kind::Record;
        v.count = Cycle;
        v.view = nullptr;
        v.obj.p = p;
        v.obj.ops = o;
    }

    // What the thread's chains are while a record of the program is
    // rendered, read or scanned (DESIGN 1522, the re-review's N2): saved
    // and emptied on entry, given back on exit, so that a log call the
    // program's code makes inside a walk looks at none of that walk's
    // optionals; a value of kind any or a Record found under a Record kept
    // at an optional (KeptBelow) keeps them, its place lying in what they
    // hold (a hook reading the leaf it was given)
    class SGCL_API WalkChains {
    public:
        // Nothing saved nor emptied: for a record handed to a handler of the
        // program whose attributes hold no Record and no value of kind any
        // (attrs_hold), whose scan and copy read neither chain, so that it
        // reads no thread_local there (DESIGN 1544)
        struct Skip {};

        explicit WalkChains(bool keep = false) noexcept;

        explicit WalkChains(Skip) noexcept
        : _kept(nullptr), _held(nullptr), _cleared(false) {}

        WalkChains(const WalkChains&) = delete;
        WalkChains& operator=(const WalkChains&) = delete;
        ~WalkChains();

        static bool kept_below(const Value& v) noexcept {
            return (v.kind == Kind::Record || v.kind == Kind::Any) && (v.count & KeptBelow);
        }

    private:
        const void* _kept;
        const void* _held;
        bool _cleared;   // the chains emptied here, given back by the destructor
    };

    // The table of a record: the view in force for its type, else its
    // default view (nullptr: it has none). The list of a type described
    // object by object is made in list, which the caller keeps outside the
    // walk's frames (a walk as deep as MaxDepth fits a small stack: a
    // field_list is about 2 KB); a type described once needs none
    SGCL_API const MapperTable* record_table_for(const void* p, const ValueOps* ops, const ViewLink* views, std::unique_ptr<field_list>& list);

    // One entry of a described value as an attribute, to f (empty and
    // omit_empty: left out); below the views in force under it
    template<class F>
    void field_attr(const MapperEntry& info, const void* v, const ValueOps* o, const MapperTable* t, const ViewLink* below, F& f) {
        if ((info.flags & sgcl::detail::OmitEmpty) && o->is_empty(v)) {
            return;
        }
        Attr a;
        a.key = info.name.data();
        a.key_n = info.name.size();
        string keep;
        field_value(a.value, v, o, t, &info, keep, below);
        f(a);
    }

    // The same for a getter's value that is not plain, as with_held gives
    // it: a place on the way a Record marked Cycle; a copy's Record marked
    // Held, the place its getter gave on the thread's chain while f writes
    // it (path_below puts it on the way beside the copy)
    template<class F>
    SGCL_NOINLINE void held_attr(const MapperEntry& info, const void* v, const ValueOps* o, const MapperTable* t, const ViewLink* below, HeldFrom from,
                                 const void* place, F& f) {
        if ((info.flags & sgcl::detail::OmitEmpty) && o->is_empty(v)) {
            return;
        }
        Attr a;
        a.key = info.name.data();
        a.key_n = info.name.size();
        if (from == HeldFrom::Cycle) {
            cycle_value(a.value, v, o);
            f(a);
            return;
        }
        string keep;
        field_value(a.value, v, o, t, &info, keep, below);
        if (from == HeldFrom::Copy && a.value.kind == Kind::Record) {
            a.value.count |= Held;
            const HeldScope held(v, place, o);
            f(a);
            return;
        }
        f(a);
    }

    // The walk of for_each_field over a Record kept at an optional or
    // under one: the record found through the optional, the optional on
    // the thread's chain while its fields are written, and the chain
    // looked at before a field is read after the program's code ran (a
    // describe, a getter, an emptiness test, a text form, a value below
    // the field written); a changed one ends the fields with changed_attr
    template<class F>
    SGCL_NOINLINE void for_each_kept_field(const Value& rv, const RecordPath* path, F& f) {
        const void* p = nullptr;
        const ValueOps* ops = nullptr;
        if (!record_of(rv, p, ops)) {
            Attr e;
            changed_attr(e);
            f(e);
            return;
        }
        struct Scope {
            KeptNode node;
            bool pushed;
            ~Scope() {
                if (pushed) {
                    kept_pop(node);
                }
            }
        } scope{KeptNode{rv.obj.p, rv.obj.ops, p, nullptr}, (rv.count & KeptThrough) != 0};
        if (scope.pushed) {
            kept_push(scope.node);
        }
        std::unique_ptr<field_list> list;
        const MapperTable* t = record_table_for(p, ops, rv.view, list);
        if (!t) {
            return;   // a record no view reaches: a group of nothing
        }
        bool ran = ops->per_object;   // its describe
        bool gone = false;
        auto changed = [&] {
            gone = true;
            Attr e;
            changed_attr(e);
            f(e);
        };
        for (const MapperEntry& info : *t) {
            if (info.flags & sgcl::detail::NoGet) {
                continue;
            }
            if (ran && !kept_intact()) {
                changed();
                return;
            }
            ViewLink here;
            const ViewLink* below = sgcl::detail::entry_views(rv.view, *t, info, here);
            const bool got = info.flags & sgcl::detail::GetsThrough;
            ran = got;
            // from: Place for a member; for a getter's value as with_held
            // gives it (a plain one read where the getter gave it)
            auto emit = [&](const void* v, const ValueOps* o, HeldFrom from, const void* place) -> bool {
                if (got && from != HeldFrom::Copy && !kept_intact()) {   // the getter's: the record looked at before its value is read (a copy's before the copy)
                    changed();
                    return false;
                }
                if (info.flags & sgcl::detail::OmitEmpty) {
                    if (!empty_plain(o)) {
                        const bool empty = o->is_empty(v);
                        if (!kept_intact()) {
                            changed();
                            return false;
                        }
                        if (empty) {
                            return true;
                        }
                    } else if (o->is_empty(v)) {
                        return true;
                    }
                }
                Attr a;
                a.key = info.name.data();
                a.key_n = info.name.size();
                ran = true;   // its writer may run the program's code: a text form, a value below, the program's hook
                if (from == HeldFrom::Cycle) {
                    cycle_value(a.value, v, o);
                    f(a);
                    return true;
                }
                string keep;
                field_value(a.value, v, o, t, &info, keep, below);
                if (from == HeldFrom::Copy && a.value.kind == Kind::Record) {
                    a.value.count |= Held;
                    const HeldScope held(v, place, o);
                    f(a);
                    return true;
                }
                if (from == HeldFrom::Place && (a.value.kind == Kind::Record || a.value.kind == Kind::Any)) {
                    a.value.count |= KeptBelow;   // its place may lie in what the optional holds (a reader of it keeps the chain: WalkChains)
                }
                f(a);
                return true;
            };
            if (!got) [[likely]] {
                emit(info.at(p), info.ops, HeldFrom::Place, nullptr);
            } else if (held_entry(info, below)) {
                with_held(*t, info, p, path, [&] {
                    if (!kept_intact()) {   // the getter emptied an optional holding the record: not called on it again
                        changed();
                        return false;
                    }
                    return true;
                }, emit);
            } else {
                sgcl::detail::emit_entry(*t, info, p, [&](const void* v, const ValueOps* o) { return emit(v, o, HeldFrom::Place, v); });
            }
            if (gone) {
                return;
            }
        }
        if (ran && !kept_intact()) {   // changed by its last field: the whole group the error's text, as for any field
            changed();
        }
    }

    // Every entry of a described value (rv: a Record, its views) as an
    // attribute, to f: of the view in force for its type, else of its
    // default view (the ones marked omit_empty and empty left out, a
    // mapper's write-only ones too). An entry's view stays in force over
    // what is under it, the call's too, at any depth: a view never falls
    // back to a type's default view below a record of another type. path:
    // the way down to rv's fields, rv on it (a getter giving a place on it
    // is a cycle)
    template<class F>
    void for_each_field(const Value& rv, const RecordPath* path, F&& f) {
        if (rv.count & Kept) [[unlikely]] {   // KeptThrough, KeptBelow
            for_each_kept_field(rv, path, f);
            return;
        }
        const void* p = rv.obj.p;
        std::unique_ptr<field_list> list;
        const MapperTable* t = record_table_for(p, rv.obj.ops, rv.view, list);
        if (!t) {
            return;   // a record no view reaches: a group of nothing
        }
        for (const MapperEntry& info : *t) {
            if (info.flags & sgcl::detail::NoGet) {
                continue;
            }
            ViewLink here;
            const ViewLink* below = sgcl::detail::entry_views(rv.view, *t, info, here);
            if (!(info.flags & sgcl::detail::GetsThrough)) [[likely]] {
                field_attr(info, info.at(p), info.ops, t, below, f);
                continue;
            }
            if (held_entry(info, below)) {
                with_held(*t, info, p, path, [] { return true; }, [&](const void* v, const ValueOps* o, HeldFrom from, const void* place) {
                    held_attr(info, v, o, t, below, from, place, f);
                    return true;
                });
                continue;
            }
            auto emit = [&](const void* v, const ValueOps* o) -> bool {
                field_attr(info, v, o, t, below, f);
                return true;
            };
            sgcl::detail::emit_entry(*t, info, p, emit);
        }
    }

    SGCL_INLINE_HOT bool is_groupish(const Value& v) noexcept {
        return v.kind == Kind::Group || v.kind == Kind::Record;
    }

    // Whether a value at depth (the Records above it) is past the limit
    SGCL_INLINE_HOT bool too_deep(const Value& v, int depth) noexcept {
        return v.kind == Kind::Record && depth > MaxDepth;
    }

    // Whether a value is a Record already on the way down to it: a cycle
    SGCL_INLINE_HOT bool on_path(const Value& v, const RecordPath* path) noexcept {
        if (v.kind != Kind::Record) {
            return false;
        }
        if (v.count & Cycle) [[unlikely]] {
            return true;   // its place given by a getter while it was on the way
        }
        if (!path) {
            return false;
        }
        const void* p = nullptr;
        const ValueOps* o = nullptr;
        return record_of(v, p, o) && path->holds(p, o);
    }

    // The way below a group: the group itself added when it is a Record
    SGCL_INLINE_HOT const RecordPath* path_below(const Value& v, const RecordPath* path, RecordPath& here) noexcept {
        const void* p = nullptr;
        const ValueOps* o = nullptr;
        if (v.kind != Kind::Record || !record_of(v, p, o)) {
            return path;
        }
        here = RecordPath{p, o, path};
        if (v.count & Held) [[unlikely]] {
            held_alias(v.obj.p, here);   // the place its getter gave, beside the copy
        }
        return &here;
    }

    // The depth of the attributes of a group at depth
    SGCL_INLINE_HOT int child_depth(const Value& v, int depth) noexcept {
        return depth + (v.kind == Kind::Record);
    }

    // Every attribute of a group, the call's in place of a Splice; path:
    // the way below the group (path_below)
    template<class F>
    void for_each_child(const Value& v, const Tail& t, const RecordPath* path, F&& f) {
        if (v.kind == Kind::Record) {
            for_each_field(v, path, f);
            return;
        }
        for (uint32_t i = 0; i < v.count; ++i) {
            const Attr& a = v.g[i];
            if (a.value.kind == Kind::Splice) {
                for (size_t k = 0; k < t.n; ++k) {
                    f(t.a[k]);
                }
            } else {
                f(a);
            }
        }
    }

    // A group of no attributes, or of empty groups only (a described type
    // past the limit among them): left out, as slog leaves it
    // (a Record on the way, a cycle, is written, so not empty)
    SGCL_API bool group_empty(const Value& v, const Tail& t, int depth = 0, const RecordPath* path = nullptr);

    //--------------------------------------------------------------------
    // Go's %+v of a value of the program (the text of KindAny). With a
    // redaction (options::redact), the value under a map's key, a
    // described type's field (one inside a container) or a document's
    // member whose name is on the list is written as [REDACTED]: one look
    // per key, only with a list
    //--------------------------------------------------------------------
    SGCL_API void go_text(Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth, const RecordPath* path = nullptr,
                          const ViewLink* views = nullptr, const Redact* redact = nullptr);

    struct GoTextCtx {
        Buf* b;
        const ValueOps* ops;
        int depth;
        bool first;
        const RecordPath* path;
        const ViewLink* views;
        const Redact* redact;
    };

    //--------------------------------------------------------------------
    // json.Marshal of a value of the program (the JSON of KindAny), the
    // redaction as go_text's
    //--------------------------------------------------------------------
    struct JsonFail {
        bool failed = false;
        bool cycle = false;
        bool valueless = false;   // a variant valueless by an exception
        bool changed = false;     // the program's code changed the value while it was written (DESIGN 1522)
        double value = 0;
    };

    SGCL_API bool json_any(Buf& b, const void* p, const ValueOps* ops, const MapperTable* l, const MapperEntry* f, int depth, JsonFail& fail,
                         const RecordPath* path = nullptr, const ViewLink* views = nullptr, const Redact* redact = nullptr);

    struct JsonAnyCtx {
        Buf* b;
        const ValueOps* ops;
        int depth;
        bool first;
        JsonFail* fail;
        const RecordPath* path;
        const ViewLink* views;
        const Redact* redact;
    };

    // What slog writes in place of a value json.Marshal refused
    SGCL_API void json_error(Buf& b, const JsonFail& fail) noexcept;

    //--------------------------------------------------------------------
    // Redaction and the attribute hook (options::redact, replace_attr;
    // DESIGN 625)
    //--------------------------------------------------------------------
    // The keys whose values are written as [REDACTED], compiled: a key
    // longer than the longest held is no one at once; else a table of 64
    // words by the key's length (mod 64), a bit per its first and last
    // characters (case aside) rejects nearly every other key in one load
    // and a test; what passes is compared without case against the keys of
    // its length. Any number of keys, of any length
    struct Redact {
        uint64_t filter[64] = {};
        size_t longest = 0;
        // plain: the keys the program redacts, its configuration (DESIGN 886)
        std::vector<std::string> keys;   // lowered, by length

        // A key's bit in the word of its length: its two ends, ASCII
        // letters folded (| 0x20 leaves a lowered key's own bytes as they are)
        SGCL_INLINE_HOT static unsigned bit(const char* k, size_t n) noexcept {
            return ((uint8_t(k[0]) | 0x20u) + (uint8_t(k[n - 1]) | 0x20u)) & 63u;
        }

        // Whether a key is one of the set: the length, the filter, then the compare
        SGCL_INLINE_HOT bool hit(const char* k, size_t n) const noexcept {
            if (n - 1 >= longest) [[likely]] {
                return false;   // empty, or past the longest key the set holds
            }
            if (!((filter[n & 63] >> bit(k, n)) & 1)) [[likely]] {
                return false;
            }
            return matches(k, n);
        }

        SGCL_API bool matches(const char* k, size_t n) const noexcept;
    };

    // What a redacted value is written as
    inline constexpr std::string_view Redacted = "[REDACTED]";

    // A group (a described type, a view) under a key on the list as the
    // one attribute it is written as: the key, [REDACTED]
    SGCL_API Attr redacted_group(const Attr& a) noexcept;

    // A group the program's code changed while it was written as the one
    // attribute it is written as: its key (an inline group's: "!ERROR"),
    // the error's text (DESIGN 1522, 1529)
    SGCL_API Attr changed_group(const Attr& a) noexcept;

    // A group's name on the way to an attribute (slog::attr_path's)
    struct GroupName {
        const char* p;
        size_t n;
    };

    // The hook's answer for one attribute: its verdict, the attribute it
    // gave (kept by `keep`), or the text of what it threw
    struct HookOutcome {
        enum class kind : uint8_t { allow, deny, replace, threw } k = kind::allow;
        const Attr* replacement = nullptr;
        tracked_ptr<const void> keep;
        std::string error;
    };

    struct Lines;

    // The hook of options::replace_attr called on an attribute (the groups
    // in Lines::groups): src/slog/redact.cpp, where the hook's types are
    SGCL_API HookOutcome call_hook(const Lines& w, const Attr& a);

    //--------------------------------------------------------------------
    // The handlers' attributes
    //--------------------------------------------------------------------
    // The line and the buffers the values are made in on the way to it
    struct Lines {
        Buf line;       // the record
        Buf tmp;        // a value's text before it is quoted
        Buf prefix;     // the text handler's group prefix ("req.")
        // The logger's redaction and hook while a record (or a with()) is
        // written; the groups entered, for the hook's path (a list of the
        // writer's own, set with the hook: a record without one constructs
        // and destroys nothing more)
        const Redact* redact = nullptr;
        const void* hook = nullptr;
        std::vector<GroupName>* groups = nullptr;

        // What a thread keeps between records (DESIGN 561 (2)): the room
        // of a record past it given back once the record is written
        static constexpr size_t Keep = size_t(64) << 10;

        SGCL_INLINE_HOT void release_large() noexcept {
            line.release_above(Keep);
            tmp.release_above(Keep);
            prefix.release_above(Keep);
        }
    };

    // A value that writes itself, into tmp
    SGCL_API std::string_view formatted(Buf& tmp, const Value& v);

    // A document's text (Kind::Document): its to_string(), compact, after
    // the redaction's look at its member names (null: none), O(n) in the
    // document either way (render.cpp: redacted_document)
    SGCL_API string document_text(const Value& v, const Redact* redact);

    SGCL_API void text_value(Lines& w, const Value& v);

    // prefix + key, quoted as one text when either part needs it
    SGCL_API void text_key(Buf& b, const Buf& prefix, const char* key, size_t n) noexcept;

    SGCL_API bool text_attr(Lines& w, const Attr& a, const Tail& t, int depth = 0, const RecordPath* path = nullptr);

    SGCL_API bool text_attrs(Lines& w, const Attr* a, size_t n, const Tail& t = Tail{});

    // One attribute, ` key=value`, or a group's attributes under its
    // name; false when nothing was written
    SGCL_API bool text_attr(Lines& w, const Attr& a, const Tail& t, int depth, const RecordPath* path);

    SGCL_API void json_value(Lines& w, const Value& v);

    SGCL_API bool json_attr(Lines& w, const Attr& a, bool& first, const Tail& t, int depth = 0, const RecordPath* path = nullptr);

    SGCL_API bool json_attrs(Lines& w, const Attr* a, size_t n, bool& first, const Tail& t = Tail{});

    // One attribute, `"key":value` after a comma unless first, or a
    // group as an object (a group without a name: its attributes inline)
    SGCL_API bool json_attr(Lines& w, const Attr& a, bool& first, const Tail& t, int depth, const RecordPath* path);
}
