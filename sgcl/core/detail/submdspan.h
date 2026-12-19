//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own submdspan (C++26 [mdspan.sub]), for a build whose
// standard library has none (sgcl/core/mdspan.h chooses, DESIGN 528 and
// 611): full_extent, strided_slice, submdspan_mapping_result,
// submdspan_extents and submdspan, over the mdspan in use (the standard's
// or the library's own) and its three layouts. One difference from C++26's
// final wording: where C++26 returns layout_left_padded or
// layout_right_padded (which this library does not have), this returns
// layout_stride with the same strides, the same elements.
#pragma once

#include <sgcl/core/detail/mdspan.h>

#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>
#include <version>   // IWYU pragma: keep (needed by C++23)
#if defined(__cpp_lib_mdspan)
#include <mdspan>
#endif

namespace sgcl::inline v1::detail::md {
    struct full_extent_t {
        explicit full_extent_t() = default;
    };

    inline constexpr full_extent_t full_extent{};

    template<class OffsetType, class ExtentType, class StrideType>
    struct strided_slice {
        using offset_type = OffsetType;
        using extent_type = ExtentType;
        using stride_type = StrideType;

        SGCL_NO_UNIQUE_ADDRESS OffsetType offset{};
        SGCL_NO_UNIQUE_ADDRESS ExtentType extent{};
        SGCL_NO_UNIQUE_ADDRESS StrideType stride{};
    };

    template<class LayoutMapping>
    struct submdspan_mapping_result {
        SGCL_NO_UNIQUE_ADDRESS LayoutMapping mapping = LayoutMapping();
        size_t offset;
    };

    template<class T>
    inline constexpr bool IsStridedSlice = false;

    template<class O, class E, class S>
    inline constexpr bool IsStridedSlice<strided_slice<O, E, S>> = true;

    // index-pair-like
    template<class T, class IndexType>
    concept IndexPairLike = requires {
        requires std::tuple_size<T>::value == 2;
        requires std::convertible_to<std::tuple_element_t<0, T>, IndexType>;
        requires std::convertible_to<std::tuple_element_t<1, T>, IndexType>;
    };

    // What one slice specifier is, in the wording's order
    enum class SliceKind { index, full, pair, strided };

    template<class S, class IndexType>
    constexpr SliceKind slice_kind() noexcept {
        if constexpr (std::is_convertible_v<S, IndexType>) {
            return SliceKind::index;
        } else if constexpr (std::is_convertible_v<S, full_extent_t>) {
            return SliceKind::full;
        } else if constexpr (IndexPairLike<S, IndexType>) {
            return SliceKind::pair;
        } else {
            static_assert(IsStridedSlice<S>, "sgcl::submdspan: a slice is an index, full_extent, a pair of indices or a strided_slice");
            return SliceKind::strided;
        }
    }

    template<class IndexType, class T>
    constexpr IndexType index_value(const T& v) noexcept {
        if constexpr (IntegralConstantLike<T>) {
            return static_cast<IndexType>(T::value);
        } else {
            return static_cast<IndexType>(v);
        }
    }

    // first_k: where the slice starts in its dimension
    template<class IndexType, class S>
    constexpr IndexType slice_first(const S& s) noexcept {
        constexpr SliceKind k = slice_kind<S, IndexType>();
        if constexpr (k == SliceKind::index) {
            return index_value<IndexType>(s);
        } else if constexpr (k == SliceKind::full) {
            return 0;
        } else if constexpr (k == SliceKind::pair) {
            using std::get;
            return index_value<IndexType>(get<0>(s));
        } else {
            return index_value<IndexType>(s.offset);
        }
    }

    // last_k: one past where it ends (the index itself plus one)
    template<class IndexType, class S, class E>
    constexpr IndexType slice_last(const S& s, const E& e, size_t r) noexcept {
        constexpr SliceKind k = slice_kind<S, IndexType>();
        if constexpr (k == SliceKind::index) {
            return index_value<IndexType>(s) + 1;
        } else if constexpr (k == SliceKind::full) {
            return e.extent(r);
        } else if constexpr (k == SliceKind::pair) {
            using std::get;
            return index_value<IndexType>(get<1>(s));
        } else {
            return index_value<IndexType>(s.offset) + index_value<IndexType>(s.extent);
        }
    }

