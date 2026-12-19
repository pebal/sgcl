//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/grpc/health.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/net/grpc/channel.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/health.h>

#include <utility>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        async::task<expected<health_status, error>> check_health(channel ch, string service, call_options o) noexcept {
            HealthCheckRequest r;
            r.service = std::move(service);
            auto got = co_await ch.async_call<HealthCheckRequest, HealthCheckResponse>(HealthCheck, r, o);
            if (!got) {
                co_return unexpected(got.error());
            }
            co_return got->status;
        }

        async::task<> watch_health(client_call<HealthCheckRequest, HealthCheckResponse> call, async::channel<health_status> out) noexcept {
            auto in = call.responses();
            while (auto m = co_await in.receive()) {
                if (!co_await out.send(m->status)) {
                    call.cancel();
                    break;
                }
            }
            (void)co_await call.async_finish();
            out.close();
        }
    }

    async::channel<health_status> watch_health(const channel& ch, const string& service, const call_options& o) {
        detail::HealthCheckRequest r;
        r.service = service;
        async::channel<health_status> out(1);
        auto call = ch.server_stream<detail::HealthCheckRequest, detail::HealthCheckResponse>(detail::HealthWatch, r, o);
        async::go(detail::watch_health(call, out));
        return out;
    }
}

namespace sgcl::inline v1::net::grpc {
    expected<health_status, error> check_health(const channel& ch, const string& service, const call_options& o) {
        return detail::check_health(ch, service, o).wait();
    }

    async::task<expected<health_status, error>> async_check_health(const channel& ch, const string& service, const call_options& o) noexcept {
        return detail::check_health(ch, service, o);
    }
}
