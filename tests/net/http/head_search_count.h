//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The work of HTTP's search for a head's end, counted for a test through the
// parser's hook (net::http::detail::head_search_test_hook, DESIGN 1628): the
// searches made, the bytes they were given (from the place a search went on
// from to the bytes' end) and how far the last one reached. One count at a
// time in the process, set while the object lives; plain counters, no
// tracked word, so any thread's search may add to them
#pragma once

#include <src/net/http/detail/parser.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sgcl_test {
    struct HeadSearchCount {
        static inline std::atomic<uint64_t> searches{0};
        static inline std::atomic<uint64_t> bytes{0};
        static inline std::atomic<uint64_t> reached{0};

        static void count(size_t from, size_t n) {
            bytes.fetch_add(n > from ? n - from : 0);
            reached.store(n);
            searches.fetch_add(1);
        }

        HeadSearchCount() {
            searches.store(0);
            bytes.store(0);
            reached.store(0);
            sgcl::net::http::detail::head_search_test_hook.store(&count);
        }

        ~HeadSearchCount() {
            sgcl::net::http::detail::head_search_test_hook.store(nullptr);
        }

        HeadSearchCount(const HeadSearchCount&) = delete;
        HeadSearchCount& operator=(const HeadSearchCount&) = delete;
    };
}
