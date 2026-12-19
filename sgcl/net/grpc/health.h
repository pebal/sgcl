//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/expected.h>
#include <sgcl/net/grpc/channel.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/string.h>
#include <sgcl/core/field_list.h>

#include <cstdint>

// gRPC's health checking protocol (grpc.health.v1, doc/health-checking.md):
// a server says whether it serves, as a whole ("") and per service; Check
// asks once, Watch streams every change. The server's side is
// server::options::health and server::set_serving_status (server.h); the
// client's, check_health and watch_health below.
namespace sgcl::inline v1::net::grpc {
    // grpc.health.v1.HealthCheckResponse.ServingStatus
    enum class health_status : int32_t {
        unknown = 0,
        serving = 1,
        not_serving = 2,
        service_unknown = 3   // Watch's answer for a service the server does not know
    };

    namespace detail {
        inline constexpr const char* HealthCheck = "/grpc.health.v1.Health/Check";
        inline constexpr const char* HealthWatch = "/grpc.health.v1.Health/Watch";

        struct HealthCheckRequest {
            string service;

            void describe(field_list& f) {
                f.add("service", service).number(1);
            }
        };

        struct HealthCheckResponse {
            health_status status = health_status::unknown;

            void describe(field_list& f) {
                f.add("status", status).number(1);
            }
        };

        SGCL_API async::task<expected<health_status, error>> check_health(channel ch, string service, call_options o) noexcept;

        SGCL_API async::task<> watch_health(client_call<HealthCheckRequest, HealthCheckResponse> call, async::channel<health_status> out) noexcept;
    }

    // The serving status of a service on the server (Check): "" for the
    // server as a whole. A service the server does not know is not_found;
    // a server without the health service, unimplemented
    // `check_health(...)` on this thread, `co_await async_check_health(...)` in a task
    SGCL_API expected<health_status, error> check_health(const channel& ch, const string& service = "", const call_options& o = {});

    SGCL_API async::task<expected<health_status, error>> async_check_health(const channel& ch, const string& service = "", const call_options& o = {}) noexcept;

    // The serving status of a service as it changes (Watch): the current
    // one at once, then each change, on a channel the watch closes at its
    // end (the options' stop, the server gone, an error); closing the
    // channel ends the watch
    SGCL_API async::channel<health_status> watch_health(const channel& ch, const string& service = "", const call_options& o = {});
}
