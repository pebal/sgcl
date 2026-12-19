//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/family.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <new>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

// A type's fields as named values, described outside the type, as many
// times as a program needs: mapper_view<T> reads them (a view: several of
// one type, computed fields, types one cannot touch), mapper<T> also writes
// them (setters, with logic). describe(field_list&) stays the shortest way
// to give a type its default view, which mapper_view<T>() is.
//
//     auto public_view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}});
//     json::stringify(u, public_view);            // {"id":7,"name":"Ala"}
//     auto form = mapper<account>({{"email", set_email, &account::email}});
//     json::parse(text, form);                     // the setter checks the e-mail
//
// The formats (json, xml, csv, protobuf, cbor, slog, http's binding,
// settings and the tools over describe) take a view or a mapper beside the
// value; the view of a call applies to every T the value reaches.
//
// How it works: a view is one word, a tracked pointer to its state, which
// is made in the constructor and never changes (copies share it; a move is
// a copy). The state is a table of entries (detail::MapperTable), the same
// a type's default view has: an entry made from a member is an offset, read
// and written in place; one made from a getter or a setter goes through the
// function, kept in a managed closure of its own. The offsets of a view's
// members are found on one object of T made by default when the view is
// made; a type without a default constructor reads and writes its members
// through the member pointers instead.
namespace sgcl::inline v1 {
    template<class T>
    class mapper_view;

    template<class T>
    class mapper;

    // The options of one entry: field_list::field's chain as one struct, the
    // same names. By name: {.required = true, .min = 0, .max = 150}
    struct field_options {
        bool required = false;          // reading: missing → missing_field
        bool omit_empty = false;        // writing: passed over when empty
        bool quoted = false;            // a number or a boolean as a string: "12"
        bool attribute = false;         // XML: an attribute of the element
        bool text = false;              // XML: the element's text
        vector<string> names;           // an enum's names; a variant's alternatives (with tag: tagged)
        string tag;                     // a variant: the key of the tag
        uint32_t number = 0;            // protobuf, CBOR graphs: the field's number
        bool zigzag = false;            // protobuf: sint32/sint64
        bool fixed = false;             // protobuf: fixed32/64, sfixed32/64
        bool unpacked = false;          // protobuf: a repeated number, not packed
        vector<uint32_t> oneof;         // protobuf oneof: the alternatives' numbers (names in .names)
        optional<double> min;           // constraints (JSON's typed reads, validate)
        optional<double> max;
        size_t min_length = 0;
        size_t max_length = SIZE_MAX;
        string pattern;                 // txt::regex, found anywhere
        vector<string> one_of;
    };

    // What a get, a set or a make of a view or a mapper says went wrong
    class SGCL_TYPE_VISIBLE mapper_error {
    public:
        using families = sgcl::families<family::error>;
        enum class reason : uint8_t {
            unknown_field,   // no entry of that name or index
            read_only,       // set on an entry without a setter
            write_only,      // get on an entry without a getter
            type_mismatch,   // get<V>/set<V> of another type; a text that is no value of the entry's type
            out_of_range,    // a number the entry's type cannot hold
            refused,         // the setter said no (false, or its expected's message)
            no_text          // get_text/set_text of a container, a variant, a record without a text
        };

        mapper_error(reason why, string field, string detail = string()) noexcept
        : _why(why), _field(std::move(field)), _detail(std::move(detail)) {
        }

        SGCL_INLINE_HOT reason why() const noexcept {
            return _why;
        }

        // The entry's name (an index's digits after '#' for an index past
        // the entries)
        SGCL_INLINE_HOT const string& field() const noexcept {
            return _field;
        }

        // The setter's message (refused), else empty
        SGCL_INLINE_HOT const string& detail() const noexcept {
            return _detail;
        }

        // "email: not an e-mail address"
        SGCL_API string message() const;

        friend bool operator==(const mapper_error&, const mapper_error&) noexcept = default;

    private:
        reason _why;
        string _field;
        string _detail;
    };

    namespace detail {
        struct MapperAccess;

        // What a view's state shows the headers: its table, at its start
        // (the rest of the state — the arrays the table points into, the
        // closures it keeps — is the library's, src/core/mapper.cpp)
        struct MapperStateHead {
            MapperTable table;
        };

        // --- the calls of a format: the views of one call ---

        struct ViewOverride {
            const ValueOps* of;
            const MapperTable* table;    // nullptr: the type's own form, no view (inside a view's own values)
        };

        // The view a call gives (json::stringify(v, view)): of a type, its
        // table; table nullptr: the type's default view, nothing to do
        struct CallView {
            const ValueOps* of = nullptr;
            const MapperTable* table = nullptr;
        };

        // The views of a call: the call's own (for its type), the views of
        // the entries a walk is inside (for their subtrees), innermost last
        class ViewSet {
        public:
            ViewSet() noexcept = default;
            ViewSet(const ViewSet&) = delete;
            ViewSet& operator=(const ViewSet&) = delete;

            SGCL_INLINE_HOT bool empty() const noexcept {
                return _list.empty();
            }

            // The view of a type for this place of the walk, or nullptr
            SGCL_INLINE_HOT const MapperTable* find(const ValueOps* ops) const noexcept {
                for (size_t i = _list.size(); i-- > _floor;) {
                    if (same_ops(_list[i].of, ops)) {
                        return _list[i].table;
                    }
                }
                if (_floor && _call && same_ops(_list[0].of, ops)) [[unlikely]] {
                    return _list[0].table;   // below a barrier: the call's view still
                }
                return nullptr;
            }

            // A view for a subtree; false when it is the one in force already
            // (nothing to take back)
            SGCL_INLINE_HOT bool push(const ValueOps* of, const MapperTable* table) noexcept {
                if (_list.size() > _floor && _list[_list.size() - 1].of == of && _list[_list.size() - 1].table == table) {
                    return false;
                }
                _list.push_back(ViewOverride{of, table});
                return true;
            }

            SGCL_INLINE_HOT void pop() noexcept {
                _list.pop_back();
            }

            // The views in force in another walk (a writer of one element),
            // given to an empty set
            SGCL_INLINE_HOT void inherit(const ViewSet& other) noexcept {
                if (other._floor && other._call) {
                    _list.push_back(other._list[0]);
                }
                _list.append(other._list.begin() + other._floor, other._list.end());
                _call = other._call;
            }

            // The call's view in force for the whole walk (the first of the
            // set, given to an empty one)
            SGCL_INLINE_HOT void use(CallView v) noexcept {
                if (v.table) {
                    push(v.of, v.table);
                    _call = true;
                }
            }

            // The entries' views above hidden: an object a pointer leads to
            // is under the call's view alone, the graph formats' rule (an
            // object reached from two places is one object). The floor
            // before, to give back to lower()
            SGCL_INLINE_HOT size_t raise() noexcept {
                const size_t old = _floor;
                _floor = _list.size();
                return old;
            }

            SGCL_INLINE_HOT void lower(size_t floor) noexcept {
                _floor = floor;
            }

        private:
            SmallList<ViewOverride, 8> _list;
            size_t _floor = 0;    // the views below it hidden, the call's but
            bool _call = false;   // _list[0] is the call's view
        };

        // A barrier over a ViewSet from the first pointer a walk's level
        // goes through to the level's end (ViewSet::raise)
        class ViewBarrier {
        public:
            ViewBarrier() noexcept = default;
            ViewBarrier(const ViewBarrier&) = delete;
            ViewBarrier& operator=(const ViewBarrier&) = delete;

            SGCL_INLINE_HOT void raise(ViewSet& views) noexcept {
                if (!_views && !views.empty()) {
                    _views = &views;
                    _old = views.raise();
                }
            }

            SGCL_INLINE_HOT ~ViewBarrier() {
                if (_views) [[unlikely]] {
                    _views->lower(_old);
                }
            }

        private:
            ViewSet* _views = nullptr;
            size_t _old = 0;
        };

        // The views in force at one place of a walk that hands its values
        // out (slog's attributes, the graph tools' frames): a chain of links,
        // innermost first, each where the walk keeps it while the values
        // below it are handled — on the stack of a walk that recurses, in a
        // walk's own store when it goes by frames (ViewLinks)
        struct ViewLink {
            const ValueOps* of;
            const MapperTable* table;    // nullptr: the type's own form, no view (inside a view's own values)
            const ViewLink* up;
        };

        // The view of a type in a chain, or nullptr
        SGCL_INLINE_HOT const MapperTable* find_view(const ViewLink* l, const ValueOps* ops) noexcept {
            for (; l; l = l->up) {
                if (same_ops(l->of, ops)) {
                    return l->table;
                }
            }
            return nullptr;
        }

        // The chain below an entry of a table: the entry's view in front of
        // it, made in here, when the entry has one
        SGCL_INLINE_HOT const ViewLink* entry_views(const ViewLink* up, const MapperTable& t, const MapperEntry& e, ViewLink& here) noexcept {
            if (!(e.flags & Viewed)) [[likely]] {
                return up;
            }
            const MapperAccessor& a = t.accessors[e.accessor - 1];
            here = ViewLink{a.view_of, a.view, up};
            return &here;
        }

        // The table of a record at a place of such a walk: the view in force
        // for its type, else its default view (nullptr: it has none)
        SGCL_INLINE_HOT const MapperTable* record_table(const void* p, const ValueOps* ops, const ViewLink* views, field_list& scratch) {
            if (views) [[unlikely]] {
                for (const ViewLink* l = views; l; l = l->up) {
                    if (same_ops(l->of, ops)) {
                        if (l->table) {
                            return l->table;
                        }
                        break;   // the type's own form here
                    }
                }
            }
            return ops->default_view ? ops->default_view(const_cast<void*>(p), &scratch) : nullptr;
        }

        // An entry's view in force over its value, taken back at the end of
        // the scope
        class ViewScope {
        public:
            SGCL_INLINE_HOT ViewScope(ViewSet& views, const MapperTable& t, const MapperEntry& e) noexcept {
                if (e.flags & Viewed) [[unlikely]] {
                    const MapperAccessor& a = t.accessors[e.accessor - 1];
                    if (views.push(a.view_of, a.view)) {
                        _views = &views;
                    }
                }
            }

            // A view's own values (a representation, a value form) are of
            // the type plainly: its view out of force over them
            SGCL_INLINE_HOT ViewScope(ViewSet& views, const ValueOps* plain) noexcept {
                if (views.push(plain, nullptr)) {
                    _views = &views;
                }
            }

            ViewScope(const ViewScope&) = delete;
            ViewScope& operator=(const ViewScope&) = delete;

