//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/family.h>
#include <sgcl/core/field_list.h>
#include <sgcl/encoding/detail/constraints.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/encoding/detail/bool_class.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/detail/json_number.h>
#include <sgcl/encoding/detail/element_block.h>
#include <sgcl/encoding/detail/typed_walks.h>
#include <sgcl/encoding/detail/json_out.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/encoding/detail/kept_way.h>
#include <sgcl/encoding/detail/json_relaxed.h>
#include <sgcl/encoding/detail/json_text.h>
#include <sgcl/encoding/detail/task_value.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/mixin/file_format.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <new>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

// The operations of the types and their tables are core's (core/detail/value_ops.h)
namespace sgcl::inline v1::encoding::detail {
    using namespace sgcl::detail;
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        // The integer types a json is made of: every one but bool and the
        // character types (a char is a letter, not a number)
        template<class I>
        concept JsonInteger = std::integral<I> && !std::same_as<I, bool> && !std::same_as<I, char> && !std::same_as<I, wchar_t>
            && !std::same_as<I, char8_t> && !std::same_as<I, char16_t> && !std::same_as<I, char32_t>;

        struct JsonAccess;
        class JsonParser;
        class JsonReaderState;
        struct JsonReaderAccess;
        struct JsonWriterCore;

        template<class T>
        struct JsonScalar;

