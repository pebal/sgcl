//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A document's value as the tests compare it (DESIGN 857): exact_x is the
// value when the node is of the kind is_x() asks (a number whose value the
// type holds whole for is_int() and is_uint(), a number in a double's range
// for is_double(), a boolean for is_bool(), a string for is_string()),
// nullopt otherwise — so that EXPECT_EQ(exact_int(j["n"]), 7) asks the kind
// and the value at once, and EXPECT_EQ(exact_int(j["s"]), std::nullopt) that
// it is none: a string "8080" is no integer and a number no boolean. The
// conversions themselves are the node's as_x() (an optional: the value when
// a conversion exists, "8080" the integer 8080). The shared rows of DESIGN
// 857's table over every node: tests/encoding/document_rows.h.
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>

#include <cstdint>

namespace sgcl_test {
    template<class D>
    sgcl::optional<int64_t> exact_int(const D& d) {
        return d.is_int() ? d.as_int() : sgcl::nullopt;
    }

    template<class D>
    sgcl::optional<uint64_t> exact_uint(const D& d) {
        return d.is_uint() ? d.as_uint() : sgcl::nullopt;
    }

    template<class D>
    sgcl::optional<double> exact_double(const D& d) {
        return d.is_double() ? d.as_double() : sgcl::nullopt;
    }

    template<class D>
    sgcl::optional<bool> exact_bool(const D& d) {
        return d.is_bool() ? d.as_bool() : sgcl::nullopt;
    }

    template<class D>
    sgcl::optional<sgcl::string> exact_string(const D& d) {
        return d.is_string() ? sgcl::optional<sgcl::string>(d.as_string()) : sgcl::nullopt;
    }

    // A cbor's byte string or extension data (is_bytes())
    template<class D>
    sgcl::optional<sgcl::slice<const sgcl::byte>> exact_bytes(const D& d) {
        return d.is_bytes() ? sgcl::optional<sgcl::slice<const sgcl::byte>>(d.as_bytes()) : sgcl::nullopt;
    }
}

using sgcl_test::exact_bool;
using sgcl_test::exact_bytes;
using sgcl_test::exact_double;
using sgcl_test::exact_int;
using sgcl_test::exact_string;
using sgcl_test::exact_uint;
