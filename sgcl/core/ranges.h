//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The ranges of C++23 for the library's C++20 (DESIGN 528): sgcl::views is
// the standard's views and the fourteen C++23 adds, sgcl::ranges the
// standard's algorithms and concepts, ranges::to and the algorithms C++23
// adds. Each C++23 item is the standard's own (`using std::...`) when the
// standard library of the build announces it by its feature-test macro,
// and the library's own, written from the C++23 wording, when it does not:
// the same names and the same behaviour under -std=c++20 and -std=c++23.
// SGCL_RANGES_OWN takes the library's own for every item (its tests).
//
// Included apart from sgcl/core.h, as core/mapper.h is: the views'
// templates would take the umbrella past its budget (DESIGN 572). The
// containers' range constructors and the tag from_range are in core.h.
#pragma once

#include <sgcl/core/detail/ranges/base.h>
#include <sgcl/core/detail/ranges/adjacent.h>
#include <sgcl/core/detail/ranges/algorithms.h>
#include <sgcl/core/detail/ranges/as_const.h>
#include <sgcl/core/detail/ranges/as_rvalue.h>
#include <sgcl/core/detail/ranges/cartesian_product.h>
#include <sgcl/core/detail/ranges/chunk.h>
#include <sgcl/core/detail/ranges/chunk_by.h>
#include <sgcl/core/detail/ranges/enumerate.h>
#include <sgcl/core/detail/ranges/join_with.h>
#include <sgcl/core/detail/ranges/repeat.h>
#include <sgcl/core/detail/ranges/slide.h>
#include <sgcl/core/detail/ranges/stride.h>
#include <sgcl/core/detail/ranges/to.h>
#include <sgcl/core/detail/ranges/zip.h>

#include <cstddef>

namespace sgcl::inline v1 {
    namespace views {
        // the standard's views (all, filter, transform, take, iota, ...) and
        // what a later standard adds when the build has it; a name declared
        // below is found before them
        using namespace std::views;

#if SGCL_RANGES_STD_ENUMERATE
        using std::views::enumerate;
#else
        inline constexpr detail::EnumerateFn enumerate{};
#endif

#if SGCL_RANGES_STD_ZIP
        using std::views::zip;
        using std::views::zip_transform;
        using std::views::adjacent;
        using std::views::pairwise;
        using std::views::adjacent_transform;
        using std::views::pairwise_transform;
#else
        inline constexpr detail::ZipFn zip{};
        inline constexpr detail::ZipTransformFn zip_transform{};
        template<size_t N>
        inline constexpr detail::AdjacentFn<N> adjacent{};
        inline constexpr detail::AdjacentFn<2> pairwise{};
        template<size_t N>
        inline constexpr detail::AdjacentTransformFn<N> adjacent_transform{};
        inline constexpr detail::AdjacentTransformFn<2> pairwise_transform{};
#endif

#if SGCL_RANGES_STD_CHUNK
        using std::views::chunk;
#else
        inline constexpr detail::ChunkFn chunk{};
#endif

#if SGCL_RANGES_STD_SLIDE
        using std::views::slide;
#else
        inline constexpr detail::SlideFn slide{};
#endif

#if SGCL_RANGES_STD_CHUNK_BY
        using std::views::chunk_by;
#else
        inline constexpr detail::ChunkByFn chunk_by{};
#endif

#if SGCL_RANGES_STD_STRIDE
        using std::views::stride;
#else
        inline constexpr detail::StrideFn stride{};
#endif

#if SGCL_RANGES_STD_JOIN_WITH
        using std::views::join_with;
#else
        inline constexpr detail::JoinWithFn join_with{};
#endif

#if SGCL_RANGES_STD_CARTESIAN_PRODUCT
        using std::views::cartesian_product;
#else
        inline constexpr detail::CartesianProductFn cartesian_product{};
#endif

#if SGCL_RANGES_STD_REPEAT
        using std::views::repeat;
#else
        inline constexpr detail::RepeatFn repeat{};
#endif

#if SGCL_RANGES_STD_AS_CONST
        using std::views::as_const;
#else
        inline constexpr detail::AsConstFn as_const{};
#endif

#if SGCL_RANGES_STD_AS_RVALUE
        using std::views::as_rvalue;
#else
        inline constexpr detail::AsRvalueFn as_rvalue{};
#endif
    }

    namespace ranges {
        // the standard's algorithms, concepts, subrange, begin and end, ...
        using namespace std::ranges;
        // ranges::views as the standard spells it: the library's views
        namespace views = sgcl::views;

#if SGCL_RANGES_STD_TO
        using std::ranges::to;
#else
        using sgcl::detail::to;
#endif

#if SGCL_RANGES_STD_CONTAINS
        using std::ranges::contains;
        using std::ranges::contains_subrange;
#else
        inline constexpr sgcl::detail::ContainsFn contains{};
        inline constexpr sgcl::detail::ContainsSubrangeFn contains_subrange{};
#endif

#if SGCL_RANGES_STD_STARTS_ENDS_WITH
        using std::ranges::starts_with;
        using std::ranges::ends_with;
#else
        inline constexpr sgcl::detail::StartsWithFn starts_with{};
        inline constexpr sgcl::detail::EndsWithFn ends_with{};
#endif

#if SGCL_RANGES_STD_FIND_LAST
        using std::ranges::find_last;
        using std::ranges::find_last_if;
        using std::ranges::find_last_if_not;
#else
        inline constexpr sgcl::detail::FindLastFn find_last{};
        inline constexpr sgcl::detail::FindLastIfFn find_last_if{};
        inline constexpr sgcl::detail::FindLastIfNotFn find_last_if_not{};
#endif

#if SGCL_RANGES_STD_FOLD
        using std::ranges::fold_left;
        using std::ranges::fold_left_first;
        using std::ranges::fold_right;
        using std::ranges::fold_right_last;
        using std::ranges::fold_left_with_iter;
        using std::ranges::fold_left_first_with_iter;
        using std::ranges::in_value_result;
        using std::ranges::fold_left_with_iter_result;
        using std::ranges::fold_left_first_with_iter_result;
#else
        template<class I, class T>
        using in_value_result = sgcl::detail::InValueResult<I, T>;
        template<class I, class T>
        using fold_left_with_iter_result = sgcl::detail::InValueResult<I, T>;
        template<class I, class T>
        using fold_left_first_with_iter_result = sgcl::detail::InValueResult<I, T>;
        inline constexpr sgcl::detail::FoldLeftFn fold_left{};
        inline constexpr sgcl::detail::FoldLeftFirstFn fold_left_first{};
        inline constexpr sgcl::detail::FoldRightFn fold_right{};
        inline constexpr sgcl::detail::FoldRightLastFn fold_right_last{};
        inline constexpr sgcl::detail::FoldLeftWithIterFn fold_left_with_iter{};
        inline constexpr sgcl::detail::FoldLeftFirstWithIterFn fold_left_first_with_iter{};
#endif

#if SGCL_RANGES_STD_IOTA
        using std::ranges::iota;
        using std::ranges::iota_result;
        using std::ranges::out_value_result;
#else
        template<class O, class T>
        using out_value_result = sgcl::detail::OutValueResult<O, T>;
        template<class O, class T>
        using iota_result = sgcl::detail::OutValueResult<O, T>;
        inline constexpr sgcl::detail::IotaFn iota{};
#endif
    }
}
