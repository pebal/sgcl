//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/encoding/detail/bool_class.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/detail/small_vector.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;
        struct TomlAccess;
        class TomlParser;
        class TomlWriter;
    }

    // One TOML value (TOML v1.0.0), immutable, as json is one JSON value: a
    // pointer, a word and a kind, 24 bytes, shared by copying. A document is
    // a table; a number, a boolean and a date or time keep their text as
    // written, the string its characters. Read by parse, written by to_string.
    class toml
    : public mixin::document_ops<toml>
    , public mixin::file_format<toml> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
        using error = encoding::error;

        // The kinds of TOML
        enum class kind : uint8_t {
            table = 0,
            string,
            integer,
            floating,
            boolean,
            offset_datetime,   // 1979-05-27T07:32:00-08:00: an instant
            local_datetime,    // 1979-05-27T07:32:00: a date and a time, no zone
            local_date,        // 1979-05-27
            local_time,        // 07:32:00
            array
        };

        // A member of a table: a key and its value
        struct member;

        // What a parse accepts
        struct options {
            uint32_t max_depth = 512;   // tables and arrays inside one another
            size_t max_size = size_t(64) << 20;   // the text's bytes: limit_exceeded past it; of a stream at most max_size + 1 bytes read
        };

        // --- making one ---

        // An empty table
        SGCL_API toml() noexcept = default;

        template<class B>
        requires std::same_as<B, bool>
        toml(B b) noexcept
        : toml(kind::boolean, string(b ? "true" : "false")) {
        }

        // A class whose implicit conversion picks bool
        // (std::vector<bool>::reference, std::atomic<bool>, an operator
        // bool however qualified) is refused, never taken for a number: the
        // program writes bool(x) (DESIGN 1456)
        template<class B>
        requires detail::BoolClass<B> && (!std::derived_from<std::remove_cvref_t<B>, toml>)
              && (!req::declares<std::remove_cvref_t<B>, sgcl::family::text>)
        toml(B&&) = delete;

        // An integer: TOML's are 64-bit signed (§Integer), so an unsigned
        // value past INT64_MAX is invalid_argument (it would be written as
        // a text toml::parse refuses)
        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>) && (!std::same_as<I, char>) && (!std::same_as<I, wchar_t>)
              && (!std::same_as<I, char8_t>) && (!std::same_as<I, char16_t>) && (!std::same_as<I, char32_t>)
        toml(I v) noexcept(std::is_signed_v<I> || sizeof(I) < sizeof(int64_t))
        : toml(kind::integer, string(std::to_string(_checked(v)))) {
        }

        // A float: its shortest digits, inf, -inf, nan
        SGCL_API toml(double d) noexcept;

        SGCL_INLINE_HOT toml(const string& s) noexcept
        : toml(kind::string, s) {
        }

        SGCL_INLINE_HOT toml(const char* s) noexcept
        : toml(kind::string, string(s)) {
        }

        // An offset date-time: the instant in the offset of its zone at it
        SGCL_API toml(const time::datetime& t) noexcept;

        // A local date
        SGCL_API toml(const time::date& d) noexcept;

        // A local time, the time since midnight; and a local date-time.
        // invalid_argument for a time outside a day
        SGCL_API static toml local_time(duration since_midnight);
        SGCL_API static toml local_datetime(const time::date& d, duration since_midnight);

        static toml array(std::initializer_list<toml> elements) noexcept;
        SGCL_API static toml array(const vector<toml>& elements) noexcept;
        SGCL_API static toml table(std::initializer_list<member> members) noexcept;
        SGCL_API static toml table(const vector<member>& members) noexcept;

        // A JSON value as TOML: null has no TOML and is left out of a table
        // and an array (a null alone, an empty table)
        SGCL_API static toml from_json(const json& j) noexcept;

        // --- reading and writing ---

        SGCL_API static expected<toml, error> parse(string_view text) noexcept;
        SGCL_API static expected<toml, error> parse(string_view text, const options& o) noexcept;
        SGCL_API static expected<toml, error> parse(const io::reader& in);
        SGCL_API static expected<toml, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<toml, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<toml, error>> async_parse(io::reader in, options o) noexcept;

        // A document of a table: its values, then its tables as [a.b] and
        // its arrays of tables as [[a.b]]. invalid_argument for a value that
        // is no table, or one deeper than 512 levels
        SGCL_API string to_string() const;

        // --- files: one line each ---

        // A document of a file, read as parse reads it: toml::load("app.toml"); to_string into a file, made or
        // written over; the same in a task. load, save, async_load and async_save are mixin::file_format's: a
        // file that does not open is errc::io, io_error() saying why

        // As JSON: a date or a time its text
        SGCL_API json to_json() const noexcept;

        // --- what it is ---

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // The kind as every tree format names it (encoding::value_kind): a
        // table is a map, an integer and a float a number, the four dates
        // and times other
        SGCL_INLINE_HOT encoding::value_kind value_kind() const noexcept {
            switch (_kind) {
                case kind::table: return encoding::value_kind::map;
                case kind::string: return encoding::value_kind::string;
                case kind::integer:
                case kind::floating: return encoding::value_kind::number;
                case kind::boolean: return encoding::value_kind::boolean;
                case kind::array: return encoding::value_kind::array;
                default: return encoding::value_kind::other;
            }
        }

        SGCL_INLINE_HOT bool is_table() const noexcept {
            return _kind == kind::table;
        }

        SGCL_INLINE_HOT bool is_array() const noexcept {
            return _kind == kind::array;
        }

        SGCL_INLINE_HOT bool is_string() const noexcept {
            return _kind == kind::string;
        }

        SGCL_INLINE_HOT bool is_integer() const noexcept {
            return _kind == kind::integer;
        }

        SGCL_INLINE_HOT bool is_floating() const noexcept {
            return _kind == kind::floating;
        }

        SGCL_INLINE_HOT bool is_number() const noexcept {
            return _kind == kind::integer || _kind == kind::floating;
        }

        // Any of the four dates and times
        SGCL_INLINE_HOT bool is_datetime() const noexcept {
            return _kind == kind::offset_datetime || _kind == kind::local_datetime || _kind == kind::local_date || _kind == kind::local_time;
        }

        // The value (DESIGN 713, 857): mixin::document_ops's is_bool …
        // is_string, the conversions as_bool() … as_double() (an optional)
        // and as_bool(fallback) … as_double(fallback), empty(); as_uint for
        // a non-negative integer

        // The text of the value whatever its kind (DESIGN 720): a scalar's
        // as written (a number's, a boolean's, a date's TOML literal; a
        // string's characters, its object shared), a table's document
        // (to_string()), an array's inline form ([1, 2]).
        // invalid_argument for a value deeper than 512 levels
        SGCL_INLINE_HOT string as_string() const {
            if (_kind != kind::table && _kind != kind::array) {
                return _text();
            }
            return _collection_text();
        }

        // An offset date-time's instant, in the fixed zone of its offset
        SGCL_API optional<time::datetime> as_datetime() const noexcept;

        // A local date-time, or a local date at midnight, as the instant of
        // that clock in the zone; an offset date-time's instant in the zone
        SGCL_API optional<time::datetime> as_datetime(const time::zone& z) const noexcept;

        // The date of a date or a date-time
        SGCL_API optional<time::date> as_date() const noexcept;

        // The time since midnight of a time or a date-time
        SGCL_API optional<duration> as_time() const noexcept;

        // A number, a boolean, a date or a time as written; a string's
        // characters; empty for a table and an array
        SGCL_API string text() const noexcept;

        // --- inside it ---

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _kind == kind::table || _kind == kind::array ? size_t(_bits) : 0;
        }

        // An array's element at the index; an empty table past the end
        SGCL_INLINE_HOT toml operator[](size_t index) const noexcept {
            return _kind == kind::array && index < _bits ? _elements()[index] : toml();
        }

        // A table's value of the key; an empty table when there is none
        SGCL_API toml operator[](string_view key) const noexcept;

        // No key of a null pointer: the keys are text, and a null pointer,
        // which a view takes (C++20), is none (a literal 0 is the index)
        template<class N>
        requires std::same_as<N, std::nullptr_t>
        toml operator[](N) const = delete;

        bool contains(string_view key) const noexcept;
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        bool contains(std::same_as<std::nullptr_t> auto) const = delete;

        SGCL_API slice<const toml> elements() const noexcept;
        SGCL_API slice<const member> members() const noexcept;

        // New versions: a table with the key set, without it; an array with
        // the element at the index set (one past the end appending), an
        // array with the value appended
        SGCL_API toml set(const string& key, const toml& value) const noexcept;
        SGCL_API toml set(size_t index, const toml& value) const noexcept;
        SGCL_API toml erase(string_view key) const noexcept;
        toml erase(std::same_as<std::nullptr_t> auto) const = delete;
        SGCL_API toml push_back(const toml& value) const noexcept;

        // Deep: scalars by their kind and the value they read (0xFF is 255,
        // 1e2 is 100.0, every nan one value, an offset date-time by its
        // instant), tables as sets of members
        friend bool operator==(const toml& a, const toml& b) noexcept {
            return a._equals(b);
        }

        // A string node of these characters, in either order (a node is
        // text; == keeps the node's meaning: the integer 8080 is no "8080")
        SGCL_INLINE_HOT friend bool operator==(const toml& a, const string& b) noexcept {
            return a._kind == kind::string && a._text() == b;
        }

        // The same of a literal or a pointer to characters, as toml(b) reads it
        friend bool operator==(const toml& a, const char* b) noexcept {
            return a == toml(b);
        }

        // The same of a slice of characters, in either order: one of its
        // own, so that the text provider's comparison of a slice with a
        // text (by the node's text: 8080 would equal "8080") never stands
        // for a node (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const toml& a, const string_slice& b) noexcept {
            return a._kind == kind::string && a._text().as_string_view() == b.as_string_view();
        }

        // The same of a slice of mutable characters (a vector<char>'s or a
        // managed array's as_slice()): text too, through the same provider,
        // so one of its own as well (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const toml& a, const slice<char>& b) noexcept {
            return a._kind == kind::string && a._text().as_string_view() == b.as_string_view();
        }

        // No order of a node against text: a node is text by its
        // as_string(), and the text provider's <=> would order it by that
        // text, while == above keeps the node's meaning; s < j does not
        // compile, in either order (DESIGN 785)
        friend std::strong_ordering operator<=>(const toml&, const string&) = delete;
        friend std::strong_ordering operator<=>(const toml&, const string_slice&) = delete;
        friend std::strong_ordering operator<=>(const toml&, const slice<char>&) = delete;
        friend std::strong_ordering operator<=>(const toml&, const char*) = delete;

        SGCL_API size_t hash() const noexcept;

    private:
        friend struct detail::TomlAccess;
        friend class detail::TomlParser;
        friend class detail::TomlWriter;
        friend struct detail::DocumentAccess;

        SGCL_API string _collection_text() const;

        // For mixin::document_ops: the value of a boolean or a number node
        // from its kept text, and a text read as a number of TOML's grammar
        // (its integers with _ and 0x, 0o, 0b; its floats, inf and nan)
        SGCL_API detail::DocumentNumber _number() const noexcept;
        SGCL_API static detail::DocumentNumber _read_number(std::string_view text) noexcept;

        // An integer TOML holds: an unsigned one past INT64_MAX refused
        template<class I>
        static I _checked(I v) noexcept(std::is_signed_v<I> || sizeof(I) < sizeof(int64_t)) {
            if constexpr (!std::is_signed_v<I> && sizeof(I) >= sizeof(int64_t)) {
                if (uint64_t(v) > uint64_t(INT64_MAX)) {
                    throw invalid_argument("sgcl::encoding::toml: an integer past INT64_MAX, which TOML does not hold");
                }
            }
            return v;
        }

        tracked_ptr<const void> _ptr;   // a scalar's text, a collection's buffer
        uint64_t _bits = 0;             // a collection's count
        kind _kind = kind::table;

        SGCL_INLINE_HOT toml(kind k, const string& text) noexcept
        : _ptr(text.as_slice().owner()), _kind(k) {
        }

        SGCL_INLINE_HOT string _text() const noexcept {
            return sgcl::detail::StringAccess::over<string>(_ptr);
        }

        SGCL_INLINE_HOT const toml* _elements() const noexcept {
            return static_cast<const toml*>(_ptr.get());
        }

        const member* _members() const noexcept;
        SGCL_API size_t _find(std::string_view key) const noexcept;
        SGCL_API bool _equals(const toml& o) const noexcept;
    };

    static_assert(sizeof(toml) == 24, "a toml is a pointer, a word and a kind");

    struct toml::member {
        string key;
        toml value;
    };

    namespace detail {
        struct TomlAccess {
            template<class T>
            static tracked_ptr<const void> buffer(const T* first, size_t n) noexcept {
                tracked_ptr<const void> owner;
                if (n) {
                    T* p = json_buffer<T>(n, owner);
                    for (size_t i = 0; i < n; ++i) {
                        Maker<T>::construct(p + i, first[i]);
                    }
                }
                return owner;
            }

            static toml scalar(toml::kind k, const string& text) noexcept {
                return toml(k, text);
            }

            SGCL_API static toml collection(toml::kind k, tracked_ptr<const void> owner, size_t n) noexcept;

            // A table's members as they lie, their count in n (0 for no
            // table): read while the caller holds the document, no slice made
            SGCL_INLINE_HOT static const toml::member* members(const toml& t, size_t& n) noexcept {
                n = t._kind == toml::kind::table ? size_t(t._bits) : 0;
                return n ? t._members() : nullptr;
            }
        };

        SGCL_INLINE_HOT bool toml_digit(char c) noexcept {
            return c >= '0' && c <= '9';
        }

        // The fields of a date, a time, or a date-time with its offset, read
        // from its text (known good: the parse checked it)
        struct TomlMoment {
            bool has_date = false, has_time = false, has_offset = false;
            int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
            uint32_t ns = 0;
            int offset = 0;   // seconds east of UTC
        };

        // The text of a date, a time or a date-time checked and read: false
        // for what TOML does not take (a field out of its range, a day the
        // month has not, a missing second)
        SGCL_API bool toml_moment(std::string_view s, TomlMoment& m) noexcept;

        // A number's text: its value, the underscores and the prefixes read
        SGCL_API bool toml_integer(std::string_view s, int64_t& out) noexcept;

        SGCL_API optional<double> toml_float(std::string_view s) noexcept;

        SGCL_API std::string toml_float_text(double d) noexcept;

        inline std::string toml_two(int v) {
            return std::string(1, char('0' + v / 10)) + char('0' + v % 10);
        }

        SGCL_API std::string toml_time_text(int64_t ns_of_day);

        SGCL_API std::string toml_date_text(const time::date& d);
    }

    // --- making ---







    inline toml toml::array(std::initializer_list<toml> elements) noexcept {
        return detail::TomlAccess::collection(kind::array, detail::TomlAccess::buffer(elements.begin(), elements.size()), elements.size());
    }

    inline const toml::member* toml::_members() const noexcept {
        return static_cast<const member*>(_ptr.get());
    }



    inline bool toml::contains(string_view key) const noexcept {
        return _find(key) != size_t(-1);
    }

    // --- values ---

    namespace detail {
        // The seconds since 1970 of the moment's clock (its UTC seconds once
        // the offset is taken off); a leap second as the second before
        SGCL_API int64_t toml_wall_seconds(const TomlMoment& m) noexcept;

        // Whether the seconds are inside time::datetime's range (the years
        // 1677 to 2262), a day kept off either end for a zone's offset
        SGCL_INLINE_HOT bool toml_in_datetime_range(int64_t seconds) noexcept {
            return seconds > INT64_MIN / 1000000000 + 86400 && seconds < INT64_MAX / 1000000000 - 86400;
        }
    }

    // --- equality and hash ---

    namespace detail {
        // A scalar's value as two words that are equal when the values are
        SGCL_API pair<uint64_t, uint64_t> toml_key(const toml& t) noexcept;
    }

    // --- the parse ---

    namespace detail {
        class TomlParser {
        public:
            SGCL_API TomlParser(std::string_view text, const toml::options& o) noexcept;

            SGCL_API expected<toml, error> run(std::string_view text) noexcept;

        private:
            friend class encoding::toml;   // _scalar_kind: a text read as a number (toml::_read_number)

            // A member is a table still open to keys (a node: of a header,
            // a dotted key, an array of tables, an inline table being read),
            // or a value read whole (in _values): Value marks the second
            static constexpr size_t Value = size_t(1) << 63;

            struct Node {
                std::vector<pair<std::string_view, size_t>> members;   // keys in _keys
                std::unordered_map<std::string_view, size_t, sgcl::detail::KeyedHash, std::equal_to<>> index;   // past 8 members; keys of the input: keyed
                std::vector<size_t> elements;   // an array of tables' tables
                bool defined = false;        // by a [header] (or the root)
                bool by_dotted = false;      // made by dotted keys
                bool table_array = false;    // an array of [[tables]]
                size_t depth = 0;
            };

            const char* _p;
            size_t _n;
            size_t _at = 0;
            const toml::options& _o;
            std::vector<Node> _nodes;
            size_t _used = 0;   // the nodes in use: past them, room kept
            std::deque<std::string> _keys;   // the keys, where they stay
            vector<toml> _values;            // the values read whole
            error _e;
            bool _failed = false;

            SGCL_API bool _fail(errc code, size_t at, const char* text) noexcept;

            SGCL_API bool _fail(errc code, size_t at, const std::string& text) noexcept;

            SGCL_INLINE_HOT char _c(size_t k = 0) const noexcept {
                return _at + k < _n ? _p[_at + k] : '\0';
            }

            SGCL_INLINE_HOT bool _end() const noexcept {
                return _at >= _n;
            }

            SGCL_API void _spaces() noexcept;

            // A comment, if one, then the end of the line
            SGCL_API bool _line_end() noexcept;

            SGCL_API bool _comment() noexcept;

            // Blank lines, comments, and the newlines inside an array
            SGCL_API bool _skip_blank_lines() noexcept;

            SGCL_API bool _document(size_t& current) noexcept;

            static bool _bare(char c) noexcept {
                return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
            }

            // The parts of the keys being read, one stack for every key (a
            // value's inline table reads its keys above its key's), and
            // where each began
            std::vector<std::string_view> _parts;
            std::vector<size_t> _places;

            // The parts of one key, taken off the stack when it is done (a
            // member of an inline table whose value is a container keeps
            // them until that value is read: keep, _member takes them off)
            struct Key {
                TomlParser& p;
                size_t base;
                bool keep = false;
                explicit Key(TomlParser& parser) noexcept
                : p(parser), base(parser._parts.size()) {
                }
                SGCL_API ~Key();
                size_t size() const noexcept {
                    return p._parts.size() - base;
                }
                SGCL_API std::string_view operator[](size_t i) const noexcept;
                size_t place(size_t i) const noexcept {
                    return p._places[base + i];
                }
                SGCL_API std::string name(size_t n) const;
            };

            // A key: its parts, bare or quoted, joined by dots; a part that
            // stands as written is a view of the text, one with escapes kept
            // in _keys
            SGCL_API bool _key() noexcept;

            // A node: one an inline table made whole left behind, its room
            // kept, or a new one
            SGCL_API size_t _new(size_t depth);

            SGCL_API size_t _find(size_t table, std::string_view key) const noexcept;

            SGCL_API void _add(size_t table, std::string_view k, size_t value);

            SGCL_API bool _depth(size_t depth, size_t at) noexcept;

            SGCL_API bool _header(size_t& current) noexcept;

            // A key and its value into the table
            SGCL_API bool _key_value(size_t table, bool in_inline) noexcept;

            // A key, its '=' and the tables of its dotted path: the table
            // the value goes into, the key not there yet
            SGCL_API bool _member_key(size_t table, const Key& parts, size_t& into) noexcept;

            // The value read into the table under the last part of the key
            // at key_base, the key's parts taken off the stack
            SGCL_API void _member(size_t table, const toml& value, size_t key_base);

            // The arrays and inline tables being read, the innermost last
            // (DESIGN 1456: the depth the text chooses lies here, never on
            // the thread's stack): an array's elements read so far on
            // _stack from at; an inline table's node at, and the table and
            // the key of the member whose value is open
            struct Open {
                size_t at;
                size_t depth;
                size_t table;
                size_t key_base;
                bool array;
                uint8_t state;   // Start, Want, After
            };

            static constexpr uint8_t Start = 0, Want = 1, After = 2;

            sgcl::detail::SmallVector<Open, 8> _open;   // the first levels in the parser, on its caller's stack
            vector<toml> _stack;   // the open arrays' elements; the frozen tables under a node being frozen

            // A container opened at _at ('[' or '{'), its depth checked
            SGCL_API bool _begin(size_t depth) noexcept;

            // The innermost container read on to its end, or until it
            // opens another: 0 failed, 1 opened one, 2 ended, its value in v
            SGCL_API int _array_step(toml& v) noexcept;
            SGCL_API int _table_step(toml& v) noexcept;

            // A string, a number, a boolean, a date or a time
            SGCL_API bool _scalar(toml& out) noexcept;

            // The string at _at: basic, literal, and their multi-line forms
            SGCL_API bool _string(std::string& out, bool& multi) noexcept;

            static bool _delimiter(char c) noexcept {
                return c == '\0' || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '#' || c == ',' || c == ']' || c == '}';
            }

            // digits with single underscores between them
            SGCL_API static bool _digits(std::string_view s, bool (*ok)(char)) noexcept;

            // A number, a boolean, a date or a time: the kind its text is of
            SGCL_API static bool _scalar_kind(std::string_view s, toml::kind& k) noexcept;

            // A value; an array or an inline table read by frames on _open
            // (an inline table read into a node, its dotted keys making
            // tables inside it, then made whole, a value no key extends)
            SGCL_API bool _value(toml& out, size_t depth) noexcept;

            // A node as a value, the nodes under it first, by frames (as
            // deep as the depth limit lets them be)
            struct Freezing {
                size_t node;
                size_t next;   // the member or element to look at next
                size_t at;     // its frozen nodes on _stack from here
            };

            sgcl::detail::SmallVector<Freezing, 8> _freezing;   // the first levels in the parser, on its caller's stack

            SGCL_API toml _freeze(size_t node) noexcept;

            // The node made from its values and its frozen nodes on _stack
            // from at
            SGCL_API toml _made(size_t node, size_t at) noexcept;
        };
    }

    // --- writing ---

    namespace detail {
        class TomlWriter {
        public:
            std::string out;

            SGCL_API static bool bare(std::string_view k) noexcept;

            SGCL_API void quoted(std::string_view s);

            SGCL_API void key(std::string_view k);

            SGCL_API void path(const std::vector<std::string>& keys);

            // A value inline (an array, an inline table, a scalar)
            SGCL_API void inline_value(const toml& top, size_t depth);

            SGCL_API static bool table_array(const toml& v) noexcept;

            // A table of tables alone needs no header: theirs make it
            SGCL_API static bool only_tables(const toml& t) noexcept;

            // A table's body under its header: its values, then its tables,
            // each under its header, by frames (DESIGN 1456)
            SGCL_API void table(const toml& t, std::vector<std::string>& keys, bool header_written);

            // A table's header, [path] or [[path]] for an array of tables
            SGCL_API void _header(const std::vector<std::string>& keys, bool array);
        };
    }
}

template<>
struct std::hash<sgcl::encoding::toml> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::encoding::toml& t) const noexcept {
        return t.hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::toml) == 24);
    static_assert(alignof(sgcl::encoding::toml) == 8);
}
#endif
// ABI layout end
