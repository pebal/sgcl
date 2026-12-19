//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/page.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/detail/thread.h>
#include <sgcl/core/detail/types.h>
#include <sgcl/core/mixin/detail/synth_three_way.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>

#include <atomic>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>

namespace sgcl::inline v1::io {
    class mapping;         // the slices of a mapped region (io/mapping.h, io/shared_memory.h)
    class shared_memory;
}

namespace sgcl::inline v1 {
    template<class CharT, class Traits>
    class basic_string;

    template<class T>
    class slice;

    // string_slice, a piece of text holding its owner (a string, a managed array, another slice), is declared once
    // in family.h beside slice's forward declaration (DESIGN 978, 979); another character type spells
    // slice<const CharT>

    namespace detail {
        // The fuzz harnesses' input (tests/fuzz/input.h, DESIGN 832): test-only,
        // defined there, the library has none
        struct FuzzInputAccess;

        // The library's makers of slices per element or token (below)
        struct SliceAccess;

        // A character type: slice<const CharT> gets the text interface
        template<class T>
        inline constexpr bool IsCharacter = std::is_same_v<T, char> || std::is_same_v<T, wchar_t> || std::is_same_v<T, char8_t> || std::is_same_v<T, char16_t> || std::is_same_v<T, char32_t>;

        struct NoText {};

        // Chosen by a specialization, not by conditional_t, so that
        // mixin::text<Derived, byte> is never named: its default char_traits
        // argument would instantiate the deprecated char_traits<byte>
        template<class T, class Derived, bool = IsCharacter<std::remove_const_t<T>>>
        struct SliceBaseOf { using type = NoText; };
        template<class T, class Derived>
        struct SliceBaseOf<T, Derived, true> { using type = mixin::text<Derived, std::remove_const_t<T>>; };

        template<class T, class Derived>
        using SliceBase = typename SliceBaseOf<T, Derived>::type;

        // mixin::comparable only for a slice of elements that are not
        // characters: a character slice compares as text, by the operators
        // of mixin::text (its memcmp == and its order by unsigned bytes),
        // which the provider's element walk would otherwise beat (DESIGN
        // 755); a distinct empty base per Derived, since two bases of one
        // type are not allowed
        template<class Derived>
        struct NoCompare {};

        template<class T, class Derived>
        using SliceCompareBase = std::conditional_t<IsCharacter<std::remove_const_t<T>>, NoCompare<Derived>, mixin::comparable<Derived, std::remove_cv_t<T>>>;

        // Whether a slice (or a string) of T has the code points as a second
        // kind of begin(): a text of bytes, UTF-8 (DESIGN 716)
        template<class T>
        inline constexpr bool HasRunes = IsCharacter<std::remove_cv_t<T>> && sizeof(T) == 1;

        // The iterator begin<K>() of a text gives (string.h, slice::begin):
        // the pointer to the elements for the default kind, K the element
        // type; runes::iterator, the code points decoded from UTF-8, for
        // K = char32_t, made here where runes is complete (R is runes, a
        // dependent name so that the class may stand before it)
        template<class K, class T, class R = runes>
        struct TextIteratorOf {
            using type = typename R::iterator;

            SGCL_INLINE_HOT static constexpr type at(std::string_view text, size_t pos) noexcept {
                return type(text, pos);
            }
        };

        template<class K, class T, class R>
        requires std::is_same_v<K, std::remove_cv_t<T>>
        struct TextIteratorOf<K, T, R> {
            using type = T*;
        };

        template<class K, class T>
        using TextIterator = typename TextIteratorOf<K, T>::type;

        // The families of slice<T> (DESIGN 735, 744): contiguous, ordered and
        // elements of its value type; sequence where the elements can be
        // written; text for string_slice, bytes for slice<const byte>
        template<class T, class V = std::remove_cv_t<T>>
        using SliceFamilies = JoinFamilies<
            std::conditional_t<std::is_const_v<T>,
                families<family::contiguous<V>, family::ordered<V>, family::elements<V>>,
                families<family::contiguous<V>, family::sequence<V>, family::ordered<V>, family::elements<V>>>,
            std::conditional_t<std::is_same_v<T, const char>, families<family::text>,
                std::conditional_t<std::is_same_v<T, const byte>, families<family::bytes>, families<>>>>;

        // What slice<const T> is made of through a family (DESIGN 682, 734):
        // a member of text (const char), bytes (const byte) or elements<T>
        template<class X, class T>
        concept DataMemberOf = std::is_const_v<T> && (!IsSlice<std::remove_cvref_t<X>>) && ListsFamilies<X>
            && ((std::is_same_v<T, const char> && req::declares<X, family::text>)
             || (std::is_same_v<T, const byte> && req::declares<X, family::bytes>)
             || req::declares<X, family::elements<std::remove_cv_t<T>>>);

