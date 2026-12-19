//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: sgcl/math/random.h declares the reentrant
// lgamma_r under a name of its own, bound by an asm label, rather than
// through <math.h>, which declares it only under _REENTRANT (Apple) or
// _DEFAULT_SOURCE (glibc). This file asks for the real declaration first
// and holds the library's against it: the same symbol, the same values as
// std::lgamma (which is lgamma_r writing the sign to signgam), the sign
// given back.
//
// The symbol is compared at run time, through volatile copies: the two
// declarations are two functions to the compiler (LLVM's @"\01_lgamma_r"
// and @lgamma_r), whose addresses it may take as different and fold the
// comparison to false, although the linker binds both to one symbol (the
// integration build's failure: both printed 0x19b64b5b0, compared unequal).
// Checked against the macOS 26.5 SDK (Xcode's MacOSX.sdk); glibc's is the
// Linux machine's.
#if defined(__APPLE__) || defined(__linux__)

#if !defined(_REENTRANT)
#define _REENTRANT 1
#endif
#include <math.h>

#include <tests/types.h>
#include <sgcl/math/random.h>

#include <cmath>
#include <limits>

TEST(MathLgammaPlatform_Tests, TheSameSymbolAndValues) {
    void* volatile mine_symbol = reinterpret_cast<void*>(&sgcl::math::detail::sgcl_lgamma_r);
    void* volatile real_symbol = reinterpret_cast<void*>(&::lgamma_r);
    void* mine_address = mine_symbol;
    void* real_address = real_symbol;
    EXPECT_EQ(mine_address, real_address);
    for (double x : {1.0, 2.0, 0.5, 3.5, 10.0, 51.0, 1001.0, 1e6, 1e300, -0.5, -2.5, 1e-300,
                     std::numeric_limits<double>::infinity()}) {
        int sign = 0;
        int real_sign = 0;
        double mine = sgcl::math::detail::sgcl_lgamma_r(x, &sign);
        double real = ::lgamma_r(x, &real_sign);
        EXPECT_EQ(mine, real) << x;
        EXPECT_EQ(sign, real_sign) << x;
        EXPECT_EQ(sgcl::math::detail::log_gamma(x), std::lgamma(x)) << x;
    }
    int sign = 0;
    (void)sgcl::math::detail::sgcl_lgamma_r(-0.5, &sign);
    EXPECT_EQ(sign, -1);   // Γ(-0.5) = -2√π
}

#endif
