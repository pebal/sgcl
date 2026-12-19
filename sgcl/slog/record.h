//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/mapper.h>
#include <sgcl/slog/detail/render.h>
#include <sgcl/slog/detail/text.h>
#include <sgcl/slog/detail/value.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/detail/owned.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>

namespace sgcl::inline v1::slog {
    class attr;
    class attrs;
    class record;

    // The message of a record and where in the code it was written: a
    // string literal, a const char*, a string, a std::string, a
    // std::string_view or a text slice (a text built per call gives its
    // .as_string() at the call: DESIGN 963), and the source_location of the call, which the
    // constructor's default argument takes where the call is (a pack of
    // attributes after the message leaves no place for a default
    // argument of the verb itself). Refers to the text, as the call does.
    class message {
    public:
        template<class C>
        requires std::same_as<C, const char*> || std::same_as<C, char*>
        SGCL_INLINE_HOT message(C text, source_location where = source_location::current()) noexcept
        : _p(text ? text : ""), _n(text ? std::strlen(text) : 0), _where(where) {
        }

        template<size_t N>
        SGCL_INLINE_HOT message(const char (&text)[N], source_location where = source_location::current()) noexcept
        : _p(text), _n(detail::array_length(text)), _where(where) {
        }

        // Every other text read where it lies, through its view: one form
        // for a string, a std::string, a view and a text slice (DESIGN 963);
        // a template, as the message is made at the verb's call by one
        // conversion from what the call gives
        template<class T>
        requires std::is_convertible_v<const T&, string_view> && (!std::is_pointer_v<T>) && (!std::is_array_v<T>)
              && (!std::is_same_v<T, std::nullptr_t>)
        SGCL_INLINE_HOT message(const T& text, source_location where = source_location::current()) noexcept(std::is_nothrow_convertible_v<const T&, string_view>)
        : message(static_cast<string_view>(text), where, Viewed{}) {
        }

        SGCL_INLINE_HOT string_view text() const noexcept {
            return string_view(_p, _n);
        }

        SGCL_INLINE_HOT const source_location& where() const noexcept {
            return _where;
        }

    private:
        friend struct detail::Access;

        struct Viewed {};

        SGCL_INLINE_HOT message(string_view text, source_location where, Viewed) noexcept
        : _p(text.data()), _n(text.size()), _where(where) {
        }

        const char* _p;
        size_t _n;
        source_location _where;
    };

    namespace detail {
        // What a record is: its time, level, message and place, and its
        // attributes, the logger's (a list with a Splice where the call's
        // go) and the call's (the tail), or the call's alone
        struct RecordData {
            int64_t ns = 0;
            int32_t offset = 0;
            bool utc = false;
            bool has_source = false;
            slog::level lvl = slog::level::info;
            const char* msg = "";
            size_t msg_n = 0;
            source_location where;
            const Attr* attrs = nullptr;
            size_t n = 0;
            Tail tail;
        };

        // A record's copy: its data and the memory it points into, the
        // first block of it inside the copy. First holds a record of five
        // attributes whole (about 300 bytes: the message, five attributes
        // of 48 bytes, their keys and texts, what the redaction writes),
        // so such a copy is this one managed object; a larger one goes on
        // into blocks sized to it (owned.h: Arena)
        struct RecordCopy {
            static constexpr size_t First = 448;

            Arena arena;
            RecordData data;
            alignas(16) char first[First];

            RecordCopy() noexcept {
                arena.start(first, First);
            }
        };
    }

    // A value of an attribute, as a handler reads it (slog.Value): a
    // view of the record's, valid while the record is. type() says the
    // kind; as_...() gives the value of that kind (another kind: a
    // logic_error); text() and json() write it as the two handlers do.
    // A type described by its fields is a group of them; a container,
    // a variant or a json of the program is `any`, read through text()
    // and json().
    class value {
    public:
        enum class kind : uint8_t {
            null,
            boolean,
            int64,
            uint64,
            float64,
            string,
            duration,
            time,
            group,
            any
        };

        value() noexcept = default;

