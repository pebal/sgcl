//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// tests_numeric26 only (C++26, no SGCL_NUMERIC_OWN): an item whose
// feature-test macro the standard library defines is the standard's own;
// every other item is the library's (DESIGN 528, 611: the gate is the macro
// alone). float16, bfloat16 and inplace_vector are always the library's
// (the owner's decision of 2026-10-18).
#include <tests/numeric/common.h>
#include <sgcl/core/inplace_vector.h>

TEST(NumericAlias, TheStandardsWhereItsMacroIsDefined) {
#if defined(__cpp_lib_mdspan)
    static_assert(std::is_same_v<sgcl::mdspan<int, sgcl::dims<2>>, std::mdspan<int, std::dextents<size_t, 2>>>);
    static_assert(std::is_same_v<sgcl::layout_stride, std::layout_stride>);
    static_assert(std::is_same_v<sgcl::extents<int, 3>, std::extents<int, 3>>);
#else
    static_assert(std::is_same_v<sgcl::layout_stride, sgcl::detail::md::layout_stride>);
#endif
#if defined(__cpp_lib_submdspan)
    static_assert(std::is_same_v<sgcl::full_extent_t, std::full_extent_t>);
#else
    static_assert(std::is_same_v<sgcl::full_extent_t, sgcl::detail::md::full_extent_t>);
#endif
#if defined(__cpp_lib_saturation_arithmetic) && __cpp_lib_saturation_arithmetic >= 202603L
    EXPECT_EQ(&sgcl::saturating_add<int>, &std::saturating_add<int>);
#else
    // the old names of the draft (add_sat, macro 202311) are not taken: the
    // library's own under the final ones
#if defined(SGCL_NUMERIC_STD_SATURATING)
    static_assert(false, "the standard's saturating arithmetic taken below its final names");
#endif
#endif
    static_assert(!std::is_same_v<sgcl::inplace_vector<int, 2>, void>);
    SUCCEED();
}
