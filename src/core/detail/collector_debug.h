//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <src/core/detail/collector.h>   // IWYU pragma: keep (needed by the build with assertions)
#include <src/core/detail/library_settings.h>

#include <atomic>   // IWYU pragma: keep (needed by the library's portable, diagnostic, logging or shared variant)

// The library's own (src/, never installed): the collector's state that a
// build setting decides, out of the Collector the programs see (DESIGN 571:
// no field of it depends on NDEBUG or a setting). One collector per
// process, so one of each.

namespace sgcl::inline v1::detail {
#if SGCL_DIAGNOSTICS
    // the phase of the cycle, named in a rule 2 report (_describe_removed_word):
    // the diagnostic build's (library_settings.h, DESIGN 670)
    inline std::atomic<const char*> collector_debug_phase = {"idle"};
#endif
#if !defined(NDEBUG)
    // The sweep's order, for tests (DESIGN 599; Debug builds only, not a
    // byte of it in Release): the next sweep in which the managed object p
    // points into (any address in it) dies destroys it first, alone, on the
    // collector's thread, before the sweep's runs begin; every other
    // destructor of that sweep runs after it (a channel's state destroyed
    // before the frame or the object whose destructor uses it). The slot is
    // left to the sweep in state Destroyed, as delete_unique leaves one. One
    // object at a time: a call replaces the request, nullptr drops it; it
    // stays until a sweep in which the object dies takes it.
    // swept_first(): whether the last request was taken
    SGCL_API void sweep_first(const void* p) noexcept;
    SGCL_API bool swept_first() noexcept;
#endif
#ifdef SGCL_MARK_STATS
    // the parallel marking's counts of a pass (-DSGCL_MARK_STATS, _mark_reachable)
    inline std::atomic<size_t> mark_spills = {0};
    inline std::atomic<size_t> mark_takes = {0};
    inline std::atomic<size_t> mark_parks = {0};
#endif
}
