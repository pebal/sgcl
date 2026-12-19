//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/math/fft.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/math/fft.h>

#include <atomic>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::math {
    namespace detail {
        bool fft_factor(size_t n, std::vector<uint32_t>& radices) {
            radices.clear();
            while (n % 4 == 0) {
                radices.push_back(4);
                n /= 4;
            }
            if (n % 2 == 0) {
                radices.push_back(2);
                n /= 2;
            }
            for (uint32_t r : {3u, 5u}) {
                while (n % r == 0) {
                    radices.push_back(r);
                    n /= r;
                }
            }
            return n == 1;
        }

        void fft_build_stages(FftEngine& e, const std::vector<uint32_t>& radices) {
            size_t length = e.n;
            size_t stride = 1;
            size_t offset = 0;
            for (uint32_t r : radices) {
                size_t m = length / r;
                e.stages.push_back({r, m, stride, offset});
                offset += (r - 1) * m;
                length = m;
                stride *= r;
            }
            e.twiddles_d.re.resize(offset);
            e.twiddles_d.im.resize(offset);
            length = e.n;
            for (const FftStage& s : e.stages) {
                for (size_t j = 1; j < s.radix; ++j) {
                    for (size_t p = 0; p < s.m; ++p) {
                        // w_L^(p·j), the exponent reduced modulo L in integers
                        uint64_t e_pj = uint64_t(p) * j % length;
                        double a = -2 * FftPi * double(e_pj) / double(length);
                        e.twiddles_d.re[s.offset + (j - 1) * s.m + p] = std::cos(a);
                        e.twiddles_d.im[s.offset + (j - 1) * s.m + p] = std::sin(a);
                    }
                }
                length = s.m;
            }
        }

        void fft_build(FftEngine& e, size_t n) {
            e.n = n;
            std::vector<uint32_t> radices;
            if (n < 2 || fft_factor(n, radices)) {
                fft_build_stages(e, radices);
                return;
            }
            // Bluestein over the next power of two at least 2n - 1
            size_t m = std::bit_ceil(2 * n - 1);
            e.inner = make_tracked<FftEngine>();
            fft_build(*e.inner, m);
            e.chirp_d.resize(n);
            for (size_t k = 0; k < n; ++k) {
                // k² modulo 2n, so the angle stays small and exact
                uint64_t q = uint64_t(k) * k % (2 * uint64_t(n));
                double a = -FftPi * double(q) / double(n);
                e.chirp_d[k] = {std::cos(a), std::sin(a)};
            }
            vector<std::complex<double>>& b = e.spectrum_d;
            b.resize(m);
            b[0] = conj(e.chirp_d[0]);
            for (size_t k = 1; k < n; ++k) {
                b[k] = b[m - k] = conj(e.chirp_d[k]);
            }
            fft_run<double, false>(*e.inner, b.data());
        }

        // An engine's float tables from its double ones, its inner one's
        // too: each made whole in an object of its own, then stored into
        // the engine's word
        static void fft_make_floats(FftEngine& e) {
            for (FftEngine* x = &e; x; x = x->inner.get()) {
                auto f = make_tracked<FftFloats>();
                f->twiddles.re.assign(x->twiddles_d.re.begin(), x->twiddles_d.re.end());
                f->twiddles.im.assign(x->twiddles_d.im.begin(), x->twiddles_d.im.end());
                f->chirp.assign(x->chirp_d.begin(), x->chirp_d.end());
                f->spectrum.assign(x->spectrum_d.begin(), x->spectrum_d.end());
                x->floats.store(std::move(f), std::memory_order_release);
            }
        }

        void fft_make_floats(const FftPlan& plan) {
            static std::mutex lock;
            std::lock_guard g(lock);
            if (plan.floats.load(std::memory_order_relaxed)) {
                return;   // made by another thread meanwhile
            }
            // the tables are the plan's own, made once and read only after
            // this: each made apart and stored into its atomic word under
            // the lock before `floats` is set (release), read after it is
            // seen set (acquire); no other word of the shared plan is
            // written (RULES 3.14)
            FftPlan& p = const_cast<FftPlan&>(plan);
            fft_make_floats(p.full);
            if (p.half) {
                fft_make_floats(*p.half);
            }
            auto split = make_tracked<FftTables<float>>();
            split->re.assign(p.split_d.re.begin(), p.split_d.re.end());
            split->im.assign(p.split_d.im.begin(), p.split_d.im.end());
            p.split_f.store(std::move(split), std::memory_order_release);
            plan.floats.store(true, std::memory_order_release);
        }
    }

    void fft::inverse(span<std::complex<double>> data) const {
        _check(data.size(), "inverse");
        if (data.size()) {
            detail::fft_inverse(_plan->full, data.data());
        }
    }

    void fft::inverse(span<std::complex<float>> data) const {
        _check(data.size(), "inverse");
        if (data.size()) {
            detail::fft_floats(*_plan);
            detail::fft_inverse(_plan->full, data.data());
        }
    }

    fft::fft(size_t n) {
        if (n > (size_t(1) << 30)) {
            throw length_error("sgcl::math::fft: a length past 2^30");
        }
        tracked_ptr<detail::FftPlan> plan = make_tracked<detail::FftPlan>();
        detail::fft_build(plan->full, n);
        if (n >= 2 && n % 2 == 0) {
            plan->half = make_tracked<detail::FftEngine>();
            detail::fft_build(*plan->half, n / 2);
            size_t half = n / 2;
            plan->split_d.re.resize(half);
            plan->split_d.im.resize(half);
            for (size_t k = 0; k < half; ++k) {
                double a = -2 * detail::FftPi * double(k) / double(n);
                plan->split_d.re[k] = std::cos(a);
                plan->split_d.im[k] = std::sin(a);
            }
        }
        _plan = std::move(plan);
    }
}

namespace sgcl::inline v1::math {
    void fft::forward(span<std::complex<double>> data) const {
        _check(data.size(), "forward");
        detail::fft_forward(_plan->full, data.data());
    }

    void fft::forward(span<std::complex<float>> data) const {
        _check(data.size(), "forward");
        detail::fft_floats(*_plan);
        detail::fft_forward(_plan->full, data.data());
    }

    void fft::_check(size_t length, const char* what) const {
        if (length != _plan->full.n) {
            throw invalid_argument(std::string("sgcl::math::fft::") + what + ": a span of another length than the plan's");
        }
    }
}

namespace sgcl::inline v1::math {
    vector<double> convolve(span<const double> a, span<const double> b) {
        return detail::convolve(a, b);
    }

    vector<float> convolve(span<const float> a, span<const float> b) {
        return detail::convolve(a, b);
    }
}
