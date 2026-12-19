//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/amqp/error.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/net/amqp/error.h>

#include <system_error>

namespace sgcl::inline v1::net::amqp {
    namespace detail {
        const char* amqp_code_text(int c) noexcept {
            switch (c) {
                case 311: return "content too large";
                case 312: return "no route";
                case 313: return "no consumers";
                case 320: return "connection forced";
                case 402: return "invalid path";
                case 403: return "access refused";
                case 404: return "not found";
                case 405: return "resource locked";
                case 406: return "precondition failed";
                case 501: return "frame error";
                case 502: return "syntax error";
                case 503: return "command invalid";
                case 504: return "channel error";
                case 505: return "unexpected frame";
                case 506: return "resource error";
                case 530: return "not allowed";
                case 540: return "not implemented";
                case 541: return "internal error";
                case 1000: return "malformed AMQP frame";
                case 1001: return "publication nacked";
            }
            return "unknown AMQP reply";
        }
    }

    const std::error_category& category() noexcept {
        static const detail::AmqpCategory instance;
        return instance;
    }
}
