//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/utf8.h>

#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace sgcl::inline v1 {
    class runes;

    template<class CharT, class Traits>
    class basic_string;   // string.h

    template<class T>
    class slice;          // slice.h

    namespace mixin {
        template<class D, class CharT, class Traits>
        class text;
    }
}

namespace sgcl::inline v1::detail {
    // A code point as the units of a wide text: one unit of a 32-bit
    // text, one or a surrogate pair of a UTF-16 one; a value that is not
    // a scalar value (a surrogate, past U+10FFFF) as the replacement
    // character, as utf8::encoded writes it
    template<class CharT>
    struct WideEncoded {
        CharT units[sizeof(CharT) == 2 ? 2 : 1] = {};
        size_t size = 1;

        constexpr WideEncoded(char32_t c) noexcept {
            if (!utf8::valid(c)) {
                c = utf8::replacement;
            }
            if constexpr (sizeof(CharT) == 2) {
                if (c >= 0x10000) {
                    units[0] = CharT(0xD800 + ((c - 0x10000) >> 10));
                    units[1] = CharT(0xDC00 + ((c - 0x10000) & 0x3FF));
                    size = 2;
                    return;
                }
            }
            units[0] = CharT(c);
        }
    };

    // An array of characters as text: up to its first NUL or its end,
    // whichever comes first — a literal without its terminator, and an
    // array filled to the brim, which has no NUL, not read past its end
    // (a pointer's strlen would go on into whatever follows it)
    template<class CharT, class Traits, size_t N>
    SGCL_INLINE_HOT constexpr std::basic_string_view<CharT, Traits> array_text(const CharT (&text)[N]) noexcept {
        const CharT* nul = Traits::find(text, N, CharT());
        return std::basic_string_view<CharT, Traits>(text, nul ? size_t(nul - text) : N);
    }

    // The texts a provider's operators compare a class with, by the
    // character type: for char the family, req::declares<B, family::text>
    // (the contract, whether or not B derives the provider); for the other
    // character types, which have no family, a class that derives
    // mixin::text<B, CharT, Tr> (the wide strings and slices)
    template<class B, class CharT, class Traits>
    CharT text_provider_char(const mixin::text<B, CharT, Traits>*);

    template<class B, class CharT>
    concept DerivesTextProvider = requires { { text_provider_char<B>(static_cast<const B*>(nullptr)) } -> std::same_as<CharT>; };

    // A member of family::text, behind the cheap test (a named concept: a
    // negation of it, `!TextMember<V>`, still short-circuits inside, where
    // `!(ListsFamilies<V> && req::declares<…>)` is one atomic constraint that
    // evaluates both)
    template<class B>
    concept TextMember = ListsFamilies<B> && req::declares<B, family::text>;

    // The as_string_view() a provider derives for a class with an own
    // slice, told from a class's own by the class that declares it
    template<class M>
    struct ProviderView : std::false_type {};

    template<class D, class CharT, class Traits, class V>
    struct ProviderView<V (mixin::text<D, CharT, Traits>::*)() const noexcept> : std::true_type {};

    template<class B, class CharT>
    concept TextOf = (std::is_same_v<CharT, char> && TextMember<B>)
                  || (!std::is_same_v<CharT, char> && DerivesTextProvider<std::remove_cvref_t<B>, CharT>);

    // The ends a trim cuts, and the characters [from, to) it keeps: the
    // positions string's trims and a text slice's both take from the
    // provider (mixin::text::_trimmed), each making its piece of them; from
    // == to when nothing is kept, a piece without an owner (DESIGN 1025)
    enum class TrimEnds { Both, Left, Right };

    struct TrimRange {
        size_t from;
        size_t to;
    };
}

namespace sgcl::inline v1::mixin {
    // text<D, CharT, Traits>: the provider of family::text (DESIGN
    // 734, 744; MIXINS.md §5, §6). D is the final class, CharT the
    // character type it operates on (char: a text of the family; the wide
    // types for the wide strings and slices, which have the provider's code
    // and no family). It works over the class's text, found in this order:
    // as_string_view() where the class has it (a view that lives as long as
    // the object, read instead of copied: DESIGN 721), else the class's own
    // as_slice() (the characters the object keeps, with their owner), else
    // the string the class builds with its own as_string(), held for the
    // length of the operation. It derives the form of the contract the
    // class lacks (as_string() from the own slice or the view, as_slice()
    // from the own string or, through a new string, from the view), answers
    // is_string(), gives as_span() over stable characters, the read side
    // of std::string_view (length, at, copy, compare, starts_with,
    // ends_with, contains, find, rfind, find_first_of and the rest), str(),
    // the Unicode members (runes, rune_count, decode, is_valid_utf8,
    // equal_fold) and the operators as hidden friends: the same type (a
    // template the class's own operator beats), another text member over
    // the contract, a view, a literal, a pointer, a std::basic_string. A
    // provider: a static interface, no virtual method, no state; its copy
    // constructor and assignment are protected (never taken by value), its
    // default constructor public and the place of the one check, that the
    // class gives at least one of the three forms.
    //
    // The text is Unicode: UTF-8 in a char (or char8_t) string, whose
    // size() counts bytes and whose runes() walks the code points; UTF-16
    // in a char16_t one (a wchar_t one where wchar_t has 16 bits), whose
    // size() counts units and where a code point past U+FFFF is a
    // surrogate pair; one code point per unit in a char32_t one (and a
    // wchar_t one of 32 bits). A char32_t is a character wherever a CharT
    // is (find(U'ż'), contains(U'😀')), encoded into the text's units and
    // searched as text; a std::u32string_view is a set of characters
    // where a view is (find_first_of(U"«»"), trim(U"　")), the text
    // walked by code points. An int is
    // refused: 'ż' in a UTF-8 source is a multi-character literal of type
    // int, silently cut to one byte, so find(int) and the rest are
    // deleted and the call says to write U'ż'. The white space of trim()
    // and fields() and the case of to_lower() are Unicode's ([unicode]).
    template<class D, class CharT = char, class Traits = std::char_traits<CharT>>
    class text {
    public:
        using view_type = basic_string_view<CharT, Traits>;   // sgcl/core/aliases.h
        using size_type = size_t;
        static constexpr size_type npos = view_type::npos;

