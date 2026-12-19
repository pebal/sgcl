//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/csrf.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/detail/os.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>

#include <sgcl/net/http/csrf.h>
#include <src/crypto/detail/key_gate.h>
#include <memory>

#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct CsrfState {
            uint8_t kind = 0;                  // csrf::tokens
            vector<string> trusted;            // origins let through as they are serialized
            string header;
            string field;
            string cookie;
            mutable std::unique_ptr<crypto::secret_bytes> key;   // double_submit's HMAC key, in plain memory, read under a use of gate
            function<void(const request&, response_writer&)> deny;
            // The uses of key, published per thread (each one HMAC of a
            // request's cookie or token); close() ends the middleware's
            // work: the key zeroed, every unsafe request refused (DESIGN 1101)
            mutable crypto::detail::ThreadGate gate;

            // The key zeroed and freed (its own destructor zeroes it): by
            // close() or the last use after it
            void wipe() const noexcept {
                key.reset();
            }

            // Whether close() ended the middleware's work (closed for good
            // once true)
            SGCL_INLINE_HOT bool closed() const noexcept {
                const crypto::detail::KeyUse<const CsrfState> use(*this);
                return !use;
            }

            SGCL_INLINE_HOT bool trusted_origin(std::string_view origin) const noexcept {
                for (auto& t : trusted) {
                    if (t.as_string_view() == origin) {
                        return true;
                    }
                }
                return false;
            }
        };
    }
}
