//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <cstddef>

#if defined(_WIN32)
#include <sgcl/io/detail/win_mapping.h>
#else
#include <cerrno>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace sgcl::inline v1::io::detail {
    // A region of memory mapped from a file or from a named shared memory
    // object (DESIGN 289): the object under io::mapping and
    // io::shared_memory alike, which are one tracked word to it. Managed
    // (make_tracked), so that a slice of the region holds it as its owner
    // (slice.h: OutsideOwner) and the mapping lives for as long as any
    // slice of it or any handle does. The destructor, on the collector's
    // thread after the sweep that finds the region dead, unmaps it and
    // closes the descriptor (the view and the handles on Windows); a
    // shared memory object's name is not removed then: that is
    // shared_memory::remove, explicitly.
    //
    // The mapping starts at `base` (a page, or on Windows an allocation
    // granule, at or before the range asked for) and spans `mapped` bytes;
    // the range handed out is [data, data + size) within it. A region of
    // size 0 (an empty file, an empty range) has no mapping at all.
    //
    // close() gives the file back at once without leaving a slice taken
    // before it pointing at nothing: on POSIX the range is replaced, in
    // one mmap with MAP_FIXED, by anonymous pages of the same protection
    // (zeros, untouched pages cost nothing), and the descriptor is closed;
    // the address range itself is given back by the destructor. On
    // Windows, which has no such replacement in one call, close() closes
    // the handles and the view stays until the destructor.
    //
    // The memory is outside the managed heap: the collector never looks
    // into it, so only trivial data lies there, never a tracked word.
    class MappedRegion;   // src/io/detail/mapped_region_state.h (the library's alone)
}