        // A value of the program written through a view of its type, an
        // argument of a call ("user", slog::value(u, public_view)): a group
        // of the view's readable entries, every T it holds through the
        // view too, at any depth; a view of one value (its unnamed entry
        // alone) gives that value's text. It refers to v, as the call's
        // own arguments do: valid while v is. The program's code the walk
        // runs (a getter, a value form, a to_text, a describe, an empty(),
        // a map key's text, a replace_attr hook) may change v: a change of
        // what holds the element being written, or of a holder above it,
        // writes the value as "!ERROR:slog: the program's code changed the
        // value while it was written", nothing thrown. A getter's value
        // that is not plain is written where it lies when the getter made
        // it, else from a copy the walk holds (the getter called once more),
        // the place it gave looked at first: one on the way down is a cycle
        // ("...", in JSON json.Marshal's cycle error). What it does not
        // catch: an entry erased by its own code, an erase and an
        // insert that leave a vector's count and first element as they
        // were, the program's own sequence type whose begin(), size() or
        // iterator changes what holds it, and a getter returning a
        // reference to an object that cannot be copied, below a holder the
        // walk does not note (read across the program's code; core's mark
        // lifts it)
        template<class T>
        value(const T& v, const mapper_view<T>& view);

        SGCL_API kind type() const noexcept;

        SGCL_INLINE_HOT bool as_bool() const {
            _want(kind::boolean, "as_bool");
            return _v->b;
        }

        SGCL_INLINE_HOT int64_t as_int() const {
            _want(kind::int64, "as_int");
            return _v->i;
        }

        SGCL_INLINE_HOT uint64_t as_uint() const {
            _want(kind::uint64, "as_uint");
            return _v->u;
        }

        SGCL_INLINE_HOT double as_double() const {
            _want(kind::float64, "as_double");
            return _v->d;
        }

        SGCL_INLINE_HOT sgcl::duration as_duration() const {
            _want(kind::duration, "as_duration");
            return sgcl::duration(std::chrono::nanoseconds(_v->ns));
        }

        // The time, in a zone of its offset (UTC for none)
        SGCL_INLINE_HOT time::datetime as_time() const {
            _want(kind::time, "as_time");
            return _v->offset ? time::datetime::from_unix_nano(_v->ns, time::zone::fixed(std::chrono::seconds(_v->offset)))
                              : time::datetime::from_unix_nano(_v->ns, time::zone::utc());
        }

        // The text of a string (a value that writes itself, written)
        SGCL_INLINE_HOT string as_string() const {
            _want(kind::string, "as_string");
            if (_v->kind == detail::Kind::Formatted) {
                detail::Buf tmp;
                auto t = detail::formatted(tmp, *_v);
                return string(t.data(), t.size());
            }
            if (_v->kind == detail::Kind::Document) {
                return detail::document_text(*_v, _tail.redact);
            }
            return string(_v->s.p, _v->s.n);
        }

        // The attributes of a group, in order
        slog::attrs as_group() const;

        // The value as the text handler writes it, not quoted: 5, 1.5s,
        // [a b]; a group [k=v k2=v2]
        SGCL_API string text() const;

        // The value as the JSON handler writes it: "a", 5, {"k":1}
        SGCL_API string json() const;

    private:
        friend class attr;
        friend class attrs;
        friend struct detail::Access;

        SGCL_INLINE_HOT value(const detail::Value* v, const detail::Tail& t, const tracked_ptr<const void>& owner) noexcept
        : _v(v), _tail(t), _owner(owner) {
        }

        SGCL_INLINE_HOT void _want(kind k, const char* what) const {
            if (type() != k) {
                throw std::logic_error(std::string("sgcl::slog::value::") + what + ": a value of another kind");
            }
        }

        static inline constinit const detail::Value Null{};

        const detail::Value* _v = &Null;
        detail::Tail _tail;
        tracked_ptr<const void> _owner;   // what keeps a group made of a described type
    };

    // An attribute of a record (slog.Attr): its key and value. A view of
    // the record's as a handler reads it; one made by a program (a hook's
    // replacement, options::replace_attr) owns a copy of its key and value
    class attr {
    public:
        // Empty key, null value (decision<attr>'s T{}): an attribute that
        // writes nothing
        SGCL_INLINE_HOT attr() noexcept
        : _a(&Empty) {
        }

