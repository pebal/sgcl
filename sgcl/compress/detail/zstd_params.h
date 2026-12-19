//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>

#include <bit>
#include <cstdint>
#include <cstring>

// The strategies and the parameters of Zstandard's levels (zstd_match.h
// says what each strategy does)
namespace sgcl::inline v1::compress::detail {
    enum class ZstdStrategy : uint8_t {
        fast,
        dfast,
        greedy,
        lazy,
        lazy2,
        btlazy2,
        btopt,
        btultra,
        btultra2
    };

    struct ZstdParams {
        unsigned window_log;
        unsigned chain_log;
        unsigned hash_log;
        unsigned search_log;
        unsigned min_match;
        unsigned target_length;
        ZstdStrategy strategy;
        unsigned window_trim = 0;   // bytes the window lacks of 2^window_log (brotli's 16)
        unsigned sequence_price = 0;      // the optimal parser's price of a sequence past its codes, 1/256 bits (brotli's 512)
        bool capped_code_prices = true;   // the optimal parser's cap on a code's price (brotli's false)
    };

    // The levels as zstd's command numbers them, for inputs past 256 KB;
    // smaller inputs shrink the window and the tables to the input
    SGCL_API ZstdParams zstd_params(int level, uint64_t size, unsigned window_log) noexcept;

    SGCL_INLINE_HOT uint64_t zstd_read64(const uint8_t* p) noexcept {
        uint64_t v;
        std::memcpy(&v, p, 8);
        if constexpr (std::endian::native == std::endian::big) {
            v = __builtin_bswap64(v);
        }
        return v;
    }

}