        template<class T>
        struct JsonValueWriter;
    }

    // One JSON value (RFC 8259): null, a boolean, a number, a string, an
    // array or an object. Immutable, as a string is: a copy is a copy of
    // the handle, a value is shared between threads with no lock, and a
    // "change" (set, erase, push_back, set_path) returns a new value and
    // leaves this one as it was; builder makes one in a loop without a
    // copy per step. Read it with methods: doc["user"]["name"].as_string()
    // — a key that is not there, an index past the end, a member asked of
    // an array all give null, so a chain of lookups never fails half-way.
    //
    // 24 bytes: a tracked pointer to what does not fit in a word (the
    // characters of a string, the elements of an array, the members of an
    // object), a word for a boolean or a number, and the kind. An array is
    // its elements side by side in one managed buffer; an object is its
    // members in the order of the input, side by side, with a hash index
    // (keyed: the hash of sgcl::string) past 16 members.
    //
    // Numbers: an integer literal is an int64 when one holds it, else an
    // uint64, else kept as its text (its digits are never lost, as Go's
    // float64 loses them); any other number is a double, rounded once
    // from the decimal, or its text with options.keep_number_text. A
    // number is written back with the shortest digits that read as the
    // same double, laid out as ECMAScript's JSON.stringify does.
    class json
    : public mixin::document_ops<json>
    , public mixin::file_format<json> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
        using error = encoding::error;

        enum class kind : uint8_t {
            null,
            boolean,
            number,
            string,
            array,
            object
        };

        // A member of an object: works with [key, value]
        struct member;

        // What a parse or a reader accepts. The defaults are Go's v2:
        // invalid UTF-8, a lone surrogate and a key given twice in one
        // object are errors; unknown fields of a typed read are skipped.
        struct options {
            uint32_t max_depth = 512;             // arrays and objects inside one another
            bool allow_duplicate_keys = false;    // then the last one wins
            bool allow_invalid_utf8 = false;      // then U+FFFD, for a lone surrogate \uD800 too
            bool keep_number_text = false;        // a number that is not an integer kept as its literal
            bool reject_unknown_fields = false;   // a typed read: a key no field has is an error
            size_t max_token_size = size_t(64) << 20;   // what a reader of a stream holds at once, a token or a value read whole: errc::out_of_range past it
            bool comments = false;                // // and /* */ are white space (JSONC: VS Code's settings, tsconfig)
            bool trailing_commas = false;         // one ',' before ']' or '}' (JSONC)
            bool json5 = false;                   // JSON5 1.0.0 whole: comments, trailing commas, its keys, strings and numbers
        };

        // How a value is written
        struct style {
            uint8_t indent = 0;                   // 0: compact, no space at all
            bool escape_html = false;             // <, > and & as <, >, &
            bool sort_keys = true;                // the keys of a hash map of a typed value, sorted
        };

        class builder;
        class reader;
        class writer;
        class token;

        static const style compact;
        static const style pretty;                // an indent of 2

        // --- making one ---

        json() noexcept = default;

        SGCL_INLINE_HOT json(std::nullptr_t) noexcept {
        }

        // A bool alone: a pointer converts to bool, so json(u8"text") or
        // json(&n) would be true (DESIGN 1456)
        template<class B>
        requires std::same_as<B, bool>
        SGCL_INLINE_HOT json(B b) noexcept
        : _bits(b), _tag(Tag::boolean) {
        }

        // A class whose implicit conversion picks bool
        // (std::vector<bool>::reference, std::atomic<bool>, an operator
        // bool however qualified) is refused, never taken for a number: the
        // program writes bool(x) (DESIGN 1456)
        template<class B>
        requires detail::BoolClass<B> && (!std::derived_from<std::remove_cvref_t<B>, json>)
              && (!req::declares<std::remove_cvref_t<B>, sgcl::family::text>)
        json(B&&) = delete;

        template<class I>
        requires detail::JsonInteger<I>
        json(I v) noexcept {
            if constexpr (std::is_signed_v<I>) {
                _bits = uint64_t(int64_t(v));
                _tag = Tag::int64;
            } else if (uint64_t(v) <= uint64_t(INT64_MAX)) {
                _bits = uint64_t(v);
                _tag = Tag::int64;
            } else {
                _bits = uint64_t(v);
                _tag = Tag::uint64;
            }
        }

        // NaN and the infinities are not JSON numbers: an assertion in a
        // debug build, null in a release one (as JSON.stringify writes them)
        SGCL_INLINE_HOT json(double d) noexcept {
            assert(std::isfinite(d) && "NaN and the infinities are not JSON numbers");
            if (std::isfinite(d)) {
                _bits = std::bit_cast<uint64_t>(d);
                _tag = Tag::float64;
            }
        }

        // A float is the number its shortest digits are: json(0.1f) is
        // 0.1, written "0.1" as a float field is, not the double it widens to
        SGCL_INLINE_HOT json(float f) noexcept
        : json(std::isfinite(f) ? detail::float_as_written(f) : double(f)) {
        }

        SGCL_INLINE_HOT json(const string& s) noexcept
        : _ptr(s.as_slice().owner()), _tag(Tag::string) {
        }

        SGCL_INLINE_HOT json(const char* s) noexcept
        : json(string(s)) {
        }

        SGCL_INLINE_HOT json(const string_slice& s) noexcept
        : json(string(s)) {
        }

        static json array(std::initializer_list<json> elements) noexcept;

        // Any range of values a json is made of
        template<class R>
        requires std::ranges::input_range<const R&> && std::is_convertible_v<std::ranges::range_reference_t<const R&>, json>
        static json array(const R& elements);

        // The members in their order; a key given twice keeps the last value
        static json object(std::initializer_list<member> members) noexcept;

        // --- reading it in ---

        // The one value of the text, with nothing but white space around
        SGCL_API static expected<json, error> parse(string_view text) noexcept;
        static expected<json, error> parse(string_view text, const options& o) noexcept;

        // The one value of the stream, to its end; in a task
        // `co_await json::async_parse(in)`
        SGCL_API static expected<json, error> parse(const io::reader& in);
        SGCL_API static expected<json, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<json, error>> async_parse(const io::reader& in) noexcept;
        SGCL_API static async::task<expected<json, error>> async_parse(io::reader in, options o) noexcept;

        // --- typed values: a type of core/field_list.h (describe, to_json, to_text) or
        // any the fields may have (a number, a string, a container...) ---

        // The value of the text as a T: its fields by their names, the
        // error with the path of the value that failed ("/users/3/age").
        // The program's code the reading runs (a setter, a value form, a
        // from_text, a container's own operations) that empties or changes
        // what holds a value being read: std::logic_error. Not caught: a
        // text value in an optional whose own from_text empties that
        // optional is assigned by core straight after from_text (core's
        // limit, DESIGN 1511), and a constructor, destructor or move of the
        // program's, or a comparison or hash of the program's that core runs
        // inside its own putting of an element into a set, that empties such
        // a holder (DESIGN 1510)
        template<class T>
        static expected<T, error> parse(string_view text);
        template<class T>
        static expected<T, error> parse(string_view text, const options& o);
        template<class T>
        static expected<T, error> parse(const io::reader& in);
        template<class T>
        static expected<T, error> parse(const io::reader& in, const options& o);
        template<class T>
        static async::task<expected<T, error>> async_parse(const io::reader& in) noexcept;
        template<class T>
        static async::task<expected<T, error>> async_parse(io::reader in, options o) noexcept;

        // The value of the text read through a mapper of T: a T, or a V
        // holding Ts (parse<vector<user>>(text, m)), every T by the mapper,
        // an object as the entries (a pair, a tuple, an array or a container
        // as a record), any other value as T's kind: a map written under a
        // view with no readable entry is not read back through it (its keys
        // are no entries)
        template<class T>
        static expected<T, error> parse(string_view text, const mapper<T>& m);
        template<class T>
        static expected<T, error> parse(string_view text, const mapper<T>& m, const options& o);
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        static expected<V, error> parse(string_view text, const mapper<T>& m);
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        static expected<V, error> parse(string_view text, const mapper<T>& m, const options& o);
        template<class T>
        static expected<T, error> parse(const io::reader& in, const mapper<T>& m);
        template<class T>
        static async::task<expected<T, error>> async_parse(io::reader in, mapper<T> m) noexcept;

        // The text of a T; fails on NaN, a value past its names, nesting
        // past 512 (a cycle), a variant's alternative with no describe().
        // The program's code that takes away the element being written (a
        // vector's element erased, an optional emptied, a hash container or
        // one not on the library's closed list moved under its iteration, a
        // map of keys with a text of their own moved while an entry is open) throws
        // std::logic_error (DESIGN 1514). Not caught (stringify.md, until
        // core's change of DESIGN 1510): a getter that erases the list's,
        // set's or map's element it is given, and a getter of a value that
        // cannot be copied returning a reference into its object while the
        // program's code below moves the object, each read a destroyed
        // element; and a std::vector or std::deque over a program
        // allocator whose pointer type throws, which ends the program
        // inside std's and core's noexcept element access
        template<class T>
        static expected<string, error> stringify(const T& value);
        template<class T>
        static expected<string, error> stringify(const T& value, const style& s);

        // The text of a value through a view of T: the value a T, or one
        // holding Ts, every T by the view, a pair, a tuple, an array or a
        // container as a record, a scalar as its first readable
        // representation alone; with no readable entry, as its kind writes it
        template<class V, class T>
        static expected<string, error> stringify(const V& value, const mapper_view<T>& view);
        template<class V, class T>
        static expected<string, error> stringify(const V& value, const mapper_view<T>& view, const style& s);

        // --- files: one line each (DESIGN 285) ---

        // The value of a file, read as it comes: json::load("config.json")
        // (mixin::file_format's), json::load<config>("config.json"); a file
        // that does not open is errc::io, io_error() saying why
        using file_format::load;
        using file_format::async_load;
        template<class T>
        static expected<T, error> load(const string& path);
        template<class T>
        static async::task<expected<T, error>> async_load(string path) noexcept;
        template<class T>
        static expected<T, error> load(const string& path, const mapper<T>& m);
        template<class T>
        static async::task<expected<T, error>> async_load(string path, mapper<T> m) noexcept;

        // The text of a T into a file, made or written over, with a new
        // line after it: json::save("config.json", cfg); the value's own
        // save(path) for a json (its async_save is mixin::file_format's,
        // over this save). A task's text that views memory (a
        // std::string_view, a char pointer) is copied into a string before
        // the task starts (DESIGN 677); a slice is kept as it is, holding
        // its owner
        template<class T>
        static expected<void, error> save(string_view path, const T& value);
        template<class T>
        static async::task<expected<void, error>> async_save(string path, T value) noexcept(detail::nothrow_task_value<T>());
        // A char array: copied at the call to its first NUL or its end, as
        // save reads it (by value it would be a pointer, read to a NUL past
        // an array that has none)
        template<size_t N>
        static async::task<expected<void, error>> async_save(string path, const char (&value)[N]) noexcept;
        template<class V, class T>
        static expected<void, error> save(string_view path, const V& value, const mapper_view<T>& view);
        template<class V, class T>
        static async::task<expected<void, error>> async_save(string path, V value, mapper_view<T> view) noexcept(detail::nothrow_task_value<V>());
        SGCL_API expected<void, error> save(string_view path) const;
        using file_format::async_save;

        // The value of a T, as xml::from makes an element of one: what
        // stringify writes, read back as a value (through the text: a
        // value made once, for a tree to go on building or to hand on)
        template<class T>
        static expected<json, error> from(const T& value);
        template<class V, class T>
        static expected<json, error> from(const V& value, const mapper_view<T>& view);

        // This value as a T
        template<class T>
        expected<T, error> as() const;
        template<class T>
        expected<T, error> as(const options& o) const;

        // This value read through a mapper of T: a T, or a V holding Ts
        template<class T>
        expected<T, error> as(const mapper<T>& m) const;
        template<class T>
        expected<T, error> as(const mapper<T>& m, const options& o) const;
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        expected<V, error> as(const mapper<T>& m) const;
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        expected<V, error> as(const mapper<T>& m, const options& o) const;

        // --- writing it out ---

        // A value always has a text: the strings' invalid UTF-8 is written
        // as �, and a json holds no NaN
        SGCL_API string to_string(const style& s = compact) const;

        // --- the kind ---

        SGCL_API kind type() const noexcept;

        // The kind as every tree format names it (encoding::value_kind): an
        // object is a map
        SGCL_INLINE_HOT encoding::value_kind value_kind() const noexcept {
            switch (_tag) {
                case Tag::null: return encoding::value_kind::null;
                case Tag::boolean: return encoding::value_kind::boolean;
                case Tag::int64:
                case Tag::uint64:
                case Tag::float64:
                case Tag::number_text: return encoding::value_kind::number;
                case Tag::string: return encoding::value_kind::string;
                case Tag::array: return encoding::value_kind::array;
                case Tag::object:
                case Tag::large_object: return encoding::value_kind::map;
            }
            return encoding::value_kind::null;
        }

        SGCL_INLINE_HOT bool is_null() const noexcept {
            return _tag == Tag::null;
        }

        SGCL_INLINE_HOT bool is_number() const noexcept {
            return type() == kind::number;
        }

        // A number whose value is an integer an int64 or an uint64 holds
        // (a kind's question: a string "5" is no integer)
        SGCL_INLINE_HOT bool is_integer() const noexcept {
            return value_kind() == encoding::value_kind::number && (is_int() || is_uint());
        }

        SGCL_INLINE_HOT bool is_string() const noexcept {
            return _tag == Tag::string;
        }

        SGCL_INLINE_HOT bool is_array() const noexcept {
            return _tag == Tag::array;
        }

        SGCL_INLINE_HOT bool is_object() const noexcept {
            return _tag == Tag::object || _tag == Tag::large_object;
        }

        // --- the value (DESIGN 713, 857): mixin::document_ops's is_bool …
        //     is_string, the conversions as_bool() … as_double() (an
        //     optional) and as_bool(fallback) … as_double(fallback), empty() ---

        // The text of the value whatever its kind (DESIGN 720): a string's
        // characters (its object shared, no copy), a number's shortest form
        // (1e30 is "1e+30", 2.0 "2") or its literal kept, "true" or
        // "false", "" for null, an array's or an object's to_string().
        // length_error past a string's size
        SGCL_INLINE_HOT string as_string() const {
            if (_tag == Tag::string) {
                return _string();
            }
            return _text_of_value();
        }

        // The literal of a number kept as its text (an integer past uint64,
        // any with keep_number_text); nullopt for any other value
        SGCL_INLINE_HOT optional<string> number_text() const noexcept {
            if (_tag != Tag::number_text) {
                return nullopt;
            }
            return _string();
        }

        // --- what is inside ---

        // The member's value, or null when there is none (or this is not an
        // object); a key of any text a view is made of (a document node's
        // as_string(), spelled at the call)
        SGCL_INLINE_HOT const json& operator[](string_view key) const noexcept {
            return _find(key, string::hash_of(key));
        }

        // No key of a null pointer: the keys are text, and a null pointer,
        // which a view takes (C++20), is none (a literal 0 is the index)
        template<class N>
        requires std::same_as<N, std::nullptr_t>
        const json& operator[](N) const = delete;

        // The element, or null past the end (or when this is not an array)
        SGCL_INLINE_HOT const json& operator[](size_t index) const noexcept {
            if (_tag != Tag::array || index >= _bits) {
                return _null();
            }
            return _elements()[index];
        }

        SGCL_INLINE_HOT bool contains(string_view key) const noexcept {
            return _find_index(key, string::hash_of(key)) != NotFound;
        }
        // No key of a null pointer: a view takes one (C++20) and reads address 0;
        // each lookup by a text below refuses it beside its view form
        bool contains(std::same_as<std::nullptr_t> auto) const = delete;

        // The elements or the members; 0 for anything else
        SGCL_INLINE_HOT size_t size() const noexcept {
            return is_array() || is_object() ? size_t(_bits) : 0;
        }

        SGCL_INLINE_HOT slice<const json> elements() const noexcept {
            if (_tag != Tag::array || _bits == 0) {
                return {};
            }
            return slice<const json>(_ptr, _elements(), size_t(_bits));
        }

        // In the order of the input
        slice<const member> members() const noexcept;

        // The value at a JSON Pointer (RFC 6901): "" is this, "/users/0/name"
        // a member of an element of a member; ~0 is '~' and ~1 is '/'
        SGCL_API optional<json> at_path(string_view pointer) const noexcept;
        optional<json> at_path(std::same_as<std::nullptr_t> auto) const = delete;

        // The values a JSONPath query (RFC 9535) selects in this value, in
        // the query's order (json_path.h: a query compiled once)
        SGCL_API expected<vector<json>, error> query(const string& path) const noexcept;

        // --- new versions (this value never changes) ---

        // An object with the member added or its value replaced; on a value
        // that is not an object, an object of one member
        SGCL_API json set(const string& key, const json& value) const noexcept;

        // The object without the member (the same value when there is none)
        SGCL_API json erase(string_view key) const noexcept;
        json erase(std::same_as<std::nullptr_t> auto) const = delete;

        // An array with the element replaced; an index past the end is the
        // same value
        SGCL_API json set(size_t index, const json& value) const noexcept;

        // An array with the element at the end; on a value that is not an
        // array, an array of one element
        json push_back(const json& value) const noexcept;

        // The value with the one at the pointer replaced or added: a member
        // set, an element replaced, "-" or the size appending one; members
        // missing on the way are made as objects (null is replaced by one).
        // A pointer that goes through a number, a string or a boolean, or
        // past the end of an array, gives this value unchanged.
        SGCL_API json set_path(string_view pointer, const json& value) const noexcept;
        json set_path(std::same_as<std::nullptr_t> auto, const json&) const = delete;

        // The value without the one at the pointer, as RFC 6902's remove
        // takes it: a member removed, an element removed and the rest moved
        // down; this value when there is none at the pointer
        SGCL_API json erase_path(string_view pointer) const noexcept;
        json erase_path(std::same_as<std::nullptr_t> auto) const = delete;

        // The pointer of the tokens, each escaped (RFC 6901: '~' as ~0, '/'
        // as ~1): path_of({"a/b", "0"}) is "/a~1b/0"; none is ""
        SGCL_API static string path_of(std::initializer_list<string> tokens) noexcept;

        // RFC 6902: the operations of the patch (an array of objects of
        // "op", "path", "from", "value") applied in their order, all or
        // nothing: the new value, or the error of the first that fails, its
        // path the operation's place in the patch ("/2")
        SGCL_API expected<json, error> patch(const json& operations) const noexcept;

        // RFC 7396: an object merged member by member (null removes a
        // member, an object merges into the member's value), anything else
        // the value instead of this
        SGCL_API json merge_patch(const json& patch) const noexcept;

        // A JSON Patch (RFC 6902) that turns from into to: patch applied to
        // from gives to. Members removed, added and replaced, arrays element
        // by element and their tails removed or added
        SGCL_API static json diff(const json& from, const json& to) noexcept;

        // Deep. Numbers by value: two integers exactly, an integer and a
        // double as doubles (1 == 1.0, and an integer past 2^53 equals the
        // double it rounds to — the double 2^63 written is the integer
        // 9223372036854775808 read), a number kept as text with another
        // text by its digits and with anything else as the rest compare.
        // Objects as sets of members: the order does not matter, as it
        // does not in JSON.
        SGCL_INLINE_HOT friend bool operator==(const json& a, const json& b) noexcept {
            return a._equals(b);
        }

        // A string node of these characters, in either order: a node is text
        // (its as_string()), and this keeps == in the node's meaning (the
        // number 8080 is no "8080")
        SGCL_INLINE_HOT friend bool operator==(const json& a, const string& b) noexcept {
            return a._tag == Tag::string && a._string() == b;
        }

        // The same of a literal or a pointer to characters, as json(b) reads it
        SGCL_INLINE_HOT friend bool operator==(const json& a, const char* b) noexcept {
            return a == json(b);
        }

        // The same of a slice of characters, in either order: one of its
        // own, so that the text provider's comparison of a slice with a
        // text (by the node's text: 8080 would equal "8080") never stands
        // for a node (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const json& a, const string_slice& b) noexcept {
            return a._tag == Tag::string && a._string().as_string_view() == b.as_string_view();
        }

        // The same of a slice of mutable characters (a vector<char>'s or a
        // managed array's as_slice()): text too, through the same provider,
        // so one of its own as well (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const json& a, const slice<char>& b) noexcept {
            return a._tag == Tag::string && a._string().as_string_view() == b.as_string_view();
        }

        // No order of a node against text: a node is text by its
        // as_string(), and the text provider's <=> would order it by that
        // text, while == above keeps the node's meaning; s < j does not
        // compile, in either order (DESIGN 785)
        friend std::strong_ordering operator<=>(const json&, const string&) = delete;
        friend std::strong_ordering operator<=>(const json&, const string_slice&) = delete;
        friend std::strong_ordering operator<=>(const json&, const slice<char>&) = delete;
        friend std::strong_ordering operator<=>(const json&, const char*) = delete;

        SGCL_API size_t hash() const noexcept;

    private:
        friend struct detail::JsonAccess;
        friend class detail::JsonParser;
        friend struct detail::DocumentAccess;

        SGCL_API string _text_of_value() const;

        // The value of a boolean or a number node for mixin::document_ops,
        // read from the word; a literal kept as text read in JSON's grammar
        SGCL_INLINE_HOT detail::DocumentNumber _number() const noexcept {
            switch (_tag) {
                case Tag::boolean: return detail::DocumentNumber::of_bool(_bits != 0);
                case Tag::int64: return detail::DocumentNumber::of_int(int64_t(_bits));
                case Tag::uint64: return detail::DocumentNumber::of_uint(_bits);
                case Tag::float64: return detail::DocumentNumber::of_double(std::bit_cast<double>(_bits));
                case Tag::number_text: return _literal_number();
                default: return {};
            }
        }

        // A literal kept as text read in JSON's grammar: out of the hot
        // path (its string copy would make every call keep a frame)
        SGCL_API detail::DocumentNumber _literal_number() const noexcept;

        enum class Tag : uint8_t {
            null = 0,        // all bits zero: a zeroed json is null
            boolean,
            int64,
            uint64,
            float64,
            number_text,     // the literal, a string's object in _ptr
            string,          // the characters, a string's object in _ptr
            array,           // the first element of a managed buffer in _ptr, the count in _bits
            object,          // the first member likewise
            large_object     // a JsonLargeObject in _ptr: the members and the index
        };

        static constexpr size_t NotFound = size_t(-1);

        SGCL_INLINE_HOT string _string() const noexcept {
            return StringAccessOf::over(_ptr);
        }

        struct StringAccessOf {
            SGCL_INLINE_HOT static string over(const tracked_ptr<const void>& word) noexcept {
                return sgcl::detail::StringAccess::over<string>(word);
            }
        };

        SGCL_INLINE_HOT const json* _elements() const noexcept {
            return static_cast<const json*>(_ptr.get());
        }

        const member* _members() const noexcept;
        size_t _find_index(std::string_view key, size_t hash) const noexcept;
        const json& _find(std::string_view key, size_t hash) const noexcept;
        SGCL_API bool _equals(const json& o) const noexcept;
        // The walk of _equals; Counted: each pair of values compared costs
        // 1, a pair of strings 1 more for every 64 bytes of the shorter, a
        // pair of numbers 1 more for every 64 digits of the sides kept as
        // text, taken from *left; past it Over
        enum class Equal : uint8_t {
            no,
            yes,
            over
        };
        template<bool Counted>
        static Equal _equals_walk(const json* a, const json* b, size_t* left) noexcept;

        static const json& _null() noexcept;

        tracked_ptr<const void> _ptr;
        uint64_t _bits = 0;
        Tag _tag = Tag::null;
    };

    static_assert(sizeof(json) == 24, "a json is a pointer, a word and a tag");

    struct json::member {
        string key;
        json value;
    };

    inline const json::style json::compact {};
    inline const json::style json::pretty {2};

    namespace detail {
        // An object past SmallObject members: the members, and a table of
        // their indexes by the hash of the key (open addressing, a power
        // of two twice the count at least; 0 is empty, i + 1 the member i)
        inline constexpr size_t SmallObject = 16;

        // json::_null()'s value: one zeroed json per process, in the library
        struct alignas(8) JsonNullBytes {
            unsigned char bytes[24];
        };
        SGCL_API extern const JsonNullBytes json_null_bytes;

        struct JsonLargeObject {
            // the members' buffer, by its first element (a buffer's element
            // is never addressed by a typed tracked_ptr)
            tracked_ptr<const void> members;
            // The index of the keys, a power of two 2-4 times the members
            // (8-16 B a member), by its first element: numbers in a managed
            // buffer the marking never reads, counted by the collector's
            // trigger with the members (DESIGN 919)
            tracked_ptr<const void> slots;
            uint32_t mask = 0;

            SGCL_INLINE_HOT const json::member* member_data() const noexcept {
                return static_cast<const json::member*>(members.get());
            }

            SGCL_INLINE_HOT const uint32_t* slot_data() const noexcept {
                return static_cast<const uint32_t*>(slots.get());
            }
        };

        // A managed buffer of n T's, constructed by the caller; the
        // buffer's owner goes to owner
        template<class T>
        SGCL_INLINE_HOT T* json_buffer(size_t n, tracked_ptr<const void>& owner) noexcept {
            auto u = unique_ptr<T>(Maker<T[]>::make_tracked_data(n));
            T* p = u.get();
            owner = std::move(u);
            return p;
        }

        // What the parser, the builder and the typed walk make values with
        struct JsonAccess {
            // The child i (< size()) of an array or an object, and the key
            // of an object's member i: no slice (a JSONPath walk per node)
            SGCL_INLINE_HOT static const json& child(const json& v, size_t i) noexcept {
                return v._tag == json::Tag::array ? v._elements()[i] : v._members()[i].value;
            }

            SGCL_INLINE_HOT static std::string_view key(const json& v, size_t i) noexcept {
                return v._members()[i].key.as_string_view();
            }

            // The member named key of an object: nullptr when there is none
            // (or v is not an object); one lookup
            SGCL_INLINE_HOT static const json* find(const json& v, std::string_view key) noexcept {
                const size_t i = v._find_index(key, string::hash_of(key));
                return i == json::NotFound ? nullptr : &v._members()[i].value;
            }

            // A number held as a double: not an integer, not a text (as_int
            // reads an integral double as an integer)
            SGCL_INLINE_HOT static bool is_double(const json& j) noexcept {
                return j._tag == json::Tag::float64;
            }

            SGCL_INLINE_HOT static json number_text(const string& literal) noexcept {
                json j;
                j._ptr = literal.as_slice().owner();
                j._tag = json::Tag::number_text;
                return j;
            }

            SGCL_INLINE_HOT static json uint(uint64_t v) noexcept {
                return json(v);
            }

            // The values [first, first + n) moved into a new array
            SGCL_API static json array_of(json* first, size_t n) noexcept;

            // a == b, its work counted: each pair of values the comparison
            // walks costs 1, a pair of strings 1 more for every 64 bytes of
            // the shorter, a pair of numbers 1 more for every 64 digits of
            // the sides kept as text, taken from left;
            // nullopt when the walk would pass left (a JSONPath filter's
            // comparison under max_nodes)
            SGCL_API static optional<bool> equal_within(const json& a, const json& b, size_t& left) noexcept;

            // The members moved into a new object; the keys are all
            // different (the caller made sure)
            SGCL_API static json object_of(json::member* first, size_t n) noexcept;

            // The members with every key given once: an earlier member with
            // the key of a later one is dropped (the last one wins). The
            // index of the first key given twice, or n when every key is
            // different; with keep_last false the members are left as they
            // were and that index is all the caller wants.
            SGCL_API static size_t distinct(vector<json::member>& ms, size_t from, bool keep_last) noexcept;

            static constexpr size_t NotFoundIndex = size_t(-1);

            // The value of an object's member by its key, through the
            // object's index when it has one; null when there is none
            SGCL_INLINE_HOT static const json* member_of(const json& j, std::string_view key) noexcept {
                const size_t i = j._find_index(key, string::hash_of(key));
                return i == json::NotFound ? nullptr : &j._members()[i].value;
            }

            SGCL_INLINE_HOT static const tracked_ptr<const void>& pointer(const json& j) noexcept {
                return j._ptr;
            }

            SGCL_INLINE_HOT static const json* raw_elements(const json& j) noexcept {
                return j._elements();
            }

            SGCL_INLINE_HOT static const json::member* raw_members(const json& j) noexcept {
                return j._members();
            }

            // A number's literal as JSON writes it: the text it was read
            // with, else its digits written into `room` (a number, which
            // is_number said j is)
            SGCL_API static std::string_view number_literal(const json& j, char (&room)[NumberTextSize]) noexcept;

            // A number, a string, a boolean or null into the text
            SGCL_API static void write_scalar(JsonOut& out, const json& j) noexcept;
        };

        // --- numbers compared by value ---

        // A number's literal in a normal form: its sign, its significant
        // digits (no leading or trailing zeros) and the power of ten of the
        // first of them; zero has no digits and no sign
        struct NormalDecimal {
            bool negative = false;
            std::string digits;
            int64_t point = 0;

            friend bool operator==(const NormalDecimal&, const NormalDecimal&) = default;
        };

        SGCL_API NormalDecimal normal_decimal(std::string_view lit) noexcept;

        SGCL_INLINE_HOT size_t mix(size_t h) noexcept {
            h ^= h >> 33;
            h *= 0xff51afd7ed558ccdull;
            h ^= h >> 33;
            return h;
        }
    }

    // --- json: the members defined out of the class ---

    SGCL_INLINE_HOT json json::array(std::initializer_list<json> elements) noexcept {
        vector<json> v(elements.begin(), elements.end());
        return detail::JsonAccess::array_of(v.data(), v.size());
    }

    template<class R>
    requires std::ranges::input_range<const R&> && std::is_convertible_v<std::ranges::range_reference_t<const R&>, json>
    json json::array(const R& elements) {
        vector<json> v;
        for (auto&& e : elements) {
            v.push_back(json(e));
        }
        return detail::JsonAccess::array_of(v.data(), v.size());
    }

    SGCL_INLINE_HOT json json::object(std::initializer_list<member> members) noexcept {
        vector<member> v(members.begin(), members.end());
        detail::JsonAccess::distinct(v, 0, true);
        return detail::JsonAccess::object_of(v.data(), v.size());
    }

    SGCL_INLINE_HOT const json::member* json::_members() const noexcept {
        if (_tag == Tag::large_object) {
            return static_cast<const detail::JsonLargeObject*>(_ptr.get())->member_data();
        }
        return static_cast<const member*>(_ptr.get());
    }

    SGCL_INLINE_HOT slice<const json::member> json::members() const noexcept {
        if (!is_object() || _bits == 0) {
            return {};
        }
        if (_tag == Tag::large_object) {
            auto node = static_cast<const detail::JsonLargeObject*>(_ptr.get());
            return slice<const member>(node->members, node->member_data(), size_t(_bits));
        }
        return slice<const member>(_ptr, _members(), size_t(_bits));
    }



    SGCL_INLINE_HOT size_t json::_find_index(std::string_view key, size_t hash) const noexcept {
        if (_tag == Tag::object) {
            // a line, by the hash each key keeps in its string (computed
            // once; the keys of a parse are shared) and then the characters,
            // which measured faster than the characters alone for keys alike
            auto m = _members();
            for (size_t i = 0; i < _bits; ++i) {
                if (m[i].key.hash() == hash && m[i].key.as_string_view() == key) {
                    return i;
                }
            }
            return NotFound;
        }
        if (_tag == Tag::large_object) {
            auto node = static_cast<const detail::JsonLargeObject*>(_ptr.get());
            auto m = node->member_data();
            auto slots = node->slot_data();
            size_t s = hash & node->mask;
            while (uint32_t e = slots[s]) {
                auto& k = m[e - 1].key;
                if (k.size() == key.size() && k.as_string_view() == key) {
                    return e - 1;
                }
                s = (s + 1) & node->mask;
            }
        }
        return NotFound;
    }

    SGCL_INLINE_HOT const json& json::_null() noexcept {
        // never constructed and never written: a zeroed json is null
        return *std::launder(reinterpret_cast<const json*>(detail::json_null_bytes.bytes));
    }

    SGCL_INLINE_HOT const json& json::_find(std::string_view key, size_t hash) const noexcept {
        size_t i = _find_index(key, hash);
        return i == NotFound ? _null() : _members()[i].value;
    }











    // --- the parser of a text in memory ---

    namespace detail {
        // The relaxed readings options ask for (json_relaxed.h): JSON5 takes
        // comments and trailing commas with it
        SGCL_INLINE_HOT JsonRelaxedMode relaxed_mode(const json::options& o) noexcept {
            return JsonRelaxedMode{o.comments || o.json5, o.trailing_commas || o.json5, o.json5};
        }

        // The error of a text in memory at a byte of it: the detail's words,
        // the offset counted from the start of the whole input
        SGCL_INLINE_HOT std::string char_name(const char* p, const char* end) noexcept {
            if (p == end) {
                return "the end of the input";
            }
            return quoted_byte(uint8_t(*p));
        }

        // A cursor over a text in memory, all of it there: the pieces of
        // the grammar (white space, a string, a number, a word) and the
        // first failure, which stops everything. The parser of a whole
        // value and the typed read walk the text with it.
        class JsonCursor {
        public:
            SGCL_INLINE_HOT JsonCursor(const char* begin, const char* end, uint64_t base, const json::options& o) noexcept
            : p(begin), end(end), begin(begin), base(base), options(o) {
            }

            const char* p;
            const char* end;
            const char* begin;
            uint64_t base;
            const json::options& options;
            std::string scratch;
            optional<error> failure;

            SGCL_API bool fail(errc code, const char* at, std::string detail) noexcept;

            SGCL_INLINE_HOT void space() noexcept {
                p = skip_space(p, end);
            }

            SGCL_INLINE_HOT bool at_end() const noexcept {
                return p == end;
            }

            // The end of the input where a value was wanted
            bool fail_end(const char* what) noexcept {
                return fail(errc::unexpected_end, end, std::string("unexpected end of input, expected ") + what);
            }

            // A string at p (the quote): its characters, which are the
            // text's own or the scratch's, valid until the next string
            SGCL_API bool string_token(std::string_view& out) noexcept;

            SGCL_API bool fail_string(errc code, const char* at) noexcept;

            // A number at p: its literal, and whether it is an integer's
            SGCL_API bool number_token(std::string_view& literal, bool& plain) noexcept;

            SGCL_INLINE_HOT bool word(std::string_view w) noexcept {
                if (scan_word(p, end, true, w) != ScanStatus::done) {
                    if (p == end) {
                        return fail(errc::unexpected_end, p, "unexpected end of input inside the literal " + std::string(w));
                    }
                    return fail(errc::syntax, p, "invalid character " + char_name(p, end) + " in the literal " + std::string(w));
                }
                return true;
            }

            // A number's literal out of a double's range
            SGCL_API bool fail_range(const char* at, std::string_view literal) noexcept;
        };

        // The stacks a parse gathers the elements and the members of its
        // open arrays and objects on, and the table of the keys it saw
        // last. The stacks hold values, and values hold tracked words, so
        // they are managed and have to stay so; what is not necessary is
        // making them again for every parse. Grown by doubling afresh each
        // time they were four fifths of what a parse left behind — ten
        // kilobytes of numbers made 187 KB of garbage for 37 KB of values
        // — so a thread keeps one set and lends it to its parses
        // (JsonScratchLease).
        struct JsonScratch {
            vector<json> values;
            vector<json::member> members;
            vector<string> keys;
        };

        // Past this many bytes a stack is let go when the parse ends
        // rather than kept, so that a thread which once read a document of
        // a hundred thousand elements does not hold their room for the
        // rest of its life
        inline constexpr size_t JsonScratchKeep = 64 * 1024;

        // A thread's scratch and whether a parse has it now. Nothing in
        // the library begins a parse while another one on the thread is
        // running, but should one begin (a caller holding a lease), it
        // finds the scratch taken and uses stacks of its own, as every
        // parse did before.
        //
        // The root is made with the scratch, at the first parse on the
        // thread, and not before: a thread that never parses holds nothing.
        struct JsonScratchSlot {
            optional<root_ptr<JsonScratch>> scratch;
            bool busy = false;
        };

        SGCL_API JsonScratchSlot& json_scratch_slot() noexcept;

        // The scratch of one parse: the thread's when it is free, its own
        // otherwise. The stacks are handed back empty, their elements
        // destroyed, whether the parse succeeded or not, so that a stack
        // kept holds nothing alive; the table of keys stays full, which is
        // what makes a key met in the last document free in this one.
        class JsonScratchLease {
        public:
            SGCL_API JsonScratchLease() noexcept;

            JsonScratchLease(const JsonScratchLease&) = delete;
            JsonScratchLease& operator=(const JsonScratchLease&) = delete;

            SGCL_INLINE_HOT ~JsonScratchLease() {
                if (!_slot) {
                    return;
                }
                _release(_scratch->values);
                _release(_scratch->members);
                _slot->busy = false;
            }

            SGCL_INLINE_HOT JsonScratch& operator*() const noexcept {
                return *_scratch;
            }

        private:
            template<class T>
            SGCL_INLINE_HOT static void _release(vector<T>& stack) noexcept {
                if (stack.capacity() * sizeof(T) > JsonScratchKeep) {
                    stack = vector<T>();
                } else {
                    stack.clear();
                }
            }

            JsonScratchSlot* _slot = nullptr;
            JsonScratch* _scratch = nullptr;
            JsonScratch _own;
        };

        // A value of the text built as a json: iterative, with an explicit
        // stack of the arrays and objects open (a nesting as deep as
        // max_depth costs no stack of calls), their elements and members
        // gathered on managed stacks and moved into their buffers when
        // they close. The keys of one parse are shared: a key met again
        // (the same field of a thousand objects) is found in a small table
        // of the keys seen last and not made again.
        class JsonParser {
        public:
            SGCL_INLINE_HOT explicit JsonParser(const json::options& o) noexcept
            : _options(o) {
            }

            // The value at the start of [begin, end) with nothing but white
            // space after it; offsets in errors count from base
            SGCL_API expected<json, error> parse(const char* begin, const char* end, uint64_t base, uint32_t max_depth);

            // One value from the cursor, which is left past it
            SGCL_API bool _value(JsonCursor& c, uint32_t max_depth, json& out);

        private:
            // A key and its colon, the member pushed with a null value
            SGCL_API bool _key(JsonCursor& c, vector<json::member>& members, std::vector<const char*>& key_at);

            // A key made once per parse: the table of the keys seen last,
            // by a cheap hash of the characters (a collision only makes a
            // string anew)
            // A key is taken from the table only when its characters are
            // the ones asked for, compared in full; a key longer than
            // KeyCacheMax is never put in it, so the table a thread keeps
            // between parses is at most KeyTable short strings.
            SGCL_API string _shared_key(std::string_view k);

            SGCL_API bool _number(JsonCursor& c, const char* at, std::string_view lit, bool plain, json& v);

            static constexpr size_t KeyTable = 256;
            static constexpr size_t KeyCacheMax = 32;   // bytes
            const json::options& _options;
            JsonScratch* _scratch = nullptr;   // the stacks and keys of the _value running now
        };
    }

    SGCL_INLINE_HOT expected<json, json::error> json::parse(string_view text, const options& o) noexcept {
        detail::JsonParser parser(o);
        if (detail::relaxed_mode(o).any()) [[unlikely]] {
            std::string strict;
            detail::JsonOffsetMap map;
            error failed;
            if (!detail::json_relax(text, detail::relaxed_mode(o), strict, map, failed)) {
                return unexpected<error>(std::move(failed.locate(text)));
            }
            auto r = parser.parse(strict.data(), strict.data() + strict.size(), 0, o.max_depth);
            if (!r) {
                return unexpected<error>(detail::json_relaxed_error(std::move(r.error()), map, text));
            }
            return r;
        }
        auto r = parser.parse(text.data(), text.data() + text.size(), 0, o.max_depth);
        if (!r) {
            r.error().locate(text);
        }
        return r;
    }

    // --- writing ---

    namespace detail {
        // A value into the text: iterative, as the comparison is (a value
        // built by hand may be deeper than a stack of calls)
        SGCL_API void write_json(JsonOut& out, const json& root) noexcept;
    }



    // --- new versions ---

    namespace detail {
        // The tokens of a JSON Pointer (RFC 6901): "" none, "/a/b" two, ~1
        // and ~0 the '/' and the '~' of a key; nullopt for a text that is
        // not a pointer (no leading '/', a '~' followed by anything else)
        SGCL_API optional<std::vector<std::string>> pointer_tokens(std::string_view p) noexcept;

        // The index an array token names: digits, no leading zero but in
        // "0" itself; nullopt for anything else ("-" among them)
        SGCL_API optional<size_t> pointer_index(std::string_view t) noexcept;
    }







    SGCL_INLINE_HOT json json::set(size_t index, const json& value) const noexcept {
        if (!is_array() || index >= _bits) {
            return *this;
        }
        vector<json> es(_elements(), _elements() + _bits);
        es[index] = value;
        return detail::JsonAccess::array_of(es.data(), es.size());
    }

    SGCL_INLINE_HOT json json::push_back(const json& value) const noexcept {
        vector<json> es;
        if (is_array()) {
            es.reserve(_bits + 1);
            es.insert(es.end(), _elements(), _elements() + _bits);
        }
        es.push_back(value);
        return detail::JsonAccess::array_of(es.data(), es.size());
    }



    namespace detail {
        // The JSON Patch of RFC 6902 over json values: a strict walk to the
        // parent of a pointer's target and the containers rebuilt from it up
        struct JsonPatch {
            enum class fault { none, syntax, missing, range, test };

            struct Result {
                json value;
                fault why = fault::none;
                std::string text;
            };

            SGCL_API static Result fail(fault f, std::string t) noexcept;

            // The value at the tokens [from, n), or none
            SGCL_API static const json* at(const json& doc, const std::vector<std::string>& tokens, size_t n, size_t from = 0) noexcept;

            enum class edit { add, remove, replace };

            // add, remove or replace at the tokens; the containers on the way
            // must be there
            SGCL_API static Result change(const json& doc, const std::vector<std::string>& tokens, edit e, const json& value, const char* what) noexcept;

            SGCL_API static std::string prefix(const std::vector<std::string>& tokens, size_t n) noexcept;
        };

        // A document a JSON Patch is applied to, changed in place: a
        // container an operation went into is open (its elements or
        // members as slots, each the value as it was or the node of one an
        // operation opened), so that an operation costs its path and its
        // change, not a copy of every container on the path (100 000
        // appends to an array were 5·10⁹ copies of values). A node is
        // closed into a json when an operation reads it (copy, move)
        // and at the end, and keeps that json until it changes again. The
        // nodes are managed: they hold the values.
        class JsonPatchDoc {
        public:
            using Result = JsonPatch::Result;
            using fault = JsonPatch::fault;

            SGCL_API explicit JsonPatchDoc(const json& doc) noexcept;

            // One operation of the patch
            SGCL_API Result apply(const json& op) noexcept;

            // The document as it is now
            SGCL_API json value() noexcept;

        private:
            struct Node;

            // A value of an open container: as it was, or the node of it
            // an operation opened (whose value it is then)
            struct Slot {
                json value;
                tracked_ptr<Node> node;
            };

            struct Node {
                json value;              // closed: the value; open and clean: its last closing
                bool open = false;
                bool clean = true;       // value is what the node holds
                bool object = false;
                vector<Slot> slots;      // the elements, or the members' values
                vector<string> keys;     // an object's keys, by slot
                // plain: a node of one patch call, unreachable once the call returns: a call's working data (DESIGN 681, 886)
                std::vector<uint8_t> removed;   // an object's slots taken out (kept, so that index's views stay)
                // plain: a node of one patch call, unreachable once the call returns: a call's working data (DESIGN 681, 886)
                std::unordered_map<std::string_view, size_t, sgcl::detail::KeyedHash, std::equal_to<>> index;   // an object's keys in use
            };

            static bool _container(const Node& n) noexcept {
                return n.open || n.value.is_array() || n.value.is_object();
            }

            SGCL_API static void _open(Node& n) noexcept;

            SGCL_API static Slot* _slot(Node& n, const std::string& token) noexcept;

            SGCL_API static Node& _child(Slot& s) noexcept;

            // The open container at tokens[0, n), the ones on the way opened
            // and listed in path; null, and r the failure, when there is none
            SGCL_API Node* _parent(const std::vector<std::string>& tokens, size_t n, const char* what, Result& r, std::vector<Node*>& path) noexcept;

            // add, remove or replace at the tokens; the containers on the way
            // must be there
            SGCL_API Result _change(const std::vector<std::string>& tokens, JsonPatch::edit e, const json& value, const char* what) noexcept;

            // Whether the value at the tokens equals `value` (nullopt: none
            // there), with nothing closed: an open node that changed is
            // compared by its slots, so a test after each change of a large
            // container costs the value tested, not a rebuild of the container
            SGCL_API optional<bool> _test(const std::vector<std::string>& tokens, const json& value) noexcept;

            // A node and a value compared as json's == compares them (objects
            // as sets of members, numbers by value), the open nodes that
            // changed by their slots, without recursion
            SGCL_API static bool _equal(Node& top, const json& value) noexcept;

            // The value at the tokens, closing only the nodes on the way
            SGCL_API optional<json> _get(const std::vector<std::string>& tokens) noexcept;

            // The node's json: the open nodes under it that changed built
            // again, children first, without recursion
            SGCL_API static json _close(Node& top) noexcept;

            tracked_ptr<Node> _root;
        };
    }









    // Makes an array or an object in a loop without copying it at every
    // step: push_back gathers the elements of an array, set the members
    // of an object (a key set twice keeps its last value); build() hands
    // out the value and leaves the builder empty. An empty builder builds
    // []. Mixing the two in one value is logic_error. A value of its own,
    // for one thread at a time.
    class json::builder {
    public:
        using families = sgcl::families<encoding::family::builder>;
        builder() noexcept = default;

        builder(const builder&) = default;
        builder& operator=(const builder&) = default;

        // The builder moved from is empty, as build() leaves it: its kind
        // goes with its elements, and either kind may begin it again
        SGCL_INLINE_HOT builder(builder&& other) noexcept
        : _elements(std::move(other._elements)), _members(std::move(other._members)), _mode(other._mode) {
            other._empty();
        }

        SGCL_INLINE_HOT builder& operator=(builder&& other) noexcept {
            if (this != &other) {
                _elements = std::move(other._elements);
                _members = std::move(other._members);
                _mode = other._mode;
                other._empty();
            }
            return *this;
        }

        SGCL_INLINE_HOT builder& push_back(const json& value) {
            if (_mode == Mode::object) {
                throw logic_error("sgcl: json::builder: push_back on a builder of an object");
            }
            _mode = Mode::array;
            _elements.push_back(value);
            return *this;
        }

        SGCL_INLINE_HOT builder& set(const string& key, const json& value) {
            if (_mode == Mode::array) {
                throw logic_error("sgcl: json::builder: set on a builder of an array");
            }
            _mode = Mode::object;
            _members.push_back(member{key, value});
            return *this;
        }

        // The elements or the members so far (a key set twice counts twice)
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _mode == Mode::object ? _members.size() : _elements.size();
        }

        SGCL_API json build() noexcept;

    private:
        SGCL_INLINE_HOT void _empty() noexcept {
            _elements.clear();
            _members.clear();
            _mode = Mode::none;
        }

        enum class Mode : uint8_t {
            none,
            array,
            object
        };

        vector<json> _elements;
        vector<member> _members;
        Mode _mode = Mode::none;
    };




    // --- the reader ---

    // A token of json::reader: its kind and its text — a key's or a
    // string's characters with the escapes decoded, a number's literal,
    // "true", "false", "null", or the bracket. The text is a slice of the
    // reader's block: it holds the block, but the reader reuses it, so a
    // text kept past the next call of the reader is copied (string(t.text())).
    class json::token
    : public mixin::document_ops<json::token> {
    public:
        enum class kind : uint8_t {
            begin_object,
            end_object,
            begin_array,
            end_array,
            key,
            string,
            number,
            boolean,
            null
        };

        token() noexcept = default;

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        SGCL_INLINE_HOT const string_slice& text() const noexcept {
            return _text;
        }

        // The kind as every tree format names it (encoding::value_kind): a
        // key and a string a string, a bracket other
        SGCL_INLINE_HOT encoding::value_kind value_kind() const noexcept {
            switch (_kind) {
                case kind::key:
                case kind::string: return encoding::value_kind::string;
                case kind::number: return encoding::value_kind::number;
                case kind::boolean: return encoding::value_kind::boolean;
                case kind::null: return encoding::value_kind::null;
                default: return encoding::value_kind::other;
            }
        }

        // The text of the token whatever its kind (DESIGN 720), copied out
        // of the reader's block: a key's or a string's characters, a
        // number's literal, "true" or "false", "" for null, a bracket
        string as_string() const noexcept {
            return _kind == kind::null ? string() : string(_text);
        }

        // is_bool … is_string, the conversions as_bool() … as_double() and
        // as_bool(fallback) … as_double(fallback): mixin::document_ops's,
        // a number read from its literal (1e2 is the integer 100)

    private:
        friend class detail::JsonReaderState;
        friend struct detail::DocumentAccess;

        // The value of a boolean or a number token for mixin::document_ops:
        // an integer of the literal at once, the rest read whole
        SGCL_INLINE_HOT detail::DocumentNumber _number() const noexcept {
            if (_kind == kind::boolean) {
                return detail::DocumentNumber::of_bool(_text.size() == 4);
            }
            if (_kind != kind::number) {
                return {};
            }
            if (auto v = detail::exact_integer<int64_t>(_text.as_string_view())) {
                return detail::DocumentNumber::of_int(*v);
            }
            return detail::json_document_number(_text.as_string_view());
        }

        // The tag of the reader, which makes a token in place in its
        // optional: the text's slice built once, not made and moved twice
        // (each slice holds a tracked_ptr, whose making asks the thread's
        // registration). Private, and so the two constructors below: they
        // are public only for std::optional to reach them in place, and
        // nothing outside the reader can name their first parameter.
        struct Made {
        private:
            friend class detail::JsonReaderState;
            Made() noexcept = default;
        };

    public:
        SGCL_INLINE_HOT token(Made, kind k, const tracked_ptr<const void>& owner, const char* p, size_t n) noexcept
        : _kind(k), _text(sgcl::detail::SliceAccess::held(owner, p, n)) {   // the reader's block or buffer: a token of characters has its owner
        }

        SGCL_INLINE_HOT token(Made, kind k) noexcept
        : _kind(k) {
        }

    private:

        SGCL_INLINE_HOT token(kind k, const string_slice& text) noexcept
        : _kind(k), _text(text) {
        }

        kind _kind = kind::null;
        string_slice _text;
    };

    namespace detail {
        // The keys met in each object a reader has open, to refuse one
        // given twice: a line of them while an object is small, a table of
        // their indexes by the keyed hash of the characters once it is not
        // (so that a key the input repeats a million times costs the same
        // as one it does not). The characters are copied into a buffer of
        // their own; the tables of the objects open lie one after another,
        // the innermost last, the only one that grows. About 40 bytes a key
        // of the objects open, in blocks of plain memory held in the mode
        // their holder chose (ElementBlock; DESIGN 1418): the
        // ordinary allocator where the holder is one call (a synchronous
        // parse's reader on its stack, a typed parse, skip_value), counted
        // where it is a reader's state the collector destroys
        // (make_counted), so that readers let go of after a large object
        // bring their cycle (DESIGN 870 point 5). let_go() gives the blocks
        // back where the reader's work ends (EncodingCountedHolders.
        // AJsonReadersKeysAreCounted, AJsonReaderReadToItsEndGivesItsKeysBack,
        // AJsonParseOfAStreamLeavesTheCountWhereItWas).
        class KeySeen {
        public:
            SGCL_INLINE_HOT void open() noexcept {
                _levels.push_back(Level{_entries.size(), _bytes.size(), _tables.size(), 0});
            }

            SGCL_INLINE_HOT void close() noexcept {
                const Level& l = _levels.back();
                _entries.truncate(l.first);
                _bytes.truncate(l.bytes);
                if (l.table_size) {
                    _tables.truncate(l.table_at);
                }
                _levels.pop_back();
            }

            // The blocks counted from here on (a reader's state the
            // collector destroys, before the first key)
            SGCL_INLINE_HOT void make_counted() noexcept {
                _entries.make_counted();
                _bytes.make_counted();
                _levels.make_counted();
                _tables.make_counted();
            }

            // Emptied, no object open, and each block's room past `keep`
            // bytes given back: where a value of the input ends (the keep)
            // and where the reader's work ends (0: its input read out, or
            // its error)
            SGCL_INLINE_HOT void clear_keeping(size_t keep) noexcept {
                _entries.clear_keeping(keep);
                _bytes.clear_keeping(keep);
                _levels.clear_keeping(keep);
                _tables.clear_keeping(keep);
            }

            SGCL_INLINE_HOT void let_go() noexcept {
                clear_keeping(0);
            }

            // The four blocks into a report (counted: 4 or 0, the mode is
            // the holder's, set on all of them at once)
            SGCL_API void report(BlockReport& r) const noexcept;

            // false: the key was met before in the object open last. The
            // characters compared while the object is small; past that,
            // the keyed hash of each key, and a table
            SGCL_API bool insert(std::string_view key) noexcept;

            // The memory the keys of the objects open hold: their characters,
            // their entries and the tables' slots
            SGCL_INLINE_HOT size_t held() const noexcept {
                return _bytes.size() + _entries.size() * (sizeof(Entry) + 4 * sizeof(uint32_t));   // a table holds 2 to 4 slots an entry
            }

        private:
            struct Entry {
                size_t offset;
                size_t size;
                size_t hash;
            };

            // An object open: its first entry, its first character, and its
            // table in _tables (none while the object is small)
            struct Level {
                size_t first;
                size_t bytes;
                size_t table_at;
                size_t table_size;
            };

            SGCL_INLINE_HOT std::string_view _key(size_t i) const noexcept {
                return std::string_view(_bytes.data() + _entries[i].offset, _entries[i].size);
            }

            SGCL_API void _place(const Level& l, size_t i) noexcept;

            SGCL_API void _rebuild(Level& l, size_t size) noexcept;

            // The first keys, their characters and the first objects in the
            // object itself: a small document (a record of a few fields, one
            // or two objects deep) makes no block, so that a reader made per
            // document allocates and frees none (measured: 25 ns of a 100-byte
            // document's 440 with four counted blocks; DESIGN 1418)
            static constexpr size_t InlineKeys = 8;
            static constexpr size_t InlineKeyBytes = 64;
            static constexpr size_t InlineObjects = 2;

            ElementBlock<Entry, InlineKeys> _entries;
            ElementBlock<char, InlineKeyBytes> _bytes;   // appended to inline, not by a call into the library
            ElementBlock<Level, InlineObjects> _levels;
            ElementBlock<uint32_t> _tables;
        };
    }

    namespace detail {
        // A value of a reader's input where a typed read stopped: its bytes,
        // the offset of the first in the input, the options and the depth
        // the value may still take (json::reader::read<T>)
        struct JsonExtent {
            const char* begin;
            const char* end;
            uint64_t base;
            const json::options* options;
            uint32_t depth_left;
        };

        // The parse of an extent as a T, out of the library's code: the T
        // made into the optional<T> at `out`, or false with the failure
        // (json_typed_parse<T>, below the reader)
        struct JsonTyped {
            bool (*parse)(void* out, const JsonExtent& e, CallView view, json::error& failure);
            void* out;
            CallView view;
        };

        template<class T>
        bool json_typed_parse(void* out, const JsonExtent& e, CallView view, json::error& failure);

        // What the typed reads of json::reader (templates, in this header)
        // ask of its state (src/encoding/json_state.h), which they cannot
        // see: the steps to a value's extent without input, the refill, the
        // parse through JsonTyped and the step past the value. The plain
        // forms and the parses of a stream run whole in the library, the
        // task's form steps here and awaits the stream between the steps
        struct JsonReaderAccess {
            // The state's working blocks into a report: 5 counted (the levels
            // and the keys' four) in a handle's state, 0 on a synchronous
            // parse's stack
            SGCL_API static void report(const JsonReaderState& s, BlockReport& r) noexcept;

            enum class Typed : uint8_t {
                ready,   // the extent of the next value is in the block
                more,    // the block ends first: room(), the stream's read, received()
                stop     // the end of the input, or an error
            };

            SGCL_API static Typed typed_step(JsonReaderState& s) noexcept;

            SGCL_API static slice<byte> room(JsonReaderState& s) noexcept;

            // false: the reader failed (the stream's error, or one before)
            SGCL_API static bool received(JsonReaderState& s, const expected<size_t, io::error>& r) noexcept;

            SGCL_API static const io::reader& source(const JsonReaderState& s) noexcept;

            // The value at the extent parsed through t, and the reader past
            // it; false at a failure, which the reader keeps
            SGCL_API static bool typed_done(JsonReaderState& s, const JsonTyped& t);

            // read<T>(): the steps, the refills, typed_done
            SGCL_API static bool read_typed(JsonReaderState& s, const JsonTyped& t);

            // json::parse<T> of a stream: a reader's state on the stack (no
            // handle made), the value, nothing after it
            SGCL_API static expected<void, json::error> parse_typed(const io::reader& in, const json::options& o, const JsonTyped& t);

            // async_parse<T>: the same with the state in the task's frame
            SGCL_API static async::task<expected<void, json::error>> async_parse_typed(io::reader in, json::options o, JsonTyped t) noexcept;
        };
    }

    // JSON read piece by piece: the tokens one at a time (next), whether
    // the array or the object open has another element (more), the next
    // value whole as a json (read) or skipped (skip). From a text in
    // memory, or from a stream whose input it reads a block at a time —
    // a log of values one after another (NDJSON), an array of a million
    // records read one record at a time. Several values at the top level
    // follow one another, as Go's Decoder reads them.
    //
    // Every method that may reach into the stream does it on the thread
    // that calls it, and has a form for a task with async_ in front:
    // `r.next()`, `co_await r.async_next()` (a reader of a text never
    // waits). The reader keeps the first error and stops: a method
    // returns nullopt (or false) from then on, and
    // last_error() says what and where — its line and column counted
    // across the blocks already let go. A token, a string or a number cut
    // by the end of a block is not a case of its own: the scan stops
    // where the data ends and goes on from there when the next block
    // comes, and a value read whole is gathered in the block first (a
    // block that is too small grows).
    //
    // A handle of one word (DESIGN 866, 870): the position, the block and
    // the error are a state in managed memory, and a copy is the same
    // reader (a read through one advances every copy); a reader moved from
    // is the same reader too. A task's form writes the state, never the
    // handle, so `r.async_next().wait()` is right wherever r lies. A
    // reader made by its default constructor is empty: operator bool is
    // false, == compares, every other operation throws std::logic_error.
    class json::reader {
    public:
        using families = sgcl::families<encoding::family::token_reader>;

        reader() noexcept = default;

        SGCL_API explicit reader(const string& text) noexcept;

        SGCL_API reader(const string& text, const options& o) noexcept;

        // std::invalid_argument for an empty in
        SGCL_API explicit reader(const io::reader& in);

        SGCL_API reader(const io::reader& in, const options& o);

        SGCL_API const optional<error>& last_error() const;

        // The byte of the input where the next token starts (or its white space)
        SGCL_API uint64_t offset() const;

        // The arrays and objects open
        SGCL_API uint32_t depth() const;

        // The next token; nullopt at the end of the input or at an error
        SGCL_API optional<token> next() const;

        // In a task: `co_await r.async_next()`
        SGCL_API async::task<optional<token>> async_next() const;

        // Whether the array or the object open has another element (at the
        // top level: whether another value follows). It only looks: the
        // element is read by what comes next.
        SGCL_API bool more() const;

        SGCL_API async::task<bool> async_more() const;

        // The next value, whole, as a json; nullopt at the end of the input
        // or at an error. Where a key is next, the key as a string.
        SGCL_API optional<json> read() const;

        SGCL_API async::task<optional<json>> async_read() const;

        // The next value as a T (describe, core/field_list.h); nullopt at the
        // end of the input or at an error, which last_error() gives with its path
        template<class T>
        optional<T> read() const;

        template<class T>
        async::task<optional<T>> async_read() const;

        // The next value read through a mapper: a T, or a V holding Ts
        template<class T>
        optional<T> read(const mapper<T>& m) const;

        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        optional<V> read(const mapper<T>& m) const;

        template<class T>
        async::task<optional<T>> async_read(mapper<T> m) const;

        // The next value checked and passed over (a key and its value where
        // a key is next): false at the end of the input or at an error
        SGCL_API bool skip() const;

        SGCL_API async::task<bool> async_skip() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const reader& a, const reader& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT reader(sgcl::detail::FromWord, const tracked_ptr<detail::JsonReaderState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::JsonReaderState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::JsonReaderState>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty reader
        SGCL_INLINE_HOT const tracked_ptr<detail::JsonReaderState>& _held() const {
            return io::detail::held(_s, "encoding::json::reader");
        }

        template<class T>
        optional<T> _read(detail::CallView view) const;

        // The task of a typed read: over the state's word, never the
        // handle, which may be gone before the task ends; m the mapper the
        // task keeps, or nullptr
        template<class T, class M>
        static async::task<optional<T>> _co_read(tracked_ptr<detail::JsonReaderState> s, M m);

        tracked_ptr<detail::JsonReaderState> _s;
    };


    // --- the writer ---

    namespace detail {
        // What json::writer's inline writes touch, and only that: the text
        // gathered and the style. The base of the writer's state, whose
        // rest — the stream, the stage of a task's write, the stream's
        // error — is the library's (src/encoding/json_state.h); the
        // handle's word holds the state at this base, so that a token
        // written is the append it was, with no call into the library
        struct JsonWriterCore {
            // The text and the levels open in counted plain memory
            // (JsonOut::make_counted, called by the state's constructor in
            // the library), counted by the collector's trigger (RULES 3.6 e,
            // DESIGN 1418); a flush gives the text's room past an io block
            // (8 KiB) back.
            JsonOut out;
            json::style style;

            SGCL_INLINE_HOT explicit JsonWriterCore(const json::style& s) noexcept
            : out(s.indent, s.escape_html, true), style(s) {
            }
        };
    }

    // JSON written piece by piece into a stream: begin_object, key, value,
    // end_object... chained, the text gathered in the writer and handed to
    // the stream by flush(). A mistake in the structure (an end with no
    // beginning, a key outside an object, a value where a key belongs, NaN)
    // is kept and reported by flush(), not at every step, and what comes
    // after it is not written. Each value at the top level is followed by
    // a line ending, as Go's Encoder writes it: a stream of values (NDJSON).
    // A long stream of values is flushed in the loop: what is not flushed
    // is held in memory.
    //
    // A handle of one word (DESIGN 866, 870): the text, the stream and the
    // error are a state in managed memory, a copy is the same writer (what
    // one writes, every copy flushes), a writer moved from is the same
    // writer, and `w.async_flush().wait()` is right wherever w lies. A
    // writer made by its default constructor is empty: operator bool is
    // false, == compares, every other operation throws std::logic_error.
    class json::writer {
    public:
        using families = sgcl::families<encoding::family::token_writer>;

        writer() noexcept = default;

        // std::invalid_argument for an empty out
        SGCL_API explicit writer(const io::writer& out);

        SGCL_API writer(const io::writer& out, const style& s);

        SGCL_INLINE_HOT const writer& begin_object() const {
            _core().out.begin(true);
            return *this;
        }

        SGCL_INLINE_HOT const writer& end_object() const {
            _core().out.end(true);
            return *this;
        }

        SGCL_INLINE_HOT const writer& begin_array() const {
            _core().out.begin(false);
            return *this;
        }

        SGCL_INLINE_HOT const writer& end_array() const {
            _core().out.end(false);
            return *this;
        }

        SGCL_INLINE_HOT const writer& key(string_view name) const {
            _core().out.key(name);
            return *this;
        }

        SGCL_INLINE_HOT const writer& value(std::nullptr_t) const {
            _core().out.null();
            return *this;
        }

        SGCL_INLINE_HOT const writer& value(const char* text) const {
            _core().out.quoted(std::string_view(text));
            return *this;
        }

        // A json, a boolean, a number, a text (string, slice, std::string)
        template<class T>
        const writer& value(const T& v) const;

        // A value written through a view: of its type, or of the records it holds
        template<class V, class T>
        const writer& value(const V& v, const mapper_view<T>& view) const;

        // The text so far to the stream: the first mistake in the structure
        // (an io::error of the encoding category), or the stream's failure
        SGCL_API expected<void, io::error> flush() const;

        // In a task: `co_await w.async_flush()`
        SGCL_API async::task<expected<void, io::error>> async_flush() const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::JsonWriterCore>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::JsonWriterCore>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::JsonWriterCore>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or std::logic_error for an empty writer: one plain
        // load of the handle's own word and its test, all a write pays for
        // the handle (held() and the dereference were two atomic loads of
        // the word, which the compiler keeps apart; DESIGN 870)
        SGCL_INLINE_HOT detail::JsonWriterCore& _core() const {
            auto* core = sgcl::detail::load_plain(_s);
            if (!core) [[unlikely]] {
                io::detail::used_empty("encoding::json::writer");
            }
            return *core;
        }

        tracked_ptr<detail::JsonWriterCore> _s;
    };

    namespace detail {
        // What json::writer::value and stringify write for a value of T:
        // the scalars here; a typed value by its fields (core/field_list.h, the
        // specialization for the rest)
        template<class T>
        struct JsonScalar : std::false_type {};

        template<class T>
        requires std::same_as<T, json> || std::same_as<T, bool> || JsonInteger<T> || std::floating_point<T> || std::same_as<T, string>
            || std::same_as<T, string_slice> || std::same_as<T, std::string> || std::same_as<T, std::string_view>
            || std::same_as<T, const char*> || std::same_as<T, char*>
            || (std::is_array_v<T> && std::same_as<std::remove_cv_t<std::remove_extent_t<T>>, char>)
        struct JsonScalar<T> : std::true_type {};

        template<class T>
        void write_scalar_value(JsonOut& out, const T& v) noexcept {
            if constexpr (std::is_same_v<T, json>) {
                write_json(out, v);
            } else if constexpr (std::is_same_v<T, bool>) {
                out.boolean(v);
            } else if constexpr (JsonInteger<T>) {
                out.integer(v);
            } else if constexpr (std::is_floating_point_v<T>) {
                if constexpr (std::is_same_v<T, long double>) {
                    out.floating(double(v));
                } else {
                    out.floating(v);
                }
            } else if constexpr (std::is_same_v<T, string> || std::is_same_v<T, string_slice>) {
                out.quoted(v.as_string_view());
            } else if constexpr (std::is_pointer_v<T>) {
                out.quoted(v ? std::string_view(v) : std::string_view());   // a C text to its NUL, a null pointer empty
            } else if constexpr (std::is_array_v<T>) {
                // an array of char to its first NUL or its end, never past it
                const char* nul = std::char_traits<char>::find(v, std::extent_v<T>, '\0');
                out.quoted(std::string_view(v, nul ? size_t(nul - v) : std::extent_v<T>));
            } else {
                out.quoted(std::string_view(v));
            }
        }

        template<class T>
        bool write_typed(JsonOut& out, const T& v, const json::style& s, CallView view);

        template<class T>
        struct JsonValueWriter {
            SGCL_INLINE_HOT static void write(JsonWriterCore& w, const T& v, CallView view = {}) noexcept(JsonScalar<T>::value) {
                if constexpr (JsonScalar<T>::value) {
                    write_scalar_value(w.out, v);
                } else {
                    write_typed(w.out, v, w.style, view);
                }
            }
        };
    }

    template<class T>
    SGCL_INLINE_HOT const json::writer& json::writer::value(const T& v) const {
        detail::JsonValueWriter<T>::write(_core(), v);
        return *this;
    }

    template<class V, class T>
    SGCL_INLINE_HOT const json::writer& json::writer::value(const V& v, const mapper_view<T>& view) const {
        detail::JsonValueWriter<V>::write(_core(), v, detail::MapperAccess::call(view));
        return *this;
    }

}

