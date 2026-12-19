//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/encoding/plist.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/plist.h>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::encoding {
    namespace detail {
        struct PlistData {
            plist::kind kind = plist::kind::dictionary;
            bool big = false;            // an integer past int64: u
            int64_t i = 0;
            uint64_t u = 0;
            double d = 0;
            bool b = false;
            int64_t ns = 0;              // a date: nanoseconds of Unix time
            string s;
            vector<byte> bytes;
            // the vectors' buffers taken over, the elements dying with them:
            // a slice elements() or members() gave outlives the value
            // (detail::VectorRelease, DESIGN 1069)
            slice<const plist> elements;
            slice<const plist::member> members;
        };

        // The XML form's numbers, the whole text: an integer in decimal or
        // 0x with its sign (into d.i, or d.u with d.big past int64), a real
        // as from_chars reads it, nan and inf
        bool plist_integer(std::string_view t, PlistData& d) noexcept;
        bool plist_real(std::string_view t, double& out) noexcept;
    }
}
