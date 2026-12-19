//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

// A type of the program described by its fields, once for every format: a
// method `void describe(field_list& f)` that names each field
// (f.add("name", name)), read and written by JSON, CSV, XML, protobuf, CBOR
// and slog alike, and the default view of the type for mapper_view and
// mapper (mapper.h).
//
//     struct user {
//         string name;
//         int age = 0;
//         optional<address> home;
//
//         void describe(field_list& f) {
//             f.add("name", name).required();
//             f.add("age", age).omit_empty();
//             f.add("home", home);
//         }
//     };
//
// A type of another library is described by a free function
// `void describe(field_list& f, lib::point& p)` that argument-dependent
// lookup finds, or given a view by a call (mapper_view). Two doors for a
// type fields cannot describe: `json to_json() const` with
// `static optional<T> from_json(const json&)` (JSON only), and
// `string to_text() const` with `static optional<T> from_text(const string&)`
// (one text for every format: a JSON string, a CSV field, an XML attribute,
// a key of a map).
//
// How it works, for the formats: describe() runs once for the type, on one
// object made for it, and the place of every field becomes an offset from
// the object; the names, the operations of each field's type
// (detail::ValueOps: one constant table per type) and the options go into a
// table of the type, kept for the rest of the program (it holds no tracked
// pointer). A format walks that table for every object of the type. So
// describe adds the same fields for every object, and only the object's own
// members (members of members and of base classes included); a field
// outside the object ends the program with a message naming the type and
// the field. A type without a default constructor, or with virtual
// functions, is described object by object, as it is read or written.
namespace sgcl::inline v1 {
    namespace detail {
        struct FieldAccess;
        class DefaultTable;
    }

    // What describe() fills: the fields of an object, in their order
    class field_list {
    public:
        // The options of one field, chained after field_list::add: made by
        // add alone, for the field it added (its place in the list), so an
        // option set through a field kept past the next add is still that
        // field's
        class field {
        public:
            field(const field&) = delete;
            field& operator=(const field&) = delete;

            // Missing from the input: missing_field (by default a missing
            // field keeps its value)
            SGCL_INLINE_HOT field& required() noexcept {
                return _set(detail::Required);
            }

            // Not written when it is empty: 0, false, "", an empty
            // container, nullopt, nullptr, a default value of a type of
            // fields
            SGCL_INLINE_HOT field& omit_empty() noexcept {
                return _set(detail::OmitEmpty);
            }

            // A number or a boolean written as a string and read from one:
            // "12" (Go's `json:",string"`; quoted, not as_string, which is
            // the name of a json value's string)
            SGCL_INLINE_HOT field& quoted() noexcept {
                return _set(detail::AsString);
            }

            // XML: the field is an attribute of the element, not an element
            SGCL_INLINE_HOT field& attribute() noexcept {
                return _set(detail::Attribute);
            }

            // XML: the field is the text of the element
            SGCL_INLINE_HOT field& text() noexcept {
                return _set(detail::Text);
            }

            // An enum written as one of the names: the name of the value v
            // is names[v] (the values from 0); a value past the names is an
            // error when written, a name not among them when read
            field& names(std::initializer_list<const char*> names) noexcept;

            // A variant written as an object with a tag: {"type": "circle",
            // ...the circle's fields}; the names of the alternatives in
            // their order, each alternative a type with describe()
            field& tagged(const char* key, std::initializer_list<const char*> names) noexcept;

            // The field's number: its key in protobuf and in the CBOR of
            // object graphs, where a name may change and a number may not
            // (1 to 536870911, each once in a type)
            SGCL_INLINE_HOT field& number(uint32_t n) noexcept {
                _info().number = n;
                return *this;
            }

            // protobuf: an integer written as sint32 or sint64 (zigzag)
            SGCL_INLINE_HOT field& zigzag() noexcept {
                return _set(detail::Zigzag);
            }

            // protobuf: an integer written as fixed32, fixed64 (unsigned) or
            // sfixed32, sfixed64 (signed), by its size
            SGCL_INLINE_HOT field& fixed() noexcept {
                return _set(detail::Fixed);
            }

            // protobuf: a repeated number written as a field per element,
            // as proto2 writes it, rather than packed (proto3's); either is
            // read
            SGCL_INLINE_HOT field& unpacked() noexcept {
                return _set(detail::Unpacked);
            }

            // protobuf: a map's key written as sint32 or sint64 (zigzag), or
            // as fixed32, fixed64, sfixed32 or sfixed64 by its size; the
            // same for its value (map<string, sint32> is value_zigzag())
            SGCL_INLINE_HOT field& key_zigzag() noexcept {
                _info().map_flags |= detail::KeyZigzag;
                return *this;
            }

