//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_TYPE_VISIBLE

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/unicode_tables.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/detail/from_range.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/hash_bytes.h>
#include <sgcl/core/detail/string_data.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/family.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/utf8.h>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <charconv>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <iosfwd>
#include <iterator>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // An immutable string on the managed heap, one word: a pointer to an
    // object holding the length, the characters and a terminator, and the
    // hash once asked for, of exactly that size (detail/string_data.h).
    // What a string is in Java and Go rather than in C++: made once,
    // never modified, shared by copying the word, compared and hashed by
    // its contents, reclaimed by the collector, no destructor (the sweep
    // frees the slot and nothing runs), no reference count. Copying one
    // between managed objects costs a word and the barrier, wherever it
    // is long; a std::string past its small buffer costs an allocation
    // per copy and a free per destruction, in the sweep. Creating one
    // costs a managed allocation (README: Allocation), where a
    // std::string of a few characters costs none: a string is for text
    // that is kept, shared and compared, not for a scratch buffer, which
    // std::string remains. No small-string optimization: the word is the
    // whole of it, and the empty string is null.
    // The interface is the read side of std::string (and all of
    // std::string_view, as mixin::text, core/mixin/text.h, shared with
    // slice<const CharT>): size, data, c_str, [], at, front, back, the
    // iterators, compare, starts_with, ends_with, contains, the finds,
    // substr (a new string), the comparisons and <=> with a string, a
    // std view or a literal, operator+ (a new string), std::hash
    // (computed once, kept in the object), operator<<, conversions to a
    // std view and to std::string; the constructors from a literal, a
    // std view, a std::string, a range, (n, ch); no mutation, no capacity.
    // A piece of the string that holds it is a slice (slice.h, as_slice):
    // what split and fields hand out, and what a string is made of again
    // without a copy when the slice is the whole of one. Past
    // std::string, what the strings of Go and Java have, each a new
    // string (or the same object when nothing changes): split and fields
    // (a range of slices, the class pieces), join, trim, trim_left,
    // trim_right, trim_prefix, trim_suffix, replace, repeat, to_lower,
    // to_upper. The word is a tracked_ptr, so a string lives where one
    // may: on a stack or in a managed object.
    // The length is kept in 32 bits: a string holds up to 4 G characters.
    namespace detail {
        // A string over the word of its object, for the library's own
        // structures that keep a string's object by its address (an
        // atomic<string> loads one, an intern pool finds one through a
        // weak pointer): the word is the object's start, as the maker
        // returned it, nothing else
        struct StringAccess {
            template<class S>
            SGCL_INLINE_HOT static S over(const tracked_ptr<const void>& word) noexcept {
                return S(word);
            }

            // The same into a string there is: one store of the word, no
            // string made and dropped (intern's lookup, which locks an
            // entry into the string it hands out)
            template<class S>
            SGCL_INLINE_HOT static void assign(S& s, const tracked_ptr<const void>& word) noexcept {
                s._word = word;
            }

            // A string of `n` characters that `fill(CharT* chars)` writes
            // in place, and one of at most `bound` whose fill returns how
            // many it wrote (StringMaker::make_bounded: one object, each
            // character written once): the library's builders that know
            // their size, or a bound of it
            template<class S, class Fill>
            SGCL_INLINE_HOT static S filled(size_t n, Fill&& fill) {
                return S::_filled(n, std::forward<Fill>(fill));
            }

            template<class S, class Fill>
            SGCL_INLINE_HOT static S bounded(size_t bound, Fill&& fill) {
                return S::_bounded(bound, std::forward<Fill>(fill));
            }

            // The two steps of bounded, for a writing that waits (a read in
            // a task): the object with room for `bound` characters, then
            // the string of the first `used` of them
            template<class S>
            struct Unfilled {
                unique_ptr<void> slot;
                typename S::value_type* chars = nullptr;
                size_t bound = 0;
            };

            template<class S>
            SGCL_INLINE_HOT static Unfilled<S> unfilled(size_t bound) {
                Unfilled<S> u;
                u.bound = bound;
                if (bound) {
                    u.slot = StringMaker::make_unfilled<typename S::value_type>(bound, u.chars);
                }
                return u;
            }

            // A string of an unfilled object its builder sealed
            // (StringMaker::seal): the slot released straight into the
            // string's word, with no word made between (StringBuilder)
            template<class S>
            SGCL_INLINE_HOT static S adopt(unique_ptr<void>&& slot) noexcept {
                return S(SealedSlot(), std::move(slot));
            }

            template<class S>
            SGCL_INLINE_HOT static S finish(Unfilled<S>&& u, size_t used) noexcept {
                if (!u.bound) {
                    return S();
                }
                return S(StringMaker::finish<typename S::value_type>(std::move(u.slot), u.bound, used));
            }
        };
    }

    template<class CharT, class Traits = std::char_traits<CharT>>
    class basic_string
    : public mixin::text<basic_string<CharT, Traits>, CharT, Traits> {
        static_assert(sizeof(detail::StringHeader) % sizeof(CharT) == 0, "the header is a whole number of characters");

        using Maker = detail::StringMaker;
        using Word = typename Maker::Word;
        static constexpr size_t HeaderChars = sizeof(detail::StringHeader) / sizeof(CharT);

    public:
        using traits_type = Traits;
        using value_type = CharT;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using reference = const CharT&;
        using const_reference = const CharT&;
        using pointer = const CharT*;
        using const_pointer = const CharT*;
        using iterator = const CharT*;
        using const_iterator = const CharT*;
        using reverse_iterator = std::reverse_iterator<const_iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        // The iterator of the kind K begin<K>() walks: iterator for the
        // default kind, runes::iterator for char32_t on a string of bytes
        template<class K = CharT>
        using basic_iterator = detail::TextIterator<K, const CharT>;
        using view_type = basic_string_view<CharT, Traits>;   // sgcl/core/aliases.h
        using slice_type = slice<const CharT>;   // a piece of this string that holds it
        // The families (DESIGN 744): a string of char is text (and so bytes)
        // and a contiguous range of char; the wide strings are contiguous
        // ranges of their units, no text of the family (UTF-8 is the
        // library's text), with the provider's read side and operators
        using families = std::conditional_t<std::is_same_v<CharT, char> && std::is_same_v<Traits, std::char_traits<char>>,
            sgcl::families<family::text, family::contiguous<char>>, sgcl::families<family::contiguous<CharT>>>;

        static constexpr size_type npos = view_type::npos;

        class pieces;   // what split and fields return: a range of slices, below

        // The constructors: from what a std::string is made of, the
        // characters copied once into the string's object. The empty
        // string allocates nothing.
        constexpr basic_string() noexcept = default;

        constexpr basic_string(std::nullptr_t) = delete;

        // From an array of characters (a literal): up to its first NUL or
        // its end, whichever comes first — an array filled to the brim has
        // no NUL and is not read past its end. From a pointer (CharT* or
        // const CharT*, no other pointer converts): up to its NUL, a null
        // pointer the empty string. Of the pair, the
        // array's overload is the better match, so an array never decays
        // into the pointer's strlen
        template<size_t N>
        SGCL_INLINE_HOT basic_string(const CharT (&s)[N])
        : basic_string(detail::array_text<CharT, Traits>(s)) {
        }

        template<class P>
        requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT basic_string(P s)
        : basic_string(s ? view_type(s) : view_type()) {
        }

        SGCL_INLINE_HOT basic_string(const CharT* s, size_type n)
        : basic_string(view_type(s, n)) {
        }

        // From a view: explicit, as std::string's is (DESIGN 985), so the
        // copy of text that has no owner is spelled at the call, string(sv),
        // and a view never becomes a string unseen (a hook's zeroed secret
        // given to a lambda taking const string&); the assignment from a
        // view stays, as std's
        SGCL_INLINE_HOT explicit basic_string(view_type s)
        : _word(s.empty() ? Word() : Maker::make(s)) {
        }

        // From a std::basic_string: the characters copied, implicitly (the
        // one place a std string enters the library's text)
        template<class A>
        // rules-lint: ok the one place a std::string enters a string (RULES 4 Types: the constructors of sgcl types)
        SGCL_INLINE_HOT basic_string(const std::basic_string<CharT, Traits, A>& s)
        : basic_string(view_type(s)) {
        }

        // From any other type a string_view is made of (a type of the
        // program's that converts to a view), as std::string does: explicit;
        // a text of the family has the constructor below instead
        template<class V>
        requires std::is_convertible_v<const V&, view_type> && (!std::is_convertible_v<const V&, const CharT*>) && (!std::is_same_v<std::remove_cvref_t<V>, basic_string>)
              && (!detail::IsStdString<std::remove_cvref_t<V>>) && (!detail::TextMember<V>)
        SGCL_INLINE_HOT explicit basic_string(const V& v)
        : basic_string(view_type(v)) {
        }

        // From any text of the library or of the program (family::text,
        // DESIGN 744), implicitly: its own string where it has as_string()
        // (a string: itself, one word; a slice of the whole of a string: the
        // same object; else what the class builds), else a string of its
        // slice (the same object for the whole of a string, a copy of a
        // piece). A string and a text slice have constructors of their own
        template<class X>
        requires std::is_same_v<CharT, char> && detail::TextMember<X>
              && (!std::is_same_v<X, basic_string>) && (!std::is_same_v<X, slice_type>)
        SGCL_INLINE_HOT basic_string(const X& x) noexcept(noexcept(_text_word(x)))
        : _word(_text_word(x)) {
        }

        SGCL_INLINE_HOT basic_string(size_type n, CharT c)
        : _word(Maker::template make_filled<CharT>(n, [&](CharT* chars) { std::fill_n(chars, n, c); })) {
        }

        template<std::input_iterator It>
        SGCL_INLINE_HOT basic_string(It first, It last)
        : basic_string(std::basic_string<CharT, Traits>(first, last)) {
        }

        // A forward range is counted first and written in place
        template<std::forward_iterator It>
        SGCL_INLINE_HOT basic_string(It first, It last)
        : _word(Maker::template make_filled<CharT>(size_t(std::distance(first, last)), [&](CharT* chars) { std::copy(first, last, chars); })) {
        }

        SGCL_INLINE_HOT basic_string(std::initializer_list<CharT> il)
        : basic_string(view_type(il.begin(), il.size())) {
        }

        // From a range of characters (a view of them, a vector<char>), as
        // C++23's from_range, its one form (DESIGN 1021, 1025): text is
        // copied by the constructors above, never through this one. The end
        // may be a sentinel; a forward range is counted first and written in
        // place
        template<detail::CompatibleRange<CharT> R> SGCL_INLINE_HOT basic_string(from_range_t, R&& r) : _word(_range_word(std::ranges::begin(r), std::ranges::end(r))) {}

        // From a slice, implicitly: the string's own object when the slice
        // is the whole of a string (no copy), a new string of the
        // characters otherwise (a piece of a string, a slice of anything
        // else)
        SGCL_INLINE_HOT basic_string(const slice_type& v)
        : _word(_whole_string(v) ? Word(v.owner()) : (v.empty() ? Word() : Maker::make(v.as_string_view()))) {
        }

        // From bytes — a member of family::bytes that is not a text (a slice
        // of bytes, a vector<byte>, an array<byte, N>, a class of the
        // program), or a span of bytes read for the call: the keep pair of
        // bytes (RULES 4 "Bytes and elements in") — as the same bytes taken
        // for characters: what a decryption, a decoding or a file read gave
        // back, when it is text. Nothing checks that they are UTF-8
        // (txt::decode with the strict policy does that). Explicit, since
        // bytes are not always text: string text(opened)
        template<class B>
        requires (sizeof(CharT) == 1) && detail::ListsFamilies<B> && req::declares<B, family::bytes> && (!detail::TextMember<B>)
        SGCL_INLINE_HOT explicit basic_string(const B& bytes)
        : basic_string(_bytes_view(bytes.as_span())) {
        }

        // An expected of such an object, passed whole
        // (string(io::read_file(p))), is taken as its value: copied as the
        // object is; without a value, bad_expected_access<E> with the error's
        // message, as string(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires (sizeof(CharT) == 1) && detail::ListsFamilies<B> && req::declares<B, family::bytes> && (!detail::TextMember<B>)
        explicit basic_string(const expected<B, E>& bytes)
        : basic_string(bytes.value()) {
        }

        SGCL_INLINE_HOT explicit basic_string(span<const byte> bytes) requires (sizeof(CharT) == 1)
        : basic_string(_bytes_view(bytes)) {
        }

        basic_string(const basic_string&) noexcept = default;
        basic_string(basic_string&&) noexcept = default;

        basic_string& operator=(const basic_string&) noexcept = default;
        basic_string& operator=(basic_string&&) noexcept = default;

        template<size_t N>
        SGCL_INLINE_HOT basic_string& operator=(const CharT (&s)[N]) {
            return *this = basic_string(s);
        }

        template<class P>
        requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
        SGCL_INLINE_HOT basic_string& operator=(P s) {
            return *this = basic_string(s);
        }

        SGCL_INLINE_HOT basic_string& operator=(view_type s) {
            return *this = basic_string(s);
        }

        template<class V>
        requires std::is_convertible_v<const V&, view_type> && (!std::is_convertible_v<const V&, const CharT*>) && (!std::is_same_v<std::remove_cvref_t<V>, basic_string>)
        SGCL_INLINE_HOT basic_string& operator=(const V& v) {
            return *this = basic_string(v);
        }

        // The characters, terminated; the empty string's are a terminator
        SGCL_INLINE_HOT const CharT* data() const noexcept {
            return _word ? _chars() : &_empty;
        }

        SGCL_INLINE_HOT const CharT* c_str() const noexcept {
            return data();
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return _word ? _header()->size : 0;
        }

        SGCL_INLINE_HOT size_type length() const noexcept {
            return size();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return !_word;
        }

        SGCL_INLINE_HOT static constexpr size_type max_size() noexcept {
            return UINT32_MAX;
        }

        // The string as a slice that holds the object (slice.h): the
        // whole of it, or the characters [pos, pos + n), shared, nothing
        // copied; an empty piece has no owner and keeps nothing alive, as
        // every piece of a string and of a text slice (DESIGN 1025)
        SGCL_INLINE_HOT slice_type as_slice() const noexcept {
            return sgcl::detail::SliceAccess::held(_word, data(), data() + size());
        }

        SGCL_INLINE_HOT slice_type as_slice(size_type pos, size_type n = npos) const {
            if (pos > size()) {
                throw out_of_range("sgcl::basic_string::as_slice");
            }
            return _part(pos, pos + std::min(n, size() - pos));
        }

        // The string as a string (family::text's as_string()): itself, the
        // handle copied, one word, the same object
        SGCL_INLINE_HOT basic_string as_string() const noexcept {
            return *this;
        }

        // The characters as the std view, which lives as long as the string
        // (family::text's optional as_string_view(), read by mixin::text
        // instead of a copy)
        SGCL_INLINE_HOT view_type as_string_view() const noexcept {
            return view_type(data(), size());
        }

        SGCL_INLINE_HOT operator slice_type() const noexcept {
            return as_slice();
        }

        SGCL_INLINE_HOT const CharT& operator[](size_type i) const noexcept {
            assert(i <= size());
            return data()[i];
        }

        SGCL_INLINE_HOT const CharT& front() const noexcept {
            assert(!empty());
            return data()[0];
        }

        SGCL_INLINE_HOT const CharT& back() const noexcept {
            assert(!empty());
            return data()[size() - 1];
        }

        // The iterators: the characters, const CharT*. A string of bytes
        // (char, char8_t: UTF-8) has a second kind, begin<char32_t>(): its
        // code points decoded as they are walked (runes::iterator,
        // bidirectional; the same iterator runes() hands out), DESIGN 716
        template<class K = CharT>
        requires std::same_as<K, CharT> || (detail::HasRunes<CharT> && std::same_as<K, char32_t>)
        SGCL_INLINE_HOT basic_iterator<K> begin() const noexcept {
            if constexpr (std::same_as<K, CharT>) {
                return data();
            } else {
                return detail::TextIteratorOf<K, const CharT>::at(std::string_view(reinterpret_cast<const char*>(data()), size()), 0);
            }
        }

        template<class K = CharT>
        requires std::same_as<K, CharT> || (detail::HasRunes<CharT> && std::same_as<K, char32_t>)
        SGCL_INLINE_HOT basic_iterator<K> end() const noexcept {
            if constexpr (std::same_as<K, CharT>) {
                return data() + size();
            } else {
                return detail::TextIteratorOf<K, const CharT>::at(std::string_view(reinterpret_cast<const char*>(data()), size()), size());
            }
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept { return begin(); }
        SGCL_INLINE_HOT const_iterator cend() const noexcept { return end(); }
        SGCL_INLINE_HOT const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }
        SGCL_INLINE_HOT const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }
        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept { return rbegin(); }
        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept { return rend(); }

        // The characters [pos, pos + n), `n` cut to the size: a slice of
        // this string's object, nothing copied (string(s.substr(...)) for
        // a string of its own)
        SGCL_INLINE_HOT slice_type substr(size_type pos = 0, size_type n = npos) const {
            if (pos > size()) {
                throw out_of_range("sgcl::basic_string::substr");
            }
            return _part(pos, pos + std::min(n, size() - pos));
        }

        // The pieces between the occurrences of `sep`, in order: an empty
        // piece where two separators meet or one ends the string; the
        // whole string when `sep` does not occur; every character on its
        // own for an empty `sep` (a code point a piece, as Go's Split with
        // ""); no piece for an empty string. With `max_parts`, at most that
        // many, the last holding the rest of the string; 0 is no limit.
        // The separator is a text (a string, a slice, a literal, a view, a
        // std::string) or a character. A range of slices of this string
        // (the class `pieces`, below), computed as it is walked: nothing is
        // copied, `for (string_slice piece : s.split(','))` allocates
        // nothing, and a container of strings is built from it when the
        // pieces are to be kept: `vector<string> parts(from_range, s.split(','))`.
        // The separator is kept (it lives in the pieces object), so it is
        // taken as kept text is, `const basic_string&` (RULES 4, Text in;
        // DESIGN 962, 1025): a string's own object shared, one word; a
        // slice, a std::string, a text of the family or a pointer made a
        // string once at the call; a std::string_view only as `string(sv)`
        SGCL_INLINE_HOT pieces split(const basic_string& sep, size_type max_parts = 0) const noexcept {
            return pieces(*this, sep, max_parts, sep.empty() ? pieces::Characters : pieces::Separator);
        }

        // An array of characters (a literal): up to its first NUL or its
        // end, never past it, as every member reads one; kept inline in the
        // pieces up to 16 bytes, into a string past that, with no string
        // made at the call
        template<size_t N>
        SGCL_INLINE_HOT pieces split(const CharT (&sep)[N], size_type max_parts = 0) const {
            const view_type v = detail::array_text<CharT, Traits>(sep);
            return pieces(*this, v, max_parts, v.empty() ? pieces::Characters : pieces::Separator);
        }

        SGCL_INLINE_HOT pieces split(CharT sep, size_type max_parts = 0) const noexcept {
            return pieces(*this, sep, max_parts);
        }

        // A value that is no code point (a surrogate, past U+10FFFF) occurs
        // nowhere: the whole string is one piece
        SGCL_INLINE_HOT pieces split(char32_t sep, size_type max_parts = 0) const noexcept requires (!std::same_as<CharT, char32_t>) {
            return utf8::valid(sep) ? pieces(*this, view_type(_encoded_of(sep)), max_parts, pieces::Separator) : pieces(*this, basic_string(), 1, pieces::Separator);
        }

        pieces split(int, size_type = 0) const = delete;   // 'ż' is an int: write U'ż'
        pieces split(std::nullptr_t, size_type = 0) const = delete;   // no text: not a null C string (DESIGN 985)

        // The words: the pieces between runs of white space (Unicode's:
        // space, tab, newline and the rest of the C locale's six, and the
        // no-break, ideographic and other spaces, unicode::is_space), none
        // empty
        SGCL_INLINE_HOT pieces fields() const noexcept {
            return pieces(*this, basic_string(), 0, pieces::Fields);
        }

        // One string of the parts (strings, views, literals: anything a
        // view is made of) with `sep` between each two, built once
        template<std::ranges::input_range R>
        requires std::is_convertible_v<std::ranges::range_reference_t<R>, view_type>
        static basic_string join(R&& parts, view_type sep) {
            if constexpr(std::ranges::forward_range<R>) {
                // A range walked twice: the lengths summed, then each part
                // and separator written once into a string of that size.
                // The sum may wrap 64 bits only when a part is longer than
                // max_size() (a view: a lazy range may give one long view
                // many times over) or there are more than max_size() parts;
                // below both, max_size() parts of max_size() each fit 64
                // bits. A part of this string type is never longer, so its
                // loop only sums and counts; a view's also ORs the lengths,
                // off the sum's chain. One test after the loop; past any
                // bound the length is counted again exactly (cold), which
                // throws only when the result would pass max_size(). A
                // range that knows its size gives the count itself: with
                // the count tested, the compiler kept the loop's counter
                // (one more instruction a part) instead of the distance
                constexpr bool Bounded = std::same_as<std::remove_cvref_t<std::ranges::range_reference_t<R>>, basic_string>;
                size_t total = 0;
                size_t count = 0;
                [[maybe_unused]] size_t wide = 0;
                for (auto&& part : parts) {
                    if constexpr (Bounded) {
                        total += view_type(part).size();
                    } else {
                        size_t n = view_type(part).size();
                        total += n;
                        wide |= n;
                    }
                    ++count;
                }
                if constexpr (std::ranges::sized_range<R>) {
                    count = size_t(std::ranges::size(parts));
                }
                const size_t seps = count > 1 ? count - 1 : 0;
                if ((Bounded ? count : wide | count) > max_size() || total > max_size() || sep.size() > max_size()
                    || seps * sep.size() > max_size() - total) [[unlikely]] {
                    total = _joined_size(parts, sep);
                } else {
                    total += seps * sep.size();
                }
                // The second walk writes at most the length the first
                // counted: a range whose second walk gives longer parts (an
                // impure views::transform, against the equality the range
                // promises) is cut at it, never written past the string's
                // object; shorter, the string is what it gave. A min a
                // part, no branch
                return _bounded(total, [&](CharT* at) {
                    CharT* const begin = at;
                    CharT* const end = at + total;
                    bool first = true;
                    for (auto&& part : parts) {
                        if (!first) {
                            const size_t n = std::min(sep.size(), size_t(end - at));
                            detail::copy_bytes(at, sep.data(), n * sizeof(CharT));
                            at += n;
                        }
                        view_type v(part);
                        const size_t n = std::min(v.size(), size_t(end - at));
                        detail::copy_bytes(at, v.data(), n * sizeof(CharT));
                        at += n;
                        first = false;
                    }
                    return size_t(at - begin);
                });
            } else {
                // a single pass: gathered, as its length is not known
                std::basic_string<CharT, Traits> s;
                bool first = true;
                for (auto&& part : parts) {
                    if (!first) {
                        s.append(sep);
                    }
                    s.append(view_type(part));
                    first = false;
                }
                return basic_string(view_type(s));
            }
        }

        template<std::ranges::input_range R>
        requires std::is_convertible_v<std::ranges::range_reference_t<R>, view_type>
        SGCL_INLINE_HOT static basic_string join(R&& parts, CharT sep) {
            return join(std::forward<R>(parts), view_type(&sep, 1));
        }

        template<std::ranges::input_range R, size_t N>
        requires std::is_convertible_v<std::ranges::range_reference_t<R>, view_type>
        SGCL_INLINE_HOT static basic_string join(R&& parts, const CharT (&sep)[N]) {
            return join(std::forward<R>(parts), detail::array_text<CharT, Traits>(sep));
        }

        template<std::ranges::input_range R, class P>
        requires std::is_convertible_v<std::ranges::range_reference_t<R>, view_type>
              && (std::same_as<P, const CharT*> || std::same_as<P, CharT*>)
        SGCL_INLINE_HOT static basic_string join(R&& parts, P sep) {
            return join(std::forward<R>(parts), view_type(sep));
        }

        template<std::ranges::input_range R>
        requires std::is_convertible_v<std::ranges::range_reference_t<R>, view_type> && (!std::same_as<CharT, char32_t>)
        SGCL_INLINE_HOT static basic_string join(R&& parts, char32_t sep) {
            return join(std::forward<R>(parts), view_type(_encoded_of(sep)));
        }

        template<std::ranges::input_range R>
        static basic_string join(R&&, int) = delete;   // 'ż' is an int: write U'ż'

        template<std::ranges::input_range R>
        static basic_string join(R&&, std::nullptr_t) = delete;   // no text: not a null C string (DESIGN 985)

        // One string of the pieces in order — strings, slices, views,
        // literals, characters — their lengths summed first and each
        // written once into a string of that size: a text made of a few
        // known parts, without the steps of a+b+c (each + a string of its
        // own) or of appending
        template<class... A>
        requires (sizeof...(A) > 0) && (((std::is_convertible_v<const A&, view_type> && !std::is_same_v<A, std::nullptr_t>) || std::is_same_v<A, CharT>) && ...)
        SGCL_INLINE_HOT static basic_string concat(const A&... pieces) {
            const size_type total = (size_type(0) + ... + _piece(pieces).size());
            return _filled(total, [&](CharT* at) {
                ((detail::copy_bytes(at, _piece(pieces).data(), _piece(pieces).size() * sizeof(CharT)), at += _piece(pieces).size()), ...);
            });
        }

        // Without the characters of `chars` (Unicode white space by
        // default, unicode::is_space; a set of code points as a
        // std::u32string_view, trim(U"«»")) at both ends, at the start, at
        // the end: a slice of this string's object, nothing copied (the
        // whole of it when there are none, so that a string made of it is
        // the same object; an empty slice without an owner when nothing is
        // left)
        SGCL_INLINE_HOT slice_type trim() const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Both));
        }

        SGCL_INLINE_HOT slice_type trim(view_type chars) const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Both, chars));
        }

        template<size_t N>
        SGCL_INLINE_HOT slice_type trim(const CharT (&chars)[N]) const noexcept {
            return trim(detail::array_text<CharT, Traits>(chars));
        }

        // rules-lint: ok the view parameter of the text mixin's readers (find, starts_with); only the result became a slice (DESIGN 642)
        SGCL_INLINE_HOT slice_type trim(std::u32string_view set) const noexcept requires (!std::same_as<CharT, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Both, set));
        }

        SGCL_INLINE_HOT slice_type trim_left() const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Left));
        }

        // rules-lint: ok the view parameter of the text mixin's readers (find, starts_with); only the result became a slice (DESIGN 642)
        SGCL_INLINE_HOT slice_type trim_left(std::u32string_view set) const noexcept requires (!std::same_as<CharT, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Left, set));
        }

        SGCL_INLINE_HOT slice_type trim_left(view_type chars) const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Left, chars));
        }

        template<size_t N>
        SGCL_INLINE_HOT slice_type trim_left(const CharT (&chars)[N]) const noexcept {
            return trim_left(detail::array_text<CharT, Traits>(chars));
        }

        SGCL_INLINE_HOT slice_type trim_right() const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Right));
        }

        // rules-lint: ok the view parameter of the text mixin's readers (find, starts_with); only the result became a slice (DESIGN 642)
        SGCL_INLINE_HOT slice_type trim_right(std::u32string_view set) const noexcept requires (!std::same_as<CharT, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Right, set));
        }

        SGCL_INLINE_HOT slice_type trim_right(view_type chars) const noexcept {
            return _part(this->_trimmed(detail::TrimEnds::Right, chars));
        }

        template<size_t N>
        SGCL_INLINE_HOT slice_type trim_right(const CharT (&chars)[N]) const noexcept {
            return trim_right(detail::array_text<CharT, Traits>(chars));
        }

        // Without `prefix` at the start (`suffix` at the end) when it is
        // there; the whole string when it is not: a slice of this string's
        // object, as trim (empty, without an owner, when nothing is left)
        SGCL_INLINE_HOT slice_type trim_prefix(view_type prefix) const noexcept {
            return _part(this->_without_prefix(prefix));
        }

        SGCL_INLINE_HOT slice_type trim_suffix(view_type suffix) const noexcept {
            return _part(this->_without_suffix(suffix));
        }

        template<size_t N>
        SGCL_INLINE_HOT slice_type trim_prefix(const CharT (&prefix)[N]) const noexcept {
            return trim_prefix(detail::array_text<CharT, Traits>(prefix));
        }

        template<size_t N>
        SGCL_INLINE_HOT slice_type trim_suffix(const CharT (&suffix)[N]) const noexcept {
            return trim_suffix(detail::array_text<CharT, Traits>(suffix));
        }

        // nullptr and a literal 0 (or NULL, an integer) are no text: deleted
        // rather than read as a null C string through the view (DESIGN 985).
        // Templates, so that {} still takes the view, as it did
        slice_type trim(std::same_as<std::nullptr_t> auto) const = delete;
        slice_type trim(std::integral auto) const = delete;
        slice_type trim_left(std::same_as<std::nullptr_t> auto) const = delete;
        slice_type trim_left(std::integral auto) const = delete;
        slice_type trim_right(std::same_as<std::nullptr_t> auto) const = delete;
        slice_type trim_right(std::integral auto) const = delete;
        slice_type trim_prefix(std::same_as<std::nullptr_t> auto) const = delete;
        slice_type trim_prefix(std::integral auto) const = delete;
        slice_type trim_suffix(std::same_as<std::nullptr_t> auto) const = delete;
        slice_type trim_suffix(std::integral auto) const = delete;

        // With every occurrence of `from` (the first `count` of them, when
        // given; 0 is every one) replaced by `to`, left to right without
        // overlapping; the same object when `from` is empty or does not
        // occur
        basic_string replace(view_type from, view_type to, size_type count = 0) const {
            auto v = this->as_string_view();
            auto at = from.empty() ? npos : v.find(from);
            if (at == npos) {
                return *this;
            }
            // A pass that counts the occurrences (as the writing will take
            // them: left to right, not overlapping, the first `count`), then
            // the text written once into a string of the size they make
            size_type hits = 0;
            for (auto k = at; k != npos; k = (count && hits == count) ? npos : v.find(from, k + from.size())) {
                ++hits;
            }
            // Past the maximum when what each occurrence adds, times their
            // number, passes the room left: checked by a division, as the
            // product of a long `to` and many occurrences may pass 64 bits
            // and wrap to a small length
            if (to.size() > from.size() && hits > (max_size() - v.size()) / (to.size() - from.size())) {
                throw length_error("sgcl::basic_string::replace");
            }
            const size_type total = v.size() - hits * from.size() + hits * to.size();
            return _filled(total, [&](CharT* out) {
                size_type pos = 0;
                auto put = [&](const CharT* p, size_type k) {
                    detail::copy_bytes(out, p, k * sizeof(CharT));
                    out += k;
                };
                for (size_type h = 0, k = at; h < hits; ++h) {
                    put(v.data() + pos, k - pos);
                    put(to.data(), to.size());
                    pos = k + from.size();
                    if (h + 1 < hits) {
                        k = v.find(from, pos);
                    }
                }
                put(v.data() + pos, v.size() - pos);
            });
        }

        // An array on either side, or both, read to its end as well
        template<size_t N, size_t M>
        SGCL_INLINE_HOT basic_string replace(const CharT (&from)[N], const CharT (&to)[M], size_type count = 0) const {
            return replace(detail::array_text<CharT, Traits>(from), detail::array_text<CharT, Traits>(to), count);
        }

        template<size_t N>
        SGCL_INLINE_HOT basic_string replace(const CharT (&from)[N], view_type to, size_type count = 0) const {
            return replace(detail::array_text<CharT, Traits>(from), to, count);
        }

        template<size_t M>
        SGCL_INLINE_HOT basic_string replace(view_type from, const CharT (&to)[M], size_type count = 0) const {
            return replace(from, detail::array_text<CharT, Traits>(to), count);
        }

        SGCL_INLINE_HOT basic_string replace(CharT from, CharT to, size_type count = 0) const {
            return replace(view_type(&from, 1), view_type(&to, 1), count);
        }

        // A `from` that is no code point occurs nowhere (the same object); a
        // `to` that is none is written as U+FFFD, as utf8::encode writes it
        SGCL_INLINE_HOT basic_string replace(char32_t from, char32_t to, size_type count = 0) const requires (!std::same_as<CharT, char32_t>) {
            if (!utf8::valid(from)) {
                return *this;
            }
            return replace(view_type(_encoded_of(from)), view_type(_encoded_of(to)), count);
        }

        basic_string replace(int, int, size_type = 0) const = delete;   // 'ż' is an int: write U'ż'

        // nullptr or a literal 0 (or NULL, an integer) beside a text is no
        // text: deleted rather than read as a null C string through the view
        // (DESIGN 985); two characters keep their forms above, and {} still
        // takes the view (the deleted forms deduce, {} does not)
        basic_string replace(std::same_as<std::nullptr_t> auto, const auto&, size_type = 0) const = delete;
        basic_string replace(const auto&, std::same_as<std::nullptr_t> auto, size_type = 0) const = delete;
        template<class T> requires (!std::integral<T>)
        basic_string replace(std::integral auto, const T&, size_type = 0) const = delete;
        template<class F> requires (!std::integral<F>)
        basic_string replace(const F&, std::integral auto, size_type = 0) const = delete;

        // The string `count` times over: empty for 0, the same object for 1
        basic_string repeat(size_type count) const {
            if (count == 0 || empty()) {
                return basic_string();
            }
            if (count == 1) {
                return *this;
            }
            auto v = this->as_string_view();
            if (v.size() > max_size() / count) {
                throw length_error("sgcl::basic_string::repeat");
            }
            return _filled(v.size() * count, [&](CharT* chars) {
                for (size_type i = 0; i < count; ++i) {
                    detail::copy_bytes(chars + i * v.size(), v.data(), v.size() * sizeof(CharT));
                }
            });
        }

        // With every letter in lower (upper) case by Unicode's simple
        // case mapping (unicode::to_lower: one code point to one, "ŁÓDŹ"
        // to "łódź"; ß stays ß, no language's rules), the other characters
        // as they are; the same object when no letter changes
        SGCL_INLINE_HOT basic_string to_lower() const {
            if constexpr (sizeof(CharT) == 1) {
                if (utf8::all_ascii(this->_bytes())) {
                    return _ascii_cased('A', 'Z', 32);
                }
            }
            return _cased<detail::unicode_tables::ToLower>();
        }

        SGCL_INLINE_HOT basic_string to_upper() const {
            if constexpr (sizeof(CharT) == 1) {
                if (utf8::all_ascii(this->_bytes())) {
                    return _ascii_cased('a', 'z', -32);
                }
            }
            return _cased<detail::unicode_tables::ToUpper>();
        }

        SGCL_INLINE_HOT void swap(basic_string& o) noexcept {
            std::swap(_word, o._word);
        }

    private:
        // The same object, or the same characters: the lengths first,
        // the hashes when both are known, the characters last (the free
        // operator== below)
        template<class C, class Tr>
        friend bool operator==(const basic_string<C, Tr>&, const basic_string<C, Tr>&) noexcept;

        bool _equals(const basic_string& o) const noexcept {
            if (object() == o.object()) {
                return true;
            }
            if (size() != o.size()) {
                return false;
            }
            if (object() && o.object()) {
                auto h = _header()->hash.load(std::memory_order_relaxed);
                auto oh = o._header()->hash.load(std::memory_order_relaxed);
                if (h && oh && h != oh) {
                    return false;
                }
            }
            return this->as_string_view() == o.as_string_view();
        }

    public:
        // The hash of the characters, computed the first time and kept in
        // the string's object (0 is "not yet"); the empty string's is a constant
        size_t hash() const noexcept {
            if (!_word) {
                return HashMultiplier;
            }
            auto header = _header();
            auto h = header->hash.load(std::memory_order_relaxed);
            if (!h) {
                h = _fold(detail::hash_bytes(data(), size() * sizeof(CharT)));
                header->hash.store(h, std::memory_order_relaxed);
            }
            return (size_t)h * HashMultiplier;
        }

        // The hash a string of these characters has: what std::hash of the
        // string is for a string_view or a literal, so that a map keyed by
        // strings is searched with either and no string is made for the
        // search (std::hash<basic_string> is transparent, below)
        SGCL_INLINE_HOT static size_t hash_of(view_type s) noexcept {
            return s.empty() ? HashMultiplier : (size_t)_fold(detail::hash_bytes(s.data(), s.size() * sizeof(CharT))) * HashMultiplier;
        }

        // nullptr and an integer (a literal 0, NULL) are no text: deleted
        // rather than read as a null C string (DESIGN 985); {} is the empty
        // view's hash, as it was
        static size_t hash_of(std::same_as<std::nullptr_t> auto) = delete;
        static size_t hash_of(std::integral auto) = delete;

        // The address of the string's object: its identity (two strings
        // made from the same characters are two objects); null when empty
        SGCL_INLINE_HOT const void* object() const noexcept {
            return _word.get();
        }

    private:
        SGCL_INLINE_HOT detail::StringHeader* _header() const noexcept {
            return const_cast<detail::StringHeader*>(static_cast<const detail::StringHeader*>(_word.get()));
        }

        static constexpr size_t HashMultiplier = 0x9E3779B97F4A7C15ull;

        // The keyed hash of the characters (detail/hash_bytes.h), folded to the 32
        // bits the header keeps; never 0
        SGCL_INLINE_HOT static uint32_t _fold(size_t h) noexcept {
            auto r = (uint32_t)(h ^ (h >> 32));
            return r ? r : 1;
        }

        SGCL_INLINE_HOT const CharT* _chars() const noexcept {
            return reinterpret_cast<const CharT*>(static_cast<const unsigned char*>(_word.get()) + sizeof(detail::StringHeader));
        }

        // The characters [from, to) as a slice of this string's object; an
        // empty one without an owner, which keeps nothing alive
        SGCL_INLINE_HOT slice_type _part(size_type from, size_type to) const noexcept {
            return from == to ? slice_type() : sgcl::detail::SliceAccess::held(_word, data() + from, data() + to);
        }

        SGCL_INLINE_HOT slice_type _part(detail::TrimRange r) const noexcept {
            return _part(r.from, r.to);
        }

        // A Latin letter changes case by one bit, and no letter of ASCII
        // maps to anything but its own pair, so a text that is all ASCII
        // needs no decoding and no table: one pass over the bytes, where
        // the general path below decodes a code point at a time and asks
        // a table about each
        basic_string _ascii_cased(char lo, char hi, int by) const noexcept {
            auto v = this->as_string_view();
            // Without a branch, because one here costs twelve times what
            // the work does: the letters of a text do not alternate in
            // any way a processor can predict, and a branch is also what
            // stops the loop being done a word at a time. A pass that only
            // reads says whether anything changes (the same object when
            // not); the second writes the new string in place
            bool changed = false;
            for (CharT c : v) {
                changed |= uint8_t(uint8_t(c) - uint8_t(lo)) <= uint8_t(hi - lo);
            }
            if (!changed) {
                return *this;
            }
            // The bounds, the step and the source in locals of the fill: a
            // store through a character pointer may alias any memory, the
            // lambda's captures included, so read from the captures the
            // compiler reloads them at every byte and does not do the loop
            // a vector at a time (three to four times slower, measured);
            // locals whose address is never taken it keeps in registers
            return _filled(v.size(), [&](CharT* chars) {
                const CharT* from = v.data();
                const size_type n = v.size();
                const uint8_t first = uint8_t(lo), span = uint8_t(hi - lo);
                const int step = by;
                for (size_type i = 0; i < n; ++i) {
                    CharT c = from[i];
                    bool letter = uint8_t(uint8_t(c) - first) <= span;
                    chars[i] = CharT(int(c) + (letter ? step : 0));
                }
            });
        }

        // The unit at i of a 16-bit text, a surrogate, as the map leaves
        // it: the same half of the mapped code point when it is a half of
        // a pair, else itself (a lone surrogate is no code point). Each
        // half is asked on its own, so the loops over units step by one;
        // out of line, so that they keep their shape for the plane
        template<class Map>
        SGCL_NOINLINE static CharT _pair_half(Map map, const CharT* u, size_type n, size_type i) noexcept {
            CharT c = u[i];
            if (char32_t(c) < 0xDC00) {
                if (i + 1 < n && (char32_t(u[i + 1]) & 0xFC00) == 0xDC00) {
                    char32_t m = map(0x10000 + ((char32_t(c) - 0xD800) << 10) + (char32_t(u[i + 1]) - 0xDC00));
                    return CharT(0xD800 + ((m - 0x10000) >> 10));
                }
            } else if (i > 0 && (char32_t(u[i - 1]) & 0xFC00) == 0xD800) {
                char32_t m = map(0x10000 + ((char32_t(u[i - 1]) - 0xD800) << 10) + (char32_t(c) - 0xDC00));
                return CharT(0xDC00 + ((m - 0x10000) & 0x3FF));
            }
            return c;
        }

        // The characters mapped a code point at a time by Table (a UTF-8
        // sequence, a UTF-16 unit or surrogate pair, a unit of a 32-bit
        // string): the same object when none changes, else a new string,
        // whose bytes may be more or fewer in UTF-8
        template<const detail::CaseTable& Table>
        basic_string _cased() const {
            auto map = [](char32_t c) { return detail::unicode_mapped(c, Table); };
            auto v = this->as_string_view();
            if constexpr (sizeof(CharT) == 1) {
                auto bytes = this->_bytes();
                size_type first = 0;
                for (; first < bytes.size();) {
                    auto [c, n] = utf8::decode(bytes, first);
                    if (map(c) != c) {
                        break;
                    }
                    first += n;
                }
                if (first == bytes.size()) {
                    return *this;
                }
                // A mapped letter may take more bytes or fewer than its own
                // (ɐ 2 → Ɐ 3, K 3 → k 1): a pass over the rest counts the
                // difference, and the string is written once at its size
                ptrdiff_t grew = 0;
                for (size_type i = first; i < bytes.size();) {
                    auto [c, n] = utf8::decode(bytes, i);
                    auto m = map(c);
                    if (m != c) {
                        grew += ptrdiff_t(utf8::width(m)) - ptrdiff_t(n);
                    }
                    i += n;
                }
                return _filled(size_type(ptrdiff_t(v.size()) + grew), [&](CharT* chars) {
                    detail::copy_bytes(chars, v.data(), first);
                    CharT* w = chars + first;
                    for (size_type i = first; i < bytes.size();) {
                        auto [c, n] = utf8::decode(bytes, i);
                        auto m = map(c);
                        if (m == c) {
                            detail::copy_bytes(w, v.data() + i, n);
                            w += n;
                        } else {
                            w += utf8::encode(m, reinterpret_cast<char*>(w));
                        }
                        i += n;
                    }
                });
            } else if constexpr (sizeof(CharT) == 2) {
                // A unit of the Basic Multilingual Plane is its own code
                // point, mapped as it is; a high surrogate followed by a
                // low one is a letter past U+FFFF (Deseret, Adlam), mapped
                // as one. No simple mapping crosses the end of the plane
                // (the tests ask every code point), so a pair maps to a
                // pair and the string keeps its size. A lone surrogate is
                // no code point and maps to itself: left as it is, as an
                // ill-formed byte of UTF-8.
                //
                // One pass: the scan stops at the first unit that changes,
                // the unchanged start is copied and the mapping goes on
                // from there. Every unit, ASCII included, maps through the
                // plane's two-stage table, without a branch; the table
                // maps no surrogate, so only the test of a surrogate,
                // which plain text never takes, sends a unit to its pair.
                // Each half of a pair is its own step (_pair_half, out of
                // line), so both loops go a unit a turn
                const CharT* u = v.data();
                const size_type n = v.size();
                size_type first = 0;
                for (; first < n; ++first) {
                    char32_t c = char32_t(u[first]);
                    if (detail::unicode_plane_mapped(c, Table) != c) {
                        break;
                    }
                    if ((c & 0xF800) == 0xD800 && _pair_half(map, u, n, first) != CharT(c)) {
                        break;
                    }
                }
                if (first == n) {
                    return *this;
                }
                return _filled(n, [&](CharT* chars) {
                    detail::copy_bytes(chars, u, first * sizeof(CharT));
                    for (size_type i = first; i < n; ++i) {
                        char32_t c = char32_t(u[i]);
                        CharT m = CharT(detail::unicode_plane_mapped(c, Table));
                        chars[i] = (c & 0xF800) == 0xD800 ? _pair_half(map, u, n, i) : m;
                    }
                });
            } else {
                auto changes = [&](CharT c) { return map(char32_t(c)) != char32_t(c); };
                if (std::find_if(v.begin(), v.end(), changes) == v.end()) {
                    return *this;
                }
                return _filled(v.size(), [&](CharT* chars) {
                    for (size_type i = 0; i < v.size(); ++i) {
                        chars[i] = CharT(map(char32_t(v[i])));
                    }
                });
            }
        }

        // A code point as the text it is split on or replaced: its units
        SGCL_INLINE_HOT static auto _encoded_of(char32_t c) noexcept requires (!std::same_as<CharT, char32_t>) {
            return typename basic_string::_encoded(c);
        }

        // Whether the slice is the whole of a string: its owner a string
        // object holding exactly its characters, of a size class or a
        // buffer past them (string_data.h: string_storage; the header of
        // the characters, StringHeader, starts either object)
        SGCL_INLINE_HOT static bool _whole_string(const slice_type& v) noexcept {
            auto o = v.owner().get();
            if (!o) {
                return false;
            }
            auto chars = reinterpret_cast<const CharT*>(static_cast<const unsigned char*>(o) + sizeof(detail::StringHeader));
            return v.data() == chars && v.size() == static_cast<const detail::StringHeader*>(o)->size && detail::string_storage(o);
        }

        inline static constexpr CharT _empty = CharT();

        SGCL_INLINE_HOT static view_type _bytes_view(std::span<const byte> b) noexcept {
            return view_type(reinterpret_cast<const CharT*>(b.data()), b.size());
        }

        // The word of a string made of a text member: its own string, else
        // a string of its slice
        template<class X>
        SGCL_INLINE_HOT static Word _text_word(const X& x) noexcept(requires { { x.as_string() } noexcept; } || (!requires { x.as_string(); } && requires { { x.as_slice() } noexcept; })) {
            if constexpr (requires { x.as_string(); }) {
                return x.as_string()._word;
            } else {
                return basic_string(x.as_slice())._word;
            }
        }

        // A string over the word of its object (detail::StringAccess:
        // atomic.h, intern.h)

        SGCL_INLINE_HOT explicit basic_string(const tracked_ptr<const void>& w) noexcept
        : _word(w) {
        }

        // The object of the characters of a range (the range constructors)
        template<class It, class S>
        static Word _range_word(It first, S last) {
            if constexpr (std::forward_iterator<It>) {
                auto n = size_t(std::ranges::distance(first, last));
                return Maker::template make_filled<CharT>(n, [&](CharT* chars) { std::ranges::copy(std::move(first), last, chars); });
            } else {
                std::basic_string<CharT, Traits> collected;
                for (; first != last; ++first) {
                    collected.push_back(*first);
                }
                return collected.empty() ? Word() : Maker::make(view_type(collected));
            }
        }

        // A piece of concat as a view: a character as one of itself
        template<class A>
        SGCL_INLINE_HOT static view_type _piece(const A& a) noexcept {
            if constexpr(std::is_same_v<A, CharT>) {
                return view_type(&a, 1);
            } else if constexpr(std::is_array_v<A>) {
                return detail::array_text<CharT, Traits>(a);   // to its first NUL or its end
            } else {
                return view_type(a);
            }
        }

        // The length of join's result counted exactly, a part or separator
        // at a time against the room left: length_error past max_size()
        template<class R>
        SGCL_NOINLINE static size_type _joined_size(R& parts, view_type sep) {
            size_type total = 0;
            bool first = true;
            for (auto&& part : parts) {
                const size_t n = view_type(part).size();
                if ((!first && sep.size() > max_size() - total) || n > max_size() - total - (first ? 0 : sep.size())) {
                    throw length_error("sgcl::basic_string::join");
                }
                total += (first ? 0 : sep.size()) + n;
                first = false;
            }
            return total;
        }

        // A string written in place (detail::StringAccess::filled, bounded)
        template<class Fill>
        SGCL_INLINE_HOT static basic_string _filled(size_type n, Fill&& fill) {
            return basic_string(Maker::template make_filled<CharT>(n, std::forward<Fill>(fill)));
        }

        template<class Fill>
        SGCL_INLINE_HOT static basic_string _bounded(size_type bound, Fill&& fill) {
            return basic_string(Maker::template make_bounded<CharT>(bound, std::forward<Fill>(fill)));
        }

        // The string of a sealed slot (detail::StringAccess::adopt)
        SGCL_INLINE_HOT basic_string(detail::SealedSlot, unique_ptr<void>&& slot) noexcept
        : _word(std::move(slot)) {
        }

        // The handle's word, for the atomics (detail/handle_word.h)
        SGCL_INLINE_HOT basic_string(detail::FromWord, const tracked_ptr<const void>& w) noexcept
        : _word(w) {
        }

        SGCL_INLINE_HOT Word& _handle_word() noexcept {
            return _word;
        }

        SGCL_INLINE_HOT const Word& _handle_word() const noexcept {
            return _word;
        }

        Word _word;

        friend struct detail::HandleWord;
        friend struct detail::StringAccess;
    };

    // The pieces of a string between the occurrences of a separator, the
    // words between white space, or the characters: what split and fields
    // hand back. A forward range of slices into the string, one piece
    // per step, found as the walk goes (one find per step); each slice
    // holds the string's object, so a piece kept anywhere a tracked_ptr
    // may live stays valid on its own. The object holds the
    // string and the separator (a copy of the view given, so that a
    // temporary separator in the head of a range-for cannot dangle: one
    // of up to 16 bytes inline, a longer one in a string of its own; a
    // string given as the separator is held as it is). A container of
    // slices or of strings is built from the range when the pieces are to
    // be kept.
    template<class CharT, class Traits>
    class basic_string<CharT, Traits>::pieces {
    public:
        using value_type = slice<const CharT>;
        using size_type = size_t;

        class iterator {
        public:
            using iterator_category = std::forward_iterator_tag;
            using value_type = slice<const CharT>;
            using difference_type = ptrdiff_t;
            using pointer = const value_type*;
            using reference = const value_type&;

            iterator() noexcept = default;

            SGCL_INLINE_HOT reference operator*() const noexcept {
                return _piece;
            }

            SGCL_INLINE_HOT pointer operator->() const noexcept {
                return &_piece;
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _advance();
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                iterator tmp = *this;
                ++(*this);
                return tmp;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._done == b._done && (a._done || a._next == b._next);
            }

        private:
            const pieces* _owner = nullptr;
            size_type _next = npos;    // where the next piece starts; npos when the last one is out
            size_type _count = 0;      // pieces given out so far
            bool _done = true;         // past the last piece: the end
            value_type _piece;

            SGCL_INLINE_HOT iterator(const pieces* owner, size_type start) noexcept
            : _owner(owner)
            , _next(start)
            , _done(false) {
                _advance();
            }

            // The piece from _next, and _next moved past it and its
            // separator (npos once the last piece is out); the end when
            // there is no piece to give
            void _advance() noexcept {
                if (_next == npos) {
                    _done = true;
                    return;
                }
                auto text = _owner->_text.as_string_view();
                switch (_owner->_mode) {
                case Fields: {
                    auto from = _owner->_text._find_space(_next, false);
                    if (from == npos) {
                        _done = true;
                        return;
                    }
                    auto to = _owner->_text._find_space(from, true);
                    _piece = _owner->_text.as_slice(from, to == npos ? npos : to - from);
                    _next = to;
                    return;
                }
                case Characters:
                    if (_next >= text.size()) {
                        _done = true;
                        return;
                    }
                    if (_last()) {
                        _piece = _owner->_text.as_slice(_next);
                        _next = npos;
                    } else {
                        auto width = _owner->_text._width_at(_next);   // a code point: its bytes, a surrogate pair
                        _piece = _owner->_text.as_slice(_next, width);
                        _next += width;
                    }
                    ++_count;
                    return;
                case Separator: {
                    auto sep = _owner->_separator();
                    auto at = _last() ? npos : text.find(sep, _next);
                    if (at == npos) {
                        _piece = _owner->_text.as_slice(_next);
                        _next = npos;
                    } else {
                        _piece = _owner->_text.as_slice(_next, at - _next);
                        _next = at + sep.size();
                    }
                    ++_count;
                    return;
                }
                }
            }

            // Whether the piece to give out is the last one allowed
            SGCL_INLINE_HOT bool _last() const noexcept {
                return _owner->_max_parts && _count + 1 == _owner->_max_parts;
            }

            friend class pieces;
        };

        using const_iterator = iterator;

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return _text.empty() ? end() : iterator(this, 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator();
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return begin() == end();
        }

        // The string the pieces are of
        SGCL_INLINE_HOT const basic_string& text() const noexcept {
            return _text;
        }

    private:
        // How the pieces are found, set by the function that made the range:
        // split by a separator, by characters (an empty separator), fields
        enum Mode { Separator, Characters, Fields };

        // The characters of a separator kept inline: 16 bytes of them, the
        // separators one writes (", ", "::", "\r\n", a character's
        // encoding) without an object of their own per split
        static constexpr size_type InlineSeparator = 16 / sizeof(CharT);

        basic_string _text;
        basic_string _sep;
        CharT _sep_chars[InlineSeparator] = {};
        unsigned char _sep_size = 0;   // the characters in _sep_chars; 0: the separator is _sep
        size_type _max_parts;
        Mode _mode;

        SGCL_INLINE_HOT pieces(const basic_string& text, const basic_string& sep, size_type max_parts, Mode mode) noexcept
        : _text(text)
        , _sep(sep)
        , _max_parts(max_parts)
        , _mode(mode) {
        }

        SGCL_INLINE_HOT pieces(const basic_string& text, view_type sep, size_type max_parts, Mode mode)
        : _text(text)
        , _max_parts(max_parts)
        , _mode(mode) {
            if (sep.size() <= InlineSeparator) {
                Traits::copy(_sep_chars, sep.data(), sep.size());
                _sep_size = (unsigned char)sep.size();
            } else {
                _sep = basic_string(sep);
            }
        }

        SGCL_INLINE_HOT pieces(const basic_string& text, CharT sep, size_type max_parts) noexcept
        : _text(text)
        , _sep_chars{sep}
        , _sep_size(1)
        , _max_parts(max_parts)
        , _mode(Separator) {
        }

        // The separator as a view: the characters kept inline, or the string
        SGCL_INLINE_HOT view_type _separator() const noexcept {
            return _sep_size ? view_type(_sep_chars, _sep_size) : _sep.as_string_view();
        }

        friend class basic_string;
    };

    using string = basic_string<char>;
    template<std::ranges::input_range R> basic_string(from_range_t, R&&) -> basic_string<std::ranges::range_value_t<R>>;

    using wstring = basic_string<wchar_t>;
    using u8string = basic_string<char8_t>;
    using u16string = basic_string<char16_t>;
    using u32string = basic_string<char32_t>;

    template<class CharT, class Traits>
    SGCL_INLINE_HOT void swap(basic_string<CharT, Traits>& l, basic_string<CharT, Traits>& r) noexcept {
        l.swap(r);
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT bool operator==(const basic_string<CharT, Traits>& a, const basic_string<CharT, Traits>& b) noexcept {
        return a._equals(b);
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT std::strong_ordering operator<=>(const basic_string<CharT, Traits>& a, const basic_string<CharT, Traits>& b) noexcept {
        return std::basic_string_view<CharT, Traits>(a) <=> std::basic_string_view<CharT, Traits>(b);
    }

    // Concatenation: a new string of the two, built once
    namespace detail {
        template<class S, class CharT, class Traits>
        SGCL_INLINE_HOT S string_concat(std::basic_string_view<CharT, Traits> a, std::basic_string_view<CharT, Traits> b) {
            return StringAccess::filled<S>(a.size() + b.size(), [&](CharT* chars) {
                copy_bytes(chars, a.data(), a.size() * sizeof(CharT));
                copy_bytes(chars + a.size(), b.data(), b.size() * sizeof(CharT));
            });
        }
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(b));
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, std::type_identity_t<std::basic_string_view<CharT, Traits>> b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), b);
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(std::type_identity_t<std::basic_string_view<CharT, Traits>> a, const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(a, std::basic_string_view<CharT, Traits>(b));
    }

    // An array (a literal) up to its first NUL or its end; a pointer
    // (CharT* or const CharT*) up to its NUL
    template<class CharT, class Traits, size_t N>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, const CharT (&b)[N]) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), detail::array_text<CharT, Traits>(b));
    }

    template<class CharT, class Traits, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, P b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(b));
    }

    template<class CharT, class Traits, size_t N>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const CharT (&a)[N], const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(detail::array_text<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(b));
    }

    template<class CharT, class Traits, class P>
    requires std::same_as<P, const CharT*> || std::same_as<P, CharT*>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(P a, const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(b));
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, CharT b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(&b, 1));
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(CharT a, const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(&a, 1), std::basic_string_view<CharT, Traits>(b));
    }

    // No text: nullptr and a literal 0, which would reach the view forms
    // through const char* and be read as a C string
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>&, std::nullptr_t) = delete;
    template<class CharT, class Traits>
    basic_string<CharT, Traits> operator+(std::nullptr_t, const basic_string<CharT, Traits>&) = delete;

    // A piece of text (string_slice for char, DESIGN 984) with a string, a
    // piece, an array, a pointer or a character, either side first: read
    // through its view, its owner not kept; the result is a new string built
    // once, as above. Without a string the result has the default traits
    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const basic_string<CharT, Traits>& a, const slice<const CharT>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a), std::basic_string_view<CharT, Traits>(b.data(), b.size()));
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT basic_string<CharT, Traits> operator+(const slice<const CharT>& a, const basic_string<CharT, Traits>& b) {
        return detail::string_concat<basic_string<CharT, Traits>>(std::basic_string_view<CharT, Traits>(a.data(), a.size()), std::basic_string_view<CharT, Traits>(b));
    }

    template<class CharT>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT basic_string<CharT> operator+(const slice<const CharT>& a, const slice<const CharT>& b) {
        return detail::string_concat<basic_string<CharT>>(a.as_string_view(), b.as_string_view());
    }

    template<class CharT, size_t N>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT basic_string<CharT> operator+(const slice<const CharT>& a, const CharT (&b)[N]) {
        return detail::string_concat<basic_string<CharT>>(a.as_string_view(), detail::array_text<CharT, std::char_traits<CharT>>(b));
    }

    template<class CharT, size_t N>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT basic_string<CharT> operator+(const CharT (&a)[N], const slice<const CharT>& b) {
        return detail::string_concat<basic_string<CharT>>(detail::array_text<CharT, std::char_traits<CharT>>(a), b.as_string_view());
    }

    template<class CharT, class P>
    requires detail::IsCharacter<CharT> && (std::same_as<P, const CharT*> || std::same_as<P, CharT*>)
    SGCL_INLINE_HOT basic_string<CharT> operator+(const slice<const CharT>& a, P b) {
        return detail::string_concat<basic_string<CharT>>(a.as_string_view(), std::basic_string_view<CharT>(b));
    }

    template<class CharT, class P>
    requires detail::IsCharacter<CharT> && (std::same_as<P, const CharT*> || std::same_as<P, CharT*>)
    SGCL_INLINE_HOT basic_string<CharT> operator+(P a, const slice<const CharT>& b) {
        return detail::string_concat<basic_string<CharT>>(std::basic_string_view<CharT>(a), b.as_string_view());
    }

    template<class CharT>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT basic_string<CharT> operator+(const slice<const CharT>& a, CharT b) {
        return detail::string_concat<basic_string<CharT>>(a.as_string_view(), std::basic_string_view<CharT>(&b, 1));
    }

    template<class CharT>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT basic_string<CharT> operator+(CharT a, const slice<const CharT>& b) {
        return detail::string_concat<basic_string<CharT>>(std::basic_string_view<CharT>(&a, 1), b.as_string_view());
    }

    template<class CharT, class Traits>
    SGCL_INLINE_HOT std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const basic_string<CharT, Traits>& s) {
        return os << std::basic_string_view<CharT, Traits>(s);
    }

    template<class CharT, class Traits>
    requires detail::IsCharacter<CharT>
    SGCL_INLINE_HOT std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const slice<const CharT>& v) {
        return os << v.as_string_view();
    }

    // A number as a string: to_string(42), to_string(2.5); "true"/"false"
    // for a bool; a char as a string of one
    template<class T>
    requires std::is_arithmetic_v<T> && (!std::is_same_v<T, bool>) && (!std::is_same_v<T, char>)
    SGCL_INLINE_HOT string to_string(T v) noexcept {
        return string(std::to_string(v));
    }

    SGCL_INLINE_HOT string to_string(bool v) noexcept {
        return v ? "true" : "false";
    }

    SGCL_INLINE_HOT string to_string(char c) noexcept {
        return string(1, c);
    }

    // Why parse<T> read no number: the reason and the byte it stopped on
    // (0 for an empty text or one that does not begin as a number, the
    // first byte after the digits for a text with more after them or a
    // number out of the type's range). The
    // code is what std::from_chars reports: invalid_argument, or
    // result_out_of_range for a number that does not fit the type.
    class SGCL_TYPE_VISIBLE number_error {
    public:
        using families = sgcl::families<family::error>;
        enum class reason : uint8_t {
            empty,          // no text
            not_a_number,   // the text does not begin as a number of the type
            trailing,       // a number, and more after it
            out_of_range    // a number the type cannot hold
        };

        SGCL_INLINE_HOT constexpr number_error(reason r, size_t offset) noexcept
        : _reason(r)
        , _offset(offset) {
        }

        SGCL_INLINE_HOT constexpr std::errc code() const noexcept {
            return _reason == reason::out_of_range ? std::errc::result_out_of_range : std::errc::invalid_argument;
        }

        SGCL_INLINE_HOT constexpr reason why() const noexcept {
            return _reason;
        }

        SGCL_INLINE_HOT constexpr size_t offset() const noexcept {
            return _offset;
        }

        SGCL_INLINE_HOT string message() const noexcept {
            switch (_reason) {
                case reason::empty: return "an empty text";
                case reason::not_a_number: return "not a number";
                case reason::trailing: return "more after the number";
                case reason::out_of_range: return "a number out of the type's range";
            }
            return "not a number";
        }

        friend bool operator==(const number_error&, const number_error&) noexcept = default;

    private:
        reason _reason;
        size_t _offset;
    };

    namespace detail {
        SGCL_API number_error number_failure(std::string_view text, const char* end, std::errc ec) noexcept;
    }

    // A number from its text, the reverse of to_string: parse<int>("42"),
    // parse<double>("2.5"), parse<bool>("true"); the error when the text
    // is not exactly one number (no white space, no sign for an unsigned
    // type, nothing after the digits) or it does not fit the type. What
    // C#'s TryParse, Go's strconv and Java's parseInt do, as an expected:
    // std::from_chars under it, so no locale and no allocation. A base
    // other than 10 for the integers: parse<int>("ff", 16), from 2 to 36;
    // any other reads no number (not_a_number).
    template<class T>
    requires std::is_integral_v<T> && (!std::is_same_v<T, bool>)
    SGCL_INLINE_HOT expected<T, number_error> parse(std::string_view text, int base = 10) noexcept {
        if (base < 2 || base > 36) {
            // no number is written in it: from_chars would read past its
            // tables (a precondition of the standard's, undefined behaviour)
            return unexpected(number_error(text.empty() ? number_error::reason::empty : number_error::reason::not_a_number, 0));
        }
        T value;
        auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value, base);
        if (ec != std::errc() || end != text.data() + text.size() || text.empty()) {
            return unexpected(detail::number_failure(text, end, ec));
        }
        return value;
    }

    template<class T>
    requires std::is_floating_point_v<T>
    SGCL_INLINE_HOT expected<T, number_error> parse(std::string_view text) noexcept {
        T value;
        auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
        if (ec != std::errc() || end != text.data() + text.size() || text.empty()) {
            return unexpected(detail::number_failure(text, end, ec));
        }
        return value;
    }

    template<class T>
    requires std::is_same_v<T, bool>
    SGCL_INLINE_HOT expected<T, number_error> parse(std::string_view text) noexcept {
        if (text == "true") {
            return true;
        }
        if (text == "false") {
            return false;
        }
        return unexpected(number_error(text.empty() ? number_error::reason::empty : number_error::reason::not_a_number, 0));
    }
}

