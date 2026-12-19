//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): bzip2's decoder as the codec
// reader's (DESIGN 872), where bzip2::reader's state is complete
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/bzip2.h>
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/limits.h>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    // Bzip2Decoder as CodecReader's decoder (codec_stream.h): made from no
    // options, its status in CodecStatus's words
    struct Bzip2StreamDecoder : Bzip2Decoder {
        static constexpr const char* name = "bzip2";

        Bzip2StreamDecoder(const NoOptions&, const limits&) noexcept {
            Bzip2Decoder::reset();
        }

        CodecStatus decode(const uint8_t*& in, const uint8_t* end, bool final, uint8_t* out, size_t& pos, size_t cap) noexcept {
            switch (Bzip2Decoder::decode(in, end, final, out, pos, cap)) {
                case Bzip2Status::done:
                    return CodecStatus::done;
                case Bzip2Status::failed:
                    return CodecStatus::failed;
                case Bzip2Status::need_room:
                    return CodecStatus::need_room;
                case Bzip2Status::need_input:
                    break;
            }
            return CodecStatus::need_input;
        }
    };
}