            SGCL_INLINE_HOT field& key_fixed() noexcept {
                _info().map_flags |= detail::KeyFixed;
                return *this;
            }

            SGCL_INLINE_HOT field& value_zigzag() noexcept {
                _info().map_flags |= detail::ValueZigzag;
                return *this;
            }

            SGCL_INLINE_HOT field& value_fixed() noexcept {
                _info().map_flags |= detail::ValueFixed;
                return *this;
            }

            // A number at least v, at most v (an integer, a float, an enum's
            // value; an optional's or a pointer's when there is one)
            field& min(double v) noexcept;
            field& max(double v) noexcept;

            // A string of at least min and at most max code points, a
            // container of as many elements, a map of as many entries
            field& length(size_t min, size_t max = SIZE_MAX) noexcept;

            // A string in which the pattern of txt::regex is found (JSON
            // Schema's "pattern": anywhere, ^ and $ for the whole); a
            // literal
            field& pattern(const char* regex) noexcept;

            // A string that is one of these
            field& one_of(std::initializer_list<const char*> values) noexcept;

            // A protobuf oneof: an optional<variant<...>> whose alternatives
            // are fields of their own, each with its name (proto3's JSON)
            // and its number, in the order of the variant's alternatives
            field& oneof(std::initializer_list<const char*> names, std::initializer_list<uint32_t> numbers) noexcept;

        private:
            friend class field_list;

            SGCL_INLINE_HOT field(field_list* list, size_t index) noexcept
            : _list(list), _index(index) {
            }

            SGCL_INLINE_HOT detail::MapperEntry& _info() noexcept {
                return _list->_fields[_index];
            }

            SGCL_INLINE_HOT field& _set(uint16_t f) noexcept {
                _info().flags |= f;
                return *this;
            }

            detail::FieldConstraint& _constraint() noexcept;

            field_list* _list;
            size_t _index;
        };

        field_list() noexcept = default;

        field_list(const field_list&) = delete;
        field_list& operator=(const field_list&) = delete;

        // A field of the object: its name in the formats (a literal: the
        // type's table keeps it) and the member itself
        template<class Name, class T>
        requires std::same_as<Name, const char*> || std::same_as<Name, char*>
        SGCL_INLINE_HOT field add(Name name, T& value) noexcept {
            return _add(std::string_view(name), value);
        }

        // A literal's length is its type's: no strlen for every field. An
        // array whose last character before the terminator is a zero too
        // holds a shorter string, and is measured as a pointer is.
        template<size_t N, class T>
        SGCL_INLINE_HOT field add(const char (&name)[N], T& value) noexcept {
            const bool literal = N >= 2 && name[N - 1] == 0 && name[N - 2] != 0;
            return _add(literal ? std::string_view(name, N - 1) : std::string_view(name), value);
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _fields.size();
        }

        // Where a format that can keep what it does not know (protobuf: the
        // fields of numbers the type has none of) keeps it, to write it back
        // when the object is written: the raw bytes, in the format's own form
        SGCL_INLINE_HOT void keep_unknown(vector<byte>& raw) noexcept {
            _unknown = _offset_of(std::addressof(raw));
        }

    private:
        friend struct detail::FieldAccess;
        friend class detail::DefaultTable;

        SGCL_INLINE_HOT ptrdiff_t _offset_of(const void* p) const noexcept {
            return ptrdiff_t(reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(_base));
        }

        template<class T>
        SGCL_INLINE_HOT field _add(std::string_view name, T& value) noexcept {
            detail::MapperEntry f;
            f.name = name;
            f.offset = _offset_of(std::addressof(value));
            f.ops = detail::value_ops<std::remove_cv_t<T>>();
            _fields.push_back(f);
            return field(this, _fields.size() - 1);
        }

        detail::SmallList<detail::MapperEntry, 16> _fields;
        detail::SmallList<const char*, 16> _names;
        detail::SmallList<uint32_t, 8> _numbers;
        detail::SmallList<detail::FieldConstraint, 8> _constraints;
        const void* _base = nullptr;
        ptrdiff_t _unknown = detail::NoUnknown;
        detail::MapperTable _table;
    };