    // The static extent of the sub-extents' dimension a slice makes
    template<class IndexType, size_t SourceExtent, class S>
    constexpr size_t sub_static_extent() noexcept {
        constexpr SliceKind k = slice_kind<S, IndexType>();
        if constexpr (k == SliceKind::full) {
            return SourceExtent;
        } else if constexpr (k == SliceKind::pair) {
            if constexpr (IntegralConstantLike<std::tuple_element_t<0, S>> && IntegralConstantLike<std::tuple_element_t<1, S>>) {
                return size_t(std::tuple_element_t<1, S>::value - std::tuple_element_t<0, S>::value);
            } else {
                return dynamic_extent;
            }
        } else if constexpr (k == SliceKind::strided) {
            using EX = typename S::extent_type;
            using ST = typename S::stride_type;
            if constexpr (IntegralConstantLike<EX>) {
                if constexpr (EX::value == 0) {
                    return 0;
                } else if constexpr (IntegralConstantLike<ST>) {
                    return size_t(1 + (EX::value - 1) / ST::value);
                } else {
                    return dynamic_extent;
                }
            } else {
                return dynamic_extent;
            }
        } else {
            return dynamic_extent;
        }
    }

    // The positions of the slices that keep their dimension
    template<class IndexType, class... S>
    constexpr auto kept_positions() noexcept {
        constexpr std::array<bool, sizeof...(S)> kept = {(slice_kind<S, IndexType>() != SliceKind::index)...};
        constexpr size_t n = ((slice_kind<S, IndexType>() != SliceKind::index ? 1 : 0) + ... + 0);
        std::array<size_t, n> at{};
        size_t j = 0;
        for (size_t k = 0; k < sizeof...(S); ++k) {
            if (kept[k]) {
                at[j++] = k;
            }
        }
        return at;
    }

    template<class IndexType, class... S>
    constexpr auto kept_positions_of(std::type_identity<std::tuple<S...>>) noexcept {
        return kept_positions<IndexType, S...>();
    }

    // The extents of the library's own or of the standard's
    template<class T>
    inline constexpr bool IsAnyExtents = IsExtents<T>;

#if defined(__cpp_lib_mdspan)
    template<class IndexType, size_t... E>
    inline constexpr bool IsAnyExtents<std::extents<IndexType, E...>> = true;
#endif

    template<template<class, size_t...> class Family, class Ext, class Slices, size_t... K>
    constexpr auto sub_extents_type(std::index_sequence<K...>) noexcept {
        using IndexType = typename Ext::index_type;
        constexpr auto at = kept_positions_of<IndexType>(std::type_identity<Slices>());
        return Family<IndexType, sub_static_extent<IndexType, Ext::static_extent(at[K]), std::tuple_element_t<at[K], Slices>>()...>();
    }

    // The sub-extent of one kept slice
    template<class IndexType, class S, class E>
    constexpr IndexType sub_extent(const S& s, const E& e, size_t r) noexcept {
        constexpr SliceKind k = slice_kind<S, IndexType>();
        const IndexType first = slice_first<IndexType>(s);
        const IndexType last = slice_last<IndexType>(s, e, r);
        assert(first >= 0 && first <= last && last <= e.extent(r) && "sgcl::submdspan: a slice outside its dimension");
        if constexpr (k == SliceKind::strided) {
            const IndexType extent = index_value<IndexType>(s.extent);
            const IndexType stride = index_value<IndexType>(s.stride);
            assert((extent == 0 || stride > 0) && "sgcl::submdspan: a strided_slice's stride not above zero");
            return extent == 0 ? IndexType(0) : IndexType(1 + (extent - 1) / stride);
        } else {
            return IndexType(last - first);
        }
    }