        // An attribute that owns a copy of its value: any loggable V (a
        // number, a text, a duration, an error, a described type made a
        // group of its fields, ...), or a group by slog::group(...) (the
        // key, when not empty, its name)
        template<class V>
        attr(string_view key, const V& value);

        // No key from a null pointer: nullptr and the literal 0, which a
        // string_view takes in C++20, refused (DESIGN 962, 963)
        template<class V>
        attr(std::nullptr_t, const V&) = delete;

        SGCL_INLINE_HOT string_view key() const noexcept {
            return string_view(_a->key, _a->key_n);
        }

        SGCL_INLINE_HOT slog::value value() const noexcept {
            return slog::value(&_a->value, _tail, _owner);
        }

    private:
        friend class attrs;
        friend struct detail::Access;

        SGCL_INLINE_HOT attr(const detail::Attr* a, const detail::Tail& t, const tracked_ptr<const void>& owner) noexcept
        : _a(a), _tail(t), _owner(owner) {
        }

        // The attribute made of a call's (on its stack) copied into memory
        // of its own, which this keeps; the key given in its place when not empty
        // redact: the logger's list the copy looks with (a record's value
        // given to it, DESIGN 1005)
        SGCL_API void _own(const detail::Attr& made, std::string_view key, const detail::Redact* redact = nullptr);

        // The logger's list a value made of a record's values carries (a
        // slog::value read from a record, a group of them at any depth): an
        // attribute the program makes of them (a hook's key renamed over
        // a.value()) copies them with the look, as the record's own are read
        template<class V>
        static const detail::Redact* _list_of(const V& v) noexcept {
            if constexpr (std::is_same_v<std::remove_cv_t<V>, slog::value>) {
                return v._tail.redact;
            } else if constexpr (detail::IsGroup<std::remove_cv_t<V>>) {
                return std::apply([](const auto&... a) noexcept {
                    const detail::Redact* r = nullptr;
                    ((r = r ? r : _list_of(a)), ...);
                    return r;
                }, v._args);
            } else {
                return nullptr;
            }
        }

        static inline constinit const detail::Attr Empty{};

        const detail::Attr* _a;
        detail::Tail _tail;
        tracked_ptr<const void> _owner;
    };

    // Where an attribute stands when options::replace_attr sees it: the
    // groups it is in, outermost first (a logger's group(), a
    // slog::group, a described type's field). A view of the writing's
    // own stack of names: valid for the call of the hook, kept by nothing
    class attr_path {
    public:
        attr_path() noexcept = default;

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _n == 0;
        }

        // The i-th group's name; i < size()
        SGCL_INLINE_HOT string_view operator[](size_t i) const noexcept {
            return string_view(_g[i].p, _g[i].n);
        }

    private:
        friend struct detail::Access;

        SGCL_INLINE_HOT attr_path(const detail::GroupName* g, size_t n) noexcept
        : _g(g), _n(n) {
        }

