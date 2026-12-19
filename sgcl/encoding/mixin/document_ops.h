//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/encoding/family.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT
#include <sgcl/core/string.h>

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    // What the conversions of a document read of one value (DESIGN 857): a
    // boolean, a number, or a string read as one, in two words (a class
    // returns it in registers). bits holds the value of its kind: a
    // boolean's 0 or 1, an int64's or an uint64's bits, a double's bits.
    // The provider works out of it at the call:
    //   - the conversions (to_bool, to_int, to_uint, to_double): the value
    //     as a C++ cast gives it where the cast is defined — a double
    //     truncated toward zero, a boolean 1 or 0, a number not zero true —
    //     and nullopt where the value lies past the type's range (an integer
    //     past 64 bits as either integer, a number past a double's range as
    //     a double) or is no number (a string "true" or "false" as a
    //     number, none); a fraction no double holds exactly (rounded) is
    //     cast as its nearest double;
    //   - is_int, is_uint, is_double over a number's value (the provider
    //     asks them of a number node alone): a whole value the type holds;
    //     a value within a double's range (rounded to the nearest; nan and
    //     the infinities are doubles)
    struct DocumentNumber {
        enum class Kind : uint8_t {
            none,       // no boolean, no number
            boolean,    // bits 0 or 1
            word,       // a string "true" or "false": bits 0 or 1, no number
            integer,    // an int64
            unsigned_integer,   // an uint64 past INT64_MAX
            real,       // a double, its value exactly
            rounded,    // a fraction a text gives that no double holds exactly: its nearest double
            wide_integer,   // an integer past 64 bits (below -2^63 or above 2^64 - 1): its nearest double, no int64, no uint64
            past        // a number past a double's range: no double, no integer
        };

        uint64_t bits = 0;
        Kind kind = Kind::none;

        static constexpr DocumentNumber of_bool(bool b) noexcept {
            return {uint64_t(b), Kind::boolean};
        }

        static constexpr DocumentNumber of_word(bool b) noexcept {
            return {uint64_t(b), Kind::word};
        }

        static constexpr DocumentNumber of_int(int64_t v) noexcept {
            return {uint64_t(v), Kind::integer};
        }

        static constexpr DocumentNumber of_uint(uint64_t v) noexcept {
            return {v, v <= uint64_t(INT64_MAX) ? Kind::integer : Kind::unsigned_integer};
        }

        // A sign and a magnitude (YAML's and TOML's integers are read so):
        // below -2^63 an integer past 64 bits
        static constexpr DocumentNumber of_magnitude(bool negative, uint64_t m) noexcept {
            if (!negative) {
                return of_uint(m);
            }
            if (m <= uint64_t(INT64_MAX) + 1) {
                return of_int(m == uint64_t(INT64_MAX) + 1 ? INT64_MIN : -int64_t(m));
            }
            return of_wide_integer(-double(m));
        }

        static constexpr DocumentNumber of_double(double v) noexcept {
            return {std::bit_cast<uint64_t>(v), Kind::real};
        }

        // A fraction no double holds exactly: its nearest double when
        // in_range, none past a double's range
        static constexpr DocumentNumber of_wide(double v, bool in_range) noexcept {
            return in_range ? DocumentNumber{std::bit_cast<uint64_t>(v), Kind::rounded} : DocumentNumber{0, Kind::past};
        }

        // An integer no 64-bit integer holds (past either type's range):
        // v its nearest double
        static constexpr DocumentNumber of_wide_integer(double v) noexcept {
            return {std::bit_cast<uint64_t>(v), Kind::wide_integer};
        }

        // A boolean, a number, or a string read as either
        constexpr bool exists() const noexcept {
            return kind != Kind::none;
        }

        constexpr bool is_int() const noexcept {
            if (kind == Kind::integer) {
                return true;
            }
            if (kind != Kind::real) {
                return false;
            }
            const double d = std::bit_cast<double>(bits);
            return d >= -0x1p63 && d < 0x1p63 && double(int64_t(d)) == d;
        }

        constexpr bool is_uint() const noexcept {
            if (kind == Kind::integer) {
                return int64_t(bits) >= 0;
            }
            if (kind == Kind::unsigned_integer) {
                return true;
            }
            if (kind != Kind::real) {
                return false;
            }
            const double d = std::bit_cast<double>(bits);
            return d >= 0 && d < 0x1p64 && double(uint64_t(d)) == d;
        }

        constexpr bool is_double() const noexcept {
            return kind >= Kind::integer && kind <= Kind::wide_integer;
        }

        // A number not zero is true (nan too, as a C++ cast reads it; a
        // number past a double's range is not zero)
        constexpr optional<bool> to_bool() const noexcept {
            switch (kind) {
                case Kind::none: return nullopt;
                case Kind::real:
                case Kind::rounded:
                case Kind::wide_integer: return std::bit_cast<double>(bits) != 0;
                case Kind::past: return true;
                default: return bits != 0;
            }
        }

        constexpr optional<int64_t> to_int() const noexcept {
            switch (kind) {
                case Kind::boolean:
                case Kind::integer: return int64_t(bits);
                case Kind::real:
                case Kind::rounded: {
                    const double d = std::bit_cast<double>(bits);
                    if (d >= -0x1p63 && d < 0x1p63) {   // nan fails both
                        return int64_t(d);
                    }
                    return nullopt;
                }
                default: return nullopt;
            }
        }

        constexpr optional<uint64_t> to_uint() const noexcept {
            switch (kind) {
                case Kind::boolean:
                case Kind::unsigned_integer: return bits;
                case Kind::integer:
                    if (int64_t(bits) >= 0) {
                        return bits;
                    }
                    return nullopt;
                case Kind::real:
                case Kind::rounded: {
                    const double d = std::bit_cast<double>(bits);
                    if (d > -1.0 && d < 0x1p64) {   // -0.5 truncates to 0; nan fails both
                        return uint64_t(d);
                    }
                    return nullopt;
                }
                default: return nullopt;
            }
        }

        constexpr optional<double> to_double() const noexcept {
            switch (kind) {
                case Kind::boolean: return double(bits);
                case Kind::integer: return double(int64_t(bits));
                case Kind::unsigned_integer: return double(bits);
                case Kind::real:
                case Kind::rounded:
                case Kind::wide_integer: return std::bit_cast<double>(bits);
                default: return nullopt;
            }
        }
    };

    // A text read as a number of JSON's grammar (RFC 8259 section 6), the
    // whole text or nothing: " 8080", "+1", "0x1F" and "" are no numbers.
    // An integer an int64 or an uint64 holds is that integer (1e2 and 2.0
    // too); an integer past 64 bits and a fraction their nearest double
    // (no int64, no uint64), none past a double's range
    // (src/encoding/document_ops.cpp)
    SGCL_API DocumentNumber json_document_number(std::string_view text) noexcept;

    // The door of mixin::document_ops to what a format keeps hidden (the
    // class names it a friend): _number(), the number of a boolean or a
    // number node without a text made (json and cbor read their word; toml,
    // yaml and plist their kept value), and _read_number(text), a text read
    // as a number of the format's grammar (TOML's with _ and 0x, YAML 1.2's
    // core schema, a property list's decimal or 0x). A class without them:
    // its as_string() read in JSON's grammar
    struct DocumentAccess {
        // The primitives, where the class has them: a substitution failure
        // otherwise (the access checked as the friend's; the questions are
        // the concepts below, never a constexpr variable's requires-
        // expression, which crashes Apple clang's AST dump, DESIGN 763)
        template<class D>
        SGCL_INLINE_HOT static auto number(const D& d) noexcept -> decltype(d._number()) {
            return d._number();
        }

        template<class D>
        SGCL_INLINE_HOT static auto own_read_number(std::string_view text) noexcept -> decltype(D::_read_number(text)) {
            return D::_read_number(text);
        }

        template<class D>
        SGCL_INLINE_HOT static DocumentNumber read_number(std::string_view text) noexcept;

        // The class's text of a value of any kind (DESIGN 720): its as_string()
        template<class D>
        SGCL_INLINE_HOT static string text(const D& d) noexcept(noexcept(d.as_string())) {
            return d.as_string();
        }
    };

    template<class D>
    concept KeepsNumber = requires(const D& d) {
        { DocumentAccess::number(d) } -> std::same_as<DocumentNumber>;
    };

    template<class D>
    concept ReadsNumber = requires(std::string_view t) {
        { DocumentAccess::own_read_number<D>(t) } -> std::same_as<DocumentNumber>;
    };

    template<class D>
    SGCL_INLINE_HOT DocumentNumber DocumentAccess::read_number(std::string_view text) noexcept {
        if constexpr (ReadsNumber<D>) {
            return D::_read_number(text);
        } else {
            return json_document_number(text);
        }
    }
}

