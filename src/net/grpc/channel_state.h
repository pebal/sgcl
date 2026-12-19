//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/grpc/channel.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/net/grpc/error.h>
#include <sgcl/net/grpc/metadata.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>

#include <sgcl/net/grpc/channel.h>
#include <mutex>

#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        inline constexpr const char* UserAgent = "grpc-sgcl/1.0.0";

        // The error of an exchange that failed on the way: the deadline,
        // the stop, the channel's close, or the network
        SGCL_API error transport_error(const CallCore& c, const io::error& e);

        // The call's status from the fields that carry it: grpc-status,
        // grpc-message, grpc-status-details-bin
        SGCL_API expected<void, error> status_of(const http::headers& h);
    }
    namespace detail {

        // "http://host:port" or "https://host:port" (a path after it is
        // refused: gRPC's paths are the methods')
        SGCL_API string channel_base(const string& target, bool& tls);
    }
}

namespace sgcl::inline v1::net::grpc {
    namespace detail {
        struct ChannelState {
            string base;                       // "http://host:port", no trailing slash
            bool web = false;
            // rules-lint: ok no secret: the client's credentials are reset when the channel is made; cfg holds them, closed by
            // close() (http::detail::close_settings; NetCloseSecrets_Tests.GrpcChannelCloseForgetsItsDigestSpace)
            http::client client;
            duration timeout = duration::zero();
            grpc::metadata md;
            function<async::task<expected<crypto::secret_text, error>>()> credentials;
            bool plaintext = false;                    // an http:// target: no TLS under the calls
            bool credentials_over_plaintext = false;
            size_t max_receive = 4 * 1024 * 1024;
            size_t max_send = 0;

            // The client's settings, taken once when the channel is made and
            // shared by its calls (http::detail::send_with); the client above
            // keeps no credentials (its pool alone serves). close() closes
            // them: the credentials zeroed, the pool's spaces answered with
            // them dropped (http::detail::close_settings; RULES 3.17,
            // package 1340)
            tracked_ptr<http::detail::ClientSettings> cfg;

            std::mutex m;
            bool closed = false;
            uint64_t next_id = 0;
            vector<pair<uint64_t, async::stop_source>> live;

            // A call registered: its stop, a child of its own stop; false
            // when the channel is closed
            bool enter(uint64_t& id, const async::stop_source& stop) {
                std::lock_guard lock(m);
                if (closed) {
                    return false;
                }
                id = ++next_id;
                live.push_back(pair<uint64_t, async::stop_source>(id, stop));
                return true;
            }

            void leave(uint64_t id) noexcept {
                std::lock_guard lock(m);
                for (size_t i = 0; i < live.size(); ++i) {
                    if (live[i].first == id) {
                        live[i] = live.back();
                        live.pop_back();
                        return;
                    }
                }
            }
        };
    }
}