        const detail::GroupName* _g = nullptr;
        size_t _n = 0;
    };

    // The attributes of a group or of a record, in order (the []Attr of
    // slog's Value.Group): a range of attr, the call's attributes in
    // place of the Splice that stands for them in the logger's list. A
    // view of the record's, valid while the record is; the attributes of
    // a type described by its fields are a copy of their own, which the
    // range keeps.
    class attrs {
    public:
        // An input iterator whose * is an attr, by value
        class iterator {
        public:
            using value_type = attr;
            using difference_type = std::ptrdiff_t;
            using iterator_category = std::input_iterator_tag;

            iterator() noexcept = default;

            SGCL_INLINE_HOT attr operator*() const noexcept {
                return attr(_at, _tail, _owner);
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                ++_at;
                _settle();
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                iterator i = *this;
                ++*this;
                return i;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._at == b._at;
            }

        private:
            friend class attrs;

            SGCL_INLINE_HOT iterator(const detail::Attr* at, const detail::Attr* end, const detail::Tail& tail, bool in_tail,
                     const tracked_ptr<const void>& owner) noexcept
            : _at(at), _end(end), _tail(tail), _in_tail(in_tail), _owner(owner) {
                _settle();
            }

            // Past a Splice into the call's attributes, and at their
            // end, to the one end all iterators compare with
            SGCL_INLINE_HOT void _settle() noexcept {
                if (!_in_tail && _at != _end && _at->value.kind == detail::Kind::Splice) {
                    _in_tail = true;
                    _at = _tail.a;
                    _end = _tail.a + _tail.n;
                }
                if (_at == _end) {
                    _at = nullptr;
                }
            }

            const detail::Attr* _at = nullptr;
            const detail::Attr* _end = nullptr;
            detail::Tail _tail;
            bool _in_tail = false;
            tracked_ptr<const void> _owner;   // what keeps a copy's attributes
        };

        // No attributes
        attrs() noexcept = default;

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_a, _a + _n, _tail, false, _owner);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator();
        }

        // Walked and counted: the call's attributes stand in the list
        // in place of one entry
        SGCL_API size_t size() const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return begin() == end();
        }

    private:
        friend class value;
        friend class record;

        SGCL_INLINE_HOT attrs(const detail::Attr* a, size_t n, const detail::Tail& tail,
              const tracked_ptr<const void>& owner) noexcept
        : _a(a), _n(n), _tail(tail), _owner(owner) {
        }

        // A group's attributes, a described type's made into a copy of
        // their own first, which the range keeps
        SGCL_API static attrs _group(const detail::Value& v, const detail::Tail& t, const tracked_ptr<const void>& owner);

        const detail::Attr* _a = nullptr;
        size_t _n = 0;
        detail::Tail _tail;
        tracked_ptr<const void> _owner;
    };

    namespace detail {
        struct Access {
            static const RecordData& data(const record& r) noexcept;
            static record make(const RecordData& d) noexcept;

            SGCL_INLINE_HOT static const tracked_ptr<LevelVarState>& state(const level_var& v) noexcept {
                return v._s;
            }

            SGCL_INLINE_HOT static const Attr* of(const attr& a) noexcept {
                return a._a;
            }

            SGCL_INLINE_HOT static const Value* of(const slog::value& v) noexcept {
                return v._v;
            }

            SGCL_INLINE_HOT static const char* text(const message& m) noexcept {
                return m._p;
            }

            SGCL_INLINE_HOT static size_t size(const message& m) noexcept {
                return m._n;
            }

            // redact: the logger's list a read of its value looks with (a hook's attribute, DESIGN 1005)
            SGCL_INLINE_HOT static attr view(const Attr* a, const tracked_ptr<const void>& owner, const Redact* redact = nullptr) noexcept {
                return attr(a, Tail{nullptr, 0, redact}, owner);
            }

            SGCL_INLINE_HOT static const tracked_ptr<const void>& owner(const attr& a) noexcept {
                return a._owner;
            }

            // A copy of an attribute that owns its key and value, as
            // slog::attr(key, value) makes one (a hook's replace(a)); its
            // body in src/slog/redact.cpp, its one caller's unit
            SGCL_API static attr own(const Attr& a, const Redact* redact);

            SGCL_INLINE_HOT static attr_path path(const GroupName* g, size_t n) noexcept {
                return attr_path(g, n);
            }

            static const tracked_ptr<const void>& owner_of(const record& r) noexcept;
        };

    }



    template<class V>
    attr::attr(string_view key, const V& value)
    : _a(&Empty) {
        if constexpr (detail::IsGroup<std::remove_cv_t<V>>) {
            detail::Pack<V> pack(value);
            _own(pack.attrs[0], key, _list_of(value));
        } else {
            const char* k = "";
            detail::Pack<const char*, V> pack(k, value);
            _own(pack.attrs[0], key, _list_of(value));
        }
    }

    SGCL_INLINE_HOT attrs value::as_group() const {
        _want(kind::group, "as_group");
        return attrs::_group(*_v, _tail, _owner);
    }

    namespace detail {
        // A value made through a view, and what keeps the view: the link
        // of its views (the call's view of the value's type) and the view's
        // state
        struct ViewedValue {
            Value v;
            string keep;
            sgcl::detail::ViewLink link{};
            tracked_ptr<const void> state;
        };

        // slog::value(v, view) as an argument of a call
        template<class T>
        struct Holder<T, Category::Value> {
            SGCL_INLINE_HOT Holder(const T& x) noexcept
            : p(&x) {
            }

            SGCL_INLINE_HOT void fill(Value& v) const noexcept {
                v = *Access::of(*p);
            }

            const T* p;
        };
    }

    template<class T>
    value::value(const T& v, const mapper_view<T>& view) {
        static_assert(sgcl::detail::WholeCallView<T>, "slog::value: a view of a number, a bool or an enum is given at an entry, never to a whole value");
        tracked_ptr<detail::ViewedValue> held = make_tracked<detail::ViewedValue>();
        held->state = sgcl::detail::MapperAccess::state(view);
        const sgcl::detail::MapperTable* t = sgcl::detail::MapperAccess::table(view);
        held->link = sgcl::detail::ViewLink{sgcl::detail::value_ops<T>(), t, nullptr};
        detail::field_value(held->v, std::addressof(v), sgcl::detail::value_ops<T>(), nullptr, nullptr, held->keep, t ? &held->link : nullptr);
        _v = &held->v;
        _owner = static_pointer_cast<const void>(held);
    }





    // A record as a handler of the program gets it (slog.Record): the
    // time, the level, the message, where it was written, and the
    // attributes — the logger's (from with(), inside its groups) and the
    // call's, as a tree in which a logger's group() is an attribute of
    // kind group that holds what came after it. A view of the stack of
    // the call, valid for the call to handle(); clone() is a copy that
    // owns all it holds, to keep (slog::memory keeps those).
    class record {
    public:
        record() noexcept = default;

        // The time, in the logger's zone (local, or UTC with options::utc)
        SGCL_INLINE_HOT time::datetime time() const noexcept {
            return _d.utc ? time::datetime::from_unix_nano(_d.ns, time::zone::utc()) : time::datetime::from_unix_nano(_d.ns);
        }

        SGCL_INLINE_HOT slog::level level() const noexcept {
            return _d.lvl;
        }

        SGCL_INLINE_HOT string_view message() const noexcept {
            return string_view(_d.msg, _d.msg_n);
        }

        // Where the call is; the logger's .source() makes the handlers
        // write it
        SGCL_INLINE_HOT const source_location& source() const noexcept {
            return _d.where;
        }

        SGCL_INLINE_HOT bool has_source() const noexcept {
            return _d.has_source;
        }

        SGCL_INLINE_HOT attrs::iterator begin() const noexcept {
            return _range().begin();
        }

        SGCL_INLINE_HOT attrs::iterator end() const noexcept {
            return attrs::iterator();
        }

        // The attributes at the top of the tree
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _range().size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _range().empty();
        }

        // A copy that owns everything: the texts, the attributes, the
        // values of the program made data (a described type a group, a
        // container its two texts)
        SGCL_API record clone() const;

    private:
        friend struct detail::Access;

        SGCL_INLINE_HOT attrs _range() const noexcept {
            return attrs(_d.attrs, _d.n, _d.tail, _owner);
        }

        detail::RecordData _d;
        tracked_ptr<const void> _owner;   // a clone's copy
    };

    namespace detail {
        SGCL_INLINE_HOT const RecordData& Access::data(const record& r) noexcept {
            return r._d;
        }

        SGCL_INLINE_HOT record Access::make(const RecordData& d) noexcept {
            record r;
            r._d = d;
            return r;
        }

        SGCL_INLINE_HOT const tracked_ptr<const void>& Access::owner_of(const record& r) noexcept {
            return r._owner;
        }

        // r's copy into `ar` (what clone() makes, and the copy a handler of
        // the program gets with the redaction and the hook applied): its
        // data in `to`, everything it points at in the arena
        SGCL_API void copy_record(const record& r, Arena& ar, RecordData& to);
    }
}
