//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the count of the work of the
// binary tree of Zstandard's strongest levels (ZstdTree, sgcl/compress/detail/
// zstd_opt.h), for the tests that bound it per byte of input (DESIGN 865)
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <atomic>
#include <cstdint>

namespace sgcl::inline v1::compress::detail {
    // The work of the walks: a step for every node a walk takes and one for
    // every eight bytes it compares, in all and in the dearest walk, and the
    // count of the walks (one a position put into the tree)
    struct ZstdTreeWork {
        uint64_t work = 0;
        uint64_t walks = 0;
        uint64_t most = 0;
    };

    // Null, or the count the tree adds its walks to. Read once a position
    // (relaxed); a test sets it while it alone compresses, the library counts
    // nothing otherwise
    SGCL_API extern constinit std::atomic<ZstdTreeWork*> zstd_tree_work;
}