namespace sgcl::inline v1::encoding::mixin {
    // document_ops<D>: the questions and the conversions of a value of a tree
    // format (DESIGN 857), once for json, toml, yaml, cbor and plist, over
    // the class's value_kind() and its text of every kind, and the hidden
    // number primitives where the class has them (detail::DocumentAccess).
    //
    //   is_bool(), is_int(), is_uint(), is_double(), is_string(): the kind.
    //     Outside numbers each kind answers true to one of them alone —
    //     is_bool() a boolean, is_string() a string ("8080" is no int); a
    //     number is is_int() when its value is a whole number an int64
    //     holds (1, 2.0, 1e2; not 1.5, 1e30, 2^64 - 1), is_uint() when an
    //     uint64 does (1, 2^64 - 1; not -1), is_double() when it lies
    //     within a double's range (1, 1.5, 1e30; nan and the infinities);
    //   as_bool(), as_int(), as_uint(), as_double(): the value when a
    //     conversion exists, as a C++ cast gives it, a number read from a
    //     string too — 1.5 is 1, "8080" 8080, true 1, a number not zero
    //     true, "true" true — and nullopt when none does: a string that is
    //     no number (and, as a number, "true"), null, an array, a map, a
    //     member that is not there, a value past the type's range;
    //   as_bool(fallback), as_int(fallback), as_uint(fallback),
    //     as_double(fallback): as_x().value_or(fallback) — j["port"].as_int(80)
    //     is 1 for 1.5 and 80 for "abc", null and a member not there;
    //   empty(): no elements and no members.
    //
    // The class gives as_string() itself, its text of every kind. A number
    // of a string is read in the format's grammar: "0x1F" is one in TOML,
    // YAML and a property list, not in JSON. json and cbor read a number
    // node's word and plist its kept value, allocating nothing; toml and
    // yaml read a number's kept text, a float's through a std::string copy
    // of it without its separators (an allocation past the string's inline
    // 22 characters); a string node's word is copied and its characters
    // read in place but for that float copy. A result is an optional of
    // two words, returned in registers.
    template<class D>
    class document_ops {
    public:
        document_ops() noexcept {
            static_assert(requires(const D& d) { { d.value_kind() } -> std::same_as<encoding::value_kind>; },
                          "mixin::document_ops<D>: D gives value_kind() -> encoding::value_kind");
            static_assert(requires(const D& d) { { d.as_string() } -> std::same_as<string>; },
                          "mixin::document_ops<D>: D gives as_string() -> string, its text of every kind");
        }

