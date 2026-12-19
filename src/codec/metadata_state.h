//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/codec/metadata.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/codec/metadata.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <src/codec/detail/metadata_reader.h>

#include <cstdint>

namespace sgcl::inline v1::codec::detail {
    struct MetadataState {
        vector<byte> exif;
        string xmp;
        optional<string> make, model, lens_make, lens_model, software, artist, copyright, description;
        optional<MetaStamp> original, digitized, modified, gps_time;
        optional<double> exposure_time, f_number, exposure_bias, focal_length;
        optional<uint32_t> iso, focal_length_35mm, width, height;
        optional<bool> flash_fired;
        optional<codec::location> place;
        optional<int> rating;
        uint8_t orientation = 0;   // 0: absent
    };
}
