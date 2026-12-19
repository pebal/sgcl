//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The core module: the collector and the pointers, the value types, the
// containers, atomic and atomic_ref, the clock, the managed coroutine frame
// and the generator; everything in sgcl:: itself. mapper_view and mapper
// are included apart, from core/mapper.h (each format includes it), and the
// C++23 views and algorithms of sgcl::views and sgcl::ranges from
// core/ranges.h, and to_underlying, unreachable and byteswap from
// core/utility.h (DESIGN 528): they would take the umbrella past its budget
// (DESIGN 572).
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/core/aliases.h>
#include <sgcl/core/any.h>
#include <sgcl/core/array.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/atomic_ref.h>
#include <sgcl/core/box.h>
#include <sgcl/core/box_ptr.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/config.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/decision.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/dynamic_array.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/expiry_queue.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/flat_map.h>
#include <sgcl/core/flat_set.h>
#include <sgcl/core/forward_list.h>
#include <sgcl/core/function.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mixin/mixin.h>
#include <sgcl/core/multimap.h>
#include <sgcl/core/multiset.h>
#include <sgcl/core/ordered_map.h>
#include <sgcl/core/ordered_set.h>
#include <sgcl/core/queue.h>
#include <sgcl/core/range.h>
#include <sgcl/core/req.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/rounding.h>
#include <sgcl/core/set.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/sorted_multimap.h>
#include <sgcl/core/sorted_multiset.h>
#include <sgcl/core/sorted_set.h>
#include <sgcl/core/stack.h>
#include <sgcl/core/string.h>
#include <sgcl/core/thread.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/types.h>
#include <sgcl/core/unicode.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/variant.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_map.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/core/weak_set.h>
// IWYU pragma: end_exports
