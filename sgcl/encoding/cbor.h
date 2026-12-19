//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/family.h>
#include <sgcl/core/mapper.h>
#include <sgcl/encoding/detail/item_stream.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/encoding/detail/utf8_check.h>   // IWYU pragma: keep (header_budget: no other header of sgcl/ includes it, nothing here uses it)
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/family.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/mixin/document_ops.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/maker.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>

#include <algorithm>
#include <bit>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;
        struct CborAccess;

        // The hashes of the containers one parse (or one comparison) has
        // taken, by their buffers: a container key inside a container key
        // inside ... hashed once, not again at each level that holds it
        using CborHashMemo = std::unordered_map<const void*, uint64_t>;
        class CborParser;
        class CborWriter;
    }

    // One CBOR value (RFC 8949), immutable, as json is one JSON value: a
    // pointer, a word and a kind, 24 bytes, shared by copying. Made by its
    // constructors and the static functions that name what C++ has no
    // literal for, read by parse, written by to_bytes (the preferred
    // serialization, or the deterministic one) and to_string (the
    // diagnostic notation). The same value is MessagePack's (msgpack.h),
    // whose extension types are a kind of their own.
    class cbor
    : public mixin::document_ops<cbor> {
    public:
        using families = sgcl::families<encoding::family::document>;
        using error = encoding::error;

        // The kind of a value: CBOR's data model, and MessagePack's extension
        enum class kind : uint8_t {
            null = 0,
            undefined,
            boolean,
            integer,      // -2^64 to 2^64 - 1, as major types 0 and 1 hold them
            floating,
            bytes,
            text,
            array,
            map,
            tag,          // a number and the value it tags
            simple,       // a simple value other than false, true, null, undefined
            extension     // MessagePack's: a type of -128 to 127 and bytes
        };

        // A member of a map: a key of any kind and its value
        struct member;

        // What a parse accepts. A key given twice in one map, invalid
        // UTF-8 in a text string are errors unless allowed
        struct options {
            uint32_t max_depth = 512;               // arrays, maps and tags inside one another
            bool allow_duplicate_keys = false;      // then the last one wins
            bool allow_invalid_utf8 = false;        // then the bytes as they are
            size_t max_size = size_t(64) << 20;     // the longest item read from a stream
        };

        // How a value is written: the preferred serialization (§4.1), or
        // with the keys of every map sorted by their encodings, the
        // deterministic one (§4.2.1)
        struct style {
            bool sort_keys = false;
        };

        static const style preferred;
        static const style deterministic;

        // --- making one ---

        // null
        SGCL_API cbor() noexcept = default;

        SGCL_INLINE_HOT cbor(std::nullptr_t) noexcept {
        }

        template<class B>
        requires std::same_as<B, bool>
        SGCL_INLINE_HOT cbor(B b) noexcept
        : _bits(b), _kind(kind::boolean) {
        }

        // An integer of any integral type but bool and the characters
        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>) && (!std::same_as<I, char>) && (!std::same_as<I, wchar_t>)
              && (!std::same_as<I, char8_t>) && (!std::same_as<I, char16_t>) && (!std::same_as<I, char32_t>)
        SGCL_INLINE_HOT cbor(I v) noexcept
        : _kind(kind::integer) {
            if constexpr (std::is_signed_v<I>) {
                if (v < 0) {
                    _bits = ~uint64_t(int64_t(v));   // -1 - v
                    _aux = 1;
                    return;
                }
            }
            _bits = uint64_t(v);
        }

        SGCL_INLINE_HOT cbor(double d) noexcept
        : _bits(std::bit_cast<uint64_t>(d)), _kind(kind::floating) {
        }

        SGCL_INLINE_HOT cbor(float f) noexcept
        : cbor(double(f)) {
        }

        // A text string: its characters shared, not copied
        SGCL_INLINE_HOT cbor(const string& s) noexcept
        : _ptr(s.as_slice().owner()), _kind(kind::text) {
        }

        SGCL_INLINE_HOT cbor(const char* s) noexcept
        : cbor(string(s)) {
        }

        // An integer of any size: within -2^64 to 2^64 - 1 an integer, past
        // them a bignum, tag 2 or 3 over its bytes (§3.4.3)
        SGCL_API cbor(const math::big_integer& v) noexcept;

        SGCL_API static cbor undefined() noexcept;

        // A simple value, 0 to 19 or 32 to 255; invalid_argument for 20 to
        // 31 (false, true, null, undefined have their own; 24 to 31 are no
        // simple values)
        SGCL_API static cbor simple(uint8_t value);

        // A byte string of a copy of the bytes
        SGCL_API static cbor bytes(span<const byte> b) noexcept;

        SGCL_API static cbor array(std::initializer_list<cbor> elements) noexcept;
        SGCL_API static cbor array(const vector<cbor>& elements) noexcept;
        SGCL_API static cbor map(std::initializer_list<member> members) noexcept;
        SGCL_API static cbor map(const vector<member>& members) noexcept;

        // A tag of the number over the content
        SGCL_API static cbor tagged(uint64_t number, const cbor& content) noexcept;

        // Tag 0, the instant as RFC 3339 text in UTC; tag 1, the seconds
        // since 1970 (an integer, a float when there is a part of a second)
        static cbor date_time(const time::datetime& t) noexcept;
        SGCL_API static cbor epoch_time(const time::datetime& t) noexcept;

        // Tag 4, a decimal fraction: mantissa · 10^exponent
        static cbor decimal(const math::big_integer& mantissa, int64_t exponent) noexcept;

        // MessagePack's extension of the type over a copy of the data
        SGCL_API static cbor extension(int8_t type, span<const byte> data) noexcept;

        // --- JSON (RFC 8949 §6) ---

        // The JSON value as CBOR: null, a boolean, an integer where the
        // number is one, else a float, a text, an array, a map of text keys
        SGCL_API static cbor from_json(const json& j) noexcept;

        // CBOR as JSON (§6.1): an integer or a float a number (NaN and the
        // infinities null), a byte string base64url without padding (base64
        // under tag 22, hexadecimal under tag 23), a bignum the number of its
        // digits, another tag its content, undefined and a simple value
        // null; a key that is not text its diagnostic notation
        SGCL_API json to_json() const noexcept;

        // --- reading and writing ---

        // One value of the bytes, and nothing after it
        SGCL_API static expected<cbor, error> parse(span<const byte> bytes) noexcept;
        SGCL_API static expected<cbor, error> parse(span<const byte> bytes, const options& o) noexcept;

        // A program's value as CBOR, its object graph whole
        // (detail/cbor_graph.h): a type with describe() a map of its fields
        // by their numbers or names, an object a tracked_ptr reaches more
        // than once written once (tag 28) and referred to after (tag 29), so
        // that shared objects come back one object and cycles cycles;
        // unsupported_value for pointers nested past 1000. The program's
        // code that takes away the element being written (a vector's
        // element erased, an optional emptied, a hash container or one not
        // on the library's closed list moved under its iteration, a map of
        // keys with a text of their own moved while an entry is open) throws
        // std::logic_error (DESIGN 1514). Not caught (encode.md, until
        // core's change of DESIGN 1510): a getter that erases the list's,
        // set's or map's element it is given, and a getter of a value that
        // cannot be copied returning a reference into its object while the
        // program's code below moves the object, each read a destroyed
        // element; and a std::vector or std::deque over a program
        // allocator whose pointer type throws, which ends the program
        // inside std's and core's noexcept element access
        template<class T>
        static expected<vector<byte>, error> encode(const T& value);

        // And back: a key the type has no field of skipped, a field not
        // there left as it was (required(): missing_field), the nesting
        // bounded by max_depth, every length weighed against the bytes left.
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
        static expected<T, error> decode(span<const byte> data);
        template<class T>
        static expected<T, error> decode(span<const byte> data, const options& o);

        // The same through a view or a mapper of T: every T the value holds
        // by its entries (a value a T, or one holding Ts), a map of the
        // readable ones, a pair's, a tuple's, an array's or a container's as
        // a record's, a scalar's as its first readable representation
        // alone; with no readable entry, as its kind writes it. A
        // mapper reads a map as the entries, any other item as T's kind: a
        // map written under a view with no readable entry is not read back
        // through it (its keys are no entries)
        template<class V, class T>
        static expected<vector<byte>, error> encode(const V& value, const mapper_view<T>& view);
        template<class T>
        static expected<T, error> decode(span<const byte> data, const mapper<T>& m);
        template<class T>
        static expected<T, error> decode(span<const byte> data, const mapper<T>& m, const options& o);
        template<class V, class T>
        requires (!std::is_same_v<V, T>)
        static expected<V, error> decode(span<const byte> data, const mapper<T>& m);

        // One item of a stream, and no byte past it (a CBOR sequence, RFC
        // 8742, is read an item at a time): its heads a byte at a time, so a
        // buffered_reader under a socket; an item past max_size is
        // errc::limit_exceeded before it is held. In a task
        // `co_await cbor::async_parse(in)`
        SGCL_API static expected<cbor, error> parse(const io::reader& in);
        SGCL_API static expected<cbor, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<cbor, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<cbor, error>> async_parse(io::reader in, options o) noexcept;

        // The encoding: definite lengths, the shortest argument, a float in
        // the shortest of half, single and double that holds it; with
        // deterministic, every map's keys sorted by their encodings.
        // invalid_argument for an extension, which CBOR has not
        SGCL_API vector<byte> to_bytes() const;
        SGCL_API vector<byte> to_bytes(const style& s) const;

        // The diagnostic notation (§8): 1, -1.5, h'0102', "text", [1, 2],
        // {1: "a"}, 1(1700000000), true, null, undefined, simple(16)
        SGCL_API string to_string() const;

        // --- what it is ---

        SGCL_INLINE_HOT kind type() const noexcept {
            return _kind;
        }

        // The kind as every tree format names it (encoding::value_kind):
        // undefined is null, an integer and a float a number, a text string
        // a string, a byte string bytes; a tag, a simple value and an
        // extension other
        SGCL_INLINE_HOT encoding::value_kind value_kind() const noexcept {
            switch (_kind) {
                case kind::null:
                case kind::undefined: return encoding::value_kind::null;
                case kind::boolean: return encoding::value_kind::boolean;
                case kind::integer:
                case kind::floating: return encoding::value_kind::number;
                case kind::bytes: return encoding::value_kind::bytes;
                case kind::text: return encoding::value_kind::string;
                case kind::array: return encoding::value_kind::array;
                case kind::map: return encoding::value_kind::map;
                default: return encoding::value_kind::other;
            }
        }

        SGCL_INLINE_HOT bool is_null() const noexcept {
            return _kind == kind::null;
        }

        // An integer or a float
        SGCL_INLINE_HOT bool is_number() const noexcept {
            return _kind == kind::integer || _kind == kind::floating;
        }

        SGCL_INLINE_HOT bool is_integer() const noexcept {
            return _kind == kind::integer;
        }

        SGCL_INLINE_HOT bool is_text() const noexcept {
            return _kind == kind::text;
        }

        // A byte string or an extension: as_bytes() gives its bytes
        SGCL_INLINE_HOT bool is_bytes() const noexcept {
            return _kind == kind::bytes || _kind == kind::extension;
        }

        SGCL_INLINE_HOT bool is_array() const noexcept {
            return _kind == kind::array;
        }

        SGCL_INLINE_HOT bool is_map() const noexcept {
            return _kind == kind::map;
        }

        SGCL_INLINE_HOT bool is_tag() const noexcept {
            return _kind == kind::tag;
        }

        // The value (DESIGN 713, 857): mixin::document_ops's is_bool …
        // is_string, the conversions as_bool() … as_double() (an optional)
        // and as_bool(fallback) … as_double(fallback), empty()

        // The text of the value whatever its kind (DESIGN 720): a text
        // string's characters (its object shared), a number's shortest exact
        // form (NaN, Infinity, -Infinity), "true" or "false", "" for null
        // and undefined, the diagnostic notation of the rest (to_string():
        // h'0102', 1(1700000000), [1, 2]). length_error past a string's size
        SGCL_INLINE_HOT string as_string() const {
            if (_kind == kind::text) {
                return _string();
            }
            return _text_of_value();
        }

        // An integer, or a bignum (tags 2 and 3 over bytes)
        SGCL_API optional<math::big_integer> as_big_integer() const noexcept;

        // A byte string's bytes or an extension's data (is_bytes()), the
        // fallback for any other value (DESIGN 713)
        SGCL_API slice<const byte> as_bytes(const slice<const byte>& fallback = {}) const noexcept;

        // Tag 0 (RFC 3339 text) or tag 1 (seconds since 1970, an integer or
        // a float), or MessagePack's timestamp (extension -1): the instant,
        // in UTC or the zone of the text's offset
        SGCL_API optional<time::datetime> as_time() const noexcept;

        // Tag 4: the mantissa and the exponent of ten
        SGCL_API optional<pair<math::big_integer, int64_t>> as_decimal() const noexcept;

        SGCL_API optional<uint8_t> as_simple() const noexcept;

        // A tag's number; an extension's type as its unsigned byte; 0 else
        SGCL_INLINE_HOT uint64_t tag() const noexcept {
            return _kind == kind::tag ? _bits : _kind == kind::extension ? uint64_t(uint8_t(_bits)) : 0;
        }

        // A tag's content; null else
        SGCL_API cbor content() const noexcept;

        // --- inside it ---

        // The elements of an array, the members of a map; 0 else
        SGCL_INLINE_HOT size_t size() const noexcept {
            return _kind == kind::array || _kind == kind::map ? size_t(_bits) : 0;
        }

        // An array's element at the index, or a map's value of the integer
        // key; null when there is none
        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>)
        cbor operator[](I index_or_key) const noexcept {
            if (_kind == kind::array) {
                if constexpr (std::is_signed_v<I>) {
                    if (index_or_key < 0) {
                        return cbor();
                    }
                }
                return uint64_t(index_or_key) < _bits ? _elements()[size_t(index_or_key)] : cbor();
            }
            return _at(cbor(index_or_key));
        }

        // A map's value of the text key of these characters (the node
        // cbor(key) would be); null when there is none
        SGCL_API cbor operator[](string_view key) const noexcept;

        // A map's value of the key of any kind: a cbor, or what makes one
        // (a boolean, a float, a big_integer, nullptr the null key); null
        // when there is none. A text takes the view's form (a string
        // converts to both, and a key node is never made of it), an integer
        // the form above; nullptr, which a view takes too (C++20), is the
        // null's key here, never a text
        template<class K>
        requires std::is_convertible_v<const K&, cbor>
              && (!std::is_convertible_v<const K&, string_view> || std::same_as<K, std::nullptr_t>)
              && (std::same_as<K, bool> || !std::integral<K>)
        cbor operator[](const K& key) const noexcept {
            return _at(cbor(key));
        }

        bool contains(const cbor& key) const noexcept;

        SGCL_INLINE_HOT slice<const cbor> elements() const noexcept {
            if (_kind != kind::array || _bits == 0) {
                return slice<const cbor>();
            }
            return slice<const cbor>(_ptr, _elements(), size_t(_bits));
        }

        SGCL_API slice<const member> members() const noexcept;

        // A new map with the key set to the value (in its place, or added
        // at the end); on an array, the element at an integer index (one
        // past the end appends). The value itself is unchanged
        SGCL_API cbor set(const cbor& key, const cbor& value) const noexcept;

        // A new map without the key; on an array, without the element at an
        // integer index
        SGCL_API cbor erase(const cbor& key) const noexcept;

        // A new array with the value at its end; an array of the value
        // alone made of a null
        SGCL_API cbor push_back(const cbor& value) const noexcept;

        // Deep equality: values of different kinds are never equal (1 is not
        // 1.0); floats by their bits, every NaN one value; maps as sets of
        // members, in any order
        friend bool operator==(const cbor& a, const cbor& b) noexcept {
            return a._equals(b);
        }

        // A text string of these characters, in either order (a node is
        // text; == keeps the node's meaning: 8080 is no "8080")
        SGCL_INLINE_HOT friend bool operator==(const cbor& a, const string& b) noexcept {
            return a._kind == kind::text && a._string() == b;
        }

        // The same of a literal or a pointer to characters, as cbor(b) reads it
        friend bool operator==(const cbor& a, const char* b) noexcept {
            return a == cbor(b);
        }

        // The same of a slice of characters, in either order: one of its
        // own, so that the text provider's comparison of a slice with a
        // text (by the node's text: 8080 would equal "8080") never stands
        // for a node (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const cbor& a, const string_slice& b) noexcept {
            return a._kind == kind::text && a._string().as_string_view() == b.as_string_view();
        }

        // The same of a slice of mutable characters (a vector<char>'s or a
        // managed array's as_slice()): text too, through the same provider,
        // so one of its own as well (DESIGN 785)
        SGCL_INLINE_HOT friend bool operator==(const cbor& a, const slice<char>& b) noexcept {
            return a._kind == kind::text && a._string().as_string_view() == b.as_string_view();
        }

        // No order of a node against text: a node is text by its
        // as_string(), and the text provider's <=> would order it by that
        // text, while == above keeps the node's meaning; s < j does not
        // compile, in either order (DESIGN 785)
        friend std::strong_ordering operator<=>(const cbor&, const string&) = delete;
        friend std::strong_ordering operator<=>(const cbor&, const string_slice&) = delete;
        friend std::strong_ordering operator<=>(const cbor&, const slice<char>&) = delete;
        friend std::strong_ordering operator<=>(const cbor&, const char*) = delete;

        size_t hash() const noexcept;

    private:
        friend struct detail::CborAccess;
        friend class detail::CborParser;
        friend class detail::CborWriter;
        friend struct detail::DocumentAccess;

        SGCL_API string _text_of_value() const;

        // The value of a boolean or a number node for mixin::document_ops,
        // read from the word: a negative integer past int64 (-2^64 to
        // -2^63 - 1) is an integer past 64 bits, -1 - _bits as its nearest
        // double (one rounding: -2^64 exactly, else of _bits + 1)
        SGCL_INLINE_HOT detail::DocumentNumber _number() const noexcept {
            switch (_kind) {
                case kind::boolean:
                    return detail::DocumentNumber::of_bool(_bits != 0);
                case kind::integer:
                    if (_aux == 0) {
                        return detail::DocumentNumber::of_uint(_bits);
                    }
                    if (_bits <= uint64_t(INT64_MAX)) {
                        return detail::DocumentNumber::of_int(-1 - int64_t(_bits));
                    }
                    return detail::DocumentNumber::of_wide_integer(_bits == UINT64_MAX ? -0x1p64 : -double(_bits + 1));
                case kind::floating:
                    return detail::DocumentNumber::of_double(std::bit_cast<double>(_bits));
                default:
                    return {};
            }
        }

        SGCL_INLINE_HOT string _string() const noexcept {
            return sgcl::detail::StringAccess::over<string>(_ptr);
        }

        SGCL_INLINE_HOT const cbor* _elements() const noexcept {
            return static_cast<const cbor*>(_ptr.get());
        }

        const member* _members() const noexcept;
        SGCL_API size_t _find(const cbor& key) const noexcept;
        SGCL_API cbor _at(const cbor& key) const noexcept;
        SGCL_API bool _equals(const cbor& o) const noexcept;
        SGCL_API bool _equals(const cbor& o, detail::CborHashMemo& memo) const noexcept;
        // Two values of one kind that hold no other: equal
        SGCL_API static bool _leaf_equals(const cbor& a, const cbor& b) noexcept;

        tracked_ptr<const void> _ptr;   // a string's object, an array's or a map's buffer, a tag's content
        uint64_t _bits = 0;             // the value, the argument, the count, the tag's number
        kind _kind = kind::null;
        uint8_t _aux = 0;               // an integer's major type, 0 or 1
    };

    static_assert(sizeof(cbor) == 24, "a cbor is a pointer, a word and a kind");

    struct cbor::member {
        cbor key;
        cbor value;
    };

    inline const cbor::style cbor::preferred{};
    inline const cbor::style cbor::deterministic{true};

    namespace detail {
        struct CborAccess {
            // A managed buffer of n T's constructed from [first, first + n)
            template<class T>
            static tracked_ptr<const void> buffer(const T* first, size_t n) noexcept {
                tracked_ptr<const void> owner;
                T* p = json_buffer<T>(n, owner);
                for (size_t i = 0; i < n; ++i) {
                    Maker<T>::construct(p + i, first[i]);
                }
                return owner;
            }

            template<class T>
            static tracked_ptr<const void> buffer_moved(T* first, size_t n) noexcept {
                tracked_ptr<const void> owner;
                T* p = json_buffer<T>(n, owner);
                for (size_t i = 0; i < n; ++i) {
                    Maker<T>::construct(p + i, std::move(first[i]));
                }
                return owner;
            }

            SGCL_API static cbor array_of(tracked_ptr<const void> owner, size_t n) noexcept;

            SGCL_API static cbor map_of(tracked_ptr<const void> owner, size_t n) noexcept;

            SGCL_API static cbor integer(uint64_t argument, bool negative) noexcept;

            SGCL_API static cbor of_string(cbor::kind k, const string& s) noexcept;

            SGCL_API static cbor simple(uint64_t v) noexcept;

            SGCL_API static cbor extension_of(int8_t type, const string& data) noexcept;

            // The hash of a value (cbor::hash): a scalar's kind and word
            // through the per-process keyed hash, so that which keys share a
            // slot is not known outside the process; an array's elements
            // folded in order, a map's members each a key's hash and its
            // value's mixed (KeyedHash::combine) and summed in any order, a
            // tag's number and content. No recursion: an explicit stack,
            // each container's hash put in memo when one is given and taken
            // from it when it is there
            SGCL_API static uint64_t hash_of(const cbor& top, CborHashMemo* memo) noexcept;

            // The map of the pairs of values[first...], every key once (an
            // error at start for a key given twice, unless the options let
            // the last one win in the place of the first)
            SGCL_API static expected<cbor, error> map_from(vector<cbor>& values, size_t first, size_t pairs, const cbor::options& o, size_t start,
                                                  CborHashMemo* memo = nullptr) noexcept;

            SGCL_INLINE_HOT static uint64_t bits(const cbor& c) noexcept {
                return c._bits;
            }

            SGCL_INLINE_HOT static bool negative(const cbor& c) noexcept {
                return c._aux != 0;
            }

            SGCL_INLINE_HOT static string text(const cbor& c) noexcept {
                return c._string();
            }

            SGCL_INLINE_HOT static const cbor* elements(const cbor& c) noexcept {
                return c._elements();
            }

            SGCL_INLINE_HOT static const cbor::member* members(const cbor& c) noexcept {
                return c._members();
            }
        };

        // A double as half precision when it is one exactly: the 16 bits,
        // or false
        SGCL_API bool cbor_half(double d, uint16_t& out) noexcept;

        // Half precision as a double (RFC 8949 appendix D)
        SGCL_API double cbor_from_half(uint16_t h) noexcept;

        // The writer of the encoding: an explicit stack, no recursion
        class CborWriter {
        public:
            std::string out;

            SGCL_API void head(uint8_t major, uint64_t arg) noexcept;

            SGCL_API void put(uint64_t v, int n) noexcept;

            SGCL_API void floating(double d) noexcept;

            // One value, its elements after it
            SGCL_API void write(const cbor& top, bool sort_keys);
        };
    }

    // --- making ---

    inline cbor cbor::date_time(const time::datetime& t) noexcept {
        return tagged(0, cbor(t.utc().format(time::rfc3339_nano)));
    }

    inline cbor cbor::decimal(const math::big_integer& mantissa, int64_t exponent) noexcept {
        return tagged(4, array({cbor(exponent), cbor(mantissa)}));
    }

    inline const cbor::member* cbor::_members() const noexcept {
        return static_cast<const member*>(_ptr.get());
    }



    inline bool cbor::contains(const cbor& key) const noexcept {
        return _find(key) != size_t(-1);
    }

    // --- values ---

    // --- equality and hash: an explicit stack, no recursion ---

    // The members of a map of many against b's: for each, the first of
    // b's members with an equal key (as _find takes it), its values put on
    // the comparison's stack; false when a key is not in b

    inline size_t cbor::hash() const noexcept {
        return size_t(detail::CborAccess::hash_of(*this, nullptr));
    }

    namespace detail {

    }

    // --- writing ---

    namespace detail {

    }

    // --- reading ---

    namespace detail {
        class CborParser {
        public:
            CborParser(const uint8_t* p, size_t n, const cbor::options& o) noexcept
            : _p(p), _n(n), _o(o) {
            }

            SGCL_API expected<cbor, error> run() noexcept;

        private:
            const uint8_t* _p;
            size_t _n;
            size_t _at = 0;
            const cbor::options& _o;
            error _e;

            template<class S>
            static void _count(S& stack) noexcept {
                if (!stack.empty() && !stack.back().indefinite) {
                    --stack.back().left;
                }
            }

            SGCL_API bool _argument(uint8_t info, uint64_t& arg, size_t start) noexcept;

            unexpected<error> _fail(errc code, size_t at, const char* text) noexcept {
                return unexpected<error>(error(code, at, string(text)));
            }

            // The container of values[first...]
            SGCL_API expected<cbor, error> _close(uint8_t major, uint64_t tag, vector<cbor>& values, size_t first, size_t start) noexcept;

            CborHashMemo _memo;   // the hashes of the container keys read
        };
    }

    // --- JSON ---

    // --- the diagnostic notation ---

    namespace detail {
        SGCL_API void cbor_number(std::string& s, double d) noexcept;

        SGCL_API void cbor_text(std::string& s, std::string_view v) noexcept;
    }

}

template<>
struct std::hash<sgcl::encoding::cbor> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::encoding::cbor& c) const noexcept {
        return c.hash();
    }
};

// cbor::encode and cbor::decode: a program's object graph
#include <sgcl/encoding/detail/cbor_graph.h>   // IWYU pragma: export (cbor::encode and cbor::decode of a program's object graph: one API)

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::cbor) == 24);
    static_assert(alignof(sgcl::encoding::cbor) == 8);
}
#endif
// ABI layout end