        // The kind (DESIGN 857 point 1)
        SGCL_INLINE_HOT bool is_bool() const noexcept {
            return self().value_kind() == encoding::value_kind::boolean;
        }

        SGCL_INLINE_HOT bool is_int() const noexcept {
            return _own().is_int();
        }

        SGCL_INLINE_HOT bool is_uint() const noexcept {
            return _own().is_uint();
        }

        SGCL_INLINE_HOT bool is_double() const noexcept {
            return _own().is_double();
        }

        SGCL_INLINE_HOT bool is_string() const noexcept {
            return self().value_kind() == encoding::value_kind::string;
        }

        // The value when a conversion exists, else nullopt (DESIGN 857)
        SGCL_INLINE_HOT optional<bool> as_bool() const noexcept {
            return _value().to_bool();
        }

        SGCL_INLINE_HOT optional<int64_t> as_int() const noexcept {
            return _value().to_int();
        }

        SGCL_INLINE_HOT optional<uint64_t> as_uint() const noexcept {
            return _value().to_uint();
        }

        SGCL_INLINE_HOT optional<double> as_double() const noexcept {
            return _value().to_double();
        }

        // as_x().value_or(fallback)
        SGCL_INLINE_HOT bool as_bool(bool fallback) const noexcept {
            return _value().to_bool().value_or(fallback);
        }

