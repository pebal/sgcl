//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests_ranges23 only (C++23, no SGCL_RANGES_OWN): an item whose
// feature-test macro the standard library defines is the standard's own
// object, the same address; every other item is the library's (DESIGN 528:
// the gate is the macro alone)
#include <tests/ranges23/common.h>

#define R23_SAME_OBJECT(own, std_object) \
    static_assert(std::is_same_v<decltype(own), decltype(std_object)>); \
    EXPECT_EQ(static_cast<const void*>(&own), static_cast<const void*>(&std_object))

TEST(Ranges23Alias, TheStandardsWhereItsMacroIsDefined) {
#if defined(__cpp_lib_ranges_to_container)
    static_assert(std::is_same_v<sgcl::from_range_t, std::from_range_t>);
    static_assert(std::is_same_v<decltype(sgcl::ranges::to<std::vector<int>>()), decltype(std::ranges::to<std::vector<int>>())>);
#else
    static_assert(!SGCL_RANGES_STD_TO);
#endif
#if defined(__cpp_lib_ranges_enumerate)
    R23_SAME_OBJECT(sgcl::views::enumerate, std::views::enumerate);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::enumerate), const sgcl::detail::EnumerateFn>);
#endif
#if defined(__cpp_lib_ranges_zip)
    R23_SAME_OBJECT(sgcl::views::zip, std::views::zip);
    R23_SAME_OBJECT(sgcl::views::pairwise, std::views::pairwise);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::zip), const sgcl::detail::ZipFn>);
#endif
#if defined(__cpp_lib_ranges_chunk)
    R23_SAME_OBJECT(sgcl::views::chunk, std::views::chunk);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::chunk), const sgcl::detail::ChunkFn>);
#endif
#if defined(__cpp_lib_ranges_slide)
    R23_SAME_OBJECT(sgcl::views::slide, std::views::slide);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::slide), const sgcl::detail::SlideFn>);
#endif
#if defined(__cpp_lib_ranges_chunk_by)
    R23_SAME_OBJECT(sgcl::views::chunk_by, std::views::chunk_by);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::chunk_by), const sgcl::detail::ChunkByFn>);
#endif
#if defined(__cpp_lib_ranges_stride)
    R23_SAME_OBJECT(sgcl::views::stride, std::views::stride);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::stride), const sgcl::detail::StrideFn>);
#endif
#if defined(__cpp_lib_ranges_join_with)
    R23_SAME_OBJECT(sgcl::views::join_with, std::views::join_with);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::join_with), const sgcl::detail::JoinWithFn>);
#endif
#if defined(__cpp_lib_ranges_cartesian_product)
    R23_SAME_OBJECT(sgcl::views::cartesian_product, std::views::cartesian_product);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::cartesian_product), const sgcl::detail::CartesianProductFn>);
#endif
#if defined(__cpp_lib_ranges_repeat)
    R23_SAME_OBJECT(sgcl::views::repeat, std::views::repeat);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::repeat), const sgcl::detail::RepeatFn>);
#endif
#if defined(__cpp_lib_ranges_as_const)
    R23_SAME_OBJECT(sgcl::views::as_const, std::views::as_const);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::as_const), const sgcl::detail::AsConstFn>);
#endif
#if defined(__cpp_lib_ranges_as_rvalue)
    R23_SAME_OBJECT(sgcl::views::as_rvalue, std::views::as_rvalue);
#else
    static_assert(std::is_same_v<decltype(sgcl::views::as_rvalue), const sgcl::detail::AsRvalueFn>);
#endif
#if defined(__cpp_lib_ranges_contains)
    R23_SAME_OBJECT(sgcl::ranges::contains, std::ranges::contains);
    R23_SAME_OBJECT(sgcl::ranges::contains_subrange, std::ranges::contains_subrange);
#endif
#if defined(__cpp_lib_ranges_starts_ends_with)
    R23_SAME_OBJECT(sgcl::ranges::starts_with, std::ranges::starts_with);
    R23_SAME_OBJECT(sgcl::ranges::ends_with, std::ranges::ends_with);
#endif
#if defined(__cpp_lib_ranges_find_last)
    R23_SAME_OBJECT(sgcl::ranges::find_last, std::ranges::find_last);
#endif
#if defined(__cpp_lib_ranges_fold)
    R23_SAME_OBJECT(sgcl::ranges::fold_left, std::ranges::fold_left);
#else
    // libc++ 21 has fold_left without the macro: the family stays the library's
    static_assert(std::is_same_v<decltype(sgcl::ranges::fold_left), const sgcl::detail::FoldLeftFn>);
#endif
#if defined(__cpp_lib_ranges_iota)
    R23_SAME_OBJECT(sgcl::ranges::iota, std::ranges::iota);
#endif
    // the standard's views and algorithms under the library's namespaces
    R23_SAME_OBJECT(sgcl::views::filter, std::views::filter);
    R23_SAME_OBJECT(sgcl::ranges::sort, std::ranges::sort);
    static_assert(std::is_same_v<decltype(sgcl::ranges::views::zip), decltype(sgcl::views::zip)>);
}

TEST(Ranges23Alias, TheThreeFunctions) {
#if defined(__cpp_lib_to_underlying)
    EXPECT_EQ(reinterpret_cast<const void*>(&sgcl::to_underlying<std::byte>), reinterpret_cast<const void*>(&std::to_underlying<std::byte>));
#endif
#if defined(__cpp_lib_byteswap)
    EXPECT_EQ(reinterpret_cast<const void*>(&sgcl::byteswap<int>), reinterpret_cast<const void*>(&std::byteswap<int>));
#endif
#if defined(__cpp_lib_unreachable)
    EXPECT_EQ(reinterpret_cast<const void*>(&sgcl::unreachable), reinterpret_cast<const void*>(&std::unreachable));
#endif
}
