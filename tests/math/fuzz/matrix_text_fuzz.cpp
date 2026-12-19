//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// math::matrix::parse fed any text (linalg.h). What must hold:
//   - a refusal names a byte inside the text (offset ≤ size);
//   - a matrix read has rows × columns elements, and its text reads back as
//     the same matrix, bit for bit (NaN as NaN): parse(to_string(m)) == m;
//   - the text is a fixed point: to_string(parse(to_string(m))) == to_string(m);
//   - the transpose of the transpose is the matrix;
//   - the matrix and its transposed view (strides apart) times a vector of
//     zeros: one value a row, 0 for a row of finite values and NaN for one
//     holding a NaN or an infinity (an empty sum 0: "[[], []]" has rows of
//     no columns, whose elements' address is null and is stepped from by
//     nothing, DESIGN 943);
//   - a copy of the transposed view is transposed(), bit for bit; the one
//     norm of the matrix is the infinity norm of its transposed view, the
//     same sums in the same order; the Frobenius norm is NaN on both paths
//     (contiguous, row by row) exactly when an element is NaN;
//   - up to 4096 elements, the pivoted QR of the matrix and of its
//     transposed view (no rows for "[[], []]"): a rank within the smaller
//     extent and a permutation of the columns.
// The parser reads a malloc'd block of exactly the input's bytes
// (tests/fuzz/input.h): a read past the end is ASan's to see. It is
// matrix::parse's own body, detail::MatrixAccess::parse over a string_view
// (src/math/linalg_state.h), since the public form takes a string, a managed
// copy; the round trip goes through the public form. Built with libFuzzer
// (tests/fuzz/run.sh tests/math/fuzz/matrix_text_fuzz.cpp) or replayed by
// the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/math/math.h>
#include <src/math/linalg_state.h>   // detail::MatrixAccess::parse (DESIGN 943)
#include <tests/fuzz/input.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    bool same(const math::matrix& a, const math::matrix& b) {
        if (a.rows() != b.rows() || a.columns() != b.columns()) {
            return false;
        }
        for (size_t i = 0; i < a.size(); ++i) {
            const double x = a.data()[i], y = b.data()[i];
            if (!(x == y || (std::isnan(x) && std::isnan(y))) || std::signbit(x) != std::signbit(y)) {
                return false;
            }
        }
        return true;
    }

    bool same_bits(double x, double y) {
        return (std::isnan(x) && std::isnan(y)) || (x == y && std::signbit(x) == std::signbit(y));
    }

    // y = a · 0: one value a row, 0 where the row is finite, NaN where it
    // holds a NaN or an infinity
    void check_times_zeros(const mdslice<const double, 2>& a) {
        const vector<double> zeros(a.extent(1));
        const vector<double> y = a * span<const double>(zeros);
        check(y.size() == a.extent(0));
        for (size_t i = 0; i < a.extent(0); ++i) {
            bool finite = true;
            for (size_t j = 0; j < a.extent(1); ++j) {
                finite = finite && std::isfinite(a(i, j));
            }
            check(finite ? y[i] == 0 : std::isnan(y[i]));
        }
    }

    void check_qr(const mdslice<const double, 2>& a) {
        for (bool pivoting : {false, true}) {
            math::qr f(a, pivoting);
            check(f.rank() <= std::min(a.extent(0), a.extent(1)));
            vector<size_t> p = f.permutation();
            check(p.size() == a.extent(1));
            std::sort(p.begin(), p.end());
            for (size_t j = 0; j < p.size(); ++j) {
                check(p[j] == j);
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    const sgcl_fuzz::exact in(data, size);
    auto r = math::detail::MatrixAccess::parse(in.view());
    if (!r.has_value()) {
        check(r.error().offset() <= size);
        check(!r.error().message().empty());
        return 0;
    }
    const math::matrix& m = r.value();
    check(m.size() == m.rows() * m.columns());
    const string out = m.to_string();
    auto back = math::matrix::parse(out);
    check(back.has_value());
    check(same(back.value(), m));
    check(back.value().to_string() == out);
    check(same(m.transposed().transposed(), m));
    const mdslice<const double, 2> t = m.view().transposed();
    check_times_zeros(m);
    check_times_zeros(t);
    check(same(math::matrix(t), m.transposed()));
    check(same_bits(math::norm(m, math::matrix_norm::one), math::norm(t, math::matrix_norm::infinity)));
    bool nan = false;
    for (size_t i = 0; i < m.size(); ++i) {
        nan = nan || std::isnan(m.data()[i]);
    }
    check(std::isnan(math::norm(m)) == nan);
    check(std::isnan(math::norm(t)) == nan);
    if (m.size() <= 4096) {
        check_qr(m);
        check_qr(t);
    }
    return 0;
}
