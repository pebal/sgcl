//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/duration.h>

#include <cstdint>
#include <limits>

// A point of net's clock a span after another, both in nanoseconds of an
// int64_t (a stream's read_by, a backend's down_until, a cache entry's
// until), saturated at the ends of int64_t instead of wrapping (DESIGN
// 1091). A span a program sets may be duration::max(), and a plain
// `now + d.nanoseconds()` then overflows (undefined; in practice a point
// in the past, a deadline already gone); saturated, it is a point the
// clock never reaches, so a limit of duration::max() never fires. Where a
// field has a "none" of its own (zero), the caller keeps that test; the
// saturated point is no other value of the field.
//
// deadline_or_none is the form for a field whose zero is "no deadline"
// and whose user arms nothing for it (dtls's handshake_deadline, DESIGN
// 1085 E4): the saturated point is that zero.
//
// Every sum of a now and a span a program or a peer sets in net goes
// through them (lint_rules_grep O1, information). The deadlines kept as
// time_point need none: sgcl::duration's mixed operator saturates there
// already (clock::now() + duration::max() is time_point::max(),
// connection.h's no_deadline_at_max).
namespace sgcl::inline v1::net::detail {
    SGCL_INLINE_HOT constexpr int64_t deadline_after(int64_t now, int64_t span) noexcept {
        int64_t out;
        if (__builtin_add_overflow(now, span, &out)) {
            return span < 0 ? std::numeric_limits<int64_t>::min() : std::numeric_limits<int64_t>::max();
        }
        return out;
    }

    SGCL_INLINE_HOT constexpr int64_t deadline_after(int64_t now, duration d) noexcept {
        return deadline_after(now, d.nanoseconds());
    }

    SGCL_INLINE_HOT constexpr int64_t deadline_or_none(int64_t now, duration d) noexcept {
        const int64_t t = deadline_after(now, d);
        return t == std::numeric_limits<int64_t>::max() ? 0 : t;
    }
}
