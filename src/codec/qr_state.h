//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/codec/qr.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/codec/error.h>
#include <sgcl/codec/qr.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <src/codec/detail/qr_encoder.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::codec {
    namespace detail {
        // The symbol, and what it holds: the bytes, the text, and of a
        // symbol read where it was, GS1, its structured append
        struct QrState {
            QrSymbol symbol;   // plain: counted by `counted`; one symbol: its modules, at most 177 x 177 (version 40), built once (DESIGN 886, 1417; CodecCountedQr)
            std::string data;   // plain: counted by `counted`; the symbol's bytes, at most version 40's capacity (2953 bytes) (DESIGN 886)
            std::string text;   // plain: counted by `counted`; the symbol's text, at most version 40's capacity (DESIGN 886)
            bool read = false;
            bool gs1 = false;
            bool has_part = false;
            uint32_t part_index = 0, part_count = 0;
            std::string part_id;   // plain: counted by `counted`; a structured append's id, a few characters (DESIGN 886)
            double corners[8] = {};
            // The symbol's blocks and the texts, counted (DESIGN 1417): a
            // loop of symbols let go of brings its cycle by them, about 190
            // KB a symbol at version 40 (the modules, the function patterns'
            // map, the data modules' order) against the state's slot of a
            // few hundred bytes
            compress::detail::CountedBytes counted;

            void note() noexcept {
                counted.set(symbol.held_bytes() + data.capacity() + text.capacity() + part_id.capacity());
            }
        };
    }
}

namespace sgcl::inline v1::codec::detail {
    SGCL_API std::vector<QrChar> qr_chars(std::string_view s, bool utf8);

    SGCL_API void qr_check(const QrOptions& o);

    // The data bits of the largest symbol the options allow (of Micro QR's
    // versions for micro): what no input past it fits in (options checked)
    SGCL_API uint64_t qr_capacity_bits(const QrOptions& o) noexcept;

    // The symbol of segments made for each group of versions: the
    // smallest version that holds them, the level raised where it
    // still does, the bit stream padded to its codewords
    SGCL_API expected<QrSymbol, error> qr_make(const QrOptions& o, auto&& segments_for);
}
