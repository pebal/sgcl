//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/net/connection.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

// The bytes of a proxy's tunnel relayed both ways (SOCKS5's CONNECT and
// BIND, the forward proxy's CONNECT), with an idle limit that ends the
// tunnel when nothing moves either way, and a write that cannot go on
// that long (a side that stops reading) ending it too
namespace sgcl::inline v1::net::detail {
    // When a byte last moved either way: the two pumps of a tunnel share it
    struct RelayActivity {
        std::atomic<int64_t> last_ns = {0};   // the clock's nanoseconds since its epoch

        SGCL_INLINE_HOT void touch() noexcept {
            last_ns.store(std::chrono::duration_cast<std::chrono::nanoseconds>(sgcl::clock::now().time_since_epoch()).count(), std::memory_order_relaxed);
        }

        SGCL_INLINE_HOT time_point last() const noexcept {
            return time_point(std::chrono::duration_cast<time_point::duration>(std::chrono::nanoseconds(last_ns.load(std::memory_order_relaxed))));
        }
    };

    // The bytes one way until the reading side ends: then the writing
    // side's half closed (a TCP FIN through). With an idle limit: a read
    // waits until the tunnel has been silent both ways that long, a write
    // at least that long and at most an eighth more; either running out,
    // or a read or a write failing, closes both connections (which ends
    // the other way's pump too: a close wakes its waits). A deadline is
    // moved only when it would move by more than an eighth of the limit:
    // a change wakes the waits of both directions of the descriptor, the
    // other pump's among them, which a deadline set before each block
    // would wake once a block (a read deadline left early ends in a
    // timeout that looks at the activity again; a write's is set an
    // eighth past the limit and moved once the limit would pass it). The
    // activity is touched once a block (32 KB) is written whole: a side
    // that reads less than a block in the limit is cut as one that does
    // not read (pieces smaller than a block would cost a write call each
    // on every tunnel's fast path)
    SGCL_API async::task<> relay_pump(net::connection from, net::connection to, duration idle, tracked_ptr<RelayActivity> activity) noexcept;

    // Bytes a tunnel passes on before its relay starts (what the client
    // sent with its request): with an idle limit, a write that cannot go
    // on that long fails, as a relay's write does; false: it failed. The
    // bytes lie where the caller keeps them until the task, awaited at
    // once, ends (a lent write, DESIGN 825 pt 2, 827)
    SGCL_API async::task<bool> relay_first(net::connection to, span<const byte> bytes, duration idle) noexcept;

    // A tunnel's activity, its clock started now
    SGCL_INLINE_HOT tracked_ptr<RelayActivity> relay_activity() noexcept {
        tracked_ptr<RelayActivity> a = make_tracked<RelayActivity>();
        a->touch();
        return a;
    }
}