namespace sgcl::inline v1::detail {
    // The texts std::hash of a string and of a text slice take: a string, a
    // text slice, an array of characters (a literal), a CharT* or const
    // CharT*, and whatever converts to the view (a std::string, a
    // std::string_view); nullptr is none (DESIGN 985)
    template<class V, class CharT, class Traits>
    concept HashedText = (!std::same_as<V, std::nullptr_t>) && (std::same_as<V, basic_string<CharT, Traits>> || std::same_as<V, slice<const CharT>>
                      || (std::is_array_v<V> && std::same_as<std::remove_cv_t<std::remove_extent_t<V>>, CharT>)
                      || std::same_as<V, const CharT*> || std::same_as<V, CharT*>
                      || std::is_convertible_v<const V&, std::basic_string_view<CharT, Traits>>);

    template<class S, class V>
    SGCL_INLINE_HOT size_t text_hash(const V& s) noexcept {
        using View = typename S::view_type;
        if constexpr (std::is_same_v<V, S>) {
            return s.hash();
        } else if constexpr (std::is_array_v<V>) {
            return S::hash_of(array_text<typename S::value_type, typename S::traits_type>(s));
        } else if constexpr (std::is_pointer_v<V>) {
            return S::hash_of(View(s));
        } else if constexpr (requires { s.as_string_view(); }) {
            return S::hash_of(View(s.data(), s.size()));
        } else {
            return S::hash_of(View(s));
        }
    }
}

