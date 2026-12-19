//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/barcode.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_image.h>

#include <cstddef>
#include <vector>

// barcode::read's engine: each pass of the cascade looks for every kind
// asked — Data Matrix and Aztec on the pass's bits, PDF417 and the linear
// symbologies on lines of its luminance (which the global threshold does
// not change: they skip that pass).
namespace sgcl::inline v1::codec::detail {
    SGCL_API std::vector<BarcodeRead> barcode_read(const ScanLuma& luma, LinearKinds kinds, const Code39Options& code39, bool fast, size_t want,
                                                 ScanStatus& status);
}