    template<template<class, size_t...> class Extents, class IndexType, size_t... E, class... S>
    requires IsAnyExtents<Extents<IndexType, E...>>
    constexpr auto submdspan_extents(const Extents<IndexType, E...>& src, S... slices) {
        static_assert(sizeof...(S) == sizeof...(E), "sgcl::submdspan_extents: one slice per dimension");
        constexpr auto at = kept_positions<IndexType, S...>();
        using Sub = decltype(sub_extents_type<Extents, Extents<IndexType, E...>, std::tuple<S...>>(std::make_index_sequence<at.size()>()));
        std::array<IndexType, at.size()> values{};
        size_t j = 0;
        const auto step = [&]<size_t K, class T>(std::integral_constant<size_t, K>, const T& s) {
            if constexpr (slice_kind<T, IndexType>() == SliceKind::index) {
                assert(slice_first<IndexType>(s) >= 0 && slice_first<IndexType>(s) < src.extent(K) && "sgcl::submdspan: an index outside its dimension");
            } else {
                values[j++] = sub_extent<IndexType>(s, src, K);
            }
        };
        [&]<size_t... K>(std::index_sequence<K...>) {
            (step(std::integral_constant<size_t, K>(), slices), ...);
        }(std::make_index_sequence<sizeof...(S)>());
        if constexpr (at.size() == 0) {
            return Sub();
        } else {
            return Sub(values);
        }
    }

    // The three layouts, the library's own and the standard's where the
    // build has <mdspan>: their kind (0 stride, 1 left, 2 right) and the
    // family the result is of
    template<class L>
    struct LayoutFamily {
        static constexpr int kind = -1;
    };

    template<class Left, class Right, class Stride, int Kind>
    struct LayoutFamilyOf {
        static constexpr int kind = Kind;
        using left = Left;
        using right = Right;
        using stride = Stride;
    };

    template<>
    struct LayoutFamily<layout_left> : LayoutFamilyOf<layout_left, layout_right, layout_stride, 1> {};

    template<>
    struct LayoutFamily<layout_right> : LayoutFamilyOf<layout_left, layout_right, layout_stride, 2> {};

    template<>
    struct LayoutFamily<layout_stride> : LayoutFamilyOf<layout_left, layout_right, layout_stride, 0> {};

#if defined(__cpp_lib_mdspan)
    template<>
    struct LayoutFamily<std::layout_left> : LayoutFamilyOf<std::layout_left, std::layout_right, std::layout_stride, 1> {};

    template<>
    struct LayoutFamily<std::layout_right> : LayoutFamilyOf<std::layout_left, std::layout_right, std::layout_stride, 2> {};

    template<>
    struct LayoutFamily<std::layout_stride> : LayoutFamilyOf<std::layout_left, std::layout_right, std::layout_stride, 0> {};
#endif

    template<class T>
    inline constexpr bool IsUnitStride = slice_kind<T, size_t>() == SliceKind::full || slice_kind<T, size_t>() == SliceKind::pair;

    template<class S>
    constexpr bool unit_stride_constant() noexcept {
        if constexpr (IntegralConstantLike<S>) {
            return S::value == 1;
        } else {
            return false;
        }
    }

    template<class O, class E, class S>
    inline constexpr bool IsUnitStride<strided_slice<O, E, S>> = unit_stride_constant<S>();

    // The kind of the result's layout: layout_left kept when the kept
    // dimensions come first, all whole but the last of them, which is any
    // unit-stride range, and indices follow (layout_right mirrored); else
    // layout_stride
    template<int Kind, class IndexType, class... S>
    constexpr int sub_layout() noexcept {
        constexpr size_t rank = sizeof...(S);
        constexpr size_t sub_rank = kept_positions<IndexType, S...>().size();
        if constexpr (rank == 0 || Kind == 0) {
            return Kind;
        } else {
            constexpr std::array<SliceKind, rank> kinds = {slice_kind<S, IndexType>()...};
            constexpr std::array<bool, rank> unit = {IsUnitStride<S>...};
            for (size_t k = 0; k < rank; ++k) {
                const size_t place = Kind == 1 ? k : rank - 1 - k;   // from the stride-1 end
                const bool ok = place + 1 < sub_rank ? kinds[k] == SliceKind::full
                              : place + 1 == sub_rank ? unit[k]
                              : kinds[k] == SliceKind::index;
                if (!ok) {
                    return 0;
                }
            }
            return Kind;
        }
    }