        SGCL_INLINE_HOT int64_t as_int(int64_t fallback) const noexcept {
            return _value().to_int().value_or(fallback);
        }

        SGCL_INLINE_HOT uint64_t as_uint(uint64_t fallback) const noexcept {
            return _value().to_uint().value_or(fallback);
        }

        SGCL_INLINE_HOT double as_double(double fallback) const noexcept {
            return _value().to_double().value_or(fallback);
        }

        // No elements and no members: a scalar, an empty array or map (a
        // class without size(), json::token, has none)
        SGCL_INLINE_HOT bool empty() const noexcept
        requires requires(const D& d) { d.size(); }
        {
            return self().size() == 0;
        }

    protected:
        document_ops(const document_ops&) = default;
        document_ops& operator=(const document_ops&) = default;

    private:
        SGCL_INLINE_HOT const D& self() const noexcept {
            return static_cast<const D&>(*this);
        }

        // The value of a number node, for the questions: a string is none
        // (a class that keeps its numbers gives a boolean's value too, which
        // no question of a number takes)
        SGCL_INLINE_HOT detail::DocumentNumber _own() const noexcept {
            if constexpr (detail::KeepsNumber<D>) {
                return detail::DocumentAccess::number(self());
            } else {
                if (self().value_kind() == encoding::value_kind::number) {
                    return _read(true);
                }
                return {};
            }
        }

        // The value of a boolean, a number, and a string read as one
        // (a class that keeps its numbers is asked first, one test of its
        // kind on the path of a number; every number and boolean it gives
        // exists: anything else is no number of its own)
        SGCL_INLINE_HOT detail::DocumentNumber _value() const noexcept {
            if constexpr (detail::KeepsNumber<D>) {
                detail::DocumentNumber n = detail::DocumentAccess::number(self());
                if (n.exists()) [[likely]] {
                    return n;
                }
                if (self().value_kind() == encoding::value_kind::string) {
                    return _read(false);
                }
                return {};
            } else {
                switch (self().value_kind()) {
                    case encoding::value_kind::boolean:
                    case encoding::value_kind::number:
                        return _read(true);
                    case encoding::value_kind::string:
                        return _read(false);
                    default:
                        return {};
                }
            }
        }

        // The text of the value read: "true" and "false" a boolean's words
        // (its value when the node is a boolean), else a number of the
        // format's grammar
        SGCL_NOINLINE detail::DocumentNumber _read(bool is_value) const noexcept {
            const string text = detail::DocumentAccess::text(self());
            const std::string_view t = text.as_string_view();
            if (t == "true" || t == "false") {
                return is_value ? detail::DocumentNumber::of_bool(t[0] == 't') : detail::DocumentNumber::of_word(t[0] == 't');
            }
            return detail::DocumentAccess::read_number<D>(t);
        }
    };
}
