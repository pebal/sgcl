//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/barcode_reader.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/barcode.h>
#include <src/codec/detail/aztec_decoder.h>
#include <src/codec/detail/barcode_reader.h>
#include <src/codec/detail/databar_decoder.h>
#include <src/codec/detail/datamatrix_decoder.h>
#include <src/codec/detail/linear_decoder.h>
#include <src/codec/detail/pdf417_decoder.h>
#include <src/codec/detail/scan_found.h>
#include <src/codec/detail/scan_image.h>

#include <cstddef>
#include <vector>

namespace sgcl::inline v1::codec::detail {
    std::vector<BarcodeRead> barcode_read(const ScanLuma& luma, LinearKinds kinds, const Code39Options& code39, bool fast, size_t want,
                                                 ScanStatus& status) {
        std::vector<BarcodeRead> results;
        ScanBudget budget(scan_budget_of(luma), luma.width, luma.height);
        scan_cascade(luma, fast, budget, [&](const ScanPass& p) {
            auto enough = [&] { return want && results.size() >= want; };
            if (linear_wants(kinds, BarcodeKind::datamatrix) && !enough()) {
                datamatrix_scan(p, want, results, status);
            }
            if (linear_wants(kinds, BarcodeKind::aztec) && !enough()) {
                aztec_scan(p, want, results, status);
            }
            if (p.index != 1) {
                if (linear_wants(kinds, BarcodeKind::pdf417) && !enough()) {
                    pdf417_scan(p, fast, want, results, status);
                }
                if ((kinds & linear_line_kinds()) && !enough()) {
                    linear_scan(p, kinds, code39, fast, results);
                }
                if ((linear_wants(kinds, BarcodeKind::databar) || linear_wants(kinds, BarcodeKind::databar_expanded)) && !enough()) {
                    databar_scan(p, kinds, fast, results);
                }
            }
            return !results.empty();
        });
        return results;
    }
}
