//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Multidimensional views (DESIGN 528, 611); not in sgcl/core.h. The
// standard's <mdspan> (C++23, with C++26's dims and submdspan) where the
// standard library of the build has each by its feature-test macro, the
// library's own otherwise (sgcl/core/detail/mdspan.h, submdspan.h);
// SGCL_NUMERIC_OWN takes the library's own for all (its tests). And the
// library's own mdslice<T, Rank>: a slice seen as a Rank-dimensional array,
// which holds the slice's owner as a slice does.
#pragma once

#include <version>   // IWYU pragma: keep (needed by C++23)

#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/detail/mdspan.h>
#include <sgcl/core/detail/submdspan.h>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>

#if defined(__cpp_lib_mdspan) && !defined(SGCL_NUMERIC_OWN)
#define SGCL_NUMERIC_STD_MDSPAN 1
#endif
#if defined(__cpp_lib_submdspan) && !defined(SGCL_NUMERIC_OWN)
#define SGCL_NUMERIC_STD_SUBMDSPAN 1
#endif

namespace sgcl::inline v1 {
    using std::dynamic_extent;

#if defined(SGCL_NUMERIC_STD_MDSPAN)
    using std::extents;
    using std::dextents;
    using std::layout_left;
    using std::layout_right;
    using std::layout_stride;
    using std::default_accessor;
    using std::mdspan;
#else
    using detail::md::extents;
    using detail::md::dextents;
    using detail::md::layout_left;
    using detail::md::layout_right;
    using detail::md::layout_stride;
    using detail::md::default_accessor;
    using detail::md::mdspan;
#endif

#if defined(SGCL_NUMERIC_STD_MDSPAN) && __cpp_lib_mdspan >= 202406L
    using std::dims;
#else
    // C++26: dextents with the rank first and size_t by default
    template<size_t Rank, class IndexType = size_t>
    using dims = dextents<IndexType, Rank>;
#endif

#if defined(SGCL_NUMERIC_STD_SUBMDSPAN)
    using std::full_extent_t;
    using std::full_extent;
    using std::strided_slice;
    using std::submdspan_mapping_result;
    using std::submdspan_extents;
    using std::submdspan;
#else
    using detail::md::full_extent_t;
    using detail::md::full_extent;
    using detail::md::strided_slice;
    using detail::md::submdspan_mapping_result;
    using detail::md::submdspan_extents;
    using detail::md::submdspan;
#endif

    template<class T, size_t Rank>
    class mdslice;

    namespace detail {
        [[noreturn]] SGCL_API void throw_mdslice_shape();
        [[noreturn]] SGCL_API void throw_mdslice_reach();
        [[noreturn]] SGCL_API void throw_mdslice_index();

        // The arithmetic of views of T, which core does not define: a
        // module that does (math, for double: math/matrix.h, beside matrix)
        // specializes this with the static functions multiply, divide,
        // add, subtract and negate, each the overloads its operators take;
        // without it a view has no operators (DESIGN 1015)
        template<class T>
        struct MdsliceArithmetic;

        template<class A>
        inline constexpr bool IsMdslice = false;

        template<class T, size_t Rank>
        inline constexpr bool IsMdslice<mdslice<T, Rank>> = true;
    }

    // The library's own: the elements of a slice seen as a Rank-dimensional
    // array, row-major by default or with strides of any choice (in
    // elements). It holds the slice, and so its owner (a vector's buffer, an
    // image's pixels stay alive while it lives); it may be returned, kept in
    // a managed object and passed to compiled functions, and lives where a
    // slice lives (a stack or a managed object). Its layout is fixed: the
    // slice, the Rank extents, the Rank strides
    template<class T, size_t Rank = 2>
    class mdslice {
        static_assert(Rank >= 1, "sgcl::mdslice: a rank of at least 1");

    public:
        using element_type = T;
        using value_type = std::remove_cv_t<T>;
        using size_type = size_t;
        using reference = T&;

        // Empty: every extent 0
        mdslice() noexcept
        : _extents{}
        , _strides{} {
        }