        // Whether that construction can throw: the member's as_slice() or,
        // for a text without one, its as_string(); for a member of bytes
        // without one, its as_span() (the copy of the span itself never:
        // refused managed memory terminates)
        template<class T, class X>
        constexpr bool slice_from_nothrow() noexcept {
            if constexpr (requires(const X& x) { x.as_slice(); }) {
                return noexcept(std::declval<const X&>().as_slice());
            } else if constexpr (std::is_same_v<T, const char>) {
                return noexcept(std::declval<const X&>().as_string());
            } else {
                return noexcept(std::declval<const X&>().as_span());
            }
        }

        template<class T, class X>
        slice<T> slice_from(const X& x) noexcept(slice_from_nothrow<T, X>());

        // Whether that construction may allocate (DESIGN 887, 889): the
        // member has no as_slice() of its own — none at all (a bytes member
        // whose span is copied, a text whose string is built), or only the
        // one mixin::text derives, which may build a string. The provider's
        // is told by the class that declares the as_slice() the lookup finds,
        // as mixin::text tells its own forms apart (ProviderView); an
        // overload set, as a string's as_slice() beside as_slice(pos, n) or
        // a vector's const and non-const forms, is the class's own, and so is
        // one a base of the program's declares. Where it may allocate the
        // constructor is explicit, so the copy is spelled at the call
        template<class M>
        struct ProviderSlice : std::false_type {};

        template<class D, class CharT, class Traits, class S>
        struct ProviderSlice<S (mixin::text<D, CharT, Traits>::*)() const> : std::true_type {};

        template<class X>
        constexpr bool slice_from_allocates() noexcept {
            if constexpr (!requires(const X& x) { x.as_slice(); }) {
                return true;
            } else {
                return requires { requires ProviderSlice<decltype(&X::as_slice)>::value; };
            }
        }

        // The bytes of a member of family::bytes without as_slice() copied
        // into a buffer of their own, which the slice holds (src/core/slice.cpp);
        // the empty slice for no bytes
        SGCL_API slice<const byte> copy_into_slice(span<const byte> b) noexcept;

        // The refusal of elements without an owner (src/core/slice.cpp):
        // std::invalid_argument, a mistake of the calling program
        [[noreturn]] SGCL_API void throw_slice_without_owner();

        // The std view of the characters of a text slice; for a slice of
        // anything else a type that no argument converts to
        struct NoView { NoView() = delete; };

        template<class T, bool = IsCharacter<std::remove_const_t<T>>>
        struct TextViewOf { using type = NoView; };
        template<class T>
        struct TextViewOf<T, true> { using type = std::basic_string_view<std::remove_const_t<T>>; };

        template<class T>
        using TextView = typename TextViewOf<T>::type;

        // A std::basic_string of any traits and allocator: what a string
        // and a text slice take by a constructor of their own
        template<class T>
        inline constexpr bool IsStdString = false;
        template<class CharT, class Traits, class A>
        inline constexpr bool IsStdString<std::basic_string<CharT, Traits, A>> = true;

        // A text argument: a literal or another array of char, a
        // std::string_view, a text slice, a std::string. Where one name takes
        // a text and bytes (a family of bytes, a span), an overload of the
        // text for these, an exact match, keeps the text's meaning chosen
        template<class T>
        concept TextArgument = (std::is_array_v<T> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<T>>, char>)
                            || std::is_same_v<std::remove_cv_t<T>, std::string_view>
                            || std::is_same_v<std::remove_cv_t<T>, string_slice>
                            || std::is_same_v<std::remove_cv_t<T>, std::string>;

        // The tag of a slice whose owner keeps its elements alive from
        // outside itself: memory the managed object is responsible for
        // but that does not lie in it, a mapped region (io::mapping,
        // io::shared_memory: the object unmaps when it dies). The slice
        // holds the owner as any other. The debug check that the elements
        // lie in the owner is not made; the owner's type is noted instead,
        // so that a slice made again of the same owner and a piece of its
        // range (`slice(s.owner(), s.data(), n)`, the const conversion)
        // passes that check too
        struct OutsideOwner {
            explicit OutsideOwner() = default;
        };

        // Debug: the types noted by OutsideOwner, a handful in a program
        SGCL_API extern constinit std::atomic<const std::type_info*> outside_owner_types[8];

        SGCL_API bool note_outside_owner(const std::type_info& t) noexcept;

        SGCL_API bool is_outside_owner(const std::type_info& t) noexcept;

    }