    template<class IndexType, class S>
    constexpr IndexType sub_stride(const S& s, IndexType source) noexcept {
        if constexpr (slice_kind<S, IndexType>() == SliceKind::strided) {
            const IndexType stride = index_value<IndexType>(s.stride);
            return stride < index_value<IndexType>(s.extent) ? IndexType(source * stride) : source;
        } else {
            return source;
        }
    }

    // submdspan_mapping of the three layouts
    template<class Mapping, class... S>
    requires(LayoutFamily<typename Mapping::layout_type>::kind >= 0)
    constexpr auto submdspan_mapping_of(const Mapping& src, S... slices) {
        using E = typename Mapping::extents_type;
        using IndexType = typename E::index_type;
        using Family = LayoutFamily<typename Mapping::layout_type>;
        constexpr size_t rank = E::rank();
        static_assert(sizeof...(S) == rank, "sgcl::submdspan: one slice per dimension");
        const auto sub = submdspan_extents(src.extents(), slices...);
        using Sub = std::remove_const_t<decltype(sub)>;
        // the first element's place: the sum of first_k stride_k (not
        // src(first...), which a slice empty at its dimension's end would
        // call past the extents)
        size_t offset = 0;
        std::array<IndexType, Sub::rank()> strides{};
        if constexpr (rank != 0) {
            size_t j = 0;
            const auto step = [&]<size_t K, class T>(std::integral_constant<size_t, K>, const T& s) {
                offset += size_t(slice_first<IndexType>(s)) * size_t(src.stride(K));
                if constexpr (slice_kind<T, IndexType>() != SliceKind::index) {
                    strides[j++] = sub_stride<IndexType>(s, IndexType(src.stride(K)));
                }
            };
            [&]<size_t... K>(std::index_sequence<K...>) {
                (step(std::integral_constant<size_t, K>(), slices), ...);
            }(std::make_index_sequence<rank>());
        }
        constexpr int kind = sub_layout<Family::kind, IndexType, S...>();
        if constexpr (kind == 1) {
            using M = typename Family::left::template mapping<Sub>;
            return submdspan_mapping_result<M>{M(sub), offset};
        } else if constexpr (kind == 2) {
            using M = typename Family::right::template mapping<Sub>;
            return submdspan_mapping_result<M>{M(sub), offset};
        } else {
            using M = typename Family::stride::template mapping<Sub>;
            return submdspan_mapping_result<M>{M(sub, strides), offset};
        }
    }

    // The mapping of a slice: the three layouts' here, any other layout's
    // by its own submdspan_mapping found beside it (the customization)
    template<class Mapping, class... S>
    constexpr auto sub_mapping(const Mapping& src, S... slices) {
        if constexpr (LayoutFamily<typename Mapping::layout_type>::kind >= 0) {
            return submdspan_mapping_of(src, slices...);
        } else {
            return submdspan_mapping(src, slices...);
        }
    }

    template<class M>
    inline constexpr bool IsMdspan = false;

    template<class T, class E, class L, class A>
    inline constexpr bool IsMdspan<mdspan<T, E, L, A>> = true;

#if defined(__cpp_lib_mdspan)
    template<class T, class E, class L, class A>
    inline constexpr bool IsMdspan<std::mdspan<T, E, L, A>> = true;
#endif

    // The elements of src the slices select, one slice per dimension: an
    // index (the dimension removed), full_extent, a pair of indices
    // [first, last), a strided_slice {offset, extent, stride}
    template<template<class, class, class, class> class Mdspan, class T, class E, class L, class A, class... S>
    requires IsMdspan<Mdspan<T, E, L, A>>
    constexpr auto submdspan(const Mdspan<T, E, L, A>& src, S... slices) {
        auto sub = sub_mapping(src.mapping(), slices...);
        using M = decltype(sub.mapping);
        using Policy = typename A::offset_policy;
        return Mdspan<T, typename M::extents_type, typename M::layout_type, Policy>(src.accessor().offset(src.data_handle(), sub.offset), sub.mapping,
                                                                                    Policy(src.accessor()));
    }
}
