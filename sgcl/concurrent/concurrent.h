//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The concurrent module: the lock-free containers, cache, a striped counter, the
// concurrent weak containers, intern, copy_on_write; atomic and atomic_ref
// are core's (core/atomic.h). family.h brings the tags of the module's
// families (DESIGN 795).
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/concurrent/bloom_filter.h>
#include <sgcl/concurrent/bounded_queue.h>
#include <sgcl/concurrent/cache.h>
#include <sgcl/concurrent/count_min_sketch.h>
#include <sgcl/concurrent/counter.h>
#include <sgcl/concurrent/error.h>
#include <sgcl/concurrent/family.h>
#include <sgcl/concurrent/hyperloglog.h>
#include <sgcl/concurrent/sorted_map.h>
#include <sgcl/concurrent/priority_queue.h>
#include <sgcl/concurrent/queue.h>
#include <sgcl/concurrent/sorted_set.h>
#include <sgcl/concurrent/stack.h>
#include <sgcl/concurrent/map.h>
#include <sgcl/concurrent/set.h>
#include <sgcl/concurrent/weak_map.h>
#include <sgcl/concurrent/weak_set.h>
#include <sgcl/concurrent/copy_on_write.h>
#include <sgcl/concurrent/intern.h>
#include <sgcl/concurrent/spsc_queue.h>
// IWYU pragma: end_exports