        // Row-major over s: the product of the extents must be s.size()
        // (length_error otherwise, an overflow included)
        mdslice(const slice<T>& s, const array<size_t, Rank>& extents)
        : _elements(s) {
            size_t n = 1;
            for (size_t r = 0; r < Rank; ++r) {
                _extents[r] = extents[r];
                if (__builtin_mul_overflow(n, extents[r], &n)) {
                    detail::throw_mdslice_shape();
                }
            }
            if (n != s.size()) {
                detail::throw_mdslice_shape();
            }
            ptrdiff_t stride = 1;
            for (size_t r = Rank; r-- > 0;) {
                _strides[r] = stride;
                stride *= ptrdiff_t(extents[r] ? extents[r] : 1);
            }
        }

        // Any strides: every element the extents and strides reach must lie
        // in s, element (0, ...) at its start (length_error otherwise)
        mdslice(const slice<T>& s, const array<size_t, Rank>& extents, const array<ptrdiff_t, Rank>& strides)
        : _elements(s) {
            for (size_t r = 0; r < Rank; ++r) {
                _extents[r] = extents[r];
                _strides[r] = strides[r];
            }
            _check_reach();
        }

        // The slice of a container (a vector, a dynamic_array, an array),
        // row-major
        template<class C>
        requires(!std::is_same_v<std::remove_cvref_t<C>, slice<T>> && std::is_convertible_v<C&, slice<T>>)
        mdslice(C& container, const array<size_t, Rank>& extents)
        : mdslice(slice<T>(container), extents) {
        }

        // The element at the indices, one per dimension: unchecked in
        // Release, asserted in Debug
        template<class... I>
        requires(sizeof...(I) == Rank && (std::is_convertible_v<I, size_t> && ...))
        SGCL_INLINE_HOT T& operator()(I... i) const noexcept {
            return _elements.data()[_offset(size_t(i)...)];
        }

#if defined(__cpp_multidimensional_subscript)
        template<class... I>
        requires(sizeof...(I) == Rank && (std::is_convertible_v<I, size_t> && ...))
        SGCL_INLINE_HOT T& operator[](I... i) const noexcept {
            return _elements.data()[_offset(size_t(i)...)];
        }
#else
        template<class I>
        requires(Rank == 1 && std::is_convertible_v<I, size_t>)
        SGCL_INLINE_HOT T& operator[](I i) const noexcept {
            return _elements.data()[_offset(size_t(i))];
        }
#endif

        // The same, checked: out_of_range for an index past its extent
        T& at(const array<size_t, Rank>& i) const {
            ptrdiff_t at = 0;
            for (size_t r = 0; r < Rank; ++r) {
                if (i[r] >= _extents[r]) {
                    detail::throw_mdslice_index();
                }
                at += ptrdiff_t(i[r]) * _strides[r];
            }
            return _elements.data()[at];
        }

        SGCL_INLINE_HOT size_t extent(size_t r) const noexcept {
            assert(r < Rank && "sgcl::mdslice::extent: not a rank index");
            return _extents[r];
        }

        SGCL_INLINE_HOT ptrdiff_t stride(size_t r) const noexcept {
            assert(r < Rank && "sgcl::mdslice::stride: not a rank index");
            return _strides[r];
        }

        static constexpr size_t rank() noexcept {
            return Rank;
        }

        // The number of elements: the product of the extents
        SGCL_INLINE_HOT size_t size() const noexcept {
            size_t n = 1;
            for (size_t r = 0; r < Rank; ++r) {
                n *= _extents[r];
            }
            return n;
        }

        SGCL_INLINE_HOT bool empty() const noexcept {
            return size() == 0;
        }

        // Row-major without gaps: the elements are elements() in order
        bool contiguous() const noexcept {
            ptrdiff_t expected = 1;
            for (size_t r = Rank; r-- > 0;) {
                if (_extents[r] > 1 && _strides[r] != expected) {
                    return false;
                }
                expected *= ptrdiff_t(_extents[r] ? _extents[r] : 1);
            }
            return true;
        }

        // The slice it was made of, the owner included
        SGCL_INLINE_HOT const slice<T>& elements() const noexcept {
            return _elements;
        }