    private:
        using string_type = basic_string<CharT, Traits>;
        using slice_type = slice<const CharT>;

        // What the class gives. The view: a member as_string_view() of the
        // view type that the class declares itself (the one the provider
        // derives for an own slice is told apart by detail::ProviderView).
        // The class's own as_string()/as_slice(), told apart
        // from the provider's by the declaring class of the member:
        // &X::as_string is a pointer to member of the class that declares
        // the as_string the lookup finds, the provider's when the class
        // hides nothing; an overload set in X (string's as_slice() and
        // as_slice(pos, n)) makes the expression ill-formed, which is X's
        // own too (the provider's is one function). No call is resolved
        // here, so the two derived forms can ask about each other without
        // a cycle; a function body is a complete-class context, so the
        // provider's own members are visible to the comparison
        template<class X>
        static constexpr bool has_view = requires(const X& x) { { x.as_string_view() } -> std::same_as<view_type>; }
                                      && !requires { requires detail::ProviderView<decltype(&X::as_string_view)>::value; };

        template<class X>
        static constexpr bool own_string() noexcept {
            return !requires { requires std::same_as<decltype(&X::as_string), decltype(&text::as_string)>; };
        }

        template<class X>
        static constexpr bool own_slice() noexcept {
            return !requires { requires std::same_as<decltype(&X::as_slice), decltype(&text::as_slice)>; };
        }

        // Characters that live as long as the object: a view, or an own
        // slice of what the object keeps. A text built per call (as_string()
        // alone) has none, so it gives no view, no span and no reference
        // into its characters
        static constexpr bool stable() noexcept {
            return has_view<D> || own_slice<D>();
        }

    public:
        // The one check, where the class is complete: at least one of the
        // three forms
        constexpr text() noexcept {
            static_assert(own_string<D>() || own_slice<D>() || has_view<D>,
                          "sgcl::mixin::text: the class gives none of as_string(), as_slice(), as_string_view() (family::text asks for as_string() or as_slice())");
        }

        // The forms of the contract the class lacks, derived (the class's
        // own hides them by ordinary lookup). as_string(): of an own slice
        // that is the whole of a string, the same object; else a copy of
        // the characters. as_slice(): of an own string, its object shared;
        // of a view, a new string of the characters, which the slice holds
        SGCL_INLINE_HOT string_type as_string() const {
            if constexpr (own_slice<D>()) {
                return string_type(_self().as_slice());
            } else if constexpr (has_view<D>) {
                return string_type(_self().as_string_view());
            } else {
                static_assert(has_view<D>, "sgcl::mixin::text: as_string() is derived from as_slice() or as_string_view(), which the class does not give");
            }
        }

        SGCL_INLINE_HOT slice_type as_slice() const {
            if constexpr (own_string<D>()) {
                return _self().as_string().as_slice();
            } else if constexpr (has_view<D>) {
                return string_type(_self().as_string_view()).as_slice();
            } else {
                static_assert(has_view<D>, "sgcl::mixin::text: as_slice() is derived from as_string() or as_string_view(), which the class does not give");
            }
        }

        // The object's text is a string value of its own (DESIGN 714, 720);
        // a document node answers its kind with an is_string() of its own
        SGCL_INLINE_HOT constexpr bool is_string() const noexcept {
            return true;
        }

        // The bytes of the characters (family::bytes), living as long as the
        // object: for stable characters only
        SGCL_INLINE_HOT span<const byte> as_span() const noexcept requires (stable()) {
            auto v = _self().as_string_view();
            return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size() * sizeof(CharT));
        }

        // The characters as a std view: what the algorithms run on, and
        // what a std interface takes; a view that outlives the call only
        // of stable characters. A class's own as_string_view() hides this
        // one, so it serves a class with an own slice; its constraint names
        // only that, since has_view<D> looks this name up (stable()
        // here would make a cycle)
        SGCL_INLINE_HOT view_type as_string_view() const noexcept requires (own_slice<D>()) {
            if constexpr (has_view<D>) {
                return _self().as_string_view();
            } else {
                auto s = _self().as_slice();
                return view_type(s.data(), s.size());
            }
        }

        SGCL_INLINE_HOT operator view_type() const noexcept requires (stable()) {
            return _self().as_string_view();
        }

        SGCL_INLINE_HOT size_type length() const noexcept(_nothrow()) {
            return _with([](view_type v) { return v.size(); });
        }

        SGCL_INLINE_HOT const CharT& at(size_type i) const requires (stable()) {
            auto v = _self().as_string_view();
            if (i >= v.size()) {
                throw out_of_range("sgcl::text::at");   // a string's or a text slice's
            }
            return v.data()[i];
        }

