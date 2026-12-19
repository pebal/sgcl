//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's build (sgcl/core/config.h: SGCL_ABI_SYMBOL): the one symbol a
// program built alike refers to; and the settings of the library's build
// (DESIGN 573), defined once, here, from the macros the library was built
// with (detail/library_settings.h): what a program and the inline code of
// the headers read as sgcl::config
#include <sgcl/core/config.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/settings.h>
#include <src/core/detail/library_settings.h>

#include <cstddef>
#include <cstdint>

extern "C" SGCL_API const char SGCL_ABI_SYMBOL = 0;

namespace sgcl::inline v1::config {
    namespace settings = sgcl::detail::settings;
    SGCL_API constinit const size_t heap_free_chunk_reserve = settings::heap_free_chunk_reserve;
    SGCL_API constinit const unsigned heap_trim_idle_cycles = settings::heap_trim_idle_cycles;
    SGCL_API constinit const size_t release_thread_pages = settings::release_thread_pages;
    SGCL_API constinit const size_t sweep_threads_max = settings::sweep_threads_max;
    SGCL_API constinit const size_t mark_object_threshold = settings::mark_object_threshold;
    SGCL_API constinit const unsigned mark_prefetch_window = settings::mark_prefetch_window;
    SGCL_API constinit const unsigned backoff_max = settings::backoff_max;
    SGCL_API constinit const unsigned workers = settings::workers;
    SGCL_API constinit const unsigned worker_spin_microseconds = settings::worker_spin_microseconds;
    SGCL_API constinit const unsigned blocking_threads = settings::blocking_threads;
    SGCL_API constinit const unsigned blocking_idle_milliseconds = settings::blocking_idle_milliseconds;
    SGCL_API constinit const size_t helpers_growth_threshold = settings::helpers_growth_threshold;
    SGCL_API constinit const unsigned helpers_budget_start = settings::helpers_budget_start;
    SGCL_API constinit const uint64_t stack_sp_tag_mask = settings::stack_sp_tag_mask;
}