        // A part, the rank kept: per dimension a pair{begin, end}, an index
        // (that dimension kept with extent 1) or full_extent; out_of_range
        // for a part outside the extents
        template<class... P>
        requires(sizeof...(P) == Rank)
        mdslice sub(P... parts) const {
            mdslice r;
            ptrdiff_t start = 0;
            size_t d = 0;
            const auto one = [&](const auto& p) {
                using Part = std::remove_cvref_t<decltype(p)>;
                size_t b = 0;
                size_t e = _extents[d];
                if constexpr (std::is_convertible_v<Part, full_extent_t>) {
                } else if constexpr (std::is_convertible_v<Part, size_t>) {
                    b = size_t(p);
                    if (b >= _extents[d]) {
                        detail::throw_mdslice_index();
                    }
                    e = b + 1;
                } else {
                    b = size_t(p.first);
                    e = size_t(p.second);
                }
                if (b > e || e > _extents[d]) {
                    detail::throw_mdslice_index();
                }
                r._extents[d] = e - b;
                r._strides[d] = _strides[d];
                start += ptrdiff_t(b) * _strides[d];
                ++d;
            };
            (one(parts), ...);
            r._elements = _rest_from(start);
            r._trim();
            return r;
        }

        // Row i: the first dimension taken away (out_of_range past it)
        mdslice<T, Rank - 1> row(size_t i) const requires(Rank >= 2) {
            if (i >= _extents[0]) {
                detail::throw_mdslice_index();
            }
            array<size_t, Rank - 1> e{};
            array<ptrdiff_t, Rank - 1> s{};
            for (size_t r = 1; r < Rank; ++r) {
                e[r - 1] = _extents[r];
                s[r - 1] = _strides[r];
            }
            mdslice<T, Rank - 1> out;
            out._elements = _rest_from(ptrdiff_t(i) * _strides[0]);
            out._extents = e;
            out._strides = s;
            out._trim();
            return out;
        }

        // Rows and columns swapped: the strides swapped, nothing copied
        mdslice transposed() const noexcept requires(Rank == 2) {
            mdslice t = *this;
            std::swap(t._extents[0], t._extents[1]);
            std::swap(t._strides[0], t._strides[1]);
            return t;
        }

        // A view for code written for std::mdspan: no owner held (the
        // mdslice, or another holder of the elements, keeps them); the
        // strides must be above zero (asserted in Debug)
        mdspan<T, dextents<size_t, Rank>, layout_stride> view() const noexcept {
            using M = typename layout_stride::template mapping<dextents<size_t, Rank>>;
            std::array<size_t, Rank> e{};
            std::array<size_t, Rank> s{};
            for (size_t r = 0; r < Rank; ++r) {
                assert(_strides[r] > 0 && "sgcl::mdslice::view: a stride not above zero");
                e[r] = _extents[r];
                s[r] = size_t(_strides[r]);
            }
            return mdspan<T, dextents<size_t, Rank>, layout_stride>(_elements.data(), M(dextents<size_t, Rank>(e), s));
        }

        // The operators of views, found by argument-dependent lookup: those
        // of detail::MdsliceArithmetic<the element type>, where a module
        // defines it (math's for double: product, sums, scaling; see
        // math/matrix.h), none otherwise. The view that owns an expression
        // is its first operand that is a view, so one operator answers it
        template<class A, class B>
            requires(std::is_same_v<A, mdslice> || (!detail::IsMdslice<A> && std::is_same_v<B, mdslice>))
        friend auto operator*(const A& a, const B& b)
            -> decltype(detail::MdsliceArithmetic<std::remove_const_t<typename std::conditional_t<std::is_same_v<A, mdslice>, A, B>::element_type>>::multiply(a, b)) {
            return detail::MdsliceArithmetic<std::remove_const_t<T>>::multiply(a, b);
        }

        template<class A, class B>
            requires(std::is_same_v<A, mdslice> || (!detail::IsMdslice<A> && std::is_same_v<B, mdslice>))
        friend auto operator/(const A& a, const B& b)
            -> decltype(detail::MdsliceArithmetic<std::remove_const_t<typename std::conditional_t<std::is_same_v<A, mdslice>, A, B>::element_type>>::divide(a, b)) {
            return detail::MdsliceArithmetic<std::remove_const_t<T>>::divide(a, b);
        }

