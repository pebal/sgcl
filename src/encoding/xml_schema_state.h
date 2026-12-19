//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of
// sgcl/encoding/xml_schema.h's xml_schema, which the programs see declared
// only (DESIGN 571 point 2)
#include <sgcl/encoding/xml_schema.h>
#include <src/encoding/detail/xsd_compile.h>

namespace sgcl::inline v1::encoding {
    struct xml_schema::State : detail::XsdSet {
    };
}