        // A text given as an array of characters (a literal) is read up to
        // its first NUL or its end, never past it; as a pointer (CharT* or
        // const CharT*, no other) up to its NUL: two overloads, so that an
        // array does not decay into the pointer's strlen
        SGCL_INLINE_HOT size_type copy(CharT* dest, size_type n, size_type pos = 0) const { return _with([&](view_type v) { return v.copy(dest, n, pos); }); }
        SGCL_INLINE_HOT int compare(view_type s) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.compare(s); }); }
        SGCL_INLINE_HOT int compare(size_type pos, size_type n, view_type s) const { return _with([&](view_type v) { return v.compare(pos, n, s); }); }
        SGCL_INLINE_HOT int compare(size_type pos, size_type n, view_type s, size_type pos2, size_type n2) const { return _with([&](view_type v) { return v.compare(pos, n, s, pos2, n2); }); }
        template<size_t N> SGCL_INLINE_HOT int compare(size_type pos, size_type n, const CharT (&s)[N]) const { return compare(pos, n, _array(s)); }
        template<size_t N> SGCL_INLINE_HOT int compare(size_type pos, size_type n, const CharT (&s)[N], size_type pos2, size_type n2) const { return compare(pos, n, _array(s), pos2, n2); }
        template<size_t N> SGCL_INLINE_HOT int compare(const CharT (&s)[N]) const noexcept(_nothrow()) { return compare(_array(s)); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT int compare(P s) const noexcept(_nothrow()) { return compare(view_type(s)); }
        SGCL_INLINE_HOT bool starts_with(view_type s) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.starts_with(s); }); }
        SGCL_INLINE_HOT bool starts_with(CharT c) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.starts_with(c); }); }
        template<size_t N> SGCL_INLINE_HOT bool starts_with(const CharT (&s)[N]) const noexcept(_nothrow()) { return starts_with(_array(s)); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT bool starts_with(P s) const noexcept(_nothrow()) { return starts_with(view_type(s)); }
        SGCL_INLINE_HOT bool ends_with(view_type s) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.ends_with(s); }); }
        SGCL_INLINE_HOT bool ends_with(CharT c) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.ends_with(c); }); }
        template<size_t N> SGCL_INLINE_HOT bool ends_with(const CharT (&s)[N]) const noexcept(_nothrow()) { return ends_with(_array(s)); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT bool ends_with(P s) const noexcept(_nothrow()) { return ends_with(view_type(s)); }
        SGCL_INLINE_HOT bool contains(view_type s) const noexcept(_nothrow()) { return find(s) != npos; }
        SGCL_INLINE_HOT bool contains(CharT c) const noexcept(_nothrow()) { return find(c) != npos; }
        template<size_t N> SGCL_INLINE_HOT bool contains(const CharT (&s)[N]) const noexcept(_nothrow()) { return contains(_array(s)); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT bool contains(P s) const noexcept(_nothrow()) { return contains(view_type(s)); }
        SGCL_INLINE_HOT size_type find(view_type s, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find(s, pos); }); }
        SGCL_INLINE_HOT size_type find(CharT c, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find(c, pos); }); }
        SGCL_INLINE_HOT size_type find(const CharT* s, size_type pos, size_type n) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find(s, pos, n); }); }
        template<size_t N> SGCL_INLINE_HOT size_type find(const CharT (&s)[N], size_type pos = 0) const noexcept(_nothrow()) { return find(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type find(P s, size_type pos = 0) const noexcept(_nothrow()) { return find(view_type(s), pos); }
        SGCL_INLINE_HOT size_type rfind(view_type s, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.rfind(s, pos); }); }
        SGCL_INLINE_HOT size_type rfind(CharT c, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.rfind(c, pos); }); }
        SGCL_INLINE_HOT size_type rfind(const CharT* s, size_type pos, size_type n) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.rfind(s, pos, n); }); }
        template<size_t N> SGCL_INLINE_HOT size_type rfind(const CharT (&s)[N], size_type pos = npos) const noexcept(_nothrow()) { return rfind(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type rfind(P s, size_type pos = npos) const noexcept(_nothrow()) { return rfind(view_type(s), pos); }
        SGCL_INLINE_HOT size_type find_first_of(view_type s, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_first_of(s, pos); }); }
        SGCL_INLINE_HOT size_type find_first_of(CharT c, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_first_of(c, pos); }); }
        template<size_t N> SGCL_INLINE_HOT size_type find_first_of(const CharT (&s)[N], size_type pos = 0) const noexcept(_nothrow()) { return find_first_of(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type find_first_of(P s, size_type pos = 0) const noexcept(_nothrow()) { return find_first_of(view_type(s), pos); }
        SGCL_INLINE_HOT size_type find_last_of(view_type s, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_last_of(s, pos); }); }
        SGCL_INLINE_HOT size_type find_last_of(CharT c, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_last_of(c, pos); }); }
        template<size_t N> SGCL_INLINE_HOT size_type find_last_of(const CharT (&s)[N], size_type pos = npos) const noexcept(_nothrow()) { return find_last_of(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type find_last_of(P s, size_type pos = npos) const noexcept(_nothrow()) { return find_last_of(view_type(s), pos); }
        SGCL_INLINE_HOT size_type find_first_not_of(view_type s, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_first_not_of(s, pos); }); }
        SGCL_INLINE_HOT size_type find_first_not_of(CharT c, size_type pos = 0) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_first_not_of(c, pos); }); }
        template<size_t N> SGCL_INLINE_HOT size_type find_first_not_of(const CharT (&s)[N], size_type pos = 0) const noexcept(_nothrow()) { return find_first_not_of(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type find_first_not_of(P s, size_type pos = 0) const noexcept(_nothrow()) { return find_first_not_of(view_type(s), pos); }
        SGCL_INLINE_HOT size_type find_last_not_of(view_type s, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_last_not_of(s, pos); }); }
        SGCL_INLINE_HOT size_type find_last_not_of(CharT c, size_type pos = npos) const noexcept(_nothrow()) { return _with([&](view_type v) { return v.find_last_not_of(c, pos); }); }
        template<size_t N> SGCL_INLINE_HOT size_type find_last_not_of(const CharT (&s)[N], size_type pos = npos) const noexcept(_nothrow()) { return find_last_not_of(_array(s), pos); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT size_type find_last_not_of(P s, size_type pos = npos) const noexcept(_nothrow()) { return find_last_not_of(view_type(s), pos); }

        // The Unicode characters: the code points of a UTF-8 string
        // decoded as they are walked (sgcl::runes, a range over a slice
        // that holds the text), their count, the one at a byte position
        // with its width, and whether every sequence is valid. The count
        // of a UTF-16 text is its units less one for every surrogate
        // pair; a 32-bit text's units are its code points already.
        sgcl::runes runes() const noexcept(_nothrow()) requires (sizeof(CharT) == 1);

        size_type rune_count() const noexcept(_nothrow()) {
            return _with([](view_type v) -> size_type {
                if constexpr (sizeof(CharT) == 1) {
                    return utf8::count(_bytes_of(v));
                } else if constexpr (sizeof(CharT) == 2) {
                    size_type pairs = 0;
                    for (size_type i = 0; i + 1 < v.size(); ++i) {
                        bool pair = _high(v[i]) && _low(v[i + 1]);
                        pairs += pair;
                        i += pair;
                    }
                    return v.size() - pairs;
                } else {
                    return v.size();
                }
            });
        }

        SGCL_INLINE_HOT pair<char32_t, size_type> decode(size_type pos) const noexcept(_nothrow()) requires (sizeof(CharT) == 1) {
            return _with([&](view_type v) { return utf8::decode(_bytes_of(v), pos); });
        }

        SGCL_INLINE_HOT bool is_valid_utf8() const noexcept(_nothrow()) requires (sizeof(CharT) == 1) {
            return _with([](view_type v) { return utf8::valid(_bytes_of(v)); });
        }

        // A character as a code point: encoded into the text's units (the
        // bytes of UTF-8, one unit or a surrogate pair of UTF-16) and
        // searched as text. In a char32_t text the CharT overloads above
        // are these already. A value that is no code point (a surrogate,
        // past U+10FFFF) has no encoding and is in no such text: not the
        // U+FFFD it would be written as.
        SGCL_INLINE_HOT bool starts_with(char32_t c) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return utf8::valid(c) && starts_with(view_type(_encoded(c))); }
        SGCL_INLINE_HOT bool ends_with(char32_t c) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return utf8::valid(c) && ends_with(view_type(_encoded(c))); }
        SGCL_INLINE_HOT bool contains(char32_t c) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return utf8::valid(c) && find(view_type(_encoded(c))) != npos; }
        SGCL_INLINE_HOT size_type find(char32_t c, size_type pos = 0) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return utf8::valid(c) ? find(view_type(_encoded(c)), pos) : npos; }
        SGCL_INLINE_HOT size_type rfind(char32_t c, size_type pos = npos) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return utf8::valid(c) ? rfind(view_type(_encoded(c)), pos) : npos; }

        // A set of characters as code points: the position of the first
        // (last) character of the text that is (is not) in the set, walked
        // by code points; a backward search from `pos` starts with the
        // code point that begins at or before it, a forward one with the
        // first that begins at or after it. A char32_t is a set of one.
        SGCL_INLINE_HOT size_type find_first_of(std::u32string_view set, size_type pos = 0) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) {
            return _with([&](view_type v) { return _find_forward(v, _forward_start(v, pos), [&](char32_t c) { return set.find(c) != std::u32string_view::npos; }); });
        }

        SGCL_INLINE_HOT size_type find_first_not_of(std::u32string_view set, size_type pos = 0) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) {
            return _with([&](view_type v) { return _find_forward(v, _forward_start(v, pos), [&](char32_t c) { return set.find(c) == std::u32string_view::npos; }); });
        }

        SGCL_INLINE_HOT size_type find_last_of(std::u32string_view set, size_type pos = npos) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) {
            return _with([&](view_type v) { return _find_backward(v, pos, [&](char32_t c) { return set.find(c) != std::u32string_view::npos; }); });
        }

        SGCL_INLINE_HOT size_type find_last_not_of(std::u32string_view set, size_type pos = npos) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) {
            return _with([&](view_type v) { return _find_backward(v, pos, [&](char32_t c) { return set.find(c) == std::u32string_view::npos; }); });
        }

        SGCL_INLINE_HOT size_type find_first_of(char32_t c, size_type pos = 0) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return find_first_of(std::u32string_view(&c, 1), pos); }
        SGCL_INLINE_HOT size_type find_first_not_of(char32_t c, size_type pos = 0) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return find_first_not_of(std::u32string_view(&c, 1), pos); }
        SGCL_INLINE_HOT size_type find_last_of(char32_t c, size_type pos = npos) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return find_last_of(std::u32string_view(&c, 1), pos); }
        SGCL_INLINE_HOT size_type find_last_not_of(char32_t c, size_type pos = npos) const noexcept(_nothrow()) requires (!std::same_as<CharT, char32_t>) { return find_last_not_of(std::u32string_view(&c, 1), pos); }

        // Whether the two texts are the same letters in either case: by
        // the simple case folding of each code point, Go's EqualFold
        bool equal_fold(view_type s) const noexcept(_nothrow()) {
            return _with([&](view_type a) { return _equal_fold(a, s); });
        }

        template<size_t N>
        SGCL_INLINE_HOT bool equal_fold(const CharT (&s)[N]) const noexcept(_nothrow()) {
            return equal_fold(_array(s));
        }

        template<class P>
        requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT bool equal_fold(P s) const noexcept(_nothrow()) {
            return equal_fold(view_type(s));
        }

        // An int is no character: 'ż' in a UTF-8 source is a multi-character
        // literal of type int, which would be cut to its last byte. Write
        // U'ż' (a char32_t), or the character as text, "ż".
        bool starts_with(int) const = delete;
        bool ends_with(int) const = delete;
        bool contains(int) const = delete;
        size_type find(int, size_type = 0) const = delete;
        size_type rfind(int, size_type = npos) const = delete;
        size_type find_first_of(int, size_type = 0) const = delete;
        size_type find_last_of(int, size_type = npos) const = delete;
        size_type find_first_not_of(int, size_type = 0) const = delete;
        size_type find_last_not_of(int, size_type = npos) const = delete;

        // A null pointer is no text: nullptr and a literal 0 would reach the
        // view's const CharT* constructor and be read as a C string (in
        // C++20 std::string_view takes them), so every reader refuses them
        // at compile time, as the constructor does (DESIGN 985). Where an
        // int is refused already (a character's search), nullptr alone;
        // elsewhere nullptr and every integer (a literal 0, NULL), as
        // templates, so that {} still takes the view, as it did
        int compare(std::same_as<std::nullptr_t> auto) const = delete;
        int compare(std::integral auto) const = delete;
        int compare(size_type, size_type, std::same_as<std::nullptr_t> auto) const = delete;
        int compare(size_type, size_type, std::integral auto) const = delete;
        int compare(size_type, size_type, std::same_as<std::nullptr_t> auto, size_type, size_type) const = delete;
        int compare(size_type, size_type, std::integral auto, size_type, size_type) const = delete;
        bool starts_with(std::nullptr_t) const = delete;
        bool ends_with(std::nullptr_t) const = delete;
        bool contains(std::nullptr_t) const = delete;
        size_type find(std::nullptr_t, size_type = 0) const = delete;
        size_type rfind(std::nullptr_t, size_type = npos) const = delete;
        size_type find_first_of(std::nullptr_t, size_type = 0) const = delete;
        size_type find_last_of(std::nullptr_t, size_type = npos) const = delete;
        size_type find_first_not_of(std::nullptr_t, size_type = 0) const = delete;
        size_type find_last_not_of(std::nullptr_t, size_type = npos) const = delete;
        bool equal_fold(std::same_as<std::nullptr_t> auto) const = delete;
        bool equal_fold(std::integral auto) const = delete;

        // A std::string with the same characters: for the interfaces that
        // want one, and for building a new string
        SGCL_INLINE_HOT std::basic_string<CharT, Traits> str() const {
            return _with([](view_type v) { return std::basic_string<CharT, Traits>(v); });
        }

        // The comparisons, by the characters (char_traits' order: unsigned
        // bytes). The same type: the DESIGN 674 form, a template, so that
        // the class's own operator wins (string's non-member template is
        // more specialized; a character slice has no other: it derives no
        // mixin::comparable, so that these are its comparisons, DESIGN
        // 755); another text member: the full class over the
        // contract, a hidden friend on D, so that `string == name` has
        // one non-reversed candidate and the reversed one of the other
        // class's provider loses ([over.match.best]/2.8); the std texts: a
        // view, an array (to its first NUL or its end), a pointer, a
        // std::basic_string, each an exact match of its own so that nothing
        // converts to D and ties
        // The provider's own type against itself: always equal, what the
        // defaulted == or <=> of a class of the program compares its base
        // subobject by (DESIGN 674, MIXINS.md §7)
        template<class B> requires std::same_as<B, text>
        friend constexpr bool operator==(const B&, const B&) noexcept { return true; }
        template<class B> requires std::same_as<B, text>
        friend constexpr std::strong_ordering operator<=>(const B&, const B&) noexcept { return std::strong_ordering::equal; }
        template<class B> requires std::same_as<B, D>
        SGCL_INLINE_HOT friend bool operator==(const B& a, const B& b) noexcept(_nothrow()) { return a._with([&](view_type va) { return b._with([&](view_type vb) { return va == vb; }); }); }
        template<class B> requires std::same_as<B, D>
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const B& a, const B& b) noexcept(_nothrow()) { return a._with([&](view_type va) { return b._with([&](view_type vb) { return va <=> vb; }); }); }
        template<class B> requires (!std::same_as<B, D>) && detail::TextOf<B, CharT>
        SGCL_INLINE_HOT friend bool operator==(const D& a, const B& b) noexcept(_nothrow() && _nothrow_of<B>()) { return a._with([&](view_type va) { return _with_other(b, [&](view_type vb) { return va == vb; }); }); }
        template<class B> requires (!std::same_as<B, D>) && detail::TextOf<B, CharT>
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const D& a, const B& b) noexcept(_nothrow() && _nothrow_of<B>()) { return a._with([&](view_type va) { return _with_other(b, [&](view_type vb) { return va <=> vb; }); }); }
        SGCL_INLINE_HOT friend bool operator==(const D& a, view_type s) noexcept(_nothrow()) { return a._with([&](view_type v) { return v == s; }); }
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const D& a, view_type s) noexcept(_nothrow()) { return a._with([&](view_type v) { return v <=> s; }); }
        // nullptr and a literal 0 are no text (they would reach the view as
        // a null C string): an exact match of their own, deleted; != and
        // the reversed and relational forms are rewritten to these
        friend bool operator==(const D&, std::nullptr_t) = delete;
        friend std::strong_ordering operator<=>(const D&, std::nullptr_t) = delete;
        template<size_t N>
        SGCL_INLINE_HOT friend bool operator==(const D& a, const CharT (&s)[N]) noexcept(_nothrow()) { return a == _array(s); }
        template<size_t N>
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const D& a, const CharT (&s)[N]) noexcept(_nothrow()) { return a <=> _array(s); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT friend bool operator==(const D& a, P s) noexcept(_nothrow()) { return a == view_type(s); }
        template<class P> requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const D& a, P s) noexcept(_nothrow()) { return a <=> view_type(s); }
        // A std::basic_string converts to the view, to a string and to a text
        // slice alike: an exact match of its own keeps the comparison one
        template<class A>
        // rules-lint: ok a std::basic_string converts to a string, a slice and a view alike: an exact match keeps the comparison unambiguous (DESIGN 642)
        SGCL_INLINE_HOT friend bool operator==(const D& a, const std::basic_string<CharT, Traits, A>& s) noexcept(_nothrow()) { return a == view_type(s); }
        template<class A>
        // rules-lint: ok a std::basic_string converts to a string, a slice and a view alike: an exact match keeps the order unambiguous (DESIGN 642)
        SGCL_INLINE_HOT friend std::strong_ordering operator<=>(const D& a, const std::basic_string<CharT, Traits, A>& s) noexcept(_nothrow()) { return a <=> view_type(s); }

        // Public, as every provider's: an aggregate class of the program
        // initializes its base with braces (`name{{}, …}`), which asks for an
        // accessible destructor; nothing is destroyed through the provider
        ~text() = default;

    protected:
        text(const text&) = default;
        text& operator=(const text&) = default;

        // An array of characters as a view: to its first NUL or its end
        template<size_t N>
        SGCL_INLINE_HOT static constexpr view_type _array(const CharT (&s)[N]) noexcept {
            return detail::array_text<CharT, Traits>(s);
        }

        // The characters as bytes, for the UTF-8 primitives (a char8_t
        // string is bytes too): of stable characters, for the class's own
        // methods (string's and slice's trims and pieces)
        SGCL_INLINE_HOT std::string_view _bytes() const noexcept requires (sizeof(CharT) == 1 && stable()) {
            return _bytes_of(_self().as_string_view());
        }

        // The white space of trim() and fields(): the first position at or
        // after pos that is (is not) a Unicode white-space character, or
        // npos; a code point at a time in a UTF-8 string, a unit in a wide
        // one. For the class's own methods, over stable characters
        SGCL_INLINE_HOT size_type _find_space(size_type pos, bool space) const noexcept requires (stable()) {
            return _find_space(_self().as_string_view(), pos, space);
        }

        // The end of the text without its trailing white space: one past
        // the last character that is not white space, 0 for none
        SGCL_INLINE_HOT size_type _end_without_spaces() const noexcept requires (stable()) {
            return _end_without_spaces(_self().as_string_view());
        }

        // The units of the code point at i: what split("") hands out
        SGCL_INLINE_HOT size_type _width_at(size_type i) const noexcept requires (stable()) {
            return _width_at(_self().as_string_view(), i);
        }

        // What a trim keeps of the text, the positions [from, to) for the
        // class's own trims (string's and a text slice's, which make their
        // piece of them): without white space (Unicode's), without the
        // characters of `chars`, or without the code points of `set`, at
        // the ends `ends` names; {0, 0} when nothing is left
        SGCL_INLINE_HOT detail::TrimRange _trimmed(detail::TrimEnds ends) const noexcept requires (stable()) {
            const view_type v = _self().as_string_view();
            size_type from = 0;
            if (ends != detail::TrimEnds::Right) {
                from = _find_space(v, 0, false);
                if (from == npos) {
                    return {0, 0};
                }
            }
            return {from, ends == detail::TrimEnds::Left ? v.size() : _end_without_spaces(v)};
        }

        SGCL_INLINE_HOT detail::TrimRange _trimmed(detail::TrimEnds ends, view_type chars) const noexcept requires (stable()) {
            const view_type v = _self().as_string_view();
            size_type from = 0;
            if (ends != detail::TrimEnds::Right) {
                from = v.find_first_not_of(chars);
                if (from == npos) {
                    return {0, 0};
                }
            }
            size_type to = v.size();
            if (ends != detail::TrimEnds::Left) {
                const size_type last = v.find_last_not_of(chars);
                to = last == npos ? 0 : last + 1;
            }
            return {from, to};
        }

        SGCL_INLINE_HOT detail::TrimRange _trimmed(detail::TrimEnds ends, std::u32string_view set) const noexcept requires (stable() && !std::same_as<CharT, char32_t>) {
            const D& d = _self();
            size_type from = 0;
            if (ends != detail::TrimEnds::Right) {
                from = d.find_first_not_of(set);
                if (from == npos) {
                    return {0, 0};
                }
            }
            size_type to = d.as_string_view().size();
            if (ends != detail::TrimEnds::Left) {
                const size_type last = d.find_last_not_of(set);
                to = last == npos ? 0 : last + _width_at(last);
            }
            return {from, to};
        }

        // Without `prefix` at the start, `suffix` at the end, when it is
        // there; the whole text when it is not
        SGCL_INLINE_HOT detail::TrimRange _without_prefix(view_type prefix) const noexcept requires (stable()) {
            const view_type v = _self().as_string_view();
            return {v.starts_with(prefix) ? prefix.size() : 0, v.size()};
        }

        SGCL_INLINE_HOT detail::TrimRange _without_suffix(view_type suffix) const noexcept requires (stable()) {
            const view_type v = _self().as_string_view();
            return {0, v.ends_with(suffix) ? v.size() - suffix.size() : v.size()};
        }

        // The same, over a view
        static size_type _find_space(view_type v, size_type pos, bool space) noexcept {
            if constexpr (sizeof(CharT) == 1) {
                return _find_forward(v, pos, [&](char32_t c) { return unicode::is_space(c) == space; });
            } else {
                for (size_type i = pos; i < v.size(); ++i) {
                    if (unicode::is_space(char32_t(v[i])) == space) {
                        return i;
                    }
                }
                return npos;
            }
        }

        static size_type _end_without_spaces(view_type v) noexcept {
            if constexpr (sizeof(CharT) == 1) {
                auto at = _find_backward(v, npos, [](char32_t c) { return !unicode::is_space(c); });
                return at == npos ? 0 : at + utf8::decode(_bytes_of(v), at).second;
            } else {
                size_type i = v.size();
                while (i > 0 && unicode::is_space(char32_t(v[i - 1]))) {
                    --i;
                }
                return i;
            }
        }

        // The first position at or after pos whose code point satisfies
        // pred, walking forward; the last one at or before pos, backward,
        // from the code point that begins at or before pos and covers it
        template<class Pred>
        static size_type _find_forward(view_type v, size_type pos, Pred pred) noexcept requires (!std::same_as<CharT, char32_t>) {
            if constexpr (sizeof(CharT) == 1) {
                auto b = _bytes_of(v);
                for (size_type i = pos; i < b.size();) {
                    auto [c, n] = utf8::decode(b, i);
                    if (pred(c)) {
                        return i;
                    }
                    i += n;
                }
            } else {
                for (size_type i = pos; i < v.size();) {
                    auto [c, n] = _decode(v, i);
                    if (pred(c)) {
                        return i;
                    }
                    i += n;
                }
            }
            return npos;
        }

        template<class Pred>
        static size_type _find_backward(view_type v, size_type pos, Pred pred) noexcept requires (!std::same_as<CharT, char32_t>) {
            auto size = v.size();
            if (size == 0) {
                return npos;
            }
            size_type end = size;
            if (pos < size) {
                auto start = _start_of(v, pos);
                auto n = _decode(v, start).second;
                end = start + n > pos ? start + n : pos + 1;
            }
            if constexpr (sizeof(CharT) == 1) {
                auto b = _bytes_of(v);
                while (end > 0) {
                    auto [c, n] = utf8::decode_last(b, end);
                    end -= n;
                    if (pred(c)) {
                        return end;
                    }
                }
            } else {
                while (end > 0) {
                    auto [c, n] = _decode_last(v, end);
                    end -= n;
                    if (pred(c)) {
                        return end;
                    }
                }
            }
            return npos;
        }

        // The code point at i and the units it takes: a UTF-8 sequence, a
        // UTF-16 unit or surrogate pair, a unit of a 32-bit text;
        // {replacement, 1} for a unit that does not begin a valid one
        SGCL_INLINE_HOT static pair<char32_t, size_type> _decode(view_type v, size_type i) noexcept requires (!std::same_as<CharT, char32_t>) {
            if constexpr (sizeof(CharT) == 1) {
                return utf8::decode(_bytes_of(v), i);
            } else if constexpr (sizeof(CharT) == 2) {
                if (_high(v[i]) && i + 1 < v.size() && _low(v[i + 1])) {
                    return {_pair(v[i], v[i + 1]), 2};
                }
                return {_low(v[i]) || _high(v[i]) ? utf8::replacement : char32_t(char16_t(v[i])), 1};
            } else {
                return {char32_t(v[i]), 1};
            }
        }

        // The code point of UTF-16 units that covers i, where it starts and
        // its units: a surrogate pair whose either half is at i, else the
        // unit at i as its own value (a lone surrogate too, not U+FFFD)
        struct _covering_point {
            char32_t c;
            size_type start;
            size_type width;
        };

        // Where units a[i] and s[i] that differ end as halves of the same
        // letter in either case: the last unit of the pair (U+10400 and
        // U+10428 differ in the low half), else npos. The code points that
        // cover i on each side must start and end together. A surrogate
        // maps to nothing, so the units before i are equal where they are
        // surrogates and the two texts pair them alike; a lone surrogate
        // is its own value, equal only to itself. Not inlined: the loop of
        // equal_fold keeps its registers for the units
        SGCL_NOINLINE static size_type _folded_pair_end(view_type a, view_type s, size_type i) noexcept requires (sizeof(CharT) == 2) {
            auto [ca, at, wa] = _covering(a, i);
            auto [cb, bt, wb] = _covering(s, i);
            if (at == bt && wa == wb && unicode::equal_fold(ca, cb)) {
                return at + wa - 1;
            }
            return npos;
        }

        SGCL_INLINE_HOT static _covering_point _covering(view_type v, size_type i) noexcept requires (sizeof(CharT) == 2) {
            if (_low(v[i]) && i > 0 && _high(v[i - 1])) {
                return {_pair(v[i - 1], v[i]), i - 1, 2};
            }
            if (_high(v[i]) && i + 1 < v.size() && _low(v[i + 1])) {
                return {_pair(v[i], v[i + 1]), i, 2};
            }
            return {char32_t(v[i]), i, 1};
        }

        // The last code point of [0, end) and the units it takes
        SGCL_INLINE_HOT static pair<char32_t, size_type> _decode_last(view_type v, size_type end) noexcept requires (!std::same_as<CharT, char32_t>) {
            if constexpr (sizeof(CharT) == 1) {
                return utf8::decode_last(_bytes_of(v), end);
            } else if constexpr (sizeof(CharT) == 2) {
                if (end >= 2 && _low(v[end - 1]) && _high(v[end - 2])) {
                    return {_pair(v[end - 2], v[end - 1]), 2};
                }
                return {_low(v[end - 1]) || _high(v[end - 1]) ? utf8::replacement : char32_t(char16_t(v[end - 1])), 1};
            } else {
                return {char32_t(v[end - 1]), 1};
            }
        }

        // Where a forward search from pos starts: pos, or the end of the
        // code point that covers it when pos cuts one (a continuation byte,
        // the low half of a surrogate pair), so that no position inside a
        // code point is an answer
        SGCL_INLINE_HOT static size_type _forward_start(view_type v, size_type pos) noexcept requires (!std::same_as<CharT, char32_t>) {
            if (pos == 0 || pos >= v.size()) {
                return pos;
            }
            auto start = _start_of(v, pos);
            if (start == pos) {
                return pos;
            }
            auto end = start + _decode(v, start).second;
            return end > pos ? end : pos;
        }

        // The first unit of the code point the unit at pos is part of: the
        // lead byte before continuation bytes, the high surrogate before a
        // low one
        static size_type _start_of(view_type v, size_type pos) noexcept requires (!std::same_as<CharT, char32_t>) {
            if constexpr (sizeof(CharT) == 1) {
                auto b = _bytes_of(v);
                for (size_type k = 1; k < utf8::max_width && pos > 0 && !utf8::starts_rune(b[pos]); ++k) {
                    --pos;
                }
                return pos;
            } else if constexpr (sizeof(CharT) == 2) {
                return pos > 0 && _low(v[pos]) && _high(v[pos - 1]) ? pos - 1 : pos;
            } else {
                return pos;
            }
        }

        SGCL_INLINE_HOT static size_type _width_at(view_type v, size_type i) noexcept {
            if constexpr (std::same_as<CharT, char32_t>) {
                return 1;
            } else {
                return _decode(v, i).second;
            }
        }

        SGCL_INLINE_HOT static constexpr bool _high(CharT u) noexcept {
            return (char32_t(u) & 0xFFFFFC00u) == 0xD800u && sizeof(CharT) == 2;
        }

        SGCL_INLINE_HOT static constexpr bool _low(CharT u) noexcept {
            return (char32_t(u) & 0xFFFFFC00u) == 0xDC00u && sizeof(CharT) == 2;
        }

        SGCL_INLINE_HOT static constexpr char32_t _pair(CharT high, CharT low) noexcept {
            return 0x10000 + ((char32_t(high) - 0xD800) << 10) + (char32_t(low) - 0xDC00);
        }

        // The text a code point is searched as: the units of its encoding
        // (UTF-8 bytes, UTF-16 units), a view of them for the length of
        // the expression that made it
        struct _encoded {
            std::conditional_t<sizeof(CharT) == 1, utf8::encoded, detail::WideEncoded<CharT>> e;
            SGCL_INLINE_HOT constexpr _encoded(char32_t c) noexcept : e(c) {}
            SGCL_INLINE_HOT operator view_type() const noexcept {
                if constexpr (sizeof(CharT) == 1) {
                    return view_type(reinterpret_cast<const CharT*>(e.bytes), e.size);
                } else {
                    return view_type(e.units, e.size);
                }
            }
        };

    private:
        SGCL_INLINE_HOT const D& _self() const noexcept {
            return static_cast<const D&>(*this);
        }

        // Whether reading the class's text can throw: a view and an own
        // slice cannot; a string the class builds throws what its
        // as_string() throws (a function: asked only when a member is
        // named, with D complete)
        static constexpr bool _nothrow() noexcept {
            return stable() || noexcept(std::declval<const D&>().as_string());
        }

        // Whether reading another member's text can throw, by the form
        // _with_other reads: a view never; else what its as_slice()
        // declares (a class's own, or its provider's, which builds a string
        // of a text built per call); else what its as_string() declares
        template<class B>
        static constexpr bool _nothrow_of() noexcept {
            if constexpr (has_view<B>) {
                return true;
            } else if constexpr (requires(const B& b) { b.as_slice(); }) {
                return noexcept(std::declval<const B&>().as_slice());
            } else {
                return noexcept(std::declval<const B&>().as_string());
            }
        }

        // What the class's text is held in for an operation: the view
        // itself, the own slice (three words, its owner), or the string the
        // class builds; and the operation run over a view of it, which lives
        // for the call. The type is deduced from the body on purpose: a
        // trailing type would ask about D's members while D is
        // still incomplete (the provider is its base)
        SGCL_INLINE_HOT auto _text() const noexcept(_nothrow()) {
            if constexpr (has_view<D>) {
                return _self().as_string_view();
            } else if constexpr (own_slice<D>()) {
                return _self().as_slice();
            } else {
                return _self().as_string();
            }
        }

        template<class F>
        SGCL_INLINE_HOT std::invoke_result_t<F&, view_type> _with(F f) const noexcept(_nothrow() && std::is_nothrow_invocable_v<F&, view_type>) {
            auto t = _text();
            return f(_view(t));
        }

        // Another text member, read the same way: its view, else its slice,
        // else the string it builds; noexcept where that form is
        template<class B, class F>
        SGCL_INLINE_HOT static std::invoke_result_t<F&, view_type> _with_other(const B& b, F f) noexcept(_nothrow_of<B>() && std::is_nothrow_invocable_v<F&, view_type>) {
            if constexpr (has_view<B>) {
                return f(b.as_string_view());
            } else if constexpr (requires { b.as_slice(); }) {
                auto s = b.as_slice();
                return f(_view(s));
            } else {
                auto s = b.as_string();
                return f(_view(s));
            }
        }

        SGCL_INLINE_HOT static view_type _view(view_type v) noexcept {
            return v;
        }

        template<class U>
        SGCL_INLINE_HOT static view_type _view(const slice<U>& s) noexcept {
            return view_type(s.data(), s.size());
        }

        SGCL_INLINE_HOT static view_type _view(const string_type& s) noexcept {
            return view_type(s.data(), s.size());
        }

        // The characters of a one-byte text as bytes
        SGCL_INLINE_HOT static std::string_view _bytes_of(view_type v) noexcept requires (sizeof(CharT) == 1) {
            return std::string_view(reinterpret_cast<const char*>(v.data()), v.size());
        }

        static bool _equal_fold(view_type a, view_type s) noexcept {
            if constexpr (sizeof(CharT) == 1) {
                auto ab = _bytes_of(a);
                auto b = std::string_view(reinterpret_cast<const char*>(s.data()), s.size());
                size_type i = 0, j = 0;
                while (i < ab.size() && j < b.size()) {
                    // While both sides are ASCII the fold is one mask a
                    // byte: no decoding, no table, and the letters are
                    // the only bytes it touches
                    while (i < ab.size() && j < b.size()
                           && uint8_t(ab[i]) < 0x80 && uint8_t(b[j]) < 0x80) {
                        uint8_t x = uint8_t(ab[i]), y = uint8_t(b[j]);
                        x = uint8_t(x + (uint8_t(x - 'A') < 26 ? 32 : 0));
                        y = uint8_t(y + (uint8_t(y - 'A') < 26 ? 32 : 0));
                        if (x != y) {
                            return false;
                        }
                        ++i;
                        ++j;
                    }
                    if (i >= ab.size() || j >= b.size()) {
                        break;
                    }
                    // An ill-formed byte equals only itself: the decoder
                    // marks it as a value past every code point, which
                    // folds to nothing, so no test of U+FFFD is in the
                    // loop and valid text runs the loop it always did
                    auto [ca, na] = utf8::_decode<true>(ab, i);
                    auto [cb, nb] = utf8::_decode<true>(b, j);
                    if (!unicode::equal_fold(ca, cb)) {
                        return false;
                    }
                    i += na;
                    j += nb;
                }
                return i == ab.size() && j == b.size();
            } else {
                if (a.size() != s.size()) {
                    return false;
                }
                for (size_type i = 0; i < a.size(); ++i) {
                    // An equal unit needs no fold (the fold is a call)
                    if (a[i] != s[i] && !unicode::equal_fold(char32_t(a[i]), char32_t(s[i]))) {
                        if constexpr (sizeof(CharT) == 2) {
                            // Units that differ may be halves of surrogate
                            // pairs: asked out of the loop, which stays the
                            // loop of units it was before pairs were mapped
                            i = _folded_pair_end(a, s, i);
                            if (i != npos) {
                                continue;
                            }
                        }
                        return false;
                    }
                }
                return true;
            }
        }
    };
}
