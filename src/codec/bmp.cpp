//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/codec/bmp.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/bmp.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/bmp_codec.h>
#include <sgcl/core/detail/cpu.h>   // IWYU pragma: keep (needed by x86-64)
#include <src/codec/detail/input.h>
#include <src/codec/detail/output.h>

#include <cstddef>
#include <cstdint>

#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(SGCL_CODEC_PORTABLE)
#include <tmmintrin.h>
#endif

namespace sgcl::inline v1::codec {
#if defined(__x86_64__) && (defined(__clang__) || defined(__GNUC__)) && !defined(SGCL_CODEC_PORTABLE)
    // five pixels a load of 16 bytes, their 15 bytes swapped in place and
    // the 16th (the next pixel's first) kept, which the next store
    // overwrites; the loads and stores stay inside the 3n bytes
    __attribute__((target("ssse3"))) size_t detail::swap_rb24_ssse3(const uint8_t* src, uint8_t* dst, size_t n) noexcept {
        const __m128i order = _mm_setr_epi8(2, 1, 0, 5, 4, 3, 8, 7, 6, 11, 10, 9, 14, 13, 12, 15);
        size_t x = 0;
        for (; x + 6 <= n; x += 5) {
            const __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + 3 * x));
            _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + 3 * x), _mm_shuffle_epi8(v, order));
        }
        return x;
    }

    void detail::swap_rb24(const uint8_t* src, uint8_t* dst, size_t n) noexcept {
        size_t x = 0;
        if (n >= 16 && sgcl::detail::cpu::wide()) {
            x = swap_rb24_ssse3(src, dst, n);
        }
        swap_rb24_plain(src + 3 * x, dst + 3 * x, n - x);
    }
#else
    void detail::swap_rb24(const uint8_t* src, uint8_t* dst, size_t n) noexcept {
        swap_rb24_plain(src, dst, n);
    }
#endif

    auto bmp::decode(span<const byte> data, const decode_options& o) noexcept -> expected<image, error> {
        detail::MemoryInput in(data);
        return detail::BmpDecoder<detail::MemoryInput>(in, o).run();
    }

    auto bmp::decode(const io::reader& in, const decode_options& o) -> expected<image, error> {
        detail::ReaderInput source(in);
        return detail::BmpDecoder<detail::ReaderInput>(source, o).run();
    }

    auto bmp::encode(const image& im) noexcept -> expected<vector<byte>, error> {
        vector<byte> out;
        detail::VectorSink sink{out, nullopt};
        if (!detail::bmp_encode(im, sink)) {
            return unexpected(*sink.failure);
        }
        return out;
    }

    auto bmp::encode(const image& im, const io::writer& out) -> expected<void, error> {
        detail::WriterSink sink{out, 0, nullopt};
        if (!detail::bmp_encode(im, sink)) {
            return unexpected(*sink.failure);
        }
        return {};
    }
}
