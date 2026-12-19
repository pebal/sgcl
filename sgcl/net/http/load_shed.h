//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/server.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/function.h>
#include <sgcl/core/tracked_ptr.h>

#include <chrono>
#include <cstdint>

// Load shedding by queue delay with CoDel's control law (RFC 8289): when a
// server's requests wait too long before their handlers run, the excess is
// answered 503 at once instead of being served late.
namespace sgcl::inline v1::net::http {
    // How much a request matters when the server is overloaded
    enum class priority : uint8_t {
        critical,   // never shed (health checks, payments)
        normal,     // shed by CoDel's law
        low,        // shed whenever the delay is above the target, before normal ones
    };

    struct load_shed_options {
        duration target = std::chrono::milliseconds(5);      // the queue delay a request may stand (RFC 8289's TARGET)
        duration interval = std::chrono::milliseconds(100);  // the window the delay must stay above target in (INTERVAL)
        function<http::priority(const request&)> priority;   // a request's priority; none: normal for all
        int retry_after = 1;                                 // the seconds of the 503's Retry-After
    };

    namespace detail {
        struct LoadShedState;   // src/net/http/load_shed.cpp (the library's alone)
    }

    // The middleware, a state per value (copies share it): each request's
    // queue delay is the time from its head being read
    // (request::received_at()) to the middleware running, or the delay a
    // probe of the scheduler's queue measured last, whichever is greater —
    // a request of HTTP/1.1 is served in its connection's task, so its own
    // wait is spent before its bytes are read: a probe task, spawned at most
    // every interval / 8 while requests come, measures how long a task
    // waits on the queue. When the delay has stayed above target for an
    // interval, the shedder enters CoDel's dropping state: a normal request
    // is answered 503 (a problem detail, Retry-After) when the next drop is
    // due, the drops spaced interval / sqrt(count) apart; it leaves the
    // state at the first request whose delay is below target. A low
    // request is shed whenever its delay is above target; a critical one
    // never. A decision costs a clock read and a few atomic loads (no
    // lock); the state is three atomic words
    //
    //     srv.use(net::http::load_shed());
    class load_shed {
    public:
        SGCL_API explicit load_shed(const load_shed_options& o = {});

        // Requests shed so far
        SGCL_API uint64_t shed() const noexcept;

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return detail::HandlerAccess::make(_wrap(detail::HandlerAccess::step(next)), next);
        }

        // The same state: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const load_shed& a, const load_shed& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::MiddlewareAccess;

        SGCL_API detail::Step _wrap(detail::Step next) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT load_shed(sgcl::detail::FromWord, const tracked_ptr<detail::LoadShedState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::LoadShedState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::LoadShedState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::LoadShedState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::load_shed_options) == 56);
    static_assert(alignof(sgcl::net::http::load_shed_options) == 8);
    static_assert(sizeof(sgcl::net::http::load_shed) == 8);
    static_assert(alignof(sgcl::net::http::load_shed) == 8);
}
#endif
// ABI layout end
