//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/nats/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/nats/error.h>

#include <string>
#include <system_error>

namespace sgcl::inline v1::net::nats {
    const std::error_category& category() noexcept {
        static const detail::NatsCategory instance;
        return instance;
    }
}

namespace sgcl::inline v1::net::nats {
    namespace detail {
        auto NatsCategory::message(int c) const noexcept -> std::string {
            switch (static_cast<errc>(c)) {
                case errc::server_error: return "NATS server error";
                case errc::authorization_violation: return "authorization violation";
                case errc::permissions_violation: return "permissions violation";
                case errc::no_responders: return "no responders";
                case errc::max_payload: return "maximum payload exceeded";
                case errc::slow_consumer: return "slow consumer";
                case errc::invalid_subject: return "invalid subject";
                case errc::malformed: return "malformed NATS protocol line";
            }
            return "unknown nats error";
        }
    }
}
