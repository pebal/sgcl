//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The body of sgcl/encoding/mixin/document_ops.h: a text read as a number of
// JSON's grammar, the grammar of json, cbor and of a program's document, and
// a decimal float of toml, yaml and plist (src/encoding/mixin/document_ops.h)
#include <sgcl/encoding/mixin/document_ops.h>
#include <src/encoding/mixin/document_ops.h>
#include <sgcl/core/detail/json_number.h>

#include <cmath>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::encoding::detail {
    DocumentNumber json_document_number(std::string_view text) noexcept {
        const char* p = text.data();
        const char* end = p + text.size();
        auto state = sgcl::detail::NumberState::start;
        bool plain = true;
        if (sgcl::detail::scan_number(p, end, true, state, plain) != sgcl::detail::ScanStatus::done || p != end) {
            return {};
        }
        if (auto v = sgcl::detail::exact_integer<int64_t>(text)) {
            return DocumentNumber::of_int(*v);
        }
        if (auto v = sgcl::detail::exact_integer<uint64_t>(text)) {
            return DocumentNumber::of_uint(*v);
        }
        // a negative integer below -2^63 whose magnitude an uint64 holds:
        // an integer past 64 bits (DESIGN 720: 0 as an int64), its double
        // rounded once from the magnitude
        if (text[0] == '-') {
            if (auto m = sgcl::detail::exact_integer<uint64_t>(text.substr(1))) {
                return DocumentNumber::of_magnitude(true, *m);
            }
        }
        // none past a double's range; an integer's text past 64 bits an
        // integer past 64 bits, a fraction (or an exponent's integer past
        // 64 bits, which no 64-bit cast holds either) its nearest double
        auto d = sgcl::detail::floating_of<double>(text);
        if (!d) {
            return DocumentNumber::of_wide(0, false);
        }
        if (text.find_first_of(".eE") == std::string_view::npos) {
            return DocumentNumber::of_wide_integer(*d);
        }
        return DocumentNumber::of_wide(*d, true);
    }

    DocumentNumber whole_decimal_number(bool negative, std::string_view digits, double d) noexcept {
        // the text's significant digits, up to its exponent: a text of at
        // most 15 (DBL_DIG: a decimal of so many reads back from its
        // nearest double) whose double is a whole number below 2^53 is
        // that number exactly, and a 0 its zero only with no digit but 0
        // (1e-400 rounds to 0); a longer text is read whole
        int significant = 0;
        for (char c : digits) {
            if (c == 'e' || c == 'E') {
                break;
            }
            significant += (significant != 0 || c != '0') && c >= '0' && c <= '9';
        }
        if (significant <= 15 && std::fabs(d) < 0x1p53) {
            if (d == 0) {
                return significant == 0 ? DocumentNumber::of_double(d) : DocumentNumber::of_wide(d, true);
            }
            return DocumentNumber::of_magnitude(negative, uint64_t(std::fabs(d)));
        }
        if (auto m = sgcl::detail::exact_integer<uint64_t>(digits)) {
            return *m == 0 ? DocumentNumber::of_double(d) : DocumentNumber::of_magnitude(negative, *m);
        }
        return DocumentNumber::of_wide(d, true);
    }
}
