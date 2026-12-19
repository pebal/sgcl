//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
// Data: Unicode CLDR 46.0 (common/transforms) and the UCD 16.0.0 (PropList.txt), Copyright Unicode, Inc.; Unicode-3.0, see NOTICE
//------------------------------------------------------------------------------
#pragma once

// Written by tools/cldr_transforms.py: do not edit. The built-in transforms
// of txt::transliterator (CLDR's rules, as their text) and the binary
// properties of PropList.txt their sets may name; in an object file of
// their own, linked into a program that uses a transliterator
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::txt::detail {
    struct CldrTransform {
        const char* forward;     // its names one way, parted by spaces (the first its ID)
        const char* backward;    // its names the other way; empty where it has none
        const char* rules;       // the rules, comments taken out
    };

    extern const CldrTransform CldrTransforms[];
    extern const size_t CldrTransformCount;

    struct UcdBinaryProperty {
        const char* name;
        const uint32_t* ranges;  // first, last, first, last …
        size_t count;            // of ranges
    };

    extern const UcdBinaryProperty UcdBinaryProperties[];
    extern const size_t UcdBinaryPropertyCount;
}
