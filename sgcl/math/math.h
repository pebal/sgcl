//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The math module: big_integer (whole numbers of any size), rational
// (fractions of them), decimal (decimal numbers of any precision with a
// scale), random (the generator of math/rand/v2's ChaCha8, with its
// distributions), the plane's shapes and transforms (geometry.h), the
// small algebra of a 3D scene (algebra.h), interpolation and easing
// (interpolation.h), Bézier curves (bezier.h), the Fourier transform
// (fft.h), binary floating point of any precision (big_float.h) and
// statistics: accumulators, a t-digest, histograms (statistics.h); the
// order of a graph of dependencies and its strongly connected components
// (graph.h); dense linear algebra: matrices, LU, Cholesky, QR, SVD and
// eigenproblems (linalg.h); special functions (special.h), probability
// distributions (distributions.h) and statistical tests (hypothesis.h);
// roots, minima and least squares (optimize.h); integrals and ODEs
// (integrate.h); the families of the module's types, tags with their
// contracts (family.h), and the providers of their shared code (math/mixin/).
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/math/algebra.h>
#include <sgcl/math/bezier.h>
#include <sgcl/math/big_float.h>
#include <sgcl/math/big_integer.h>
#include <sgcl/math/decimal.h>
#include <sgcl/math/distributions.h>
#include <sgcl/math/error.h>
#include <sgcl/math/family.h>
#include <sgcl/math/fft.h>
#include <sgcl/math/geometry.h>
#include <sgcl/math/graph.h>
#include <sgcl/math/hypothesis.h>
#include <sgcl/math/integrate.h>
#include <sgcl/math/interpolation.h>
#include <sgcl/math/linalg.h>
#include <sgcl/math/money.h>
#include <sgcl/math/optimize.h>
#include <sgcl/math/random.h>
#include <sgcl/math/rational.h>
#include <sgcl/math/special.h>
#include <sgcl/math/statistics.h>
// IWYU pragma: end_exports