        template<class A, class B>
            requires(std::is_same_v<A, mdslice> || (!detail::IsMdslice<A> && std::is_same_v<B, mdslice>))
        friend auto operator+(const A& a, const B& b)
            -> decltype(detail::MdsliceArithmetic<std::remove_const_t<typename std::conditional_t<std::is_same_v<A, mdslice>, A, B>::element_type>>::add(a, b)) {
            return detail::MdsliceArithmetic<std::remove_const_t<T>>::add(a, b);
        }

        template<class A, class B>
            requires(std::is_same_v<A, mdslice> || (!detail::IsMdslice<A> && std::is_same_v<B, mdslice>))
        friend auto operator-(const A& a, const B& b)
            -> decltype(detail::MdsliceArithmetic<std::remove_const_t<typename std::conditional_t<std::is_same_v<A, mdslice>, A, B>::element_type>>::subtract(a, b)) {
            return detail::MdsliceArithmetic<std::remove_const_t<T>>::subtract(a, b);
        }

        template<class A>
            requires std::is_same_v<A, mdslice>
        friend auto operator-(const A& a) -> decltype(detail::MdsliceArithmetic<std::remove_const_t<typename A::element_type>>::negate(a)) {
            return detail::MdsliceArithmetic<std::remove_const_t<T>>::negate(a);
        }

        operator mdslice<const T, Rank>() const noexcept requires(!std::is_const_v<T>) {
            mdslice<const T, Rank> c;
            c._elements = _elements;
            c._extents = _extents;
            c._strides = _strides;
            return c;
        }

    private:
        template<class, size_t>
        friend class mdslice;

        template<class... I>
        SGCL_INLINE_HOT ptrdiff_t _offset(I... i) const noexcept {
            size_t r = 0;
            ptrdiff_t at = 0;
            ((assert(i < _extents[r] && "sgcl::mdslice: an index past its extent"), at += ptrdiff_t(i) * _strides[r], ++r), ...);
            return at;
        }

        // The elements from `start` to the end of the slice (the owner kept)
        slice<T> _rest_from(ptrdiff_t start) const {
            const size_t at = size_t(start) < _elements.size() ? size_t(start) : _elements.size();   // a part empty at a dimension's end
            return _elements.subslice(at);
        }

        // The slice cut to what the extents reach (elements() of a part)
        void _trim() noexcept {
            size_t reach = 0;
            for (size_t r = 0; r < Rank; ++r) {
                if (_extents[r] == 0) {
                    _elements = _elements.subslice(0, 0);
                    return;
                }
                reach += (_extents[r] - 1) * size_t(_strides[r] > 0 ? _strides[r] : 0);
            }
            _elements = _elements.subslice(0, reach + 1);
        }

        // Every element reached lies in the slice, (0, ...) at its start:
        // checked once, with the products' overflow
        void _check_reach() {
            bool empty = false;
            for (size_t r = 0; r < Rank; ++r) {
                empty = empty || _extents[r] == 0;
            }
            if (empty) {
                return;
            }
            int64_t low = 0;
            int64_t high = 0;
            for (size_t r = 0; r < Rank; ++r) {
                int64_t span;
                if (_extents[r] - 1 > size_t(INT64_MAX) || __builtin_mul_overflow(int64_t(_extents[r] - 1), int64_t(_strides[r]), &span)) {
                    detail::throw_mdslice_reach();
                }
                if (span < 0 ? __builtin_add_overflow(low, span, &low) : __builtin_add_overflow(high, span, &high)) {
                    detail::throw_mdslice_reach();
                }
            }
            if (low < 0 || uint64_t(high) >= _elements.size()) {
                detail::throw_mdslice_reach();
            }
        }

        slice<T> _elements;
        array<size_t, Rank> _extents;
        array<ptrdiff_t, Rank> _strides;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::mdslice<double, 2>) == 56);
    static_assert(alignof(sgcl::mdslice<double, 2>) == 8);
}
#endif
// ABI layout end
