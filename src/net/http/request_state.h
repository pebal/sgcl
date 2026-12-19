//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/request.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/core/function.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/form.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/url.h>

#include <sgcl/net/http/request.h>
#include <sgcl/core/clock.h>
#include <src/net/http/detail/wire.h>
#include <src/core/detail/counted_memory.h>
#include <cassert>

#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // A field of a request to send whose value is a secret
        // (request::set_secret_header, DESIGN 1347): its name as given, its
        // value in storage of its own that zeroes itself (RULES 3.17), never
        // one of the fields. A copy of the record copies the value into
        // storage of its own (secret_text's explicit copy, taken by the
        // implicit copy of the aggregate); a move leaves the source zeroed
        struct SecretField {
            string name;
            crypto::secret_text value;
        };

        struct RequestImpl {
            string method;
            string url_text;                 // a client's, as given
            optional<net::url> url;          // parsed: at construction (client), from the head (server)
            http::headers fields;
            int minor = 1;
            bool h2 = false;                 // came over HTTP/2 (a server's) or goes over it (a client's, once sent)

            // a client's body
            using BodyKind = RequestBodyKind;
            BodyKind body_kind = BodyKind::none;
            string text;
            vector<byte> bytes;
            slice<const byte> held;          // BodyKind::held: a slice with its owner (RequestAccess::set_body)
            io::reader stream;
            optional<uint64_t> stream_length;
            tracked_ptr<FormState> form;
            function<async::task<>(int, http::headers)> on_informational;   // the 1xx before the response, awaited (a reverse proxy forwards them)
            bool no_redirects = false;       // the first response whatever its status (a reverse proxy's, as Go's Transport)
            // rules-lint: ok zeroed by its owner: the request's own credentials, kept until the program sets others or drops the
            // request (a request may go again, DESIGN 769); the exchange's copies are zeroed at its end (DESIGN 1033)
            optional<http::credentials> credentials;   // set_credentials: the 401s of the request's origin answered with them
            // rules-lint: ok zeroed by its owner: the request's own Authorization, kept until the program sets it empty or drops
            // the request (DESIGN 1033 Q2); the exchange's copy and every wire buffer zeroed at the exchange's end
            crypto::secret_text authorization;         // set_authorization, set_bearer_token, set_basic_auth: never a field (DESIGN 1033)
            // rules-lint: ok zeroed by its owner: the request's own secret fields, kept until the program sets each empty or drops
            // the request (DESIGN 1347, as the Authorization); the exchange's copies and every wire buffer zeroed at its end
            vector<SecretField> secret_fields;         // set_secret_header: one record a name (compared without case), none allocated without one
            // the request's own secret body, zeroed by its secret_text, kept until the program sets it empty or drops the
            // request (DESIGN 1608, as the Authorization); the exchange's copy and every wire buffer zeroed at its end
            sgcl::detail::CountedPtr<crypto::secret_text> secret_body;   // set_secret_body: a counted block of its own, made only by it (one word on every request)
            bool secret_response = false;    // set_secret_response: the answer's body read wiping (DESIGN 1608)
            bool cache_validate = false;     // a background revalidation of the cache's: validated, never served stale
            bool duplex = false;             // HTTP/2: the body sent beside the response, the head returned before the body's end (gRPC's streams)
            bool close_body = false;         // the stream's reader closed once at every end of its exchange (RequestAccess::set_close_body)

            // a server's
            string head;                     // the block the fields are slices of
            string_slice target;             // the request-target as it came: a slice of the head
            string_slice host;               // the Host field's value, a slice of the head (empty: none)
            bool url_later = false;          // url left to the first url() (the head routed by net::detail::origin_form_path)
            bool url_set = false;            // set_url called: a server's request routed by its URL, not by the head's path (a rewrite)
            sgcl::atomic<tracked_ptr<net::url>> url_made;   // that url, once made: by whichever first asks, published with a compare-exchange

            // The url of a server's request, made on the first use when the
            // head was routed without it: "http://" + Host + the target, as
            // at the head; one made by two readers at once is one of theirs
            const net::url* url_of() noexcept {
                if (url) {
                    return &*url;
                }
                if (!url_later) {
                    return nullptr;
                }
                if (auto made = url_made.load()) {
                    return made.get();
                }
                auto parsed = net::url::parse(string::concat("http://", host.empty() ? std::string_view("localhost") : host.as_string_view(), target));
                if (!parsed) {
                    return nullptr;   // not reached: the fast path answers only what the parse takes (url.h)
                }
                tracked_ptr<net::url> fresh = make_tracked<net::url>(std::move(*parsed));
                tracked_ptr<net::url> none;
                if (!url_made.compare_exchange_strong(none, fresh)) {
                    return none.get();   // another reader's, made first
                }
                return fresh.get();
            }
            tracked_ptr<Body> body;
            vector<pair<string, string>> path_values;
            // the host and the path the router reads: slices of the head (or
            // of the serve loop's own path), owned, so that a request kept
            // past its exchange (a hijack, a task) reads them still (RULES 4
            // "Text in": no view is a field; DESIGN 1002)
            string_slice dispatch_host;
            string_slice dispatch_path;
            // what middlewares hang on the request (a session, a CSRF token,
            // a user's name), by a key of theirs: the address of a static
            vector<pair<const void*, tracked_ptr<void>>> attached;
            // the fields of the form, once a middleware read the body for
            // them (csrf's field): form() gives these, the body being gone
            optional<net::query_params> form_read;

            SGCL_INLINE_HOT tracked_ptr<void> attachment(const void* key) const noexcept {
                for (auto& a : attached) {
                    if (a.first == key) {
                        return a.second;
                    }
                }
                return tracked_ptr<void>();
            }

            void attach(const void* key, const tracked_ptr<void>& value) noexcept {
                for (auto& a : attached) {
                    if (a.first == key) {
                        a.second = value;
                        return;
                    }
                }
                attached.push_back(pair<const void*, tracked_ptr<void>>(key, value));
            }
            net::endpoint remote;
            time_point received;             // a server's: when it began to read the head, its first bytes there (request::received_at)
            string nonce;                    // the CSP nonce the csp middleware made for it (request::csp_nonce)
            net::connection conn;            // a server's: the connection it came over (its TLS state)
            async::stop_token stop;
            optional<uint64_t> content_length;
        };
    }

    namespace detail {
        // The Authorization a request carries: the secret set_authorization
        // gave (a request the program built, served by a recorder or sent),
        // else the field of its head (a received request's); a view of the
        // request's own text, nullopt for none (DESIGN 1033)
        SGCL_INLINE_HOT optional<string_view> authorization_of(const RequestImpl& r) noexcept {
            if (!r.authorization.empty()) {
                return r.authorization.as_string_view();
            }
            return HeadersAccess::find(r.fields, "authorization");
        }

        // The record of a secret field of the name (compared without case);
        // null for none
        SGCL_INLINE_HOT const SecretField* secret_field_of(const vector<SecretField>& list, std::string_view name) noexcept {
            for (auto& f : list) {
                if (iequal(f.name.as_string_view(), name)) {
                    return &f;
                }
            }
            return nullptr;
        }
    }
}