    // A slice: the elements [begin, end) of some contiguous storage, and
    // the managed object they lie in, kept alive by the slice for as
    // long as the slice exists — what a slice is in Go (a piece of the
    // array that shares it and holds it), and what std::span and
    // std::string_view are not (a range with no duty to keep its memory).
    // Three words: the owner, a tracked_ptr to the object (the string,
    // the buffer of a vector, the block of a reader), and two raw
    // pointers into it. A slice always holds its owner (DESIGN 682, 825):
    // it is made of what holds a tracked_ptr to its memory — a string, a
    // vector, a managed array, another slice, a member of a data family
    // through its as_slice() — or of an owner given explicitly by whoever
    // knows it (the constructor with the owner): a pointer into an object
    // finds the object only within its first page, so nothing is guessed
    // from an address. Memory without an owner (a stack array, a std
    // container, a literal) is read through std::span and std::string_view,
    // never through a slice; only the empty slice has a null owner (the
    // constructor with the owner refuses a null one with elements).
    //
    // A slice is a tracked_ptr's copy: the barrier and, the first time on
    // a thread, the registration of its stack; the empty slice is three
    // word stores (a null roots nothing). The rule kept: a non-null owner
    // never lands on a stack the collector does not know (the constructor
    // from an owner, the copy and the assignment from an owned slice
    // register).
    // A slice lives where a tracked_ptr may: on a stack or in a managed
    // object. The elements are T: string_slice is text (with the
    // operations of std::string_view, mixin::text), slice<byte> a buffer
    // to read into, slice<const byte> data to write. A slice is a
    // range of the library (mixin::container_ops, mixin/): what a
    // vector can be asked, a slice of it can be asked too, and sorted in
    // place when its elements are not const.
    template<class T>
    class slice
    : public detail::SliceBase<T, slice<T>>
    , public detail::SliceCompareBase<T, slice<T>>
    , public mixin::container_ops<slice<T>, std::remove_cv_t<T>> {
    public:
        using element_type = T;
        using value_type = std::remove_cv_t<T>;
        // contiguous, ordered and elements of the value type; sequence only
        // where the elements can be written (slice<T>, not slice<const T>);
        // text for string_slice, bytes for slice<const byte>
        using families = detail::SliceFamilies<T>;
        using size_type = size_t;
        using difference_type = ptrdiff_t;
        using pointer = T*;
        using const_pointer = const T*;
        using reference = T&;
        using const_reference = const T&;
        using iterator = T*;
        using const_iterator = const T*;
        using reverse_iterator = std::reverse_iterator<iterator>;
        using const_reverse_iterator = std::reverse_iterator<const_iterator>;
        // The iterator of the kind K begin<K>() walks: iterator for the
        // default kind, runes::iterator for char32_t on a text of bytes
        template<class K = value_type>
        using basic_iterator = detail::TextIterator<K, T>;
        // The std view of the characters of a text slice
        // (basic_string_view<value_type>: string_slice's is string_view); for
        // a slice of anything else a type no argument converts to
        using view_type = detail::TextView<T>;

        static constexpr size_type npos = size_type(-1);

        // Empty, no owner
        SGCL_INLINE_HOT slice() noexcept
        : _object(nullptr, detail::unregistered) {
        }

        // The elements [first, last) of the managed object `owner`, which
        // the slice holds. A null owner with elements is refused in every
        // build, std::invalid_argument (a slice always holds its owner); a
        // null owner with an empty range makes the empty slice's equal
        SGCL_INLINE_HOT slice(const tracked_ptr<const void>& owner, T* first, T* last)
        : _object(owner)
        , _begin(first)
        , _end(last) {
            if (!_object && first != last) [[unlikely]] {
                detail::throw_slice_without_owner();
            }
            assert(_within_owner() && "the elements of a slice lie in its owner");
        }

        // The count tested before the sum: a null `first` with elements is
        // refused (no owner), never moved by n first
        SGCL_INLINE_HOT slice(const tracked_ptr<const void>& owner, T* first, size_type n)
        : _object(owner)
        , _begin(first)
        , _end(first) {
            if (n != 0) {
                if (!_object) [[unlikely]] {
                    detail::throw_slice_without_owner();
                }
                _end = first + n;
            }
            assert(_within_owner() && "the elements of a slice lie in its owner");
        }

        // A null is no slice: slice(nullptr) does not compile, nor does a
        // text slice of 0
        slice(std::nullptr_t) = delete;

        // A slice of T from a slice of a type that converts (T* from U*: a
        // const from a mutable), the owner carried over
        template<class U>
        requires (!std::is_same_v<U, T>) && std::is_convertible_v<U (*)[], T (*)[]>
        SGCL_INLINE_HOT slice(const slice<U>& o) noexcept
        : slice(o.owner(), o.data(), o.data() + o.size(), static_cast<detail::SliceAccess*>(nullptr)) {   // a slice holds its owner already
        }

        // The one constructor from another object (DESIGN 682, 734, 744): a
        // member of family::text (string_slice), family::bytes
        // (slice<const byte>) or family::elements<T> (slice<const T>),
        // through its as_slice(), the owner carried over: a string, a
        // vector, a managed array, a class of the program that declares the
        // family. A text with as_string() alone gives a slice of the string
        // it builds, which the slice holds; a member of bytes without
        // as_slice() has its as_span() copied into a buffer of its own
        // (DESIGN 712). Implicit for a member whose as_slice() is its own
        // (the slice shares its owner), explicit for one whose as_slice()
        // a provider derives or which has none, where the construction may
        // allocate: the copy is spelled at the call, slice<const byte>(a)
        // (DESIGN 887, 889). A slice is made of another slice by the
        // conversions above, never here
        template<class X>
        requires detail::DataMemberOf<X, T>
        SGCL_INLINE_HOT explicit(detail::slice_from_allocates<X>()) slice(const X& x) noexcept(detail::slice_from_nothrow<T, X>())
        : slice(detail::slice_from<T>(x)) {
        }

        // The bytes of a text slice (slice<const byte> alone): what is
        // written, hashed, compressed or encrypted is given as it is, the
        // bytes where they lie, the owner carried over
        template<class U>
        requires std::is_same_v<T, const byte> && std::is_same_v<std::remove_const_t<U>, char>
        SGCL_INLINE_HOT slice(const slice<U>& text) noexcept
        : slice(text.owner(), reinterpret_cast<const byte*>(text.data()), reinterpret_cast<const byte*>(text.data() + text.size()), Unchecked{}) {
        }

        // The copy: a null owner without the registration, an owner
        // through tracked_ptr's copy (the registration, the barrier)
        SGCL_INLINE_HOT slice(const slice& o) noexcept
        : _object(_held(o._object))
        , _begin(o._begin)
        , _end(o._end) {
        }

        SGCL_INLINE_HOT slice(slice&& o) noexcept
        : slice(static_cast<const slice&>(o)) {
        }

        // The assignment: a non-null owner arriving on this stack has the
        // thread registered first, as a constructor would
        SGCL_INLINE_HOT slice& operator=(const slice& o) noexcept {
            if (o._object) {
                detail::ensure_thread_registered();
            }
            _object = o._object;
            _begin = o._begin;
            _end = o._end;
            return *this;
        }

        SGCL_INLINE_HOT slice& operator=(slice&& o) noexcept {
            return *this = static_cast<const slice&>(o);
        }

        // The two raw words nulled: inside a managed object the pointer
        // map takes any word that only ever held addresses for a pointer
        // and traces it, so a dead slice's begin and end, left as they
        // were in a container's slot, would keep the object they point
        // into alive (an interior address within its first page)
        SGCL_INLINE_HOT ~slice() noexcept {
            *(T* volatile*)&_begin = nullptr;
            *(T* volatile*)&_end = nullptr;
        }

        // The object the elements lie in (or that keeps them, OutsideOwner);
        // null only for an empty slice: a default one and every empty piece
        // (subslice, first, last, substr, the trims; DESIGN 1025), while an
        // empty range given with its owner, or a container's empty buffer,
        // still holds it
        SGCL_INLINE_HOT const tracked_ptr<const void>& owner() const noexcept {
            return _object;
        }

        SGCL_INLINE_HOT T* data() const noexcept {
            return _begin;
        }

        SGCL_INLINE_HOT size_type size() const noexcept {
            return size_type(_end - _begin);
        }

        SGCL_INLINE_HOT size_type size_bytes() const noexcept {
            return size() * sizeof(T);
        }

        // Itself: what every container with a buffer answers, so that
        // generic code asks one question (family::elements, and the text
        // and bytes families' as_slice())
        SGCL_INLINE_HOT slice as_slice() const noexcept {
            return *this;
        }

        // A text slice's characters as the std view, which lives as long as
        // the elements do (family::text's optional as_string_view(), read
        // by mixin::text instead of a copy)
        SGCL_INLINE_HOT view_type as_string_view() const noexcept requires detail::IsCharacter<value_type> {
            return view_type(_begin, size());
        }

        // The bytes of a byte slice, or of a text slice's characters, as a
        // span (family::bytes' as_span()), living as long as the elements do
        SGCL_INLINE_HOT span<const byte> as_span() const noexcept requires (std::is_same_v<value_type, byte> || detail::IsCharacter<value_type>) {
            return span<const byte>(reinterpret_cast<const byte*>(_begin), size_bytes());
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _begin == _end;
        }

        SGCL_INLINE_HOT T& operator[](size_type i) const noexcept {
            assert(i < size());
            return _begin[i];
        }

        SGCL_INLINE_HOT T& front() const noexcept {
            assert(!empty());
            return *_begin;
        }

        SGCL_INLINE_HOT T& back() const noexcept {
            assert(!empty());
            return _end[-1];
        }

        // The iterators: the elements. A text of bytes has a second kind,
        // begin<char32_t>(): its code points decoded from UTF-8 as they are
        // walked (runes::iterator, bidirectional; the same iterator
        // runes() hands out), DESIGN 716
        SGCL_INLINE_HOT iterator begin() const noexcept requires (!detail::HasRunes<T>) { return _begin; }
        SGCL_INLINE_HOT iterator end() const noexcept requires (!detail::HasRunes<T>) { return _end; }

        template<class K = value_type>
        requires detail::HasRunes<T> && (std::same_as<K, value_type> || std::same_as<K, char32_t>)
        SGCL_INLINE_HOT basic_iterator<K> begin() const noexcept {
            if constexpr (std::same_as<K, value_type>) {
                return _begin;
            } else {
                return detail::TextIteratorOf<K, T>::at(_bytes_view(), 0);
            }
        }

        template<class K = value_type>
        requires detail::HasRunes<T> && (std::same_as<K, value_type> || std::same_as<K, char32_t>)
        SGCL_INLINE_HOT basic_iterator<K> end() const noexcept {
            if constexpr (std::same_as<K, value_type>) {
                return _end;
            } else {
                return detail::TextIteratorOf<K, T>::at(_bytes_view(), size());
            }
        }

        SGCL_INLINE_HOT const_iterator cbegin() const noexcept { return _begin; }
        SGCL_INLINE_HOT const_iterator cend() const noexcept { return _end; }
        SGCL_INLINE_HOT reverse_iterator rbegin() const noexcept { return reverse_iterator(_end); }
        SGCL_INLINE_HOT reverse_iterator rend() const noexcept { return reverse_iterator(_begin); }
        SGCL_INLINE_HOT const_reverse_iterator crbegin() const noexcept { return rbegin(); }
        SGCL_INLINE_HOT const_reverse_iterator crend() const noexcept { return rend(); }

        // The elements [pos, pos + n) as a slice of the same owner, the
        // empty slice without an owner when n is 0 (every piece of a slice
        // and of a string: an empty one keeps nothing alive, DESIGN 1025);
        // std::span's names for the same
        SGCL_INLINE_HOT slice subslice(size_type pos, size_type n = npos) const {
            if (pos > size()) {
                throw out_of_range("sgcl::slice::subslice");
            }
            return _part(_begin + pos, _begin + pos + std::min(n, size() - pos));
        }

        SGCL_INLINE_HOT slice subspan(size_type pos, size_type n = npos) const {
            return subslice(pos, n);
        }

        SGCL_INLINE_HOT slice first(size_type n) const noexcept {
            assert(n <= size());
            return _part(_begin, _begin + n);
        }

        SGCL_INLINE_HOT slice last(size_type n) const noexcept {
            assert(n <= size());
            return _part(_end - n, _end);
        }

        // The slice narrowed in place, as std::string_view's
        SGCL_INLINE_HOT void remove_prefix(size_type n) noexcept {
            assert(n <= size());
            _begin += n;
        }

        SGCL_INLINE_HOT void remove_suffix(size_type n) noexcept {
            assert(n <= size());
            _end -= n;
        }

        // For a std interface: the range without the owner
        SGCL_INLINE_HOT operator std::span<T>() const noexcept {
            return std::span<T>(_begin, _end);
        }

        SGCL_INLINE_HOT void swap(slice& o) noexcept {
            slice t = *this;
            *this = o;
            o = t;
        }

        // Text (slice<const CharT>): the slice without the characters of
        // `chars` (white space by default) at both ends, at the start, at
        // the end; without a prefix or a suffix when it is there — each
        // a slice of the same owner, nothing copied, the empty slice
        // without an owner when nothing is left (the positions are the
        // provider's, mixin::text::_trimmed, the same as a string's)
        SGCL_INLINE_HOT slice trim() const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Both));
        }

        SGCL_INLINE_HOT slice trim(view_type chars) const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Both, chars));
        }

        SGCL_INLINE_HOT slice trim_left() const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Left));
        }

        SGCL_INLINE_HOT slice trim_left(view_type chars) const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Left, chars));
        }

        SGCL_INLINE_HOT slice trim_right() const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Right));
        }

        SGCL_INLINE_HOT slice trim_right(view_type chars) const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_trimmed(detail::TrimEnds::Right, chars));
        }

        // The characters to trim as code points: trim(U"«»")
        SGCL_INLINE_HOT slice trim(std::u32string_view set) const noexcept requires (detail::IsCharacter<value_type> && !std::is_same_v<value_type, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Both, set));
        }

        SGCL_INLINE_HOT slice trim_left(std::u32string_view set) const noexcept requires (detail::IsCharacter<value_type> && !std::is_same_v<value_type, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Left, set));
        }

        SGCL_INLINE_HOT slice trim_right(std::u32string_view set) const noexcept requires (detail::IsCharacter<value_type> && !std::is_same_v<value_type, char32_t>) {
            return _part(this->_trimmed(detail::TrimEnds::Right, set));
        }

        SGCL_INLINE_HOT slice trim_prefix(view_type prefix) const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_without_prefix(prefix));
        }

        SGCL_INLINE_HOT slice trim_suffix(view_type suffix) const noexcept requires detail::IsCharacter<value_type> {
            return _part(this->_without_suffix(suffix));
        }

        // nullptr and a literal 0 (or NULL, an integer) are no text: deleted
        // rather than read as a null C string through the view (DESIGN 985).
        // Templates, so that {} still takes the view, as it did
        slice trim(std::same_as<std::nullptr_t> auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim(std::integral auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_left(std::same_as<std::nullptr_t> auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_left(std::integral auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_right(std::same_as<std::nullptr_t> auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_right(std::integral auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_prefix(std::same_as<std::nullptr_t> auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_prefix(std::integral auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_suffix(std::same_as<std::nullptr_t> auto) const requires detail::IsCharacter<value_type> = delete;
        slice trim_suffix(std::integral auto) const requires detail::IsCharacter<value_type> = delete;

        // substr: std::string_view's name for subslice, on text
        SGCL_INLINE_HOT slice substr(size_type pos = 0, size_type n = npos) const requires detail::IsCharacter<value_type> {
            return subslice(pos, n);
        }

        // contains: a name in two bases (mixin::text's, of a substring or a
        // character; mixin::container_ops's, of an element) is ambiguous, so the
        // slice says which — the text's for text, the element's otherwise
        SGCL_INLINE_HOT bool contains(view_type s) const noexcept requires detail::IsCharacter<value_type> {
            return detail::SliceBase<T, slice>::contains(s);
        }

        SGCL_INLINE_HOT bool contains(value_type c) const noexcept requires detail::IsCharacter<value_type> {
            return detail::SliceBase<T, slice>::contains(c);
        }

        SGCL_INLINE_HOT bool contains(char32_t c) const noexcept requires (detail::IsCharacter<value_type> && !std::is_same_v<value_type, char32_t>) {
            return detail::SliceBase<T, slice>::contains(c);
        }

        bool contains(std::same_as<int> auto) const requires detail::IsCharacter<value_type> = delete;   // 'ż' is an int: write U'ż' (a template: slice<int> has contains(int) already)
        bool contains(std::nullptr_t) const requires detail::IsCharacter<value_type> = delete;   // no text: not a null C string (DESIGN 985)

        // A slice of writable elements against the read-only slice of such
        // elements (slice<int> == slice<const int>, both ways): the elements
        // compared, as two slices of one type are by mixin::comparable,
        // whose operators take exactly two of one type (DESIGN 674, 755); a
        // character slice has the text's operators for this
        template<class U = T>
        requires (!std::is_const_v<T>) && std::same_as<U, T> && (!detail::IsCharacter<U>) && req::equatable<U>
        SGCL_INLINE_HOT friend bool operator==(const slice& a, const slice<const U>& b) {
            return slice<const U>(a) == b;
        }

        template<class U = T>
        requires (!std::is_const_v<T>) && std::same_as<U, T> && (!detail::IsCharacter<U>) && req::comparable<U>
        SGCL_INLINE_HOT friend typename detail::ThreeWayResult<U>::type operator<=>(const slice& a, const slice<const U>& b) {
            return slice<const U>(a) <=> b;
        }

        SGCL_INLINE_HOT bool contains(const auto& value) const requires (!detail::IsCharacter<value_type>) && detail::EquatableElements<slice> {
            return mixin::container_ops<slice, value_type>::contains(value);
        }

    private:
        struct Unchecked {};

        // The bytes of a text of bytes, for the code points (begin<char32_t>)
        SGCL_INLINE_HOT std::string_view _bytes_view() const noexcept requires detail::HasRunes<T> {
            return std::string_view(reinterpret_cast<const char*>(_begin), size());
        }

        // The library's own: the elements [first, last) of memory outside
        // the managed object `owner`, which keeps that memory alive for as
        // long as it lives (detail::OutsideOwner: a mapped region, io's
        // mapping and shared_memory; the fuzz harnesses' exact buffer,
        // test-only); the slice holds it
        SGCL_INLINE_HOT slice(const tracked_ptr<const void>& owner, T* first, T* last, detail::OutsideOwner) noexcept
        : slice(owner, first, last, Unchecked{}) {
            assert((!owner || detail::note_outside_owner(detail::Page::metadata_of(owner.get()).type_info)) && "the owner's type noted");
        }

        // The library's own (detail::SliceAccess): the elements [first, last)
        // of `owner` for a maker whose owner holds every non-empty range it
        // gives (a string's word, a vector's buffer, a reader's block), with
        // no test of a null owner in an optimized build; a build with
        // assertions checks it and the range
        SGCL_INLINE_HOT slice(const tracked_ptr<const void>& owner, T* first, T* last, detail::SliceAccess*) noexcept
        : _object(owner)
        , _begin(first)
        , _end(last) {
            assert((_object || first == last) && "a slice of elements holds its owner");
            assert(_within_owner() && "the elements of a slice lie in its owner");
        }

        // The same, into a slice made already (detail::SliceAccess::set): a
        // result made in place, as the assignment stores the owner
        SGCL_INLINE_HOT void _set(const tracked_ptr<const void>& owner, T* first, T* last) noexcept {
            if (owner) {
                detail::ensure_thread_registered();
            }
            _object = owner;
            _begin = first;
            _end = last;
            assert((_object || first == last) && "a slice of elements holds its owner");
            assert(_within_owner() && "the elements of a slice lie in its owner");
        }

        friend struct detail::SliceAccess;
        friend class io::mapping;
        friend class io::shared_memory;
        friend struct detail::FuzzInputAccess;   // a malloc'd buffer of exactly the input's size, held by a managed block (DESIGN 832)

        SGCL_INLINE_HOT slice(const tracked_ptr<const void>& owner, T* first, T* last, Unchecked) noexcept
        : _object(_held(owner))
        , _begin(first)
        , _end(last) {
        }

        // The owner's word for a new slice: a null one without the
        // registration (the empty slice is three plain stores), a held one
        // through tracked_ptr's copy (the registration, the barrier)
        SGCL_INLINE_HOT static tracked_ptr<const void> _held(const tracked_ptr<const void>& owner) noexcept {
            if (owner) {
                return owner;
            }
            return tracked_ptr<const void>(nullptr, detail::unregistered);
        }

        // A piece of this slice, [from, to): of the same owner, or the empty
        // slice, no owner, when nothing is in it (DESIGN 1025: an empty
        // piece keeps nothing alive, as a string's)
        SGCL_INLINE_HOT slice _part(T* from, T* to) const noexcept {
            return from == to ? slice() : slice(_object, from, to, Unchecked{});
        }

        SGCL_INLINE_HOT slice _part(detail::TrimRange r) const noexcept {
            return _part(_begin + r.from, _begin + r.to);
        }

        // Whether [begin, end) lies in the owner (debug): the owner's
        // object from its page, its size from the page's metadata
        bool _within_owner() const noexcept {
            if (!_object) {
                return true;
            }
            auto page = detail::Page::page_of(_object.get());
            auto base = static_cast<const char*>(page->pointer_of(page->index_of(_object.get())));
            auto end = page->is_array ? reinterpret_cast<const char*>(page->data) + page->data_size() : base + page->object_size;   // a buffer or a large object: the rest of its pages
            auto first = reinterpret_cast<const char*>(_begin);
            auto last = reinterpret_cast<const char*>(_end);
            if (first >= base && last <= end && first <= last) {
                return true;
            }
            return first <= last && detail::is_outside_owner(page->metadata->type_info);   // memory the owner keeps from outside (detail::OutsideOwner)
        }

        tracked_ptr<const void> _object;
        T* _begin = nullptr;
        T* _end = nullptr;
    };

    namespace detail {
        // The owner constructor for the library's makers of slices per
        // element or token, whose owner holds every non-empty range they
        // give: a string's as_slice, substr and pieces, a vector's
        // as_slice, a buffered reader's block, a text reader's buffer. The
        // public constructor's test of a null owner is left out of those
        // paths (measured: a buffered reader's read_line from a file 11.9 ->
        // 13.2 ns a line with the test in its in-place result); a build with
        // assertions still checks it
        struct SliceAccess {
            template<class T>
            SGCL_INLINE_HOT static slice<T> held(const tracked_ptr<const void>& owner, T* first, T* last) noexcept {
                return slice<T>(owner, first, last, static_cast<SliceAccess*>(nullptr));
            }

            template<class T>
            SGCL_INLINE_HOT static slice<T> held(const tracked_ptr<const void>& owner, T* first, size_t n) noexcept {
                return slice<T>(owner, first, first + n, static_cast<SliceAccess*>(nullptr));
            }

            // The same into a slice already made (an empty one in a result
            // made in place), not through a copy of a slice made apart
            template<class T>
            SGCL_INLINE_HOT static void set(slice<T>& s, const tracked_ptr<const void>& owner, T* first, size_t n) noexcept {
                s._set(owner, first, first + n);
            }
        };
    }

    // The slice a member of a data family gives (the constructor above):
    // its as_slice() as it is or converted (a text slice's bytes with the
    // owner kept), else the slice of the string a text builds, else a copy
    // of a bytes member's span into a buffer of its own
    template<class T, class X>
    SGCL_INLINE_HOT slice<T> detail::slice_from(const X& x) noexcept(slice_from_nothrow<T, X>()) {
        if constexpr (requires { x.as_slice(); }) {
            return slice<T>(x.as_slice());   // as it is, a const one of it, or a text's characters as bytes: the owner carried over
        } else if constexpr (std::is_same_v<T, const char>) {
            return x.as_string().as_slice();   // the string the class builds, held by the slice
        } else {
            return copy_into_slice(x.as_span());   // a copy into a buffer of its own
        }
    }

    // The bytes of a slice, as std::as_bytes
    template<class T>
    SGCL_INLINE_HOT slice<const byte> as_bytes(const slice<T>& s) noexcept {
        return slice<const byte>(s.owner(), reinterpret_cast<const byte*>(s.data()), s.size_bytes());
    }

    template<class T>
    requires (!std::is_const_v<T>)
    SGCL_INLINE_HOT slice<byte> as_writable_bytes(const slice<T>& s) noexcept {
        return slice<byte>(s.owner(), reinterpret_cast<byte*>(s.data()), s.size_bytes());
    }

    // runes: the code points of a UTF-8 text, decoded as they are walked —
    // what runes() of a string or a text slice returns, Go's
    // `for i, r := range s`. A bidirectional range of char32_t over a slice of
    // the text, which holds its object for as long as the range lives
    // (`for (char32_t c : string("żółw").runes())` is safe); an invalid
    // byte is one code point, utf8::replacement. The iterator knows the
    // byte position of its code point (pos()) and its width (width()),
    // for the code that goes back to the bytes. A range of the library:
    // mixin::container_ops, so `s.runes().contains(U'ż')`,
    // `s.runes().count_of(unicode::is_upper)`, `s.runes().find_if(...)`.
    class runes
    : public mixin::container_ops<runes, char32_t> {
    public:
        using value_type = char32_t;
        using families = sgcl::families<family::bidirectional<value_type>>;
        using size_type = size_t;

        class iterator {
        public:
            using iterator_concept = std::bidirectional_iterator_tag;
            using iterator_category = std::bidirectional_iterator_tag;
            using value_type = char32_t;
            using difference_type = ptrdiff_t;
            using reference = char32_t;
            using pointer = void;

            iterator() noexcept = default;

            SGCL_INLINE_HOT char32_t operator*() const noexcept {
                return _c;
            }

            SGCL_INLINE_HOT iterator& operator++() noexcept {
                _pos += _n;
                _decode();
                return *this;
            }

            SGCL_INLINE_HOT iterator operator++(int) noexcept {
                iterator t = *this;
                ++*this;
                return t;
            }

            // Back to the code point before this one: utf8::decode_last,
            // which agrees with decode on every width (one byte for a byte
            // that is not the end of a valid sequence), so --(++it) == it
            // on any bytes; undefined at begin(), as with std
            SGCL_INLINE_HOT iterator& operator--() noexcept {
                auto [c, n] = utf8::decode_last(_text, _pos);
                _pos -= n;
                _c = c;
                _n = n;
                return *this;
            }

            SGCL_INLINE_HOT iterator operator--(int) noexcept {
                iterator t = *this;
                --*this;
                return t;
            }

            SGCL_INLINE_HOT friend bool operator==(const iterator& a, const iterator& b) noexcept {
                return a._pos == b._pos;
            }

            // The byte position of the code point in the text, and its width in bytes
            SGCL_INLINE_HOT size_t pos() const noexcept {
                return _pos;
            }

            SGCL_INLINE_HOT size_t width() const noexcept {
                return _n;
            }

        private:
            friend class runes;
            template<class K, class T, class R> friend struct detail::TextIteratorOf;   // begin<char32_t>() of a string or a text slice

            SGCL_INLINE_HOT iterator(std::string_view text, size_t pos) noexcept
            : _text(text)
            , _pos(pos) {
                _decode();
            }

            SGCL_INLINE_HOT void _decode() noexcept {
                auto [c, n] = utf8::decode(_text, _pos);
                _c = c;
                _n = n;
            }

            std::string_view _text;
            size_t _pos = 0;
            size_t _n = 0;
            char32_t _c = 0;
        };

        using const_iterator = iterator;

        runes() noexcept = default;

        SGCL_INLINE_HOT explicit runes(const string_slice& text) noexcept
        : _text(text) {
        }

        SGCL_INLINE_HOT iterator begin() const noexcept {
            return iterator(_text.as_string_view(), 0);
        }

        SGCL_INLINE_HOT iterator end() const noexcept {
            return iterator(_text.as_string_view(), _text.size());
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _text.empty();
        }

        // The code points: walked and counted, not stored
        SGCL_INLINE_HOT size_type count() const noexcept {
            return utf8::count(_text.as_string_view());
        }

        // The text the range walks
        SGCL_INLINE_HOT const string_slice& text() const noexcept {
            return _text;
        }

    private:
        string_slice _text;
    };
}

// runes(): declared in the text mixin, defined here where runes and slice
// are complete; a string's as_slice() and a slice's as_slice() hand the
// text over with its object
template<class D, class CharT, class Traits>
SGCL_INLINE_HOT sgcl::runes sgcl::mixin::text<D, CharT, Traits>::runes() const noexcept(_nothrow()) requires (sizeof(CharT) == 1) {
    auto s = _self().as_slice();
    return sgcl::runes(sgcl::string_slice(s.owner(), reinterpret_cast<const char*>(s.data()), s.size()));
}

// The hash of a text slice: the hash a string of the same characters
// has (string.h: std::hash<basic_string>, transparent), defined there

// A slice is a view (DESIGN 528), as std::span is: copied in O(1) (its
// object's word and two pointers), so views::all takes it as it is and
// ranges::to does not build one
template<class T>
inline constexpr bool std::ranges::enable_view<sgcl::slice<T>> = true;

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::slice<int>) == 24);
    static_assert(alignof(sgcl::slice<int>) == 8);
}
#endif
// ABI layout end
