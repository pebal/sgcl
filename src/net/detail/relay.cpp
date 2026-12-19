//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/detail/relay.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/error.h>
#include <sgcl/net/connection.h>
#include <src/net/detail/relay.h>
#include <src/net/connection_state.h>
#include <src/net/detail/lent.h>

#include <cstddef>

namespace sgcl::inline v1::net::detail {
    async::task<> relay_pump(net::connection from, net::connection to, duration idle, tracked_ptr<RelayActivity> activity) noexcept {
        tracked_ptr<array<std::byte, 32768>> block = make_tracked<array<std::byte, 32768>>();
        ConnImpl& source = ConnectionAccess::impl(from);   // the frame's `from` keeps it
        const bool limited = idle > duration::zero();
        const duration slack = idle / 8;
        time_point read_by, write_by;   // the deadlines last set
        for (;;) {
            if (limited) {
                const time_point want = activity->last() + idle;
                if (duration(want - read_by) > slack) {
                    from.set_read_deadline(want);
                    read_by = want;
                }
            }
            // the bytes there now (net's try_read), the readiness waited for in this frame: an idle tunnel
            // holds no read's frames, the two pumps' are all (DESIGN 582)
            // rules-lint: ok V3: room views the frame's own block, made above and never shared
            const span<byte> room(block->data(), block->size());
            expected<size_t, io::error> r = size_t(0);
            for (;;) {
                bool slow = false;
                auto t = source.try_read(room, slow);
                if (slow) {
                    r = co_await net::detail::async_lent_read(from, room);
                    break;
                }
                if (!t) {
                    r = net::detail::fail(t);
                    break;
                }
                if (*t) {
                    r = **t;
                    break;
                }
                if (auto ready = co_await source.raw_readable(); !ready) {
                    r = net::detail::fail(ready);
                    break;
                }
            }
            if (!r) {
                if (limited && r.error().is_timeout() && !from.is_closed() && duration(sgcl::clock::now() - activity->last()) < idle) {
                    read_by = time_point();   // passed: set again
                    continue;                 // this way was silent, the other was not: the deadline moved on
                }
                (void)from.close();
                (void)to.close();
                co_return;
            }
            if (*r == 0) {
                break;
            }
            activity->touch();
            if (limited) {
                const time_point need = sgcl::clock::now() + idle;
                if (write_by < need) {
                    write_by = need + slack;
                    to.set_write_deadline(write_by);
                }
            }
            if (!co_await net::detail::async_lent_write(to, span<const byte>(block->data(), *r))) {
                (void)from.close();
                (void)to.close();
                co_return;
            }
            activity->touch();
        }
        if (limited) {
            to.set_write_deadline(sgcl::clock::now() + idle);   // the end's own write (TLS's close_notify), not a stale deadline
        }
        (void)co_await to.async_close_write();   // TLS writes its close_notify: awaited, the worker not held (DESIGN 1234)
    }

    async::task<bool> relay_first(net::connection to, span<const byte> bytes, duration idle) noexcept {
        const bool limited = idle > duration::zero();
        if (limited) {
            to.set_write_deadline(sgcl::clock::now() + idle);
        }
        const bool ok = (bool)co_await net::detail::async_lent_write(to, bytes);
        if (limited) {
            to.set_write_deadline(time_point());
        }
        co_return ok;
    }
}