    SGCL_INLINE_HOT field_list::field& field_list::field::names(std::initializer_list<const char*> names) noexcept {
        auto& info = _info();
        info.names_from = uint32_t(_list->_names.size());
        info.names_count = uint32_t(names.size());
        _list->_names.append(names.begin(), names.end());
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::tagged(const char* key, std::initializer_list<const char*> names) noexcept {
        this->names(names);
        _info().tag = key;
        return *this;
    }

    // The field's constraint, made at its first option
    SGCL_INLINE_HOT detail::FieldConstraint& field_list::field::_constraint() noexcept {
        auto& f = _info();
        if (!f.constraint) {
            _list->_constraints.emplace_back();
            f.constraint = uint32_t(_list->_constraints.size());
        }
        return _list->_constraints[f.constraint - 1];
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::min(double v) noexcept {
        auto& c = _constraint();
        c.has_min = true;
        c.min = v;
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::max(double v) noexcept {
        auto& c = _constraint();
        c.has_max = true;
        c.max = v;
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::length(size_t min, size_t max) noexcept {
        auto& c = _constraint();
        c.min_length = min;
        c.max_length = max;
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::pattern(const char* regex) noexcept {
        _constraint().pattern = regex;
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::one_of(std::initializer_list<const char*> values) noexcept {
        auto& c = _constraint();
        c.one_of_from = uint32_t(_list->_names.size());
        c.one_of_count = uint32_t(values.size());
        _list->_names.append(values.begin(), values.end());
        return *this;
    }

    SGCL_INLINE_HOT field_list::field& field_list::field::oneof(std::initializer_list<const char*> names, std::initializer_list<uint32_t> numbers) noexcept {
        this->names(names);
        auto& info = _info();
        info.numbers_from = uint32_t(_list->_numbers.size());
        info.numbers_count = uint32_t(numbers.size());
        _list->_numbers.append(numbers.begin(), numbers.end());
        return *this;
    }

    namespace detail {
        // What a format reads of a field_list and of a table
        struct FieldAccess {
            // The list emptied, to be filled by describe() of the object at base
            SGCL_INLINE_HOT static void begin(field_list& l, const void* base) noexcept {
                l._fields.clear();
                l._names.clear();
                l._numbers.clear();
                l._constraints.clear();
                l._unknown = NoUnknown;
                l._base = base;
            }

            // The table of what the list holds now (of the type record)
            SGCL_INLINE_HOT static const MapperTable& table(field_list& l, const ValueOps* record) noexcept {
                MapperTable& t = l._table;
                t = MapperTable{};
                t.entries = l._fields.data();
                t.count = uint32_t(l._fields.size());
                t.names = l._names.data();
                t.numbers = l._numbers.data();
                t.constraints = l._constraints.data();
                t.unknown = l._unknown;
                t.record = record;
                if (record && !record->per_object) {
                    t.plain = table_plain(t);   // a table made once: the walk over its entries once
                }
                return t;
            }

            // The number of a variant's alternative i (oneof()); 0 for none
            SGCL_INLINE_HOT static uint32_t alternative_number(const MapperTable& t, const MapperEntry& f, size_t i) noexcept {
                return i < f.numbers_count ? t.numbers[f.numbers_from + i] : 0;
            }

            // An entry's constraint, or nullptr
            SGCL_INLINE_HOT static const FieldConstraint* constraint(const MapperTable& t, const MapperEntry& f) noexcept {
                return f.constraint ? &t.constraints[f.constraint - 1] : nullptr;
            }

            // The raw bytes keep_unknown gave, in the object at base, or nullptr
            SGCL_INLINE_HOT static vector<byte>* unknown(const MapperTable& t, const void* base) noexcept {
                return t.unknown == NoUnknown ? nullptr : static_cast<vector<byte>*>(const_cast<void*>(static_cast<const void*>(static_cast<const char*>(base) + t.unknown)));
            }

            // The names given to the entry (names() or tagged())
            SGCL_INLINE_HOT static std::string_view name(const MapperTable& t, const MapperEntry& f, size_t i) noexcept {
                return i < f.names_count ? std::string_view(t.names[f.names_from + i]) : std::string_view();
            }

            // The index of a name among the entry's, or the count when it is none of them
            static size_t index_of(const MapperTable& t, const MapperEntry& f, std::string_view n) noexcept {
                for (size_t i = 0; i < f.names_count; ++i) {
                    if (n == t.names[f.names_from + i]) {
                        return i;
                    }
                }
                return f.names_count;
            }
        };

        // The field lists of a walk over values nested in one another (a
        // tree read into a type, a type written), one a depth, on the heap
        // and reused, for the types described object by object (a type's
        // table is made once otherwise, and needs no list): a field_list is
        // about 2 KB (its entries, names and constraints kept in place), so
        // one on the stack at every level took a thread of 512 KB of stack
        // past its end at about 200 levels of input (the audit's group d).
        // The one of a depth stays the caller's until the walk goes back
        // above that depth.
        class FieldFrames {
        public:
            SGCL_API field_list& at(uint32_t depth);

        private:
            std::vector<std::unique_ptr<field_list>> _frames;
        };

        // The index of a table's names (open addressing, twice as many
        // slots as entries), for a table of eight entries or more; null
        // for a shorter one, which a walk of its entries finds names in
        SGCL_API std::unique_ptr<uint32_t[]> make_name_index(MapperTable& t);

        // A type's default table: describe() run once on a probe of the
        // type, its fields' places made offsets from the probe, the entries
        // and their side tables copied into one block of their exact size.
        // Kept for the rest of the program and never destroyed (a format
        // may run on another thread while the program ends), as the type's
        // operations are: it holds no tracked pointer (the names and the
        // options are literals)
        class DefaultTable {
        public:
            template<class T>
            explicit DefaultTable(std::type_identity<T>) {
                field_list list;
                if constexpr (sizeof(T) <= 16384) {
                    T probe = T();
                    _describe(list, probe);
                } else {
                    auto probe = make_tracked<T>();
                    _describe(list, *probe);
                }
                _finish(list, value_ops<T>(), sizeof(T));
            }

            DefaultTable(const DefaultTable&) = delete;
            DefaultTable& operator=(const DefaultTable&) = delete;

            SGCL_INLINE_HOT const MapperTable* get() const noexcept {
                return &_table;
            }

        private:
            template<class T>
            static void _describe(field_list& list, T& probe) {
                FieldAccess::begin(list, std::addressof(probe));
                describe_of(probe, list);
            }

            // The table over a copy of the list's arrays; the end of the
            // program for a field outside the object (of size bytes)
            SGCL_API void _finish(field_list& list, const ValueOps* record, size_t size);

            MapperTable _table;
            std::unique_ptr<std::byte[]> _block;
            std::unique_ptr<uint32_t[]> _index;
        };

        // Whether the formats walk a type's table made once (DESIGN 529,
        // adopted after the quiet A/B against describe run per object);
        // SGCL_DESCRIBE_PER_OBJECT, a test-only setting
        // (tests_describe_per_object), describes each object
#if defined(SGCL_DESCRIBE_PER_OBJECT)
        inline constexpr bool DescribeOnce = false;
#else
        inline constexpr bool DescribeOnce = true;
#endif

        template<class T>
        struct RecordOps {
            // Whether a table made from a probe holds for every object: a
            // type made by default, without virtual functions (whose
            // describe may be another type's on a base) or a virtual base
            // (not final: the base sits elsewhere inside a derived object)
            static constexpr bool Probed = std::is_default_constructible_v<T> && MembersAtFixedOffsets<T> && !std::is_abstract_v<T>;

            // The formats walk the type's table made once, or describe
            // each object
            static constexpr bool Once = DescribeOnce && Probed;

            // The type's names without an object (a default view's size,
            // find, name): the table made once, or one made once from a
            // probe for them alone; null for a type no probe can be made of
            static const MapperTable* names() {
                if constexpr (Once) {
                    return default_view(nullptr, nullptr);
                } else if constexpr (std::is_default_constructible_v<T> && !std::is_abstract_v<T>) {
                    static const DefaultTable& table = *new DefaultTable(std::type_identity<T>{});
                    return table.get();
                } else {
                    return nullptr;
                }
            }

            // The table of the object at p: the type's, made once in the
            // image that asks (a template's static: a shared library and the
            // program each make their own, never one found by the type's
            // identity across them, DESIGN 589), or the object's own in
            // scratch (never null for such a type: ValueOps::per_object)
            static const MapperTable* default_view(void* p, field_list* scratch) {
                if constexpr (Once) {
                    static const DefaultTable& table = *new DefaultTable(std::type_identity<T>{});
                    return table.get();
                } else {
                    FieldAccess::begin(*scratch, p);
                    describe_of(*static_cast<T*>(p), *scratch);
                    return &FieldAccess::table(*scratch, value_ops<T>());
                }
            }

            static string convert_text(const void* p) {
                const T& v = *static_cast<const T*>(p);
                if constexpr (ConvertsToString<T>) {
                    return v.operator sgcl::string();
                } else {
                    return string(v.operator std::string());
                }
            }
        };
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::field_list::field) == 16);
    static_assert(alignof(sgcl::field_list::field) == 8);
    static_assert(sizeof(sgcl::field_list) == 2128);
    static_assert(alignof(sgcl::field_list) == 8);
}
#endif
// ABI layout end
