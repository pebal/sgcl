//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/detail/asn1_core.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/mixin/text.h>   // detail::array_text
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/format.h>

#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        struct Asn1Access;
        class Asn1Walk;

        // A tiny unsigned number in decimal digits, the arcs of an OBJECT
        // IDENTIFIER of any size (2.25.<a 128-bit UUID>) turned between
        // decimal text and base 128 at compile time as at run time: at
        // most 63 bytes of base 128, 441 bits, 133 digits
        struct Asn1Decimal {
            static constexpr size_t Max = 136;
            uint8_t digits[Max] = {};   // least significant first
            size_t size = 0;            // 0 is zero

            constexpr void times_add(uint32_t m, uint32_t a) noexcept {
                uint32_t carry = a;
                for (size_t i = 0; i < size; ++i) {
                    uint32_t v = digits[i] * m + carry;
                    digits[i] = uint8_t(v % 10);
                    carry = v / 10;
                }
                while (carry && size < Max) {
                    digits[size++] = uint8_t(carry % 10);
                    carry /= 10;
                }
            }

            // Divided by d, the remainder returned
            constexpr uint32_t divide(uint32_t d) noexcept {
                uint32_t r = 0;
                for (size_t i = size; i-- > 0;) {
                    uint32_t v = r * 10 + digits[i];
                    digits[i] = uint8_t(v / d);
                    r = v % d;
                }
                while (size && digits[size - 1] == 0) {
                    --size;
                }
                return r;
            }

            constexpr bool is_zero() const noexcept {
                return size == 0;
            }

            // Less 80 or 40 (the first subidentifier's arcs); false when
            // the number is smaller
            constexpr bool subtract_small(uint32_t s) noexcept {
                uint32_t v = 0;
                for (size_t i = std::min(size, size_t(4)); i-- > 0;) {
                    v = v * 10 + digits[i];
                }
                if (size <= 4 && v < s) {
                    return false;
                }
                int borrow = 0;
                uint32_t t = s;
                for (size_t i = 0; i < size; ++i) {
                    int d = int(digits[i]) - int(t % 10) - borrow;
                    t /= 10;
                    borrow = d < 0;
                    digits[i] = uint8_t(d + (borrow ? 10 : 0));
                }
                while (size && digits[size - 1] == 0) {
                    --size;
                }
                return true;
            }
        };

        // The base-128 bytes of an arc given in decimal, appended at out
        // (room bytes left): false past the room
        constexpr bool asn1_arc_bytes(Asn1Decimal d, uint8_t* out, size_t room, size_t& written) noexcept {
            uint8_t rev[64] = {};
            size_t n = 0;
            do {
                if (n == 64) {
                    return false;
                }
                rev[n++] = uint8_t(d.divide(128));
            } while (!d.is_zero());
            if (n > room) {
                return false;
            }
            for (size_t i = 0; i < n; ++i) {
                out[i] = uint8_t(rev[n - 1 - i] | (i + 1 < n ? 0x80 : 0));
            }
            written = n;
            return true;
        }

        // The DER content of a dotted OBJECT IDENTIFIER into out (room
        // bytes): false for what is not one (fewer than two arcs, a first
        // arc past 2, a second past 39 under 0 and 1, a leading zero, a
        // character but digits and dots) or past the room (limit true)
        constexpr bool asn1_oid_from_text(std::string_view text, uint8_t* out, size_t room, size_t& size, bool& limit, size_t& at) noexcept {
            limit = false;
            at = 0;
            size_t written = 0;
            size_t arcs = 0;
            uint32_t first = 0;
            while (true) {
                size_t start = at;
                Asn1Decimal d;
                while (at < text.size() && text[at] >= '0' && text[at] <= '9') {
                    if (d.size >= Asn1Decimal::Max - 1) {
                        limit = true;
                        return false;
                    }
                    d.times_add(10, uint32_t(text[at] - '0'));
                    ++at;
                }
                if (at == start || (at - start > 1 && text[start] == '0')) {
                    at = start;
                    return false;
                }
                if (arcs == 0) {
                    if (at - start != 1 || text[start] > '2') {
                        at = start;
                        return false;
                    }
                    first = uint32_t(text[start] - '0');
                } else {
                    if (arcs == 1) {
                        if (first < 2 && (at - start > 2 || (d.size == 2 && d.digits[1] * 10 + d.digits[0] > 39))) {
                            at = start;
                            return false;
                        }
                        d.times_add(1, first * 40);
                    }
                    size_t w = 0;
                    if (!asn1_arc_bytes(d, out + written, room - written, w)) {
                        limit = true;
                        return false;
                    }
                    written += w;
                }
                ++arcs;
                if (at == text.size()) {
                    break;
                }
                if (text[at] != '.') {
                    return false;
                }
                ++at;
            }
            if (arcs < 2) {
                at = text.size();
                return false;
            }
            size = written;
            return true;
        }

        // The decimal digits of a base-128 arc of n bytes appended to s
        SGCL_API void asn1_arc_text(const uint8_t* p, size_t n, uint32_t subtract, std::string& s) noexcept;
    }

    // One element of ASN.1's BER or DER (X.690): a tag and its content,
    // immutable — a view of 32 bytes into the bytes it was read from or
    // made into, so a value that lives where a tracked_ptr may. The same
    // type is read and written, as json is: parse gives an element whose
    // elements are walked by [] or an iterator and whose value is taken by
    // the as_* functions; sequence, integer and the rest make one, and
    // bytes() is its encoding, which is DER.
    class asn1 {
    public:
        using error = encoding::error;

        // The class of a tag (X.680 §8.1): the top two bits of its first byte
        enum class tag_class : uint8_t {
            universal,
            application,
            context_specific,
            private_use
        };

        // The universal types by their tag numbers (X.680 §8.6)
        enum class type : uint32_t {
            boolean = 1,
            integer = 2,
            bit_string = 3,
            octet_string = 4,
            null = 5,
            object_identifier = 6,
            object_descriptor = 7,
            external = 8,
            real = 9,
            enumerated = 10,
            embedded_pdv = 11,
            utf8_string = 12,
            relative_oid = 13,
            sequence = 16,
            set = 17,
            numeric_string = 18,
            printable_string = 19,
            t61_string = 20,
            videotex_string = 21,
            ia5_string = 22,
            utc_time = 23,
            generalized_time = 24,
            graphic_string = 25,
            visible_string = 26,
            general_string = 27,
            universal_string = 28,
            character_string = 29,
            bmp_string = 30
        };

        class oid;
        struct bits;
        class iterator;

        // What a parse accepts. DER by default; ber takes the indefinite
        // length, the constructed strings, the lengths in a longer form than
        // they need, and BER's forms of the values (a BOOLEAN of any byte,
        // a BIT STRING's unused bits set, the times without their seconds,
        // with an offset or a comma)
        struct options {
            bool ber = false;
            uint32_t max_depth = 512;               // elements inside one another
            size_t max_size = size_t(64) << 20;     // the longest element read from a stream
        };

        static const options der;                   // the defaults
        static const options ber;                   // ber set

        // --- making one ---

        // No element: false, what [] gives past the end; a sequence or a
        // set leaves it out, so an absent OPTIONAL component is asn1()
        asn1() noexcept = default;

        SGCL_API static asn1 boolean(bool value) noexcept;

        // An INTEGER of any integral type but bool, in its shortest form
        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>)
        static asn1 integer(I value) noexcept {
            return _integer(uint32_t(type::integer), (__int128)value);
        }

        SGCL_API static asn1 integer(const math::big_integer& value) noexcept;

        template<class I>
        requires std::integral<I> && (!std::same_as<I, bool>)
        static asn1 enumerated(I value) noexcept {
            return _integer(uint32_t(type::enumerated), (__int128)value);
        }

        // A BIT STRING of every bit of the bytes, or of the first `length`
        // bits (invalid_argument past them); the bits past the length are
        // written zero, as DER requires
        SGCL_API static asn1 bit_string(span<const byte> bytes) noexcept;
        SGCL_API static asn1 bit_string(span<const byte> bytes, size_t length);

        SGCL_API static asn1 octet_string(span<const byte> bytes) noexcept;
        static asn1 null() noexcept;

        // invalid_argument for an oid() of no arcs
        SGCL_API static asn1 object_identifier(const oid& id);

        // The strings, each holding its character set: invalid_argument for
        // a text outside it — invalid UTF-8; for PrintableString anything
        // but A-Z a-z 0-9, space and '()+,-./:=?; ASCII for IA5String;
        // digits and space for NumericString; printable ASCII for
        // VisibleString; a code point past U+FFFF for BMPString (UCS-2)
        SGCL_API static asn1 utf8_string(string_view text);
        static asn1 printable_string(string_view text);
        static asn1 ia5_string(string_view text);
        static asn1 numeric_string(string_view text);
        static asn1 visible_string(string_view text);
        SGCL_API static asn1 bmp_string(string_view text);

        // The instant in UTC: YYMMDDHHMMSSZ, the years 1950 to 2049 only
        // (invalid_argument outside them), the part of a second dropped;
        // YYYYMMDDHHMMSS[.f]Z with the fraction's trailing zeros dropped
        SGCL_API static asn1 utc_time(const time::datetime& t);
        SGCL_API static asn1 generalized_time(const time::datetime& t) noexcept;

        // A SEQUENCE of the elements in their order. A SET of them in DER's
        // order: a SET's components (their tags all different) by their
        // tags, the universal class first, then application, context-
        // specific and private, each by its number (X.690 §10.3, X.680
        // §8.6); elements with a tag twice, which no SET has, by their
        // encodings as a SET OF. A SET OF in DER's order: by the elements'
        // encodings (X.690 §11.6), whatever their tags (a SET OF a CHOICE).
        // An asn1() among them is left out
        static asn1 sequence(std::initializer_list<asn1> elements) noexcept;
        SGCL_API static asn1 sequence(const vector<asn1>& elements) noexcept;
        static asn1 set(std::initializer_list<asn1> elements) noexcept;
        SGCL_API static asn1 set(const vector<asn1>& elements) noexcept;
        static asn1 set_of(std::initializer_list<asn1> elements) noexcept;
        SGCL_API static asn1 set_of(const vector<asn1>& elements) noexcept;

        // [number] EXPLICIT: a constructed element holding inner; [number]
        // IMPLICIT: inner's content under the tag. asn1() for asn1();
        // invalid_argument for a number past 2^28
        SGCL_API static asn1 explicit_tag(uint32_t number, const asn1& inner, tag_class c = tag_class::context_specific);
        SGCL_API static asn1 implicit_tag(uint32_t number, const asn1& inner, tag_class c = tag_class::context_specific);

        // Any tag over the content given: invalid_argument for one DER does
        // not take (a constructed content that is not elements, an INTEGER
        // not in its shortest form, a number past 2^28)
        SGCL_API static asn1 raw(tag_class c, uint32_t number, bool constructed, span<const byte> content);

        // --- reading ---

        // Exactly one element of the bytes, its structure and the content
        // of every universal type checked; the element is a view into the
        // bytes (into a new buffer for BER with an indefinite length or a
        // constructed string)
        SGCL_API static expected<asn1, error> parse(const slice<const byte>& bytes) noexcept;
        SGCL_API static expected<asn1, error> parse(const slice<const byte>& bytes, const options& o) noexcept;

        // One element of a stream, and no byte past it: its header a byte
        // at a time, so a buffered_reader under a socket. A declared length
        // past max_size is errc::limit_exceeded before anything is held
        SGCL_API static expected<asn1, error> parse(const io::reader& in);
        SGCL_API static expected<asn1, error> parse(const io::reader& in, const options& o);
        SGCL_API static async::task<expected<asn1, error>> async_parse(io::reader in) noexcept;
        SGCL_API static async::task<expected<asn1, error>> async_parse(io::reader in, options o) noexcept;

        // --- what it is ---

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return !_bytes.empty();
        }

        SGCL_INLINE_HOT tag_class cls() const noexcept {
            return tag_class(_flags & 3);
        }

        // The tag's number
        SGCL_INLINE_HOT uint32_t tag() const noexcept {
            return _number;
        }

        SGCL_INLINE_HOT bool constructed() const noexcept {
            return (_flags & Constructed) != 0;
        }

        // Of the universal type t
        SGCL_INLINE_HOT bool is(type t) const noexcept {
            return (_flags & 3) == 0 && _number == uint32_t(t) && !_bytes.empty();
        }

        // [number], context-specific
        SGCL_INLINE_HOT bool is_context(uint32_t number) const noexcept {
            return (_flags & 3) == uint8_t(tag_class::context_specific) && _number == number;
        }

        // --- inside it ---

        // The elements inside a constructed element (0 for a primitive one)
        SGCL_API size_t size() const noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !constructed() || _bytes.size() == _header;
        }

        // The element at the index, asn1() past the end
        SGCL_API asn1 operator[](size_t index) const noexcept;

        iterator begin() const noexcept;
        iterator end() const noexcept;

        // The content octets, and the whole element (its tag and length
        // with them): the bytes a signature covers
        SGCL_INLINE_HOT slice<const byte> content() const noexcept {
            return _bytes.last(_bytes.size() - _header);
        }

        SGCL_INLINE_HOT slice<const byte> bytes() const noexcept {
            return _bytes;
        }

        // --- its value: nullopt for another type, or for a content its
        // type does not allow. An element of a class other than universal
        // and primitive ([1] IMPLICIT INTEGER) is read as the type asked ---

        SGCL_API optional<bool> as_bool() const noexcept;
        SGCL_API optional<int64_t> as_int() const noexcept;
        SGCL_API optional<math::big_integer> as_big_integer() const noexcept;
        SGCL_API optional<slice<const byte>> as_bytes() const noexcept;
        SGCL_API optional<bits> as_bits() const noexcept;
        SGCL_API optional<oid> as_oid() const noexcept;
        SGCL_API optional<string> as_string() const noexcept;
        SGCL_API optional<time::datetime> as_time() const noexcept;

        // The element as the schema knows it: a SET, or a SET OF — a
        // universal SET, or a constructed element of another class (an
        // IMPLICIT one). DER's order of the kind asked (X.690 §10.3 and
        // §11.6), which a parse does not check (both are tag 17; it takes
        // the elements in any order, as encoded): a SET's components by
        // their tags ascending, the universal class first, then
        // application, context-specific and private, each by its number
        // (X.680 §8.6; a component's own tag, a CHOICE's the one of its
        // alternative); a SET OF's elements by their encodings ascending,
        // equal ones side by side. nullopt for another order, another type
        // or no element; an element read as BER takes any order
        SGCL_API optional<asn1> as_set() const noexcept;
        SGCL_API optional<asn1> as_set_of() const noexcept;

        // An indented dump, one element a line: the type and its value
        SGCL_API string to_string() const noexcept;

        // The same bytes
        SGCL_API friend bool operator==(const asn1& a, const asn1& b) noexcept;

        size_t hash() const noexcept {
            return string::hash_of(std::string_view(reinterpret_cast<const char*>(_bytes.data()), _bytes.size()));
        }

    private:
        friend struct detail::Asn1Access;
        friend class detail::Asn1Walk;
        friend class iterator;

        static constexpr uint8_t Constructed = 4;
        static constexpr uint8_t Ber = 8;

        slice<const byte> _bytes;   // the whole element
        uint32_t _number = 0;
        uint8_t _header = 0;        // the bytes of the tag and the length
        uint8_t _flags = 0;         // the class (bits 0-1), Constructed, Ber

        SGCL_INLINE_HOT asn1(const slice<const byte>& whole, uint32_t number, uint8_t header, uint8_t flags) noexcept
        : _bytes(whole), _number(number), _header(header), _flags(flags) {
        }

        SGCL_INLINE_HOT const uint8_t* _p() const noexcept {
            return reinterpret_cast<const uint8_t*>(_bytes.data());
        }

        SGCL_INLINE_HOT bool _ber() const noexcept {
            return (_flags & Ber) != 0;
        }

        // Universal of the number, or of another class and primitive: what
        // an as_* reads
        SGCL_INLINE_HOT bool _readable_as(uint32_t t) const noexcept {
            if (_bytes.empty() || constructed()) {
                return false;
            }
            return (_flags & 3) != 0 || _number == t;
        }

        SGCL_API static asn1 _integer(uint32_t number, __int128 v) noexcept;

        // An element of DER's header and length bytes of content that fill
        // writes
        template<class Fill>
        static asn1 _make(uint8_t cls, bool constructed, uint32_t number, size_t length, Fill&& fill) noexcept;

        // The order of a constructed list's elements: as given (SEQUENCE),
        // a SET's (by tags, by encodings when a tag is there twice), a SET
        // OF's (by encodings)
        enum class Order : uint8_t {
            given,
            set,
            set_of
        };

        SGCL_API static asn1 _list(uint32_t number, const asn1* first, size_t n, Order order) noexcept;

        // The child at the offset of the content (a header known good)
        SGCL_INLINE_HOT asn1 _child(size_t at) const noexcept {
            auto p = _p() + _header + at;
            auto h = detail::asn1_trusted_header(p);
            size_t whole = h.size + h.length;
            return asn1(slice<const byte>(_bytes.owner(), _bytes.data() + _header + at, whole), h.number, h.size,
                        uint8_t(h.cls | (h.constructed ? Constructed : 0) | (_flags & Ber)));
        }

        // The pieces of a constructed element of another class joined, when
        // every one is a primitive OCTET STRING (BER's strings in pieces)
        SGCL_API optional<slice<const byte>> _joined() const noexcept;

        SGCL_API static void _check_number(uint32_t number);
    };

    // A BIT STRING read: its bytes, and how many of their bits it holds,
    // the first bit the top one of the first byte
    struct asn1::bits {
        slice<const byte> bytes;
        size_t length = 0;

        // The bit at the index; index < length
        SGCL_INLINE_HOT bool operator[](size_t index) const noexcept {
            return (uint8_t(bytes[index >> 3]) >> (7 - (index & 7))) & 1;
        }
    };

    // The elements inside a constructed element, in their order: a forward
    // iterator whose * makes the element (a view, nothing copied)
    class asn1::iterator {
    public:
        using iterator_category = std::forward_iterator_tag;
        using iterator_concept = std::forward_iterator_tag;
        using value_type = asn1;
        using difference_type = std::ptrdiff_t;
        using reference = asn1;
        using pointer = void;

        iterator() noexcept = default;

        SGCL_INLINE_HOT asn1 operator*() const noexcept {
            return _parent._child(_at);
        }

        SGCL_INLINE_HOT iterator& operator++() noexcept {
            auto h = detail::asn1_trusted_header(_parent._p() + _parent._header + _at);
            _at += h.size + h.length;
            return *this;
        }

        SGCL_INLINE_HOT iterator operator++(int) noexcept {
            iterator t = *this;
            ++*this;
            return t;
        }

        SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
            return a._at == b._at;
        }

    private:
        friend class asn1;

        asn1 _parent;
        size_t _at = 0;

        SGCL_INLINE_HOT iterator(const asn1& parent, size_t at) noexcept
        : _parent(parent), _at(at) {
        }
    };

    // An OBJECT IDENTIFIER: the DER of its arcs kept inline, 63 bytes at
    // most (2.25.<a UUID> takes 20), so a plain value of 64 bytes with no
    // tracked word: a constant or a global may hold one. A literal is
    // checked at compile time; a text from outside is parsed
    class asn1::oid {
    public:
        static constexpr size_t max_size = 63;   // the bytes of its DER content

        // No arcs: false, and no OBJECT IDENTIFIER
        constexpr oid() noexcept = default;

        // A dotted literal, "1.2.840.113549.1.1.1": one that is not an OID
        // is an error of the compiler (DESIGN 234: a text constructs
        // explicitly); the array is read up to its first NUL or its end,
        // never past (DESIGN 980: an array filled to the brim keeps its last
        // character)
        template<size_t N>
        explicit consteval oid(const char (&text)[N]) {
            size_t size = 0;
            size_t at = 0;
            bool limit = false;
            if (!detail::asn1_oid_from_text(sgcl::detail::array_text<char, std::char_traits<char>>(text), _bytes, max_size, size, limit, at)) {
                throw "not an OBJECT IDENTIFIER";
            }
            _size = uint8_t(size);
        }

        // parse's value, or bad_expected_access<encoding::error>; a null
        // pointer and a literal 0 refused at compile time (a view takes
        // both in C++20)
        explicit oid(string_view text)
        : oid(parse(text).value()) {
        }

        oid(std::nullptr_t) = delete;

        // From the arcs: invalid_argument for fewer than two, a first past
        // 2, a second past 39 under 0 and 1, or more than 63 bytes of DER
        SGCL_API oid(std::initializer_list<uint64_t> arcs);

        // A dotted text: errc::syntax for one that is not an OID,
        // errc::limit_exceeded past 63 bytes of DER
        SGCL_API static expected<oid, error> parse(string_view text) noexcept;

        // The arcs (the first two count as two)
        SGCL_API size_t size() const noexcept;

        // The arc at the index; nullopt past the end or past 64 bits
        SGCL_API optional<uint64_t> arc(size_t index) const noexcept;

        SGCL_API bool starts_with(const oid& prefix) const noexcept;

        // Dotted, the arcs of any size
        SGCL_API string to_string() const noexcept;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _size != 0;
        }

        SGCL_INLINE_HOT friend bool operator==(const oid& a, const oid& b) noexcept {
            return a._size == b._size && std::memcmp(a._bytes, b._bytes, a._size) == 0;
        }

        // Arc by arc, a prefix first: the order of the shortest base 128
        // compared byte by byte is the order of the arcs
        friend std::strong_ordering operator<=>(const oid& a, const oid& b) noexcept {
            size_t n = std::min(a._size, b._size);
            int c = n ? std::memcmp(a._bytes, b._bytes, n) : 0;
            if (c != 0) {
                return c < 0 ? std::strong_ordering::less : std::strong_ordering::greater;
            }
            return a._size <=> b._size;
        }

        size_t hash() const noexcept {
            return string::hash_of(std::string_view(reinterpret_cast<const char*>(_bytes), _size));
        }

    private:
        friend class asn1;
        friend struct detail::Asn1Access;

        uint8_t _size = 0;
        uint8_t _bytes[max_size] = {};
    };

    static_assert(sizeof(asn1::oid) == 64);
    static_assert(sizeof(asn1) == 32, "a slice, the number, the header, the flags");

    inline const asn1::options asn1::der{};
    inline const asn1::options asn1::ber{true};

    // The arc of the SGCL Project's IANA Private Enterprise Number, 67295
    // (iso.org.dod.internet.private.enterprise): every OBJECT IDENTIFIER the
    // library defines for itself lies under it, and SNMP's engine ids carry
    // the number (DESIGN 983, 990)
    inline constexpr asn1::oid sgcl_arc{"1.3.6.1.4.1.67295"};

    SGCL_API void format_value(txt::format_sink& out, const asn1::oid& id, const txt::format_spec& spec) noexcept;

    namespace detail {
        struct Asn1Access {
            SGCL_INLINE_HOT static asn1 make(const slice<const byte>& whole, uint32_t number, uint8_t header, uint8_t flags) noexcept {
                return asn1(whole, number, header, flags);
            }

            SGCL_INLINE_HOT static const uint8_t* oid_bytes(const asn1::oid& id) noexcept {
                return id._bytes;
            }

            SGCL_INLINE_HOT static size_t oid_size(const asn1::oid& id) noexcept {
                return id._size;
            }

            // An oid of DER content, false past its room or for content that
            // is not an OID's
            SGCL_API static bool oid_of(const uint8_t* p, size_t n, asn1::oid& out) noexcept;
        };

        // The universal types whose content is checked by a parse, and how
        enum class Asn1Content : uint8_t {
            any, boolean, integer, null, oid, bit_string, utf8, printable, numeric, visible, ia5, bmp,
            universal, utc_time, generalized_time
        };

        SGCL_INLINE_HOT Asn1Content asn1_content_of(uint32_t number) noexcept {
            switch (number) {
                case 1: return Asn1Content::boolean;
                case 2:
                case 10: return Asn1Content::integer;
                case 5: return Asn1Content::null;
                case 6:
                case 13: return Asn1Content::oid;
                case 3: return Asn1Content::bit_string;
                case 12: return Asn1Content::utf8;
                case 18: return Asn1Content::numeric;
                case 19: return Asn1Content::printable;
                case 22: return Asn1Content::ia5;
                case 26: return Asn1Content::visible;
                case 28: return Asn1Content::universal;
                case 30: return Asn1Content::bmp;
                case 23: return Asn1Content::utc_time;
                case 24: return Asn1Content::generalized_time;
                default: return Asn1Content::any;
            }
        }

        // The universal types BER may cut in pieces: the strings (and the
        // times, VisibleStrings)
        SGCL_INLINE_HOT bool asn1_is_string(uint32_t number) noexcept {
            return number == 3 || number == 4 || number == 7 || number == 12 || (number >= 18 && number <= 30 && number != 29);
        }

        // Of the types X.680 makes primitive, and constructed
        SGCL_INLINE_HOT bool asn1_primitive_only(uint32_t number) noexcept {
            return number == 1 || number == 2 || number == 5 || number == 6 || number == 9 || number == 10 || number == 13;
        }

        SGCL_INLINE_HOT bool asn1_constructed_only(uint32_t number) noexcept {
            return number == 16 || number == 17 || number == 8 || number == 11 || number == 29;
        }

        // A BMPString's content as UCS-2 (X.680 §41: the code points of the
        // Basic Multilingual Plane, a surrogate none of them, as Go reads
        // it): its UTF-8 appended to out when out is given
        SGCL_API bool asn1_bmp(const uint8_t* p, size_t n, std::string* out) noexcept;

        // A UniversalString's content as UCS-4
        SGCL_API bool asn1_ucs4(const uint8_t* p, size_t n, std::string* out) noexcept;

        // A content of the universal type checked: nullptr when it is good,
        // else the words of the error and in at the offset of the content
        // where it broke (0 for the whole)
        SGCL_API const char* asn1_check_content(Asn1Content k, const uint8_t* p, size_t n, bool ber, size_t& at, errc& code) noexcept;

        // X.690 §11.6: two encodings compared as octet strings, the shorter
        // padded at its end with zero octets; whether x comes before y
        SGCL_API bool asn1_encoding_less(const uint8_t* x, size_t xn, const uint8_t* y, size_t yn) noexcept;

        inline bool asn1_encoding_less(const slice<const byte>& x, const slice<const byte>& y) noexcept {
            return asn1_encoding_less(reinterpret_cast<const uint8_t*>(x.data()), x.size(), reinterpret_cast<const uint8_t*>(y.data()), y.size());
        }

        // The walk of a parse: every header and every universal content
        // checked, without recursion; in BER the sizes of the definite
        // form counted on the way, and when the input has an indefinite
        // length or a constructed string a second walk records the
        // lengths of its constructed elements, from which the definite form
        // is written
        class Asn1Walk {
        public:
            // lengths, when given: the content's bytes in the definite form
            // of each constructed element that is not a piece of a string,
            // and of each string in pieces, in the order their headers come
            // (8 bytes for each such element: a node of every element of the
            // input, primitives among them, was 56 bytes for each two of BER)
            Asn1Walk(const uint8_t* p, size_t n, const asn1::options& o, std::vector<uint64_t>* lengths) noexcept
            : _p(p), _n(n), _o(o), _lengths(lengths) {
            }

            // False with the error; needs_rewrite: BER that DER's form needs
            // writing for
            SGCL_API bool run(error& e, bool& needs_rewrite) noexcept;

            // The definite form of the input into out, the input walked
            // again (its headers known good: the first walk checked them):
            // a constructed element's header with its length from lengths,
            // taken in order; a primitive one copied; a string in pieces
            // written primitive, its pieces' contents joined. False with the
            // error for a joined string its type does not allow
            SGCL_API static bool write(const uint8_t* in, size_t n, const std::vector<uint64_t>& lengths, uint8_t* out, error& e) noexcept;

            // The parse of bytes: the element, or the error
            SGCL_API static expected<asn1, error> parse(const slice<const byte>& bytes, const asn1::options& o) noexcept;

            // The same parse, the definite form a BER input needs written into
            // out, the caller's buffer (empty on entry), which the elements
            // view and the caller keeps longer than them: a caller whose input
            // may hold a secret zeroes it after them (crypto::pkcs12, a
            // private key in the clear); out is left empty when the input is
            // its own definite form, and holds what was written of it when the
            // writing fails
            SGCL_API static expected<asn1, error> parse(const slice<const byte>& bytes, const asn1::options& o, vector<byte>& out) noexcept;

        private:
            const uint8_t* _p;
            size_t _n;
            const asn1::options& _o;
            std::vector<uint64_t>* _lengths;
        };

        // The reading of one element from a stream: the header's bytes as
        // they come, then the content, an indefinite length's elements
        // until their end-of-contents. read(n) appends n bytes of the
        // stream to the buffer, false with the error
        struct Asn1StreamState {
            vector<byte> buffer;
            size_t open = 0;      // the elements of indefinite length not yet ended
            bool done = false;
        };

        // What the header just read asks for next: the bytes of a header
        // so far are buffer[start, end); returns the count of bytes to read
        // for the header to be whole (0 when it is), or the error
        SGCL_API bool asn1_header_needs(const uint8_t* p, size_t n, size_t& more) noexcept;
    }

    // --- making ---

    template<class Fill>
    asn1 asn1::_make(uint8_t cls, bool constructed, uint32_t number, size_t length, Fill&& fill) noexcept {
        size_t hs = detail::asn1_header_size(number, length);
        vector<byte> v;
        sgcl::detail::VectorOverwrite::resize(v, hs + length);
        auto p = reinterpret_cast<uint8_t*>(v.data());
        detail::asn1_put_header(p, cls, constructed, number, length);
        fill(p + hs);
        return asn1(slice<const byte>(v.as_slice()), number, uint8_t(hs), uint8_t(cls | (constructed ? Constructed : 0)));
    }

    inline asn1 asn1::null() noexcept {
        return _make(0, false, uint32_t(type::null), 0, [](uint8_t*) {});
    }

    namespace detail {
        SGCL_API asn1 asn1_restricted(uint32_t number, std::string_view text, uint8_t set, const char* what);
    }

    inline asn1 asn1::printable_string(string_view text) {
        return detail::asn1_restricted(uint32_t(type::printable_string), text, detail::Asn1Printable, "printable_string");
    }

    inline asn1 asn1::ia5_string(string_view text) {
        return detail::asn1_restricted(uint32_t(type::ia5_string), text, detail::Asn1Ia5, "ia5_string");
    }

    inline asn1 asn1::numeric_string(string_view text) {
        return detail::asn1_restricted(uint32_t(type::numeric_string), text, detail::Asn1Numeric, "numeric_string");
    }

    inline asn1 asn1::visible_string(string_view text) {
        return detail::asn1_restricted(uint32_t(type::visible_string), text, detail::Asn1Visible, "visible_string");
    }

    namespace detail {
        SGCL_API asn1 asn1_restricted(uint32_t number, std::string_view text, uint8_t set, const char* what);

        // The two digits of v at p
        SGCL_INLINE_HOT void asn1_put_two(uint8_t* p, int v) noexcept {
            p[0] = uint8_t('0' + v / 10);
            p[1] = uint8_t('0' + v % 10);
        }
    }

    inline asn1 asn1::sequence(std::initializer_list<asn1> elements) noexcept {
        return _list(uint32_t(type::sequence), elements.begin(), elements.size(), Order::given);
    }

    inline asn1 asn1::set(std::initializer_list<asn1> elements) noexcept {
        return _list(uint32_t(type::set), elements.begin(), elements.size(), Order::set);
    }

    inline asn1 asn1::set_of(std::initializer_list<asn1> elements) noexcept {
        return _list(uint32_t(type::set), elements.begin(), elements.size(), Order::set_of);
    }

    // --- reading ---

    namespace detail {
        // After the header now whole at buffer[start, end): how many bytes
        // of content follow, and whether an element of indefinite length
        // opened or one ended; false with the error
        SGCL_API bool asn1_stream_step(vector<byte>& buffer, size_t start, const asn1::options& o, size_t& open, size_t& content, error& e) noexcept;

        // The next piece of an element's content to read: a header's length
        // is a claim, so the buffer grows with what has come — 64 KiB, then
        // as much as is held — never by the length at once (a 6-byte stream
        // claiming 16 MB held 16 MB)
        SGCL_INLINE_HOT size_t asn1_stream_piece(size_t held, size_t left) noexcept {
            return std::min(left, std::max(size_t(64) << 10, held));
        }
    }

    // --- inside ---

    inline asn1::iterator asn1::begin() const noexcept {
        return iterator(*this, 0);
    }

    inline asn1::iterator asn1::end() const noexcept {
        return iterator(*this, constructed() ? _bytes.size() - _header : 0);
    }

    // --- values ---

    // --- the dump ---

    namespace detail {
        SGCL_API const char* asn1_type_name(uint32_t n) noexcept;

        SGCL_API void asn1_hex(std::string& s, const uint8_t* p, size_t n) noexcept;

        SGCL_API void asn1_quoted(std::string& s, std::string_view v) noexcept;

        // One line of the dump: the tag and the value
        SGCL_API void asn1_line(std::string& s, const asn1& e) noexcept;
    }

    // --- oid ---

}

// Which specifications an oid takes: none but the width, the fill and the
// alignment; the writing is format_value's, above
template<>
struct sgcl::txt::formatter<sgcl::encoding::asn1::oid> {
    SGCL_INLINE_HOT static constexpr bool takes(char type) noexcept {
        return !type;
    }

    SGCL_INLINE_HOT static constexpr bool takes_precision() noexcept {
        return false;
    }
};

template<>
struct std::hash<sgcl::encoding::asn1::oid> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::encoding::asn1::oid& id) const noexcept {
        return id.hash();
    }
};

template<>
struct std::hash<sgcl::encoding::asn1> {
    SGCL_INLINE_HOT size_t operator()(const sgcl::encoding::asn1& e) const noexcept {
        return e.hash();
    }
};

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::asn1) == 32);
    static_assert(alignof(sgcl::encoding::asn1) == 8);
    static_assert(sizeof(sgcl::encoding::asn1::iterator) == 40);
    static_assert(alignof(sgcl::encoding::asn1::iterator) == 8);
    static_assert(sizeof(sgcl::encoding::asn1::oid) == 64);
    static_assert(alignof(sgcl::encoding::asn1::oid) == 1);
}
#endif
// ABI layout end