            SGCL_INLINE_HOT ~ViewScope() {
                if (_views) {
                    _views->pop();
                }
            }

        private:
            ViewSet* _views = nullptr;
        };

        // The table of a record for this place of a walk: the call's view of
        // its type, else its default view (nullptr: it has none); scratch
        // is filled for a type described object by object
        SGCL_INLINE_HOT const MapperTable* record_table(const void* p, const ValueOps* ops, const ViewSet& views, field_list& scratch) {
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    return t;
                }
            }
            return ops->default_view ? ops->default_view(const_cast<void*>(p), &scratch) : nullptr;
        }

        // The same in a walk over nested values: the scratch list of a
        // type described object by object is the walk's of this depth
        // (on the heap: about 2 KB, never one a level on the stack), and
        // none is taken for a type whose table is made once
        SGCL_INLINE_HOT const MapperTable* record_table(const void* p, const ValueOps* ops, const ViewSet& views, FieldFrames& frames, uint32_t depth) {
            if (!views.empty()) [[unlikely]] {
                if (const MapperTable* t = views.find(ops)) {
                    return t;
                }
            }
            if (!ops->default_view) {
                return nullptr;
            }
            return ops->default_view(const_cast<void*>(p), ops->per_object ? &frames.at(depth) : nullptr);
        }

        // Whether a table is of the type ops (a view of a record, its value form)
        SGCL_INLINE_HOT bool table_of(const MapperTable* t, const ValueOps* ops) noexcept {
            return t && same_ops(t->record, ops);
        }

        // What a format says of a record with no view: the message
        SGCL_API std::string no_view_message(const ValueOps* ops);

        // The value of an entry of the object, to f(value, ops): in place,
        // or made by its getter
        template<class F>
        SGCL_INLINE_HOT bool emit_entry(const MapperTable& t, const MapperEntry& e, const void* object, F&& f) {
            if (!(e.flags & GetsThrough)) [[likely]] {
                return f(e.at(object), e.ops);
            }
            const MapperAccessor& a = t.accessors[e.accessor - 1];
            using G = std::remove_reference_t<F>;
            return a.get(a.get_fn, object, const_cast<void*>(static_cast<const void*>(std::addressof(f))), [](void* ctx, const void* v, const ValueOps* o) -> bool {
                return (*static_cast<G*>(ctx))(v, o);
            });
        }

        // An entry of the object filled by f(value, ops): in place, or a
        // value of the setter's type filled and given to the setter.
        // SetDone, SetFailed (f's), SetRefused (the setter's message in message)
        template<class F>
        SGCL_INLINE_HOT int fill_entry(const MapperTable& t, const MapperEntry& e, void* object, F&& f, std::string& message) {
            if (!(e.flags & SetsThrough)) [[likely]] {
                return f(e.at(object), e.ops) ? SetDone : SetFailed;
            }
            const MapperAccessor& a = t.accessors[e.accessor - 1];
            using G = std::remove_reference_t<F>;
            return a.set(a.set_fn, object, const_cast<void*>(static_cast<const void*>(std::addressof(f))), [](void* ctx, void* v, const ValueOps* o) -> bool {
                return (*static_cast<G*>(ctx))(v, o);
            }, &message);
        }

        // The value form of an object (the view's unnamed entry), to f
        template<class F>
        SGCL_INLINE_HOT bool emit_value_form(const MapperAccessor& a, const void* object, F&& f) {
            using G = std::remove_reference_t<F>;
            return a.get(a.get_fn, object, const_cast<void*>(static_cast<const void*>(std::addressof(f))), [](void* ctx, const void* v, const ValueOps* o) -> bool {
                return (*static_cast<G*>(ctx))(v, o);
            });
        }

        template<class F>
        SGCL_INLINE_HOT int fill_value_form(const MapperAccessor& a, void* object, F&& f, std::string& message) {
            using G = std::remove_reference_t<F>;
            return a.set(a.set_fn, object, const_cast<void*>(static_cast<const void*>(std::addressof(f))), [](void* ctx, void* v, const ValueOps* o) -> bool {
                return (*static_cast<G*>(ctx))(v, o);
            }, &message);
        }

        // Whether a table writes its type as one value in a structural place
        // (an object, a record): it has no named entries to write, only a
        // value form
        SGCL_INLINE_HOT bool writes_value_form(const MapperTable& t) noexcept {
            return t.count == 0 && t.value_form && t.value_form->get;
        }

        // Whether a table reads its type from any input through its value
        // form's setter: one whose parameter is a json (an own decoder)
        SGCL_INLINE_HOT bool value_form_takes_json(const MapperTable& t) noexcept {
            return t.value_form && t.value_form->set && t.value_form->value_ops->kind == ValueKind::json;
        }

        // --- the text of a value (CSV fields, HTTP parameters, get_text) ---

        // NaN and the infinities as strconv.ParseFloat reads them, what the
        // writer writes for them ("NaN", "+Inf", "-Inf") among them: inf or
        // infinity with a sign or none, nan with none, in either case
        SGCL_API optional<double> special_float(std::string_view t) noexcept;

        // What the text of a value says: done, not a value of the type, out
        // of its range, no text for its kind
        enum TextStatus : int {
            TextDone = 0,
            TextMismatch = 1,
            TextRange = 2,
            TextNone = 3
        };

        // The text of a value: true/false, a number's shortest digits (NaN,
        // +Inf, -Inf), a string as it is, an enum by its names (the entry's)
        // or its number, an empty optional or a null pointer "". A record:
        // its value form — the view's unnamed entry (`view`, the one in
        // force for its type), a conversion operator to a string — or, in
        // the place of a text (text_place), its type's name; else TextNone,
        // as for a container and a variant
        SGCL_API int value_text(const void* p, const ValueOps* ops, const MapperTable* t, const MapperEntry* e, std::string& out, bool text_place,
                                const MapperTable* view = nullptr);

        // A value set from its text, by the rules of value_text (a boolean
        // also from 1, t, T, TRUE, True and their false; "" resets an
        // optional or a pointer)
        SGCL_API int set_value_text(void* p, const ValueOps* ops, const MapperTable* t, const MapperEntry* e, std::string_view text,
                                    const MapperTable* view = nullptr);

        // --- typed reads and writes of an entry (get<V>, set<V>) ---

        enum ConvertStatus : int {
            ConvertDone = 0,
            ConvertMismatch = 1,
            ConvertRange = 2
        };

        template<class V>
        inline constexpr bool IsNumber = std::is_arithmetic_v<V> && !std::is_same_v<V, bool> && !IsCharacter<V>;

        template<class V>
        int number_as(const void* p, const ValueOps* ops, V& out) noexcept {
            switch (ops->kind) {
                case ValueKind::signed_integer:
                case ValueKind::enumeration: {
                    const int64_t i = ops->get_int(p);
                    if constexpr (std::is_floating_point_v<V>) {
                        out = V(i);
                        return ConvertDone;
                    } else if constexpr (std::is_signed_v<V>) {
                        if (i < int64_t(std::numeric_limits<V>::min()) || i > int64_t(std::numeric_limits<V>::max())) {
                            return ConvertRange;
                        }
                        out = V(i);
                        return ConvertDone;
                    } else {
                        if (i < 0 || uint64_t(i) > uint64_t(std::numeric_limits<V>::max())) {
                            return ConvertRange;
                        }
                        out = V(i);
                        return ConvertDone;
                    }
                }
                case ValueKind::unsigned_integer: {
                    const uint64_t u = ops->get_uint(p);
                    if constexpr (std::is_floating_point_v<V>) {
                        out = V(u);
                        return ConvertDone;
                    } else {
                        if (u > uint64_t(std::numeric_limits<V>::max())) {
                            return ConvertRange;
                        }
                        out = V(u);
                        return ConvertDone;
                    }
                }
                case ValueKind::floating: {
                    const double d = ops->get_double(p);
                    if constexpr (std::is_floating_point_v<V>) {
                        if (std::isfinite(d) && std::fabs(d) > double(std::numeric_limits<V>::max())) {
                            return ConvertRange;
                        }
                        out = V(d);
                        return ConvertDone;
                    } else {
                        if (std::isnan(d) || (std::isfinite(d) && d != std::trunc(d))) {
                            return ConvertMismatch;
                        }
                        // [-2^digits, 2^digits) for a signed V, [0, 2^digits) for an unsigned one
                        const double top = std::ldexp(1.0, std::numeric_limits<V>::digits);
                        if (!std::isfinite(d) || d >= top || d < (std::is_signed_v<V> ? -top : 0.0)) {
                            return ConvertRange;
                        }
                        out = V(d);
                        return ConvertDone;
                    }
                }
                default:
                    return ConvertMismatch;
            }
        }

        // The value (p, ops) as a V: a number converted with its range
        // checked; anything else of exactly V's type
        template<class V>
        int value_as(const void* p, const ValueOps* ops, V& out) {
            if constexpr (std::is_same_v<V, bool>) {
                if (ops->kind == ValueKind::boolean) {
                    out = ops->get_bool(p);
                    return ConvertDone;
                }
                return ConvertMismatch;
            } else if constexpr (IsNumber<V>) {
                return number_as(p, ops, out);
            } else {
                if (!same_ops(ops, value_ops<V>())) {
                    return ConvertMismatch;
                }
                if constexpr (std::is_copy_assignable_v<V>) {
                    out = *static_cast<const V*>(p);
                    return ConvertDone;
                } else {
                    return ConvertMismatch;
                }
            }
        }

        // A V put into the value (p, ops): the same rules
        template<class V>
        int assign_value(void* p, const ValueOps* ops, const V& v) {
            if constexpr (std::is_same_v<V, bool>) {
                if (ops->kind == ValueKind::boolean) {
                    ops->set_bool(p, v);
                    return ConvertDone;
                }
                return ConvertMismatch;
            } else if constexpr (IsNumber<V>) {
                switch (ops->kind) {
                    case ValueKind::signed_integer:
                    case ValueKind::unsigned_integer:
                    case ValueKind::enumeration:
                        if constexpr (std::is_floating_point_v<V>) {
                            if (!std::isfinite(v) || v != std::trunc(v)) {
                                return std::isfinite(v) || std::isnan(v) ? ConvertMismatch : ConvertRange;
                            }
                            if (v < -9223372036854775808.0 || v >= 18446744073709551616.0) {
                                return ConvertRange;
                            }
                            if (v < 0) {
                                return ops->set_int(p, int64_t(v)) ? ConvertDone : ConvertRange;
                            }
                            return ops->set_uint(p, uint64_t(v)) ? ConvertDone : ConvertRange;
                        } else if constexpr (std::is_signed_v<V>) {
                            return ops->set_int(p, int64_t(v)) ? ConvertDone : ConvertRange;
                        } else {
                            return ops->set_uint(p, uint64_t(v)) ? ConvertDone : ConvertRange;
                        }
                    case ValueKind::floating:
                        if (ops->size == sizeof(float) && std::isfinite(double(v)) && std::fabs(double(v)) > double(std::numeric_limits<float>::max())) {
                            return ConvertRange;
                        }
                        ops->set_double(p, double(v));
                        return ConvertDone;
                    default:
                        return ConvertMismatch;
                }
            } else {
                if (!same_ops(ops, value_ops<V>())) {
                    return ConvertMismatch;
                }
                if constexpr (std::is_copy_assignable_v<V>) {
                    *static_cast<V*>(p) = v;
                    return ConvertDone;
                } else {
                    return ConvertMismatch;
                }
            }
        }

        // --- getters, setters and their closures ---

        // A function of an entry kept in a managed object of its own: it
        // may capture tracked pointers, and the view's state keeps it
        template<class F>
        struct MapperClosure {
            F f;
        };

        template<class F>
        tracked_ptr<const void> keep_closure(F f) {
            tracked_ptr<MapperClosure<F>> p = make_tracked<MapperClosure<F>>(MapperClosure<F>{std::move(f)});
            return static_pointer_cast<const void>(p);
        }

        template<class F>
        concept HasCallOperator = requires { &F::operator(); };

        // A callable whose parameters are concrete: a function, a pointer to
        // a member, a class with one operator() (not a generic lambda)
        template<class F>
        inline constexpr bool ConcreteCallable = !std::is_class_v<F> || HasCallOperator<F>;

        // A getter of T: R(const T&), a R (T::*)() const, never void
        template<class G, class T>
        concept GetterOf = !std::is_member_object_pointer_v<G> && std::is_invocable_v<const G&, const T&>
            && !std::is_void_v<std::invoke_result_t<const G&, const T&>>;

        template<class G, class T>
        using GetterValue = std::remove_cvref_t<std::invoke_result_t<const G&, const T&>>;

        template<class Sig>
        struct SetterSignature {};

        template<class R, class O, class V>
        struct SetterSignature<R(O, V)> {
            using value = std::remove_cvref_t<V>;
            using result = R;
        };

        template<class S>
        struct SetterOfType {};

        template<class R, class C, class V>
        struct SetterOfType<R (C::*)(V)> : SetterSignature<R(C&, V)> {};

        template<class R, class C, class V>
        struct SetterOfType<R (C::*)(V) noexcept> : SetterSignature<R(C&, V)> {};

        template<class R, class O, class V>
        struct SetterOfType<R (*)(O, V)> : SetterSignature<R(O, V)> {};

        template<class R, class O, class V>
        struct SetterOfType<R (*)(O, V) noexcept> : SetterSignature<R(O, V)> {};

        template<class S>
        requires std::is_class_v<S> && HasCallOperator<S>
        struct SetterOfType<S> : SetterSignature<typename CallSignature<decltype(&S::operator())>::type> {};

        template<class S>
        using SetterValue = typename SetterOfType<S>::value;

        template<class S>
        using SetterResult = typename SetterOfType<S>::result;

        template<class R>
        inline constexpr bool SetterResultOk = std::is_void_v<R> || std::is_same_v<std::remove_cvref_t<R>, bool> || std::is_same_v<std::remove_cvref_t<R>, expected<void, string>>;

        // A setter of T: S(T&, V) returning void, bool or expected<void,
        // string>; a void (T::*)(V)
        template<class S, class T>
        concept SetterOf = !std::is_member_object_pointer_v<S> && requires { typename SetterOfType<S>::value; }
            && (std::is_invocable_v<const S&, T&, SetterValue<S>&> || std::is_invocable_v<const S&, T&, SetterValue<S>&&>)
            && SetterResultOk<SetterResult<S>>;

        template<class P>
        struct MemberType;

        template<class M, class C>
        struct MemberType<M C::*> {
            using type = std::remove_cv_t<M>;
        };

        // A data member of T (or of a base of T)
        template<class P, class T>
        concept MemberOf = std::is_member_object_pointer_v<P> && requires(const T& t, P m) { t.*m; };

        // A data member a setter's place can write: not const
        template<class P, class T>
        concept WritableMemberOf = MemberOf<P, T> && !std::is_const_v<std::remove_reference_t<decltype(std::declval<T&>().*std::declval<P>())>>;

        // What a view of an entry's values is a view of: the type reached
        // through optionals, pointers and the elements of containers
        template<class M>
        struct InnerOf {
            using type = M;
        };

        template<class M>
        requires IsOptional<M>
        struct InnerOf<M> : InnerOf<typename M::value_type> {};

        template<class M>
        requires IsPointer<M>
        struct InnerOf<M> : InnerOf<std::remove_cv_t<typename M::element_type>> {};

        template<class M>
        requires IsFixed<M>
        struct InnerOf<M> : InnerOf<typename FixedOf<M>::element> {};

        template<class M>
        requires (!IsOptional<M> && !IsPointer<M> && !IsFixed<M> && IsMap<M>)
        struct InnerOf<M> : InnerOf<std::remove_cv_t<typename M::mapped_type>> {};

        template<class M>
        requires (!IsOptional<M> && !IsPointer<M> && !IsFixed<M> && !IsMap<M> && (IsSet<M> || IsSequence<M>))
        struct InnerOf<M> : InnerOf<std::remove_cv_t<std::ranges::range_value_t<M>>> {};

        template<class M>
        using Inner = typename InnerOf<M>::type;

        // The type an entry's setter takes, its getter gives
        template<class S, class T>
        struct SetValueOf {
            using type = SetterValue<S>;
        };

        template<class S, class T>
        requires std::is_member_object_pointer_v<S>
        struct SetValueOf<S, T> {
            using type = typename MemberType<S>::type;
        };

        template<class G, class T>
        struct GetValueOf {
            using type = GetterValue<G, T>;
        };

        template<class G, class T>
        requires std::is_member_object_pointer_v<G>
        struct GetValueOf<G, T> {
            using type = typename MemberType<G>::type;
        };

        // Whether a member's place is an offset: found on one object of T
        // made by default when the view is made (a type without a default
        // constructor goes through the member pointer), of a type whose
        // members sit at offsets fixed for it (no virtual functions, no
        // virtual base unless final) and of a size a view's probe may take
        template<class T>
        inline constexpr bool MemberByOffset = std::is_default_constructible_v<T> && MembersAtFixedOffsets<T> && !std::is_abstract_v<T> && sizeof(T) <= 65536;

        // A member's offset, on the probe: the member pointer is the closure fn
        template<class T, class P>
        ptrdiff_t member_offset(const void* fn, const void* probe) noexcept {
            const P& m = static_cast<const MapperClosure<P>*>(fn)->f;
            const T* t = static_cast<const T*>(probe);
            return reinterpret_cast<const char*>(std::addressof(t->*m)) - reinterpret_cast<const char*>(t);
        }

        template<class T, class G>
        bool getter_thunk(const void* fn, const void* object, void* ctx, EmitFn emit) {
            const G& g = static_cast<const MapperClosure<G>*>(fn)->f;
            decltype(auto) r = std::invoke(g, *static_cast<const T*>(object));
            using R = std::remove_cvref_t<decltype(r)>;
            return emit(ctx, std::addressof(r), value_ops<R>());
        }

        // The place of a member a pointer names (MapperAccessor::get_place, set_place)
        template<class T, class P>
        const void* member_place(const void* fn, const void* object) noexcept {
            const P& m = static_cast<const MapperClosure<P>*>(fn)->f;
            return std::addressof(static_cast<const T*>(object)->*m);
        }

        // A getter's value copied into a managed object (MapperAccessor::hold)
        template<class T, class G>
        tracked_ptr<const void> getter_hold(const void* fn, const void* object) {
            const G& g = static_cast<const MapperClosure<G>*>(fn)->f;
            using R = GetterValue<G, T>;
            return static_pointer_cast<const void>(make_tracked<R>(std::invoke(g, *static_cast<const T*>(object))));
        }

        // A value of a setter's type made managed, default (MapperAccessor::make)
        template<class S>
        tracked_ptr<void> setter_make() {
            return static_pointer_cast<void>(make_tracked<SetterValue<S>>());
        }

        template<class T, class P>
        int member_setter_thunk(const void* fn, void* object, void* ctx, FillFn fill, std::string*) {
            const P& m = static_cast<const MapperClosure<P>*>(fn)->f;
            auto& v = static_cast<T*>(object)->*m;
            return fill(ctx, std::addressof(v), value_ops<std::remove_cvref_t<decltype(v)>>()) ? SetDone : SetFailed;
        }

        // The result of a setter's call: SetDone, SetRefused (its message)
        template<class C>
        int setter_result(C& call, std::string* message) {
            using R = decltype(call());
            if constexpr (std::is_void_v<R>) {
                call();
                return SetDone;
            } else if constexpr (std::is_same_v<std::remove_cvref_t<R>, bool>) {
                return call() ? SetDone : SetRefused;
            } else {
                auto r = call();
                if (r) {
                    return SetDone;
                }
                if (message) {
                    message->assign(r.error().as_string_view());
                }
                return SetRefused;
            }
        }

        template<class T, class S>
        int setter_thunk(const void* fn, void* object, void* ctx, FillFn fill, std::string* message) {
            using V = SetterValue<S>;
            const S& s = static_cast<const MapperClosure<S>*>(fn)->f;
            V v{};
            if (!fill(ctx, std::addressof(v), value_ops<V>())) {
                return SetFailed;
            }
            T& o = *static_cast<T*>(object);
            auto call = [&]() -> decltype(auto) {
                if constexpr (std::is_invocable_v<const S&, T&, V&&>) {
                    return std::invoke(s, o, std::move(v));
                } else {
                    return std::invoke(s, o, v);
                }
            };
            return setter_result(call, message);
        }

        // The setter given a value made by setter_make, filled since
        // (MapperAccessor::set_from): moved from
        template<class T, class S>
        int setter_from(const void* fn, void* object, void* value, std::string* message) {
            using V = SetterValue<S>;
            const S& s = static_cast<const MapperClosure<S>*>(fn)->f;
            V& v = *static_cast<V*>(value);
            T& o = *static_cast<T*>(object);
            auto call = [&]() -> decltype(auto) {
                if constexpr (std::is_invocable_v<const S&, T&, V&&>) {
                    return std::invoke(s, o, std::move(v));
                } else {
                    return std::invoke(s, o, v);
                }
            };
            return setter_result(call, message);
        }

        // One direction of an entry while a view is made: in place at an
        // offset (found on the view's probe by offset_of), or through a
        // function
        struct EntrySide {
            bool present = false;
            bool direct = false;
            ptrdiff_t offset = 0;
            ptrdiff_t (*offset_of)(const void* fn, const void* probe) = nullptr;
            GetFn get = nullptr;
            SetFn set = nullptr;
            const void* fn = nullptr;
            // for the walks by frames (MapperAccessor's): a member's place,
            // or a getter's held value, a setter's value made and given
            PlaceFn place = nullptr;
            HoldFn hold = nullptr;
            MakeFn make = nullptr;
            SetFromFn set_from = nullptr;
        };

        // An entry as its braces gave it, the types gone: what the view's
        // state is made of
        struct EntrySpec {
            string name;
            const ValueOps* ops = nullptr;
            EntrySide get;
            EntrySide set;
            tracked_ptr<const void> get_closure;
            tracked_ptr<const void> set_closure;
            tracked_ptr<const void> view_state;     // keeps the entry's view
            const MapperTable* view = nullptr;
            const ValueOps* view_of = nullptr;
            field_options options;
            bool has_options = false;
        };

        // The unnamed entry while a view is made: its getter and setter
        struct ValueFormSpec {
            GetFn get = nullptr;
            const void* get_fn = nullptr;
            const ValueOps* get_ops = nullptr;
            HoldFn hold = nullptr;
            SetFn set = nullptr;
            const void* set_fn = nullptr;
            const ValueOps* set_ops = nullptr;
            MakeFn make = nullptr;
            SetFromFn set_from = nullptr;
            tracked_ptr<const void> get_closure;
            tracked_ptr<const void> set_closure;
        };

        SGCL_API bool default_options(const field_options& o) noexcept;

        template<class T, class G>
        void spec_getter(EntrySpec& s, const G& g) {
            if constexpr (std::is_member_object_pointer_v<G>) {
                s.ops = value_ops<typename MemberType<G>::type>();
                if constexpr (MemberByOffset<T>) {
                    s.get.direct = true;
                    s.get.offset_of = &member_offset<T, G>;
                }
                s.get.place = &member_place<T, G>;
            } else {
                static_assert(ConcreteCallable<G>, "mapper_view: a getter's parameter is concrete: write (const T& x), not (const auto& x)");
                s.ops = value_ops<GetterValue<G, T>>();
                if constexpr (std::is_constructible_v<GetterValue<G, T>, std::invoke_result_t<const G&, const T&>>) {
                    s.get.hold = &getter_hold<T, G>;   // none for a value that cannot be copied: the graph tools refuse the entry
                }
            }
            s.get_closure = keep_closure(g);
            s.get.present = true;
            s.get.get = &getter_thunk<T, G>;
            s.get.fn = s.get_closure.get();
        }

        template<class T, class S>
        void spec_setter(EntrySpec& s, const S& setter) {
            if constexpr (std::is_member_object_pointer_v<S>) {
                s.ops = value_ops<typename MemberType<S>::type>();
                if constexpr (MemberByOffset<T>) {
                    s.set.direct = true;
                    s.set.offset_of = &member_offset<T, S>;
                }
                s.set_closure = keep_closure(setter);
                s.set.set = &member_setter_thunk<T, S>;
                s.set.place = &member_place<T, S>;
            } else {
                static_assert(ConcreteCallable<S>, "mapper: a setter's parameters are concrete: write (T& x, const V& v), not auto");
                s.ops = value_ops<SetterValue<S>>();
                s.set_closure = keep_closure(setter);
                s.set.set = &setter_thunk<T, S>;
                s.set.make = &setter_make<S>;
                s.set.set_from = &setter_from<T, S>;
            }
            s.set.present = true;
            s.set.fn = s.set_closure.get();
        }

        template<class T, class G>
        void form_getter(ValueFormSpec& f, const G& g) {
            static_assert(ConcreteCallable<G>, "mapper_view: a getter's parameter is concrete: write (const T& x), not (const auto& x)");
            f.get_closure = keep_closure(g);
            f.get = &getter_thunk<T, G>;
            f.get_fn = f.get_closure.get();
            f.get_ops = value_ops<GetterValue<G, T>>();
            if constexpr (std::is_constructible_v<GetterValue<G, T>, std::invoke_result_t<const G&, const T&>>) {
                f.hold = &getter_hold<T, G>;
            }
        }

        template<class T, class S>
        void form_setter(ValueFormSpec& f, const S& s) {
            static_assert(ConcreteCallable<S>, "mapper: a setter's parameters are concrete: write (T& x, const V& v), not auto");
            f.set_closure = keep_closure(s);
            f.set = &setter_thunk<T, S>;
            f.set_fn = f.set_closure.get();
            f.set_ops = value_ops<SetterValue<S>>();
            f.make = &setter_make<S>;
            f.set_from = &setter_from<T, S>;
        }

        // What a view's state is made of, for the library's builders
        // (src/core/mapper.cpp): the type, the probe the offsets are found
        // on (null: none, every entry through its functions), whether named
        // entries of the type are representations of one value (a scalar)
        struct MapperBuild {
            const ValueOps* record = nullptr;
            const void* probe = nullptr;
            bool representations = false;
            const char* who = "mapper_view";
        };

        // A view of entries given (the specs), and the value form
        SGCL_API tracked_ptr<const MapperStateHead> mapper_make(const MapperBuild& b, const EntrySpec* const* specs, size_t n, const ValueFormSpec& form);

        // The entries of `from` named, in the order named; base keeps from
        SGCL_API tracked_ptr<const MapperStateHead> mapper_narrow(const MapperBuild& b, const MapperTable& from, const tracked_ptr<const MapperStateHead>& base,
                                                                  const string* names, size_t n);

        // A view extended: from's entries read only, given setters (and
        // getters) by name; new names appended
        SGCL_API tracked_ptr<const MapperStateHead> mapper_extend(const MapperBuild& b, const MapperTable& from, const tracked_ptr<const MapperStateHead>& base,
                                                                  const EntrySpec* const* specs, size_t n, const ValueFormSpec& form);

        // A view with base's value form alone
        SGCL_API tracked_ptr<const MapperStateHead> mapper_as_value(const MapperBuild& b, const tracked_ptr<const MapperStateHead>& base);

        // Whether a type's named entries are representations of one value
        // (a number, a string...) rather than fields
        template<class T>
        inline constexpr bool ScalarKind = std::is_arithmetic_v<T> || std::is_enum_v<T> || std::is_same_v<T, string> || std::is_same_v<T, std::string> || HasText<T>
            || HasJson<T>;

        // A probe of T for the offsets of a view's members: on the stack, or
        // a managed object for a large T
        template<class T>
        class MapperProbe {
        public:
            MapperProbe() {
                if constexpr (MemberByOffset<T>) {
                    if constexpr (sizeof(T) <= 16384) {
                        _p = ::new (static_cast<void*>(_room)) T();
                    } else {
                        _held = make_tracked<T>();
                        _p = _held.get();
                    }
                }
            }

            MapperProbe(const MapperProbe&) = delete;
            MapperProbe& operator=(const MapperProbe&) = delete;

            ~MapperProbe() {
                if constexpr (MemberByOffset<T> && sizeof(T) <= 16384) {
                    // rules-lint: ok E1: the probe made by a placement new in _room, plain memory of this object, which its one owner ends here; the managed one is the collector's (RULES 3.7)
                    _p->~T();
                }
            }

            SGCL_INLINE_HOT const void* get() const noexcept {
                return _p;
            }

        private:
            struct Empty {};
            static constexpr bool InRoom = MemberByOffset<T> && sizeof(T) <= 16384;
            alignas(InRoom ? alignof(T) : 1) std::byte _room[InRoom ? sizeof(T) : 1];
            std::conditional_t<MemberByOffset<T> && !InRoom, tracked_ptr<T>, Empty> _held;
            // rules-lint: ok P1: the object in _room, or the managed one that _held beside it holds for as long as this probe lives (RULES 3.5)
            T* _p = nullptr;
        };

        // Whether the members describe gives a T sit at the same offsets
        // inside an object derived from T as in a complete T: false for a
        // class with a virtual base (the base moves). Two objects described
        // once, managed (their members may hold tracked words), two lists
        // on the stack of this call: when a view is made over a type
        // described object by object
        template<class T>
        SGCL_NOINLINE bool members_hold_in_derived() {
            struct Derived : T {
                unsigned char sgcl_pad[alignof(std::max_align_t)] = {};
            };
            auto whole = make_tracked<T>();
            auto inside = make_tracked<Derived>();
            T& part = *inside;
            field_list a, b;
            FieldAccess::begin(a, whole.get());
            describe_of(*whole, a);
            FieldAccess::begin(b, std::addressof(part));
            describe_of(part, b);
            const MapperTable& x = FieldAccess::table(a, value_ops<T>());
            const MapperTable& y = FieldAccess::table(b, value_ops<T>());
            if (x.count != y.count || x.unknown != y.unknown) {
                return false;
            }
            for (size_t i = 0; i < x.count; ++i) {
                if (x[i].offset != y[i].offset) {
                    return false;
                }
            }
            return true;
        }

        // A type's default table for a view made over it (narrowing,
        // extension): the table made once, or one made now from a probe for
        // a type described object by object (not for one whose members
        // move inside a derived object: a virtual base)
        template<class T>
        struct DefaultTableFor {
            static const MapperTable* get(std::unique_ptr<DefaultTable>& made) {
                if constexpr (!(HasDescribe<T> || HasFreeDescribe<T>)) {
                    throw invalid_argument(std::string("mapper_view: ") + value_ops<T>()->type
                                           + " has no default view (no describe): narrow or extend a view of it given by its entries");
                } else if constexpr (RecordOps<T>::Once) {
                    return value_ops<T>()->default_view(nullptr, nullptr);
                } else if constexpr (std::is_default_constructible_v<T> && !std::is_abstract_v<T>) {
                    if constexpr (!std::is_final_v<T> && HasVtablePointer<T>::value) {
                        if (!members_hold_in_derived<T>()) {
                            throw invalid_argument(std::string("mapper_view: ") + value_ops<T>()->type
                                                   + " has a virtual base, so its members have no fixed places and its default view is made object by object: give its entries");
                        }
                    }
                    made = std::make_unique<DefaultTable>(std::type_identity<T>{});
                    return made->get();
                } else {
                    throw invalid_argument(std::string("mapper_view: ") + value_ops<T>()->type
                                           + " has no default constructor, so its default view is made object by object and cannot be narrowed or extended: give its entries");
                }
            }
        };

        // A view of a number, a bool or an enum is given at an entry, never
        // to a whole call: it would turn every such value of the structure
        template<class T>
        inline constexpr bool WholeCallView = !std::is_arithmetic_v<T> && !std::is_enum_v<T>;

        // What the formats, sql and lua read of a view
        struct MapperAccess {
            template<class T>
            SGCL_INLINE_HOT static const MapperTable* table(const mapper_view<T>& v) noexcept {
                return v._state ? &v._state->table : nullptr;
            }

            template<class T>
            SGCL_INLINE_HOT static tracked_ptr<const void> state(const mapper_view<T>& v) noexcept {
                return static_pointer_cast<const void>(v._state);
            }

            // The view a call gives
            template<class T>
            SGCL_INLINE_HOT static CallView call(const mapper_view<T>& v) noexcept {
                static_assert(WholeCallView<T>, "a view of a number, a bool or an enum is given at an entry ({\"width\", &shape::width, &shape::width, length}), never to a whole call, where it would turn every such value");
                return CallView{value_ops<T>(), v._state ? &v._state->table : nullptr};
            }
        };
    }

    // A view of T: its fields as named values, read (writing a T in a
    // format, get, get_text). One word; immutable after the constructor
    template<class T>
    class mapper_view {
    public:
        // An entry of a view, made by braces only: {"id", &T::id},
        // {"name", getter}, {"home", &T::home, home_view}, each with
        // field_options last; the name is kept, so it is taken as kept text
        // is, `const string&` (RULES 4, Text in; DESIGN 962, 1025): a
        // literal, a std::string, a slice or a text of the family made a
        // string once, a string shared; a std::string_view as `string(sv)`
        class entry {
        public:
            template<class P>
            requires detail::MemberOf<P, T>
            entry(const string& name, P member, const field_options& o = {}) {
                _spec.name = name;
                detail::spec_getter<T>(_spec, member);
                _options(o);
            }

            template<class P, class V>
            requires detail::MemberOf<P, T>
            entry(const string& name, P member, const mapper_view<V>& view, const field_options& o = {}) {
                static_assert(std::is_same_v<V, detail::Inner<typename detail::MemberType<P>::type>>,
                              "mapper_view: an entry's view is of the member's type, or of what it holds (an optional's, a pointer's, a container's)");
                _spec.name = name;
                detail::spec_getter<T>(_spec, member);
                _view(view);
                _options(o);
            }

            template<class G>
            requires detail::GetterOf<G, T>
            entry(const string& name, G getter, const field_options& o = {}) {
                _spec.name = name;
                detail::spec_getter<T>(_spec, getter);
                _options(o);
            }

            template<class G, class V>
            requires detail::GetterOf<G, T>
            entry(const string& name, G getter, const mapper_view<V>& view, const field_options& o = {}) {
                static_assert(std::is_same_v<V, detail::Inner<detail::GetterValue<G, T>>>,
                              "mapper_view: an entry's view is of the getter's type, or of what it holds");
                _spec.name = name;
                detail::spec_getter<T>(_spec, getter);
                _view(view);
                _options(o);
            }

            // A setter in a view: a compile-time error, with the way out
            template<class S, class... More>
            requires (!detail::MemberOf<S, T> && !detail::GetterOf<S, T>)
            entry(const string&, S, More&&...) {
                static_assert(detail::GetterOf<S, T>, "mapper_view: a view has no setters (an entry is {name, member} or {name, getter}): put this entry in a mapper, or extend the view with mapper(view, {...})");
            }

            template<class P, class Q, class... More>
            requires detail::MemberOf<P, T> && (detail::MemberOf<Q, T> || detail::GetterOf<Q, T>)
            entry(const string&, P, Q, More&&...) {
                static_assert(!detail::MemberOf<P, T>, "mapper_view: a view has no setters ({name, member, member} writes): put this entry in a mapper");
            }

        private:
            friend class mapper_view<T>;
            friend class mapper<T>;

            template<class V>
            void _view(const mapper_view<V>& view) {
                if (const detail::MapperTable* t = detail::MapperAccess::table(view)) {
                    _spec.view = t;
                    _spec.view_of = detail::value_ops<V>();
                    _spec.view_state = detail::MapperAccess::state(view);
                }
            }

            void _options(const field_options& o) {
                _spec.has_options = !detail::default_options(o);
                if (_spec.has_options) {
                    _spec.options = o;
                }
            }

            detail::EntrySpec _spec;
        };

        // The type's default view: describe's fields. No allocation
        SGCL_INLINE_HOT mapper_view() noexcept {
            static_assert(detail::HasDescribe<T> || detail::HasFreeDescribe<T>,
                          "mapper_view<T>(): T has no default view: give it describe(field_list&) or a free describe(field_list&, T&), or pass a mapper_view");
        }

        // The entries given, in their order; invalid_argument for an empty
        // name or one given twice
        mapper_view(std::initializer_list<entry> entries)
        : _state(_made(entries, detail::ValueFormSpec{})) {
        }

        // The entries and the value form: the view's one unnamed entry
        template<class G>
        requires detail::GetterOf<G, T>
        mapper_view(std::initializer_list<entry> entries, G getter)
        : _state(_made(entries, _form(getter))) {
        }

        // The value form alone: T as one value (e.g. a relation as its id)
        template<class G>
        requires detail::GetterOf<G, T>
        explicit mapper_view(G getter)
        : _state(_made({}, _form(getter))) {
        }

        // The entries of base named, in the order named (a projection);
        // invalid_argument for a name base lacks or one given twice
        mapper_view(const mapper_view& base, std::initializer_list<string> names)
        : _state(_narrowed(base, names, "mapper_view")) {
        }

        SGCL_INLINE_HOT mapper_view(const mapper_view&) noexcept = default;

        // A move is a copy: a view moved from keeps its state, and never
        // turns into the default view (which would show what it hides)
        SGCL_INLINE_HOT mapper_view(mapper_view&& other) noexcept
        : _state(other._state) {
        }

        SGCL_INLINE_HOT mapper_view& operator=(const mapper_view&) noexcept = default;

        SGCL_INLINE_HOT mapper_view& operator=(mapper_view&& other) noexcept {
            _state = other._state;
            return *this;
        }

        // The number of named entries
        size_t size() const noexcept {
            const detail::MapperTable* t = _table();
            return t ? t->count : 0;
        }

        // The name of entry i; "" past size()
        string name(size_t i) const noexcept {
            const detail::MapperTable* t = _table();
            return t && i < t->count ? string(t->entries[i].name) : string();
        }

        // The index of the entry of a name
        optional<size_t> find(string_view name) const noexcept {
            return _find(name);
        }

        template<size_t N>
        SGCL_INLINE_HOT optional<size_t> find(const char (&name)[N]) const noexcept {
            return _find(std::string_view(name));
        }

        // Whether entry i has a getter (false only in a mapper's write-only entry)
        bool readable(size_t i) const noexcept {
            const detail::MapperTable* t = _table();
            return t && i < t->count && !(t->entries[i].flags & detail::NoGet);
        }

        // The value of an entry as a V: V the entry's type, or any
        // arithmetic type for a number (its range checked)
        template<class V>
        expected<V, mapper_error> get(const T& object, size_t i) const {
            field_list scratch;
            const detail::MapperTable* t = _table_of(object, scratch);
            return _get<V>(object, *t, i);
        }

        template<class V>
        expected<V, mapper_error> get(const T& object, string_view name) const {
            field_list scratch;
            const detail::MapperTable* t = _table_of(object, scratch);
            const uint32_t i = t->find(name);
            if (i == t->count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, string(name)));
            }
            return _get<V>(object, *t, i);
        }

        // The text of an entry's value (core's text rules: CSV's, a form's)
        expected<string, mapper_error> get_text(const T& object, size_t i) const {
            field_list scratch;
            const detail::MapperTable* t = _table_of(object, scratch);
            return _get_text(object, *t, i);
        }

        expected<string, mapper_error> get_text(const T& object, string_view name) const {
            field_list scratch;
            const detail::MapperTable* t = _table_of(object, scratch);
            const uint32_t i = t->find(name);
            if (i == t->count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, string(name)));
            }
            return _get_text(object, *t, i);
        }

        // The text of the object itself: the value form (the unnamed
        // entry), its to_text() or a conversion to a string, else its
        // type's name
        string get_text(const T& object) const {
            std::string out;
            const detail::MapperTable* t = _state ? &_state->table : nullptr;
            if (t && t->value_form && t->value_form->get) {
                auto f = [&](const void* v, const detail::ValueOps* o) -> bool {
                    detail::value_text(v, o, nullptr, nullptr, out, true);
                    return true;
                };
                detail::emit_value_form(*t->value_form, std::addressof(object), f);
            } else {
                detail::value_text(std::addressof(object), detail::value_ops<T>(), nullptr, nullptr, out, true);
            }
            return string(std::string_view(out));
        }

        // A view with the value form alone: T written as one value where
        // the view is given (a relation as its id at an entry)
        mapper_view as_value() const {
            return mapper_view(detail::mapper_as_value(_build("mapper_view", nullptr), _state));
        }

        // The same state: copies of one view
        friend bool operator==(const mapper_view& a, const mapper_view& b) noexcept {
            return a._state.get() == b._state.get();
        }

    protected:
        friend struct detail::MapperAccess;
        friend struct detail::HandleWord;
        template<class>
        friend class mapper_view;
        template<class>
        friend class mapper;

        explicit mapper_view(tracked_ptr<const detail::MapperStateHead> s) noexcept
        : _state(std::move(s)) {
        }

        // A handle of one word (req::handle): the atomics of the library
        // hold a view and swap it whole
        mapper_view(detail::FromWord, const tracked_ptr<const detail::MapperStateHead>& w) noexcept
        : _state(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<const detail::MapperStateHead>& _handle_word() noexcept {
            return _state;
        }

        SGCL_INLINE_HOT const tracked_ptr<const detail::MapperStateHead>& _handle_word() const noexcept {
            return _state;
        }

        static detail::MapperBuild _build(const char* who, const void* probe) noexcept {
            detail::MapperBuild b;
            b.record = detail::value_ops<T>();
            b.probe = probe;
            b.representations = detail::ScalarKind<T>;
            b.who = who;
            return b;
        }

        template<class G>
        static detail::ValueFormSpec _form(const G& getter) {
            detail::ValueFormSpec f;
            detail::form_getter<T>(f, getter);
            return f;
        }

        static tracked_ptr<const detail::MapperStateHead> _made(std::initializer_list<entry> entries, const detail::ValueFormSpec& form) {
            detail::SmallList<const detail::EntrySpec*, 16> specs;
            for (const entry& e : entries) {
                specs.push_back(&e._spec);
            }
            detail::MapperProbe<T> probe;
            return detail::mapper_make(_build("mapper_view", probe.get()), specs.data(), specs.size(), form);
        }

        static tracked_ptr<const detail::MapperStateHead> _narrowed(const mapper_view& base, std::initializer_list<string> names, const char* who) {
            std::unique_ptr<detail::DefaultTable> made;
            const detail::MapperTable* from = base._state ? &base._state->table : detail::DefaultTableFor<T>::get(made);
            return detail::mapper_narrow(_build(who, nullptr), *from, base._state, names.begin(), names.size());
        }

        // The table for a call on one object: the view's, or the default
        // one (made once, or for this object)
        const detail::MapperTable* _table_of(const T& object, field_list& scratch) const {
            if (_state) {
                return &_state->table;
            }
            if constexpr (detail::HasDescribe<T> || detail::HasFreeDescribe<T>) {
                return detail::value_ops<T>()->default_view(const_cast<T*>(std::addressof(object)), &scratch);
            } else {
                (void)object;
                (void)scratch;
                return nullptr;   // never: a view of such a type has a state
            }
        }

        // The table without an object: the view's, or the type's names
        // (nullptr for a type no probe can be made of)
        const detail::MapperTable* _table() const noexcept {
            if (_state) {
                return &_state->table;
            }
            if constexpr (detail::HasDescribe<T> || detail::HasFreeDescribe<T>) {
                return detail::RecordOps<T>::names();
            }
            return nullptr;
        }

        optional<size_t> _find(std::string_view name) const noexcept {
            const detail::MapperTable* t = _table();
            if (!t) {
                return nullopt;
            }
            const uint32_t i = t->find(name);
            return i == t->count ? nullopt : optional<size_t>(i);
        }

        static string _index_name(size_t i) {
            char buf[24] = {'#'};
            return string(std::string_view(buf, size_t(1 + detail::integer_text(buf + 1, uint64_t(i)))));
        }

        template<class V>
        expected<V, mapper_error> _get(const T& object, const detail::MapperTable& t, size_t i) const {
            if (i >= t.count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, _index_name(i)));
            }
            const detail::MapperEntry& e = t.entries[i];
            if (e.flags & detail::NoGet) {
                return unexpected(mapper_error(mapper_error::reason::write_only, string(e.name)));
            }
            optional<V> out;
            int status = detail::ConvertMismatch;
            auto f = [&](const void* v, const detail::ValueOps* o) -> bool {
                if constexpr (std::is_default_constructible_v<V>) {
                    V x{};
                    status = detail::value_as(v, o, x);
                    if (status == detail::ConvertDone) {
                        out.emplace(std::move(x));
                    }
                } else {
                    if (detail::same_ops(o, detail::value_ops<V>())) {
                        out.emplace(*static_cast<const V*>(v));
                        status = detail::ConvertDone;
                    }
                }
                return true;
            };
            detail::emit_entry(t, e, std::addressof(object), f);
            if (status != detail::ConvertDone) {
                return unexpected(mapper_error(status == detail::ConvertRange ? mapper_error::reason::out_of_range : mapper_error::reason::type_mismatch, string(e.name)));
            }
            return std::move(*out);
        }

        expected<string, mapper_error> _get_text(const T& object, const detail::MapperTable& t, size_t i) const {
            if (i >= t.count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, _index_name(i)));
            }
            const detail::MapperEntry& e = t.entries[i];
            if (e.flags & detail::NoGet) {
                return unexpected(mapper_error(mapper_error::reason::write_only, string(e.name)));
            }
            std::string out;
            int status = detail::TextNone;
            const detail::MapperTable* view = (e.flags & detail::Viewed) ? t.accessors[e.accessor - 1].view : nullptr;
            auto f = [&](const void* v, const detail::ValueOps* o) -> bool {
                status = detail::value_text(v, o, &t, &e, out, true, view);
                return true;
            };
            detail::emit_entry(t, e, std::addressof(object), f);
            if (status != detail::TextDone) {
                return unexpected(mapper_error(status == detail::TextNone ? mapper_error::reason::no_text : mapper_error::reason::type_mismatch, string(e.name)));
            }
            return string(std::string_view(out));
        }

        tracked_ptr<const detail::MapperStateHead> _state;
    };

    // A mapper of T: a view that also writes — a format reads a T through
    // it, set, set_text and make. In a mapper the second element of an
    // entry writes and the third reads: {"id", &T::id} writes only,
    // {"id", &T::id, &T::id} writes and reads
    template<class T>
    class mapper : public mapper_view<T> {
        using view_type = mapper_view<T>;

    public:
        class entry {
        public:
            // {"id", &T::id} or {"id", setter}: written only
            template<class S>
            requires detail::WritableMemberOf<S, T> || detail::SetterOf<S, T>
            entry(const string& name, S setter, const field_options& o = {}) {
                _spec.name = name;
                detail::spec_setter<T>(_spec, setter);
                _options(o);
            }

            // {"id", &T::id, &T::id}, {"n", setter, getter}: written and read
            template<class S, class G>
            requires (detail::WritableMemberOf<S, T> || detail::SetterOf<S, T>) && (detail::MemberOf<G, T> || detail::GetterOf<G, T>)
            entry(const string& name, S setter, G getter, const field_options& o = {}) {
                _check<S, G>();
                _spec.name = name;
                _both(setter, getter);
                _options(o);
            }

            // A nested record through its mapper, written only
            template<class S, class V>
            requires detail::WritableMemberOf<S, T> || detail::SetterOf<S, T>
            entry(const string& name, S setter, const mapper<V>& nested, const field_options& o = {}) {
                static_assert(std::is_same_v<V, detail::Inner<_SetValue<S>>>, "mapper: an entry's mapper is of the entry's type, or of what it holds");
                _spec.name = name;
                detail::spec_setter<T>(_spec, setter);
                _view(nested);
                _options(o);
            }

            // A nested record through its mapper, written and read
            template<class S, class G, class V>
            requires (detail::WritableMemberOf<S, T> || detail::SetterOf<S, T>) && (detail::MemberOf<G, T> || detail::GetterOf<G, T>)
            entry(const string& name, S setter, G getter, const mapper<V>& nested, const field_options& o = {}) {
                _check<S, G>();
                static_assert(std::is_same_v<V, detail::Inner<_SetValue<S>>>, "mapper: an entry's mapper is of the entry's type, or of what it holds");
                _spec.name = name;
                _both(setter, getter);
                _view(nested);
                _options(o);
            }

            // A getter, or a const member, where the setter stands: a
            // compile-time error, with the way out
            template<class G, class... More>
            requires (!detail::WritableMemberOf<G, T> && !detail::SetterOf<G, T>)
            entry(const string&, G, More&&...) {
                static_assert(detail::SetterOf<G, T>, "mapper: the second element of an entry writes (a member that is not const, or a setter (T& x, V v) with concrete types): read-only entries belong to the view: put this entry in a mapper_view, or extend a view with mapper(view, {...})");
            }

        private:
            friend class mapper<T>;

            template<class S>
            using _SetValue = typename detail::SetValueOf<S, T>::type;

            template<class S, class G>
            static constexpr void _check() {
                static_assert(std::is_same_v<_SetValue<S>, typename detail::GetValueOf<G, T>::type>, "mapper: an entry has one type: the setter takes what the getter gives");
            }

            template<class S, class G>
            void _both(const S& setter, const G& getter) {
                detail::spec_setter<T>(_spec, setter);
                detail::EntrySpec g;
                detail::spec_getter<T>(g, getter);
                _spec.get = g.get;
                _spec.get_closure = g.get_closure;
            }

            template<class V>
            void _view(const mapper<V>& nested) {
                if (const detail::MapperTable* t = detail::MapperAccess::table(static_cast<const mapper_view<V>&>(nested))) {
                    _spec.view = t;
                    _spec.view_of = detail::value_ops<V>();
                    _spec.view_state = detail::MapperAccess::state(static_cast<const mapper_view<V>&>(nested));
                }
            }

            void _options(const field_options& o) {
                _spec.has_options = !detail::default_options(o);
                if (_spec.has_options) {
                    _spec.options = o;
                }
            }

            detail::EntrySpec _spec;
        };

        // The type's default view, every entry written and read
        SGCL_INLINE_HOT mapper() noexcept = default;

        mapper(std::initializer_list<entry> entries)
        : view_type(_made(entries, detail::ValueFormSpec{})) {
        }

        // The entries, and the value form's setter (and getter): T read
        // from one value (a setter of json: from any input, its own decoder)
        template<class S>
        requires detail::SetterOf<S, T>
        mapper(std::initializer_list<entry> entries, S setter)
        : view_type(_made(entries, _form(&setter, static_cast<const std::nullptr_t*>(nullptr)))) {
        }

        template<class S, class G>
        requires detail::SetterOf<S, T> && detail::GetterOf<G, T>
        mapper(std::initializer_list<entry> entries, S setter, G getter)
        : view_type(_made(entries, _form(&setter, &getter))) {
        }

        template<class S>
        requires detail::SetterOf<S, T>
        explicit mapper(S setter)
        : view_type(_made({}, _form(&setter, static_cast<const std::nullptr_t*>(nullptr)))) {
        }

        template<class S, class G>
        requires detail::SetterOf<S, T> && detail::GetterOf<G, T>
        mapper(S setter, G getter)
        : view_type(_made({}, _form(&setter, &getter))) {
        }

        // A view extended: its entries kept, in their order, read only; an
        // entry of a name it has gives that entry a setter (and a getter in
        // the third place replaces the view's); a new name is appended
        mapper(const mapper_view<T>& view, std::initializer_list<entry> entries)
        : view_type(_extended(view, entries, detail::ValueFormSpec{})) {
        }

        template<class S>
        requires detail::SetterOf<S, T>
        mapper(const mapper_view<T>& view, std::initializer_list<entry> entries, S setter)
        : view_type(_extended(view, entries, _form(&setter, static_cast<const std::nullptr_t*>(nullptr)))) {
        }

        template<class S, class G>
        requires detail::SetterOf<S, T> && detail::GetterOf<G, T>
        mapper(const mapper_view<T>& view, std::initializer_list<entry> entries, S setter, G getter)
        : view_type(_extended(view, entries, _form(&setter, &getter))) {
        }

        // The entries of base named, in the order named, setters kept
        mapper(const mapper& base, std::initializer_list<string> names)
        : view_type(view_type::_narrowed(base, names, "mapper")) {
        }

        SGCL_INLINE_HOT mapper(const mapper&) noexcept = default;

        // A move is a copy (mapper_view's)
        SGCL_INLINE_HOT mapper(mapper&& other) noexcept
        : view_type(other) {
        }

        SGCL_INLINE_HOT mapper& operator=(const mapper&) noexcept = default;

        SGCL_INLINE_HOT mapper& operator=(mapper&& other) noexcept {
            view_type::operator=(other);
            return *this;
        }

        // Whether entry i has a setter
        bool writable(size_t i) const noexcept {
            const detail::MapperTable* t = this->_table();
            return t && i < t->count && !(t->entries[i].flags & detail::NoSet);
        }

        // An entry set from a V: V the entry's type, or any arithmetic type
        // for a number (its range checked); refused carries the setter's message
        template<class V>
        expected<void, mapper_error> set(T& object, size_t i, const V& value) const {
            field_list scratch;
            const detail::MapperTable* t = this->_table_of(object, scratch);
            return _set(object, *t, i, value);
        }

        template<class V>
        expected<void, mapper_error> set(T& object, string_view name, const V& value) const {
            field_list scratch;
            const detail::MapperTable* t = this->_table_of(object, scratch);
            const uint32_t i = t->find(name);
            if (i == t->count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, string(name)));
            }
            return _set(object, *t, i, value);
        }

        // An entry set from its text (core's text rules)
        expected<void, mapper_error> set_text(T& object, size_t i, string_view text) const {
            field_list scratch;
            const detail::MapperTable* t = this->_table_of(object, scratch);
            return _set_text(object, *t, i, text);
        }

        expected<void, mapper_error> set_text(T& object, string_view name, string_view text) const {
            field_list scratch;
            const detail::MapperTable* t = this->_table_of(object, scratch);
            const uint32_t i = t->find(name);
            if (i == t->count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, string(name)));
            }
            return _set_text(object, *t, i, text);
        }

        // A T made by default, then one entry set: T{} and the entry's setter
        template<class V>
        expected<T, mapper_error> make(string_view name, const V& value) const {
            static_assert(std::is_default_constructible_v<T>, "mapper<T>::make: T needs a default constructor");
            T object{};
            auto r = set(object, name, value);
            if (!r) {
                return unexpected(std::move(r.error()));
            }
            return object;
        }

        template<class V>
        expected<T, mapper_error> make(size_t index, const V& value) const {
            static_assert(std::is_default_constructible_v<T>, "mapper<T>::make: T needs a default constructor");
            T object{};
            auto r = set(object, index, value);
            if (!r) {
                return unexpected(std::move(r.error()));
            }
            return object;
        }

    private:
        friend struct detail::HandleWord;

        explicit mapper(tracked_ptr<const detail::MapperStateHead> s) noexcept
        : view_type(std::move(s)) {
        }

        mapper(detail::FromWord, const tracked_ptr<const detail::MapperStateHead>& w) noexcept
        : view_type(w) {
        }

        template<class S, class G>
        static detail::ValueFormSpec _form(const S* setter, const G* getter) {
            detail::ValueFormSpec f;
            detail::form_setter<T>(f, *setter);
            if constexpr (!std::is_same_v<G, std::nullptr_t>) {
                detail::form_getter<T>(f, *getter);
            }
            return f;
        }

        static tracked_ptr<const detail::MapperStateHead> _made(std::initializer_list<entry> entries, const detail::ValueFormSpec& form) {
            detail::SmallList<const detail::EntrySpec*, 16> specs;
            for (const entry& e : entries) {
                specs.push_back(&e._spec);
            }
            detail::MapperProbe<T> probe;
            return detail::mapper_make(view_type::_build("mapper", probe.get()), specs.data(), specs.size(), form);
        }

        static tracked_ptr<const detail::MapperStateHead> _extended(const mapper_view<T>& view, std::initializer_list<entry> entries, const detail::ValueFormSpec& form) {
            std::unique_ptr<detail::DefaultTable> made;
            const detail::MapperTable* from = view._state ? &view._state->table : detail::DefaultTableFor<T>::get(made);
            detail::SmallList<const detail::EntrySpec*, 16> specs;
            for (const entry& e : entries) {
                specs.push_back(&e._spec);
            }
            detail::MapperProbe<T> probe;
            return detail::mapper_extend(view_type::_build("mapper", probe.get()), *from, view._state, specs.data(), specs.size(), form);
        }

        template<class V>
        expected<void, mapper_error> _set(T& object, const detail::MapperTable& t, size_t i, const V& value) const {
            if (i >= t.count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, view_type::_index_name(i)));
            }
            const detail::MapperEntry& e = t.entries[i];
            if (e.flags & detail::NoSet) {
                return unexpected(mapper_error(mapper_error::reason::read_only, string(e.name)));
            }
            int status = detail::ConvertMismatch;
            auto f = [&](void* v, const detail::ValueOps* o) -> bool {
                status = detail::assign_value(v, o, value);
                return status == detail::ConvertDone;
            };
            std::string message;
            const int r = detail::fill_entry(t, e, std::addressof(object), f, message);
            if (r == detail::SetRefused) {
                return unexpected(mapper_error(mapper_error::reason::refused, string(e.name), string(std::string_view(message))));
            }
            if (r != detail::SetDone) {
                return unexpected(mapper_error(status == detail::ConvertRange ? mapper_error::reason::out_of_range : mapper_error::reason::type_mismatch, string(e.name)));
            }
            return {};
        }

        expected<void, mapper_error> _set_text(T& object, const detail::MapperTable& t, size_t i, string_view text) const {
            if (i >= t.count) {
                return unexpected(mapper_error(mapper_error::reason::unknown_field, view_type::_index_name(i)));
            }
            const detail::MapperEntry& e = t.entries[i];
            if (e.flags & detail::NoSet) {
                return unexpected(mapper_error(mapper_error::reason::read_only, string(e.name)));
            }
            int status = detail::TextNone;
            const detail::MapperTable* view = (e.flags & detail::Viewed) ? t.accessors[e.accessor - 1].view : nullptr;
            auto f = [&](void* v, const detail::ValueOps* o) -> bool {
                status = detail::set_value_text(v, o, &t, &e, text, view);
                return status == detail::TextDone;
            };
            std::string message;
            const int r = detail::fill_entry(t, e, std::addressof(object), f, message);
            if (r == detail::SetRefused) {
                return unexpected(mapper_error(mapper_error::reason::refused, string(e.name), string(std::string_view(message))));
            }
            if (r != detail::SetDone) {
                return unexpected(mapper_error(status == detail::TextNone ? mapper_error::reason::no_text
                                               : status == detail::TextRange ? mapper_error::reason::out_of_range
                                                                             : mapper_error::reason::type_mismatch,
                                               string(e.name)));
            }
            return {};
        }
    };

    template<class T>
    mapper(const mapper_view<T>&, std::initializer_list<typename mapper<T>::entry>) -> mapper<T>;

    template<class T, class S>
    mapper(const mapper_view<T>&, std::initializer_list<typename mapper<T>::entry>, S) -> mapper<T>;

    template<class T, class S, class G>
    mapper(const mapper_view<T>&, std::initializer_list<typename mapper<T>::entry>, S, G) -> mapper<T>;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
