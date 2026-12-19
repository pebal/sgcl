//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <complex>

// The standard types math's public interface names, under the module's
// names (RULES §4 "Types": one alias per std type, in the aliases.h of the
// lowest module using it; DESIGN 701, 1015). Included by the headers that
// name them (fft.h, linalg.h), so a program that uses neither pays nothing.
namespace sgcl::inline v1::math {
    // A complex number of float or double: the elements of fft's
    // transforms, the eigenvalues and eigenvectors of a general matrix
    template<class T>
    using complex = std::complex<T>;
}
