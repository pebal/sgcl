//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/ed25519.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/datetime.h>

#include <chrono>

// Standard Webhooks 1.0.0: a webhook's id, timestamp and body signed
// (HMAC-SHA256 "v1", Ed25519 "v1a"), sent as a POST, and verified by the
// receiver within a tolerance of its clock.
namespace sgcl::inline v1::net::http::webhook {
    // A new symmetric secret as the spec writes it: "whsec_" and the base64
    // of 32 random bytes, a crypto::secret_text (a new secret is a secret,
    // RULES 3.17): made in a buffer zeroed as it goes, never in a string
    SGCL_API crypto::secret_text make_secret();

    // The headers of a webhook: webhook-id, webhook-timestamp (the Unix
    // seconds of `at`) and webhook-signature, "v1," and the base64 of the
    // HMAC-SHA256 of "id.timestamp.body" under the secret (its bytes: the
    // base64 after "whsec_", or the whole text when it has no such prefix
    // and is no base64; decoded into a secret_bytes of the call from
    // as_string_view()). A literal converts; a program's secret is passed
    // by reference. invalid_argument for an id with a "." (the spec's
    // rule: the signed text would be ambiguous)
    SGCL_API http::headers sign(const crypto::secret_text& secret, const string& id, time::datetime at, span<const byte> body);

    // The same signed with an Ed25519 key: "v1a," and the base64 of the
    // signature
    SGCL_API http::headers sign(const crypto::ed25519::private_key& key, const string& id, time::datetime at, span<const byte> body);

    // What a receiver trusts: the secrets of a sender (more than one while
    // it rotates them), its public keys, and how far the webhook's
    // timestamp may be from the clock. The secrets are crypto::secret_texts
    // (DESIGN 761 Q5): a literal goes in a designated initializer
    // ({.secrets = {"whsec_..."}}), a secret the program holds by
    // o.secrets.push_back(s.clone()) — an lvalue in a braced list is a copy
    // by passing, which the type refuses; the struct copies its secrets
    // with itself, each copy in storage of its own
    struct verify_options {
        vector<crypto::secret_text> secrets;
        vector<crypto::ed25519::public_key> keys;
        duration tolerance = std::chrono::minutes(5);
        optional<time::datetime> at;   // the instant checked against; nullopt: time::now()
    };

    // Whether the headers sign the body: any of the signatures of
    // webhook-signature (the first 16 read; one entry past 1 KiB, or the
    // field past 16 KiB, refused) by any of the secrets or keys, the MACs
    // compared in constant time, and the timestamp — digits only — within
    // the tolerance of the options' instant (time::now() by default):
    // crypto::errc::expired before it,
    // not_yet_valid after it, verification for a signature that does not
    // match or a header missing. The id is not remembered: a receiver that
    // must process a webhook once keeps its webhook-id (the spec's advice)
    [[nodiscard]] SGCL_API expected<void, crypto::error> verify(const http::headers& h, span<const byte> body, const verify_options& o);

    namespace detail {
        struct VerifierState;   // src/net/http/webhook.cpp (the library's alone)
    }

    // The middleware of a receiving route: the body read once (within the
    // route's limit), verified, and handed to the handler as it came; one
    // that does not verify is answered 401 with a problem detail and the
    // handler not run
    //
    //     srv.route("POST /hooks/billing", net::http::webhook::verifier({.secrets = {secret}}).wrap(on_event));
    class verifier {
    public:
        SGCL_API explicit verifier(const verify_options& o);

        SGCL_INLINE_HOT handler wrap(const handler& next) const {
            return net::http::detail::HandlerAccess::make(_wrap(net::http::detail::HandlerAccess::step(next)), next);
        }

        // The same secrets and settings: copies of one handle (DESIGN 1002)
        SGCL_INLINE_HOT friend bool operator==(const verifier& a, const verifier& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct net::http::detail::MiddlewareAccess;

        SGCL_API net::http::detail::Step _wrap(net::http::detail::Step next) const;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT verifier(sgcl::detail::FromWord, const tracked_ptr<detail::VerifierState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::VerifierState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::VerifierState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::VerifierState> _s;
    };

    // A webhook sent: the payload's compact JSON POSTed with
    // Content-Type application/json, a fresh id ("msg_" and a UUID v7), the
    // time now and its v1 signature. The response, whatever its status
    // (2xx is a delivery, the spec says); retries are the program's.
    // send() blocks the thread and reads the secret; a task writes
    // `co_await webhook::async_send(...)`, whose frame holds its own
    // secret_text (a temporary, a std::move or a clone(); an lvalue does
    // not pass by value), zeroed when the frame goes
    SGCL_API expected<http::response, io::error> send(const client& c, const string& url, const crypto::secret_text& secret, const encoding::json& payload);

    SGCL_API async::task<expected<http::response, io::error>> async_send(client c, string url, crypto::secret_text secret, encoding::json payload) noexcept;
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::webhook::verify_options) == 80);
    static_assert(alignof(sgcl::net::http::webhook::verify_options) == 8);
    static_assert(sizeof(sgcl::net::http::webhook::verifier) == 8);
    static_assert(alignof(sgcl::net::http::webhook::verifier) == 8);
}
#endif
// ABI layout end