#include <cstddef>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::mapper_view<int>) == 8);
    static_assert(alignof(sgcl::mapper_view<int>) == 8);
    static_assert(sizeof(sgcl::mapper<int>) == 8);
    static_assert(alignof(sgcl::mapper<int>) == 8);
    static_assert(sizeof(sgcl::mapper_error) == 24);
    static_assert(alignof(sgcl::mapper_error) == 8);
    static_assert(sizeof(sgcl::field_options) == 152);
    static_assert(alignof(sgcl::field_options) == 8);
    static_assert(offsetof(sgcl::field_options, required) == 0);
    static_assert(offsetof(sgcl::field_options, omit_empty) == 1);
    static_assert(offsetof(sgcl::field_options, quoted) == 2);
    static_assert(offsetof(sgcl::field_options, attribute) == 3);
    static_assert(offsetof(sgcl::field_options, text) == 4);
    static_assert(offsetof(sgcl::field_options, names) == 8);
    static_assert(offsetof(sgcl::field_options, tag) == 32);
    static_assert(offsetof(sgcl::field_options, number) == 40);
    static_assert(offsetof(sgcl::field_options, zigzag) == 44);
    static_assert(offsetof(sgcl::field_options, fixed) == 45);
    static_assert(offsetof(sgcl::field_options, unpacked) == 46);
    static_assert(offsetof(sgcl::field_options, oneof) == 48);
    static_assert(offsetof(sgcl::field_options, min) == 72);
    static_assert(offsetof(sgcl::field_options, max) == 88);
    static_assert(offsetof(sgcl::field_options, min_length) == 104);
    static_assert(offsetof(sgcl::field_options, max_length) == 112);
    static_assert(offsetof(sgcl::field_options, pattern) == 120);
    static_assert(offsetof(sgcl::field_options, one_of) == 128);
    static_assert(sizeof(sgcl::detail::ValueOps) == 520);
    static_assert(alignof(sgcl::detail::ValueOps) == 8);
    static_assert(offsetof(sgcl::detail::ValueOps, kind) == 0);
    static_assert(offsetof(sgcl::detail::ValueOps, size) == 1);
    static_assert(offsetof(sgcl::detail::ValueOps, name) == 8);
    static_assert(offsetof(sgcl::detail::ValueOps, is_empty) == 16);
    static_assert(offsetof(sgcl::detail::ValueOps, get_bool) == 24);
    static_assert(offsetof(sgcl::detail::ValueOps, set_bool) == 32);
    static_assert(offsetof(sgcl::detail::ValueOps, get_int) == 40);
    static_assert(offsetof(sgcl::detail::ValueOps, set_int) == 48);
    static_assert(offsetof(sgcl::detail::ValueOps, get_uint) == 56);
    static_assert(offsetof(sgcl::detail::ValueOps, set_uint) == 64);
    static_assert(offsetof(sgcl::detail::ValueOps, get_double) == 72);
    static_assert(offsetof(sgcl::detail::ValueOps, set_double) == 80);
    static_assert(offsetof(sgcl::detail::ValueOps, set_literal) == 88);
    static_assert(offsetof(sgcl::detail::ValueOps, number_text) == 96);
    static_assert(offsetof(sgcl::detail::ValueOps, get_text) == 104);
    static_assert(offsetof(sgcl::detail::ValueOps, set_text) == 112);
    static_assert(offsetof(sgcl::detail::ValueOps, has_value) == 120);
    static_assert(offsetof(sgcl::detail::ValueOps, value) == 128);
    static_assert(offsetof(sgcl::detail::ValueOps, emplace) == 136);
    static_assert(offsetof(sgcl::detail::ValueOps, reset) == 144);
    static_assert(offsetof(sgcl::detail::ValueOps, pointer_of) == 152);
    static_assert(offsetof(sgcl::detail::ValueOps, inner) == 168);
    static_assert(offsetof(sgcl::detail::ValueOps, key) == 176);
    static_assert(offsetof(sgcl::detail::ValueOps, count) == 184);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each) == 192);
    static_assert(offsetof(sgcl::detail::ValueOps, read_elements) == 200);
    static_assert(offsetof(sgcl::detail::ValueOps, element) == 208);
    static_assert(offsetof(sgcl::detail::ValueOps, element_of) == 216);
    static_assert(offsetof(sgcl::detail::ValueOps, fixed_count) == 224);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_entry) == 232);
    static_assert(offsetof(sgcl::detail::ValueOps, read_entries) == 240);
    static_assert(offsetof(sgcl::detail::ValueOps, merge_entries) == 248);
    static_assert(offsetof(sgcl::detail::ValueOps, hashed) == 256);
    static_assert(offsetof(sgcl::detail::ValueOps, bytes) == 257);
    static_assert(offsetof(sgcl::detail::ValueOps, in_place) == 258);
    static_assert(offsetof(sgcl::detail::ValueOps, calls_program) == 259);
    static_assert(offsetof(sgcl::detail::ValueOps, key_order) == 260);
    static_assert(offsetof(sgcl::detail::ValueOps, concurrent) == 261);
    static_assert(offsetof(sgcl::detail::ValueOps, read_calls_program) == 262);
    static_assert(offsetof(sgcl::detail::ValueOps, stage_stride) == 272);
    static_assert(offsetof(sgcl::detail::ValueOps, take) == 280);
    static_assert(offsetof(sgcl::detail::ValueOps, take_entries) == 288);
    static_assert(offsetof(sgcl::detail::ValueOps, byte_data) == 296);
    static_assert(offsetof(sgcl::detail::ValueOps, assign_bytes) == 304);
    static_assert(offsetof(sgcl::detail::ValueOps, default_view) == 312);
    static_assert(offsetof(sgcl::detail::ValueOps, per_object) == 320);
    static_assert(offsetof(sgcl::detail::ValueOps, own_iteration) == 321);
    static_assert(offsetof(sgcl::detail::ValueOps, type) == 328);
    static_assert(offsetof(sgcl::detail::ValueOps, convert_text) == 336);
    static_assert(offsetof(sgcl::detail::ValueOps, alternatives) == 344);
    static_assert(offsetof(sgcl::detail::ValueOps, index) == 352);
    static_assert(offsetof(sgcl::detail::ValueOps, alternative) == 360);
    static_assert(offsetof(sgcl::detail::ValueOps, emplace_alternative) == 368);
    static_assert(offsetof(sgcl::detail::ValueOps, to_json) == 376);
    static_assert(offsetof(sgcl::detail::ValueOps, clear) == 392);
    static_assert(offsetof(sgcl::detail::ValueOps, type_id) == 400);
    static_assert(offsetof(sgcl::detail::ValueOps, element_hold) == 408);
    static_assert(offsetof(sgcl::detail::ValueOps, contiguous) == 409);
    static_assert(offsetof(sgcl::detail::ValueOps, count_at) == 410);
    static_assert(offsetof(sgcl::detail::ValueOps, data_at) == 411);
    static_assert(offsetof(sgcl::detail::ValueOps, stride) == 412);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_held) == 416);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_held_entry) == 424);
    static_assert(offsetof(sgcl::detail::ValueOps, held_in) == 432);
    static_assert(offsetof(sgcl::detail::ValueOps, hold_version) == 440);
    static_assert(offsetof(sgcl::detail::ValueOps, append) == 448);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_entry_in) == 456);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_entry_checked) == 464);
    static_assert(offsetof(sgcl::detail::ValueOps, assign_bytes_checked) == 472);
    static_assert(offsetof(sgcl::detail::ValueOps, byte_data_checked) == 480);
    static_assert(offsetof(sgcl::detail::ValueOps, for_each_checked) == 488);
    static_assert(offsetof(sgcl::detail::ValueOps, take_checked) == 496);
    static_assert(offsetof(sgcl::detail::ValueOps, elements_by_value) == 504);
    static_assert(sizeof(sgcl::detail::FieldConstraint) == 56);
    static_assert(alignof(sgcl::detail::FieldConstraint) == 8);
    static_assert(offsetof(sgcl::detail::FieldConstraint, has_min) == 0);
    static_assert(offsetof(sgcl::detail::FieldConstraint, has_max) == 1);
    static_assert(offsetof(sgcl::detail::FieldConstraint, min) == 8);
    static_assert(offsetof(sgcl::detail::FieldConstraint, max) == 16);
    static_assert(offsetof(sgcl::detail::FieldConstraint, min_length) == 24);
    static_assert(offsetof(sgcl::detail::FieldConstraint, max_length) == 32);
    static_assert(offsetof(sgcl::detail::FieldConstraint, pattern) == 40);
    static_assert(offsetof(sgcl::detail::FieldConstraint, one_of_from) == 48);
    static_assert(offsetof(sgcl::detail::FieldConstraint, one_of_count) == 52);
    static_assert(sizeof(sgcl::detail::MapperEntry) == 80);
    static_assert(alignof(sgcl::detail::MapperEntry) == 8);
    static_assert(offsetof(sgcl::detail::MapperEntry, name) == 0);
    static_assert(offsetof(sgcl::detail::MapperEntry, offset) == 16);
    static_assert(offsetof(sgcl::detail::MapperEntry, ops) == 24);
    static_assert(offsetof(sgcl::detail::MapperEntry, flags) == 32);
    static_assert(offsetof(sgcl::detail::MapperEntry, map_flags) == 34);
    static_assert(offsetof(sgcl::detail::MapperEntry, names_from) == 36);
    static_assert(offsetof(sgcl::detail::MapperEntry, names_count) == 40);
    static_assert(offsetof(sgcl::detail::MapperEntry, tag) == 48);
    static_assert(offsetof(sgcl::detail::MapperEntry, number) == 56);
    static_assert(offsetof(sgcl::detail::MapperEntry, numbers_from) == 60);
    static_assert(offsetof(sgcl::detail::MapperEntry, numbers_count) == 64);
    static_assert(offsetof(sgcl::detail::MapperEntry, constraint) == 68);
    static_assert(offsetof(sgcl::detail::MapperEntry, accessor) == 72);
    static_assert(sizeof(sgcl::detail::MapperAccessor) == 96);
    static_assert(alignof(sgcl::detail::MapperAccessor) == 8);
    static_assert(offsetof(sgcl::detail::MapperAccessor, get) == 0);
    static_assert(offsetof(sgcl::detail::MapperAccessor, get_fn) == 8);
    static_assert(offsetof(sgcl::detail::MapperAccessor, set) == 16);
    static_assert(offsetof(sgcl::detail::MapperAccessor, set_fn) == 24);
    static_assert(offsetof(sgcl::detail::MapperAccessor, value_ops) == 32);
    static_assert(offsetof(sgcl::detail::MapperAccessor, view) == 40);
    static_assert(offsetof(sgcl::detail::MapperAccessor, view_of) == 48);
    static_assert(offsetof(sgcl::detail::MapperAccessor, get_place) == 56);
    static_assert(offsetof(sgcl::detail::MapperAccessor, hold) == 64);
    static_assert(offsetof(sgcl::detail::MapperAccessor, set_place) == 72);
    static_assert(offsetof(sgcl::detail::MapperAccessor, make) == 80);
    static_assert(offsetof(sgcl::detail::MapperAccessor, set_from) == 88);
    static_assert(sizeof(sgcl::detail::NameIndex) == 16);
    static_assert(alignof(sgcl::detail::NameIndex) == 8);
    static_assert(offsetof(sgcl::detail::NameIndex, slots) == 0);
    static_assert(offsetof(sgcl::detail::NameIndex, mask) == 8);
    static_assert(sizeof(sgcl::detail::MapperTable) == 96);
    static_assert(alignof(sgcl::detail::MapperTable) == 8);
    static_assert(offsetof(sgcl::detail::MapperTable, entries) == 0);
    static_assert(offsetof(sgcl::detail::MapperTable, count) == 8);
    static_assert(offsetof(sgcl::detail::MapperTable, names) == 16);
    static_assert(offsetof(sgcl::detail::MapperTable, numbers) == 24);
    static_assert(offsetof(sgcl::detail::MapperTable, constraints) == 32);
    static_assert(offsetof(sgcl::detail::MapperTable, accessors) == 40);
    static_assert(offsetof(sgcl::detail::MapperTable, unknown) == 48);
    static_assert(offsetof(sgcl::detail::MapperTable, record) == 56);
    static_assert(offsetof(sgcl::detail::MapperTable, value_form) == 64);
    static_assert(offsetof(sgcl::detail::MapperTable, index) == 72);
    static_assert(offsetof(sgcl::detail::MapperTable, view) == 88);
    static_assert(offsetof(sgcl::detail::MapperTable, representations) == 89);
    static_assert(offsetof(sgcl::detail::MapperTable, plain) == 90);
    static_assert(sizeof(sgcl::detail::MapperStateHead) == 96);
    static_assert(alignof(sgcl::detail::MapperStateHead) == 8);
    static_assert(offsetof(sgcl::detail::MapperStateHead, table) == 0);
    static_assert(sizeof(sgcl::detail::CallView) == 16);
    static_assert(alignof(sgcl::detail::CallView) == 8);
    static_assert(offsetof(sgcl::detail::CallView, of) == 0);
    static_assert(offsetof(sgcl::detail::CallView, table) == 8);
    static_assert(sizeof(sgcl::detail::ViewLink) == 24);
    static_assert(alignof(sgcl::detail::ViewLink) == 8);
    static_assert(offsetof(sgcl::detail::ViewLink, of) == 0);
    static_assert(offsetof(sgcl::detail::ViewLink, table) == 8);
    static_assert(offsetof(sgcl::detail::ViewLink, up) == 16);
}
#pragma GCC diagnostic pop
#endif
// ABI layout end