// --- typed values ---

// The kinds json and custom_json of the operations of a type (declared in
// core/detail/value_ops.h, where json is not known)
namespace sgcl::inline v1::detail {
    template<class T>
    SGCL_INLINE_HOT encoding::json JsonHooks<T>::to_json(const void* p) noexcept(std::is_same_v<T, encoding::json>) {
        if constexpr (std::is_same_v<T, encoding::json>) {
            return *static_cast<const encoding::json*>(p);
        } else {
            return encoding::json(static_cast<const T*>(p)->to_json());
        }
    }

    template<class T>
    bool JsonHooks<T>::from_json(void* p, const encoding::json& j) noexcept(std::is_same_v<T, encoding::json>) {
        if constexpr (std::is_same_v<T, encoding::json>) {
            *static_cast<encoding::json*>(p) = j;
            return true;
        } else {
            auto r = T::from_json(j);
            if (!r) {
                return false;
            }
            *static_cast<T*>(p) = std::move(*r);
            return true;
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {

        // The options of a field that reach its values — an enum's names,
        // a variant's tag, as_string — through an optional, a pointer and
        // the elements of a container, but not into the fields of a record
        struct FieldOptions {
            const MapperTable* list = nullptr;
            const MapperEntry* info = nullptr;

            SGCL_INLINE_HOT bool as_string() const noexcept {
                return info && (info->flags & AsString);
            }

            SGCL_INLINE_HOT size_t name_count() const noexcept {
                return info ? info->names_count : 0;
            }

            SGCL_INLINE_HOT std::string_view name(size_t i) const noexcept {
                return FieldAccess::name(*list, *info, i);
            }

            SGCL_INLINE_HOT size_t index_of(std::string_view n) const noexcept {
                return FieldAccess::index_of(*list, *info, n);
            }

            SGCL_INLINE_HOT const char* tag() const noexcept {
                return info ? info->tag : nullptr;
            }
        };

        // The path of a failure, gathered on the way out of the values it
        // is in: a segment a level, the innermost first
        class ErrorPath {
        public:
            SGCL_API void key(std::string_view k) noexcept;

            SGCL_INLINE_HOT void index(size_t i) noexcept {
                _segments.push_back(std::to_string(i));
            }

            SGCL_API string text() const noexcept;

        private:
            std::vector<std::string> _segments;
        };

        SGCL_API const char* found_kind(const char* p, const char* end) noexcept;

        // The objects a typed variant's scan for its tag passed over, each
        // with the place of its key of that name (the last, as the last
        // wins with allow_duplicate_keys): a variant among
        // them finds its tag there, with no scan of its own (in a variant
        // of variants whose tags come last, each level's scan went over
        // the levels below it again: depth times the input)
        struct TagNotes {
            std::string tag;
            std::unordered_map<const char*, const char*> at;   // an object's '{' -> the '"' of its (last) key `tag`
        };

        // A value of the text checked and passed over: iterative, its keys
        // checked for one given twice as a parse checks them; the objects
        // with a key notes->tag noted, when notes are given
        SGCL_API bool skip_value(JsonCursor& c, uint32_t max_depth, TagNotes* notes = nullptr) noexcept;

        // A typed value read from the text through a cursor, the type
        // known by its table of operations: recursive by the type, as
        // deep as the input nests its values, which max_depth bounds
        class JsonTypedReader {
            struct RecordFrame;

        public:
            SGCL_INLINE_HOT JsonTypedReader(JsonCursor& c, uint32_t max_depth) noexcept
            : _c(c), _max(max_depth), _calls(typed_walks_by_frames ? 0 : CallLevels) {
            }

            // The levels read by calls; the ones below them by frames
            static constexpr uint32_t CallLevels = 32;

            ErrorPath path;

            // The recursion goes through value() and the readers of the
            // containers and records alone, each with a small frame: a
            // record 512 deep is read on a thread of 512 KB of stack (and
            // under ASan); what is not a container is read in a frame of
            // its own, left before the next level
            SGCL_API bool value(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // The fields of a record from an object; the key `ignore` (a
            // variant's tag) passed over, none when it is {} (a view
            // without characters: the key "" is a key like any other,
            // which reject_unknown_fields refuses). What a record needs across its
            // members — the list of its fields, the ones seen — is in a
            // frame of the reader's kept for its depth, not on the stack.
            // given: the table of a view of named entries over a value
            // that is not a record (a pair, a container: DESIGN 1528), read
            // as a record of them; nullptr, the record's own
            SGCL_API bool _record(void* p, const ValueOps* ops, uint32_t depth, std::string_view ignore, const MapperTable* given = nullptr);

            // The views of the call and of the entries the reader is in
            ViewSet views;

        private:
            KeySeen _keys;

            struct RecordFrame {
                const MapperTable* table = nullptr;   // a type described object by object: its list in _lists at the depth
                std::vector<bool> seen;
                FieldOptions options;
                size_t field = 0;
                uint32_t next = 0;               // the entry the next key is looked for at first
                bool unique = true;
                bool done = false;

                SGCL_INLINE_HOT const MapperEntry& info() const noexcept {
                    return table->entries[field];
                }
            };

            // A member through its setter or its view, or one with a
            // constraint (min, max, length, pattern, one_of: once it is read)
            SGCL_API SGCL_NOINLINE bool _member_value(void* p, RecordFrame& r, const MapperEntry& e, uint32_t depth);

            // A value of a type a view is given for at this place: a scalar
            // by its representations or its value form, a record by its
            // value form where the input is no object (or always, for a
            // value form of json: its own decoder), else by its entries
            SGCL_API SGCL_NOINLINE bool _viewed(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth);

            // The value form's setter given the value of the input
            SGCL_API SGCL_NOINLINE bool _value_form(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth);

            // A scalar from one of its representations: an object of exactly
            // one key, {"in": 2}
            SGCL_API SGCL_NOINLINE bool _representation(void* p, const ValueOps* ops, const MapperTable* t, uint32_t depth);

            // The reader's frames of records, one a depth, reused; the field
            // lists of the types described object by object, one a depth
            // where such a type is met (a list is about 2 KB)
            std::vector<std::unique_ptr<RecordFrame>> _frames;
            FieldFrames _lists;

            SGCL_API RecordFrame& _frame(uint32_t depth) noexcept;

            SGCL_API SGCL_NOINLINE bool _record_begin(void* p, const ValueOps* ops, uint32_t depth, RecordFrame& r, const MapperTable* given = nullptr);

            SGCL_API SGCL_NOINLINE bool _record_end(RecordFrame& r) noexcept;

            // A member's key and its colon: 1, a field (r.field); 0, a key
            // no field has (to be skipped); -1, an error (a key given
            // twice, an unknown one refused, the text wrong)
            SGCL_API SGCL_NOINLINE int _member_key(RecordFrame& r, std::string_view ignore) noexcept;

            // After a member: another member, or the '}' (r.done); false: an error
            SGCL_API SGCL_NOINLINE bool _member_end(RecordFrame& r) noexcept;

            // null into a container, a record or a variant: its default
            // value; into an optional or a pointer: nothing
            SGCL_API SGCL_NOINLINE bool _null(void* p, const ValueOps* ops);

            // A value that is not a container: in its own frame
            SGCL_API SGCL_NOINLINE bool _leaf(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API bool _mismatch(const ValueOps* ops) noexcept;

            SGCL_INLINE_HOT bool _open(uint32_t depth) noexcept {
                if (depth >= _max) {
                    return _c.fail(errc::depth_limit, _c.p, "nesting deeper than " + std::to_string(_max));
                }
                return true;
            }

            SGCL_INLINE_HOT bool _colon() noexcept {
                _c.space();
                if (_c.at_end()) {
                    return _c.fail_end("':'");
                }
                if (*_c.p != ':') {
                    return _c.fail(errc::syntax, _c.p, "invalid character " + char_name(_c.p, _c.end) + " after an object key, expected ':'");
                }
                ++_c.p;
                return true;
            }

            SGCL_API bool _boolean(void* p, const ValueOps* ops, const FieldOptions& opt);

            SGCL_API bool _number(void* p, const ValueOps* ops, const FieldOptions& opt);

            SGCL_API bool _named(void* p, const ValueOps* ops, const FieldOptions& opt);

            // A sequence read inside its own read_elements: the container's
            // place found again where the program's code ran (seen behind
            // _ran) before core writes into it again (DESIGN 1528)
            struct Elements {
                JsonTypedReader* self;
                const ValueOps* inner;
                const FieldOptions* opt;
                uint32_t depth;
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;    // a program's container: its own operations run between the elements
                bool anchored;   // an element below which the way may be passed (not a leaf that runs no code)
                size_t index = 0;
                bool first = true;
            };

            SGCL_API bool _sequence(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API bool _fixed(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A map being read: its keys checked in the reader's _keys, a
            // level of it open while the map is (as a record's), so that a
            // nested map's frame holds no KeySeen of its own
            struct Entries {
                JsonTypedReader* self;
                const ValueOps* inner;
                const FieldOptions* opt;
                uint32_t depth;
                void* container;
                KeptWay::Place here;
                uint32_t seen;
                bool program;    // a program's map: its own operations run between the entries
                bool anchored;
                bool key_code;   // a key core makes by the program's code (its from_text) after next()
                std::string key;
                const char* key_at = nullptr;
                bool unique;
                bool first = true;
            };

            SGCL_API bool _map(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A level's place found again after the program's code ran
            // (DESIGN 1528): what it lay in gone, a std::logic_error
            SGCL_API SGCL_NOINLINE void* _found_again(const KeptWay::Place& here);

            // The same where core keeps the place (a container it fills, an
            // object a setter is given): found elsewhere, gone as well
            SGCL_API SGCL_NOINLINE void _stays(const KeptWay::Place& here, const void* p);

            SGCL_API bool _variant(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A variant's alternative made from the name its tag gives, the
            // cursor back at the object's start: its record to read next
            SGCL_API SGCL_NOINLINE bool _alternative(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, void*& ap, const ValueOps*& ao);

            // A value from CallLevels down: its containers and records by
            // frames, what goes through a setter, a view or a value form by
            // the calls again (each such call asks for the stack left: the
            // net under them), and so does a vector, a deque or a list of
            // values, a list of pointers (read inside its read_elements). A
            // vector's or a deque's pointers and a staged container's
            // elements are made before they are read, so its count is taken
            // first, from _counts
            SGCL_API SGCL_NOINLINE bool _by_frames(void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // The elements of every array and the members of every object
            // that is not empty in the value at `at`, by the place of its
            // bracket, found by one pass over its text that reads its
            // structure as skip_value does (a container a failure stops has
            // the elements begun before it; the frames reading it stop there
            // or before); 16 bytes a container of 3 bytes or more, kept for
            // one value at a time. The pass stops at the first bracket the
            // walk refuses (its depth, `at`'s and the containers open in the
            // pass, reaching max_depth): it reads no more than the walk does
            struct Count {
                const char* at;
                size_t n;
            };
            std::vector<Count> _counts;
            const char* _count_base = nullptr;
            const char* _counted = nullptr;   // the end of the text counted

            SGCL_API SGCL_NOINLINE void _count(const char* at, uint32_t depth);

            // The elements or members of the container whose bracket is at
            // `at`, at the walk's depth `depth`, counted first where the last
            // pass did not reach it
            SGCL_API size_t _elements(const char* at, uint32_t depth);

            SGCL_API SGCL_NOINLINE int _miscounted(const char* at) noexcept;

            // Where the tag of the object at `open` is, when a scan for a
            // tag of this name passed over the object; nullptr otherwise
            // (the note taken out: each object is read once)
            SGCL_INLINE_HOT const char* _noted(std::string_view tag, const char* open) noexcept {
                for (auto& n : _tag_notes) {
                    if (n.tag == tag) {
                        if (n.at.empty()) {
                            return nullptr;
                        }
                        auto it = n.at.find(open);
                        if (it == n.at.end()) {
                            return nullptr;
                        }
                        const char* at = it->second;
                        n.at.erase(it);
                        return at;
                    }
                }
                return nullptr;
            }

            // The notes of the scans for a tag of this name: the names a
            // type's variants use, a few
            SGCL_API TagNotes& _notes(std::string_view tag) noexcept;

            JsonCursor& _c;
            uint32_t _max;
            uint32_t _calls;
            std::vector<TagNotes> _tag_notes;

            // Inside a sequence the frames read by calls (_by_frames): a
            // vector's, a deque's or a list's of values by value, a list's
            // of pointers, read inside its own read_elements, which makes
            // each element apart and adds it whole. value() goes on by
            // calls there, the stack left asked a level from CallLevels down
            bool _within = false;

            // The way to the places of the levels open, found again where
            // the program's code ran: a setter, a value form, a from_text,
            // a from_json, a program's container, a key of the program's
            // text, a record described object by object (DESIGN 1528). _ran
            // counts those runs: a level whose count moved since it took its
            // place finds the place again
            KeptWay _way;
            uint32_t _ran = 0;
        };

        class PlainCopies;   // src/encoding/detail/plain_copies.h

        // A typed value written into the text through its operations
        class JsonTypedWriter {
        public:
            // frames: the field lists of the types described object by
            // object, a depth each, the writer's own or (a writer of a set's
            // element) its parent's; way: the way to the places of the levels
            // open, the caller's (a writer of a set's element: its parent's)
            SGCL_INLINE_HOT JsonTypedWriter(JsonOut& out, const json::style& s, uint32_t max_depth, KeptWay& way, FieldFrames* frames = nullptr) noexcept
            : _out(out), _style(s), _max(max_depth), _calls(typed_walks_by_frames ? 0 : CallLevels), _frames(frames ? frames : &_own), _way(way) {
            }

            // The levels written by calls; the ones below them by frames
            static constexpr uint32_t CallLevels = 32;

            JsonTypedWriter(const JsonTypedWriter&) = delete;
            JsonTypedWriter& operator=(const JsonTypedWriter&) = delete;

            ErrorPath path;

            // A level of the nesting goes through value() and _fields
            // (and _fields_of): their frames hold only what the level below
            // needs; a kind's work of its own (a number's text, a string, a
            // container's context, a variant's tag, the words of a failure)
            // is in a function of its own, out of line, whose frame is gone
            // before the next level begins. An optional or a pointer is a
            // loop, not a call a level.
            SGCL_API bool value(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // The views of the call and of the entries the writer is in
            ViewSet views;

        private:
            // A value from CallLevels down: its records, its vectors and
            // deques (an element by its index), its fixed arrays and tuples
            // by frames, and the values of its getters and views' value forms
            // held or in their places. What a frame cannot hold the place of
            // across the program's callbacks (the elements of a set, of a
            // map, of a list, of a sequence not in place: a concurrent or a
            // weak container's may go meanwhile, a list's or a map's element
            // a callback erases) and a getter's value that cannot be copied
            // are written by the calls,
            // inside the container's iteration or the getter's call, and so
            // is everything below them (_within), each level asking for the
            // stack left: the net under them
            SGCL_API SGCL_NOINLINE bool _by_frames(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // Inside a container or a getter written by the calls (by
            // _by_frames): value() goes on by calls, the stack left asked a
            // level from CallLevels down
            bool _within = false;

            // A value of a kind with no values inside: a boolean, a number,
            // an enum, a string, a json
            SGCL_API SGCL_NOINLINE bool _scalar(const void* p, const ValueOps* ops, const FieldOptions& opt);

            // A value of a type a view is given for here: a record walked by
            // the view (or written as its value form), a scalar as the object
            // of its representations, or its value form, or itself
            SGCL_API SGCL_NOINLINE bool _viewed(const void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, uint32_t depth);

            // The value the view's unnamed entry gives, written as it is
            SGCL_API SGCL_NOINLINE bool _value_form(const void* p, const ValueOps* ops, const MapperTable* t, uint32_t depth);
            // a container its own iteration writes, found again after an
            // element's code: true where it stays, false with its new place
            // where it moved, a std::logic_error where it is gone
            SGCL_API bool _container_stays(const void*& container, const KeptWay::Place& place);

            // An entry through its getter or its view
            SGCL_API SGCL_NOINLINE bool _field(const void* p, const MapperTable& t, const MapperEntry& f, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _sequence(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A list's, a set's of std's (std_node_container) whose
            // elements' writing runs the program's code: from copies of its
            // elements made first (DESIGN 1564); 1 written, 0 failed, -1 an
            // element the copy cannot take, nothing written
            SGCL_API SGCL_NOINLINE int _copied(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A vector's, a deque's or a fixed array's elements by their
            // index, the container found again through the way after each
            // whose writing may run the program's code; standard: a std
            // vector's or deque's, its elements found again outside any
            // noexcept function (the closed list's second class)
            SGCL_API SGCL_NOINLINE bool _indexed(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, bool standard);

            // A set's or a list's of the library's node containers
            // (elements_held) whose elements' writing runs the program's
            // code, in its own order: every element's node held, one the
            // code erased meanwhile passed over, one it added not given, the
            // open element found again through its node (KeptWay::HeldEntry)
            // and, erased by its own code, gone (walk_held_elements;
            // package 1576). Its state the sequence's walk (x, on the frame of
            // _sequence, which a level has always kept), so that its own
            // frame a level keeps little more than the walk's level of the
            // store: the depth on a small stack (DESIGN 1502)
            struct SequenceWalk;
            SGCL_API SGCL_NOINLINE bool _held_elements(const void* p, SequenceWalk& x);

            // Whether writing the elements of such a container may run the
            // program's code: false for numbers, strings, enums and records
            // of them alone in place (plain_record), with no view of the call
            // over their types, decided once from the first element's table
            SGCL_API SGCL_NOINLINE bool _elements_run_code(const void* p, const ValueOps* ops, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _tuple(const void* p, const ValueOps* ops, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A map of std's whose values' writing runs the program's code
            // (written_by_keys): from copies of its entries made first, in
            // its own order (PlainEntries; package 1576); 1 written, 0
            // failed, -1 a value the copy cannot take, nothing written
            SGCL_API SGCL_NOINLINE int _copied_entries(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            // A map of the library's node containers whose entries run the
            // program's code (a value's, a key's to_text), in its own order:
            // every entry's node held, an entry the code erased meanwhile
            // passed over, one it added not given, the open entry's value
            // found again through its node (KeptWay::HeldEntry; DESIGN 1558);
            // a map moved with its nodes followed, one moved by a copy gone
            // (walk_held)
            SGCL_API SGCL_NOINLINE bool _held_map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _variant(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _fail(errc code, std::string detail) noexcept;

            SGCL_INLINE_HOT bool _open(uint32_t depth) noexcept {
                return depth < _max || _too_deep();
            }

            SGCL_NOINLINE bool _too_deep() noexcept {
                return _fail(errc::unsupported_value, "nesting deeper than " + std::to_string(_max) + " (a cycle?)");
            }

            // A hashed set in the order of its elements' texts: a set has no
            // order of its own, and the text of one must not depend on the
            // key of the hash. Each element is written once, compact, into
            // one text lent by the thread (a line each), at the depth it is
            // at (a cycle through sets ends at the depth limit), and copied
            // out sorted: as it is into a compact text, laid out into an
            // indented or HTML-escaped one (json_relayout). The order is
            // that of the compact texts in every layout.
            //
            // The writing stops at the first element that cannot be
            // written, as an array's does: its failure is the set's, at its
            // index among the elements written up to it (the elements after
            // it are not written: a set of several elements on a cycle
            // wrote each of them again at every level, m^depth)
            // copies: the elements' copies (_copied), in place of the set's
            SGCL_API bool _sorted_set(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth, PlainCopies* copies = nullptr);

            // A hashed map in the order of its keys' texts (sort_keys): a
            // hash map has no order of its own, and the text must not depend
            // on the key of the hash. Each entry is written where it lies in
            // the text, in the map's own order: a map of the library's node
            // containers whose entries run the program's code by its held
            // nodes (_held_staged: an entry that code erased meanwhile passed
            // over, one it added not given; DESIGN 1558), any other inside
            // the map's own iteration; its key's text is copied aside.
            // After the iteration the entries' bytes are moved into the
            // order of the keys' texts in place (_map_close): the text is the
            // one the entries written in that order make. A failure is the
            // first failing entry's in the iteration's order. The maps open,
            // their entries and keys lie in one scratch of the writing's
            // (MapScratch, lent by the thread to the outermost map:
            // _sorted_map_lent), each map's above those of the map around it,
            // so that a level of maps keeps little more of the stack than an
            // unsorted map's (_staged_entry, an entry, holds the rest)
            SGCL_API SGCL_NOINLINE bool _sorted_map(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _sorted_map_lent(const void* p, const ValueOps* ops, const FieldOptions& opt, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _staged_entry(std::string_view k, const void* v);

            // The held form of the hashed map's entries (DESIGN 1558): each
            // staged by _staged_write, its node asked before it is
            // A map of std's whose values' writing runs the program's code,
            // staged from copies of its entries made first (PlainEntries,
            // package 1576), out of line so that the copies lie in no frame
            // a level of maps keeps; -1: a value the copy cannot take,
            // nothing staged (the map's own iteration then); else whether
            // every entry was staged
            SGCL_API SGCL_NOINLINE int _sorted_copied(const void* p, const ValueOps* ops);

            SGCL_API SGCL_NOINLINE bool _held_staged(const void* p, const ValueOps* ops);

            // A held entry staged and written: node, where its value runs
            // the program's code, its way's link (KeptWay::HeldEntry from
            // the map at container); the map's own iteration's entries are
            // _staged_entry's, which stages them inline
            SGCL_API SGCL_NOINLINE bool _staged_write(std::string_view k, const void* v, const void* container, const void* node);

            // The failure of the staged entry i: its key's text into the path
            SGCL_API SGCL_NOINLINE bool _staged_failed(size_t i);

            // The innermost map open closed: its entries put in the order
            // of their keys (ok), taken off the scratch
            SGCL_API SGCL_NOINLINE bool _map_close(bool ok);

            // The entries of the scratch from `first` (one map's, written
            // from `start` of the text) put in the order of their keys
            SGCL_API SGCL_NOINLINE void _map_order(size_t start, size_t first);

            // A record: its table (the view in force, or its type's), and
            // the object of its entries, or its value form
            SGCL_API bool _record(const void* p, const ValueOps* ops, uint32_t depth);

            // The entries of an object its caller began, and the object's
            // end: the callers call it last, in the tail
            SGCL_API bool _fields(const void* p, const MapperTable& t, uint32_t depth);

            // A record of a type described object by object: its place
            // found again after its describe()
            SGCL_API SGCL_NOINLINE bool _record_by_object(const void* p, const ValueOps* ops, uint32_t depth);

            // The link to an optional's value, or the anchor of an object
            // a pointer leads to, out of value()'s frame
            SGCL_API SGCL_NOINLINE void _pass_way(const void* p, const void* v, const ValueOps* ops);


            JsonOut& _out;
            const json::style& _style;
            uint32_t _max;
            uint32_t _calls;
            FieldFrames _own;
            FieldFrames* _frames;
            struct MapScratch;
            MapScratch* _map_scratch = nullptr;   // the hashed maps' scratch, lent while one is open
            KeptWay& _way;                        // the way to the places of the levels open, found again after the program's code
            HeldStore _held_store;                // the entries of the held maps open (walk_held, DESIGN 1558)
        };

        // A typed value read from a json: the reader of the text over the
        // tree (json::as)
        class JsonDomReader {
        public:
            SGCL_INLINE_HOT explicit JsonDomReader(uint32_t max_depth) noexcept
            : _max(max_depth), _calls(typed_walks_by_frames ? 0 : CallLevels) {
            }

            // The levels read by calls; the ones below them by frames
            static constexpr uint32_t CallLevels = 32;

            ErrorPath path;
            optional<error> failure;

            // A level of the nesting goes through value() and _record
            // (and _record_of): their frames hold only what the level below
            // needs; a kind's work of its own (a number's literal, a
            // string, a container's context, a variant's tag, the words of
            // a failure) is in a function of its own, out of line, whose
            // frame is gone before the next level begins. An optional or a
            // pointer is a loop, not a call a level.
            SGCL_API bool value(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            const json::options* options = nullptr;

            // The views of the call and of the entries the reader is in
            ViewSet views;

        private:
            // A value of a kind with no values inside: a boolean, a number,
            // an enum, a string, a json
            SGCL_API SGCL_NOINLINE bool _scalar(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j);

            // A value of a type a view is given for here (as the typed
            // reader's _viewed)
            SGCL_API SGCL_NOINLINE bool _viewed(void* p, const ValueOps* ops, const MapperTable* t, const FieldOptions& opt, const json& j, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _sequence(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _fixed(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _map(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _variant(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            SGCL_API SGCL_NOINLINE bool _fail(errc code, std::string detail) noexcept;

            SGCL_API SGCL_NOINLINE bool _mismatch(const ValueOps* ops, const json& j) noexcept;

            SGCL_INLINE_HOT bool _open(uint32_t depth) noexcept {
                return depth < _max || _too_deep();
            }

            SGCL_NOINLINE bool _too_deep() noexcept {
                return _fail(errc::depth_limit, "nesting deeper than " + std::to_string(_max));
            }

            SGCL_API SGCL_NOINLINE bool _unknown_field(std::string_view k) noexcept;

            SGCL_API bool _record(void* p, const ValueOps* ops, const json& j, uint32_t depth, std::string_view ignore, const MapperTable* given = nullptr);

            // An entry through its setter or its view
            SGCL_API SGCL_NOINLINE bool _entry(void* p, const MapperTable& list, const MapperEntry& e, const json& v, uint32_t depth);

            // A value from CallLevels down: its containers and records by
            // frames over the tree, what goes through a setter, a view's
            // value form or a representation by the calls again (each such
            // call asks for the stack left: the net under them), and so does
            // a vector, a deque or a list of values, a list of pointers (read
            // inside its read_elements)
            SGCL_API SGCL_NOINLINE bool _by_frames(void* p, const ValueOps* ops, const FieldOptions& opt, const json& j, uint32_t depth);

            FieldFrames _frames;
            uint32_t _max;
            uint32_t _calls;
            bool _within = false;   // inside a sequence the frames read by calls (as the typed reader's)

            // The way to the places of the levels open and the count of the
            // program's code run, as the typed reader's (DESIGN 1528)
            KeptWay _way;
            uint32_t _ran = 0;

            SGCL_API SGCL_NOINLINE void* _found_again(const KeptWay::Place& here);
            SGCL_API SGCL_NOINLINE void _stays(const KeptWay::Place& here, const void* p);
        };

        // A T read from [begin, end) of a text in memory, all of it
        template<class T>
        expected<T, error> parse_typed(const char* begin, const char* end, uint64_t base, const json::options& o, uint32_t max_depth, bool whole, CallView view = {}) {
            static_assert(std::is_default_constructible_v<T>, "json::parse<T>: T needs a default constructor");
            JsonCursor c(begin, end, base, o);
            JsonTypedReader r(c, max_depth);
            r.views.use(view);
            T value{};
            if (!r.value(std::addressof(value), value_ops<T>(), FieldOptions{}, 0)) {
                c.failure->set_path(r.path.text());
                return unexpected<error>(std::move(*c.failure));
            }
            if (whole) {
                c.space();
                if (!c.at_end()) {
                    c.fail(errc::syntax, c.p, "invalid character " + char_name(c.p, c.end) + " after the value");
                    return unexpected<error>(std::move(*c.failure));
                }
            }
            return value;
        }

        // A typed value into the text; the path of a failure into path
        template<class T>
        SGCL_INLINE_HOT bool write_typed(JsonOut& out, const T& v, const json::style& s, string* path, CallView view = {}) {
            KeptWay way;
            JsonTypedWriter w(out, s, 512, way);
            w.views.use(view);
            if (!w.value(std::addressof(v), value_ops<T>(), FieldOptions{}, 0)) {
                *path = w.path.text();
                return false;
            }
            return true;
        }

        // For json::writer: the path goes into the words of the mistake
        template<class T>
        SGCL_INLINE_HOT bool write_typed(JsonOut& out, const T& v, const json::style& s, CallView view) {
            string path;
            if (!write_typed(out, v, s, &path, view)) {
                if (!path.empty()) {
                    out.set_detail(std::string(path.as_string_view()) + ": " + out.detail());
                }
                return false;
            }
            return true;
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::parse(string_view text) {
        return parse<T>(text, options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::parse(string_view text, const options& o) {
        if (detail::relaxed_mode(o).any()) [[unlikely]] {
            std::string strict;
            detail::JsonOffsetMap map;
            error failed;
            if (!detail::json_relax(text, detail::relaxed_mode(o), strict, map, failed)) {
                return unexpected<error>(std::move(failed.locate(text)));
            }
            auto r = detail::parse_typed<T>(strict.data(), strict.data() + strict.size(), 0, o, o.max_depth, true);
            if (!r) {
                return unexpected<error>(detail::json_relaxed_error(std::move(r.error()), map, text));
            }
            return r;
        }
        auto r = detail::parse_typed<T>(text.data(), text.data() + text.size(), 0, o, o.max_depth, true);
        if (!r) {
            r.error().locate(text);
        }
        return r;
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::parse(const io::reader& in) {
        return parse<T>(in, options());
    }

    template<class T>
    expected<T, json::error> json::parse(const io::reader& in, const options& o) {
        optional<T> out;
        auto r = detail::JsonReaderAccess::parse_typed(in, o, detail::JsonTyped{&detail::json_typed_parse<T>, &out, {}});
        if (!r) {
            return unexpected<error>(std::move(r.error()));
        }
        return std::move(*out);
    }

    template<class T>
    SGCL_INLINE_HOT async::task<expected<T, json::error>> json::async_parse(const io::reader& in) noexcept {
        return async_parse<T>(in, options());
    }

    template<class T>
    async::task<expected<T, json::error>> json::async_parse(io::reader in, options o) noexcept {
        optional<T> out;   // in this frame: the library's task writes it, this one awaits
        auto r = co_await detail::JsonReaderAccess::async_parse_typed(std::move(in), std::move(o), detail::JsonTyped{&detail::json_typed_parse<T>, &out, {}});
        if (!r) {
            co_return unexpected<error>(std::move(r.error()));
        }
        co_return std::move(*out);
    }

    template<class T>
    SGCL_INLINE_HOT expected<string, json::error> json::stringify(const T& value) {
        return stringify(value, compact);
    }

    template<class T>
    SGCL_INLINE_HOT expected<json, json::error> json::from(const T& value) {
        auto text = stringify(value, compact);
        if (!text) {
            return unexpected<error>(std::move(text.error()));
        }
        return parse(*text);
    }

    template<class T>
    expected<string, json::error> json::stringify(const T& value, const style& s) {
        detail::JsonOut out(s.indent, s.escape_html);
        detail::JsonLent lent(out);   // the thread's block and stack: nothing allocated but the string
        out.limit(string::max_size());
        string path;
        if constexpr (detail::JsonScalar<T>::value) {
            detail::write_scalar_value(out, value);
        } else {
            detail::write_typed(out, value, s, &path);
        }
        if (out.too_long()) {
            throw length_error("sgcl::encoding::json: a text longer than a string can hold");
        }
        if (out.failed()) {
            error e(out.code(), 0, string(out.detail()));
            e.set_path(path);
            return unexpected<error>(std::move(detail::ErrorAccess::without_place(e)));
        }
        return string(out.text().view());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::as() const {
        return as<T>(options());
    }

    template<class T>
    expected<T, json::error> json::as(const options& o) const {
        static_assert(std::is_default_constructible_v<T>, "json::as<T>: T needs a default constructor");
        detail::JsonDomReader r(o.max_depth);
        r.options = &o;
        T value{};
        if (!r.value(std::addressof(value), detail::value_ops<T>(), detail::FieldOptions{}, *this, 0)) {
            r.failure->set_path(r.path.text());
            return unexpected<error>(std::move(detail::ErrorAccess::without_place(*r.failure)));
        }
        return value;
    }

    namespace detail {
        // The extent parsed as a T into the optional<T> at out
        template<class T>
        bool json_typed_parse(void* out, const JsonExtent& e, CallView view, json::error& failure) {
            auto r = parse_typed<T>(e.begin, e.end, e.base, *e.options, e.depth_left, true, view);
            if (!r) {
                failure = std::move(r.error());
                return false;
            }
            static_cast<optional<T>*>(out)->emplace(std::move(*r));
            return true;
        }
    }

    template<class T>
    optional<T> json::reader::_read(detail::CallView view) const {
        optional<T> out;
        if (!detail::JsonReaderAccess::read_typed(*_held(), detail::JsonTyped{&detail::json_typed_parse<T>, &out, view})) {
            return nullopt;
        }
        return out;
    }

    template<class T, class M>
    async::task<optional<T>> json::reader::_co_read(tracked_ptr<detail::JsonReaderState> s, M m) {
        using Access = detail::JsonReaderAccess;
        detail::CallView view;
        if constexpr (!std::is_same_v<M, std::nullptr_t>) {
            view = detail::MapperAccess::call(m);
        }
        auto& r = *s;   // s, in this frame, holds the state
        for (;;) {
            auto step = Access::typed_step(r);
            if (step == Access::Typed::more) {
                auto room = Access::room(r);
                if (!Access::received(r, co_await Access::source(r).async_read(room))) {
                    co_return nullopt;
                }
                continue;
            }
            if (step == Access::Typed::stop) {
                co_return nullopt;
            }
            break;
        }
        optional<T> out;
        if (!Access::typed_done(r, detail::JsonTyped{&detail::json_typed_parse<T>, &out, view})) {
            co_return nullopt;
        }
        co_return out;
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> json::reader::read() const {
        return _read<T>({});
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> json::reader::async_read() const {
        return _co_read<T>(_held(), nullptr);
    }

    template<class T>
    SGCL_INLINE_HOT optional<T> json::reader::read(const mapper<T>& m) const {
        return _read<T>(detail::MapperAccess::call(m));
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT optional<V> json::reader::read(const mapper<T>& m) const {
        return _read<V>(detail::MapperAccess::call(m));
    }

    template<class T>
    SGCL_INLINE_HOT async::task<optional<T>> json::reader::async_read(mapper<T> m) const {
        return _co_read<T>(_held(), std::move(m));
    }

    // --- through a view or a mapper ---

    namespace detail {
        // The value of a text as a V, through the view of a call
        template<class V>
        expected<V, json::error> parse_viewed(string_view text, CallView view, const json::options& o) {
            if (relaxed_mode(o).any()) [[unlikely]] {
                std::string strict;
                JsonOffsetMap map;
                json::error failed;
                if (!json_relax(text, relaxed_mode(o), strict, map, failed)) {
                    return unexpected<json::error>(std::move(failed.locate(text)));
                }
                auto r = parse_typed<V>(strict.data(), strict.data() + strict.size(), 0, o, o.max_depth, true, view);
                if (!r) {
                    return unexpected<json::error>(json_relaxed_error(std::move(r.error()), map, text));
                }
                return r;
            }
            auto r = parse_typed<V>(text.data(), text.data() + text.size(), 0, o, o.max_depth, true, view);
            if (!r) {
                r.error().locate(text);
            }
            return r;
        }

        // A json's value as a V, through the view of a call
        template<class V>
        expected<V, json::error> as_viewed(const json& j, CallView view, const json::options& o) {
            static_assert(std::is_default_constructible_v<V>, "json::as: the type read needs a default constructor");
            JsonDomReader r(o.max_depth);
            r.options = &o;
            r.views.use(view);
            V value{};
            if (!r.value(std::addressof(value), value_ops<V>(), FieldOptions{}, j, 0)) {
                r.failure->set_path(r.path.text());
                return unexpected<json::error>(std::move(ErrorAccess::without_place(*r.failure)));
            }
            return value;
        }
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::parse(string_view text, const mapper<T>& m) {
        return detail::parse_viewed<T>(text, detail::MapperAccess::call(m), options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::parse(string_view text, const mapper<T>& m, const options& o) {
        return detail::parse_viewed<T>(text, detail::MapperAccess::call(m), o);
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, json::error> json::parse(string_view text, const mapper<T>& m) {
        return detail::parse_viewed<V>(text, detail::MapperAccess::call(m), options());
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, json::error> json::parse(string_view text, const mapper<T>& m, const options& o) {
        return detail::parse_viewed<V>(text, detail::MapperAccess::call(m), o);
    }

    template<class T>
    expected<T, json::error> json::parse(const io::reader& in, const mapper<T>& m) {
        optional<T> out;
        auto r = detail::JsonReaderAccess::parse_typed(in, options(), detail::JsonTyped{&detail::json_typed_parse<T>, &out, detail::MapperAccess::call(m)});
        if (!r) {
            return unexpected<error>(std::move(r.error()));
        }
        return std::move(*out);
    }

    template<class T>
    async::task<expected<T, json::error>> json::async_parse(io::reader in, mapper<T> m) noexcept {
        optional<T> out;   // in this frame, and so the mapper the view reads
        auto r = co_await detail::JsonReaderAccess::async_parse_typed(std::move(in), options(), detail::JsonTyped{&detail::json_typed_parse<T>, &out, detail::MapperAccess::call(m)});
        if (!r) {
            co_return unexpected<error>(std::move(r.error()));
        }
        co_return std::move(*out);
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<string, json::error> json::stringify(const V& value, const mapper_view<T>& view) {
        return stringify(value, view, compact);
    }

    template<class V, class T>
    expected<string, json::error> json::stringify(const V& value, const mapper_view<T>& view, const style& s) {
        detail::JsonOut out(s.indent, s.escape_html);
        detail::JsonLent lent(out);
        out.limit(string::max_size());
        string path;
        detail::write_typed(out, value, s, &path, detail::MapperAccess::call(view));
        if (out.too_long()) {
            throw length_error("sgcl::encoding::json: a text longer than a string can hold");
        }
        if (out.failed()) {
            error e(out.code(), 0, string(out.detail()));
            e.set_path(path);
            return unexpected<error>(std::move(detail::ErrorAccess::without_place(e)));
        }
        return string(out.text().view());
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<json, json::error> json::from(const V& value, const mapper_view<T>& view) {
        auto text = stringify(value, view, compact);
        if (!text) {
            return unexpected<error>(std::move(text.error()));
        }
        return parse(*text);
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::as(const mapper<T>& m) const {
        return detail::as_viewed<T>(*this, detail::MapperAccess::call(m), options());
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::as(const mapper<T>& m, const options& o) const {
        return detail::as_viewed<T>(*this, detail::MapperAccess::call(m), o);
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, json::error> json::as(const mapper<T>& m) const {
        return detail::as_viewed<V>(*this, detail::MapperAccess::call(m), options());
    }

    template<class V, class T>
    requires (!std::is_same_v<V, T>)
    SGCL_INLINE_HOT expected<V, json::error> json::as(const mapper<T>& m, const options& o) const {
        return detail::as_viewed<V>(*this, detail::MapperAccess::call(m), o);
    }
}

// The files of json: io's open and write_file under parse and stringify
#include <sgcl/encoding/detail/files.h>

namespace sgcl::inline v1::encoding {
    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::load(const string& path) {
        return detail::with_file(path, [](const io::reader& in) { return json::parse<T>(in); });
    }

    template<class T>
    async::task<expected<T, json::error>> json::async_load(string path) noexcept {
        co_return co_await async::spawn_blocking([path] { return json::load<T>(path); });
    }

    template<class T>
    SGCL_INLINE_HOT expected<T, json::error> json::load(const string& path, const mapper<T>& m) {
        return detail::with_file(path, [&m](const io::reader& in) { return json::parse(in, m); });
    }

    template<class T>
    async::task<expected<T, json::error>> json::async_load(string path, mapper<T> m) noexcept {
        co_return co_await async::spawn_blocking([path, m] { return json::load(path, m); });
    }

    template<class T>
    SGCL_INLINE_HOT expected<void, json::error> json::save(string_view path, const T& value) {
        auto text = stringify(value);
        if (!text) {
            return unexpected(text.error());
        }
        return detail::save_text(path, *text);
    }

    namespace detail {
        // The save on the pool, of a value owned already (task_value.h)
        template<class T>
        async::task<expected<void, json::error>> json_save_task(string path, T value) noexcept(std::is_nothrow_move_constructible_v<T>) {
            co_return co_await async::spawn_blocking([path = std::move(path), value = std::move(value)] { return json::save(path, value); });
        }

        template<class V, class T>
        async::task<expected<void, json::error>> json_save_task(string path, V value, mapper_view<T> view) noexcept(std::is_nothrow_move_constructible_v<V>) {
            co_return co_await async::spawn_blocking([path = std::move(path), value = std::move(value), view = std::move(view)] { return json::save(path, value, view); });
        }
    }

    // The value made owned before the task starts (DESIGN 677)
    template<class T>
    async::task<expected<void, json::error>> json::async_save(string path, T value) noexcept(detail::nothrow_task_value<T>()) {
        return detail::json_save_task(std::move(path), detail::task_value(value));
    }

    template<size_t N>
    async::task<expected<void, json::error>> json::async_save(string path, const char (&value)[N]) noexcept {
        return detail::json_save_task(std::move(path), string(value));
    }

    template<class V, class T>
    SGCL_INLINE_HOT expected<void, json::error> json::save(string_view path, const V& value, const mapper_view<T>& view) {
        auto text = stringify(value, view);
        if (!text) {
            return unexpected(text.error());
        }
        return detail::save_text(path, *text);
    }

    template<class V, class T>
    async::task<expected<void, json::error>> json::async_save(string path, V value, mapper_view<T> view) noexcept(detail::nothrow_task_value<V>()) {
        return detail::json_save_task(std::move(path), detail::task_value(value), std::move(view));
    }
}

// JSONPath: json::query and json_path
#include <sgcl/encoding/json_path.h>   // IWYU pragma: export (JSONPath, json::query: one API)

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::json) == 24);
    static_assert(alignof(sgcl::encoding::json) == 8);
    static_assert(sizeof(sgcl::encoding::json::builder) == 56);
    static_assert(alignof(sgcl::encoding::json::builder) == 8);
    static_assert(sizeof(sgcl::encoding::json::reader) == 8);
    static_assert(alignof(sgcl::encoding::json::reader) == 8);
    static_assert(sizeof(sgcl::encoding::json::token) == 32);
    static_assert(alignof(sgcl::encoding::json::token) == 8);
    static_assert(sizeof(sgcl::encoding::json::writer) == 8);
    static_assert(alignof(sgcl::encoding::json::writer) == 8);
}
#endif
// ABI layout end