// A map keyed by strings is searched with a string_view or a literal as
// with a string, and no string is made for the search: the hash, the
// equality and the order of a string are transparent (the containers
// take a key of any type they accept, given that), and the hash of a
// view is the hash the string keeps.
namespace std {
    // One operator for every text, so that no argument has two
    // conversions to choose from (a slice and a std::string convert to a
    // string and to a view alike): a string's own hash, kept in its object;
    // for any other text the hash a string of its characters has, an
    // array (a literal) read to its first NUL or its end
    template<class CharT, class Traits>
    struct hash<sgcl::basic_string<CharT, Traits>> {
        using is_transparent = void;

        template<class V>
        requires sgcl::detail::HashedText<V, CharT, Traits>
        SGCL_INLINE_HOT size_t operator()(const V& s) const noexcept {
            return sgcl::detail::text_hash<sgcl::basic_string<CharT, Traits>>(s);
        }
    };

    template<class CharT>
    requires sgcl::detail::IsCharacter<CharT>
    struct hash<sgcl::slice<const CharT>> {
        using is_transparent = void;

        template<class V>
        requires sgcl::detail::HashedText<V, CharT, std::char_traits<CharT>>
        SGCL_INLINE_HOT size_t operator()(const V& s) const noexcept {
            return sgcl::detail::text_hash<sgcl::basic_string<CharT>>(s);
        }
    };

    template<class CharT>
    requires sgcl::detail::IsCharacter<CharT>
    struct equal_to<sgcl::slice<const CharT>> {
        using is_transparent = void;

        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            return a == b;
        }
    };

    template<class CharT>
    requires sgcl::detail::IsCharacter<CharT>
    struct less<sgcl::slice<const CharT>> {
        using is_transparent = void;

        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            return a < b;
        }
    };

    template<class CharT, class Traits>
    struct equal_to<sgcl::basic_string<CharT, Traits>> {
        using is_transparent = void;

        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            return a == b;
        }
    };

    template<class CharT, class Traits>
    struct less<sgcl::basic_string<CharT, Traits>> {
        using is_transparent = void;

        template<class A, class B>
        SGCL_INLINE_HOT bool operator()(const A& a, const B& b) const noexcept {
            return a < b;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::string) == 8);
    static_assert(alignof(sgcl::string) == 8);
}
#endif
// ABI layout end
