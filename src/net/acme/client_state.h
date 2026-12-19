//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/acme/client.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/ip.h>

#include <sgcl/net/acme/client.h>
#include <src/net/acme/detail/parse.h>
#include <mutex>
#include <src/net/detail/url_text.h>

#include <cstdint>
#include <string_view>
#include <system_error>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        SGCL_API json strings_json(const vector<string>& v) noexcept;


        // What a request got back: the status, the fields, the body, and the
        // links read from them
        struct Reply {
            int status = 0;
            http::headers headers;
            string body;
            string location;                 // Location, resolved against the request's URL
            string link_up;                  // Link rel="up"
            vector<string> alternates;       // Link rel="alternate"
            duration retry_after = duration::zero();
        };

        // Retry-After (RFC 9110 §10.2.3): seconds or an HTTP date; zero for
        // none or one that does not read
        SGCL_API duration retry_after_of(const http::headers& h) noexcept;

        // A URL of a field resolved against the URL of the request
        SGCL_API string resolved(const string& base, const string& ref) noexcept;

        // The links of a response's Link fields (RFC 8288) of a relation:
        // <uri-reference>; rel="name" (or rel=name), several per field
        SGCL_API vector<string> links_of(const http::headers& h, std::string_view rel, const string& base) noexcept;

        // The error of a problem document: its code, the operation, the
        // detail (and each subproblem's, with its identifier); a Retry-After
        // of it said in the text
        SGCL_API io::error problem_error(const problem& p, const char* op, duration retry_after) noexcept;

        inline bool is_problem_response(const Reply& r) noexcept {
            return r.status >= 400;
        }

        // A plain GET (the directory, a renewalInfo, which RFC 8555 and RFC
        // 9773 leave unauthenticated), a problem document its error
        SGCL_API async::task<expected<Reply, io::error>> co_get(tracked_ptr<ClientState> s, string url, const char* op) noexcept;

        // A fresh nonce (§7.2): one a response gave, else a HEAD of newNonce
        SGCL_API async::task<expected<string, io::error>> co_nonce(tracked_ptr<ClientState> s) noexcept;

        // How a request is signed: by the account (kid), by the key alone
        // (jwk: newAccount, a revocation by a certificate's key)
        enum class Signer : uint8_t { account, jwk };

        // A signed POST (§6.2) of a payload ("" for a POST-as-GET, §6.3):
        // the nonce, the JWS, the answer; a badNonce sent again with the
        // nonce of its answer, up to bad_nonce_retries times; a rate limit or
        // a 503 with a Retry-After within max_retry_after waited for and sent
        // again, three times at most. `key_override` signs in place of the
        // account's key (a certificate's key, by jwk)
        SGCL_API async::task<expected<Reply, io::error>> co_post(tracked_ptr<ClientState> s, string url, string payload, Signer signer, const char* op,
                                                               tracked_ptr<const KeyState> key_override = {}, string accept = {}) noexcept;

        // The JSON of a reply's body, the error a malformed_response of op
        SGCL_API expected<json, io::error> body_json(const Reply& r, const char* op) noexcept;

        template<class T>
        expected<T, io::error> with_op(expected<T, io::error> r, const char* op) noexcept {
            if (!r && r.error().code() == errc::malformed_response) {
                return unexpected(acme_error(errc::malformed_response, op, r.error().path()));
            }
            return r;
        }

        // The kid, looked up (newAccount, onlyReturnExisting) when the client
        // does not know it yet
        SGCL_API async::task<expected<string, io::error>> co_kid(tracked_ptr<ClientState> s) noexcept;

        // A name as an identifier: an IP address (RFC 8738, its text as
        // RFC 5952 writes it), else a DNS name in A-labels, lower case, a
        // trailing dot dropped, a wildcard's "*." kept
        SGCL_API expected<identifier, io::error> identifier_of_name(const string& name, const char* op) noexcept;

        inline json identifier_json(const identifier& i) noexcept {
            return json::object({{"type", i.type}, {"value", i.value}});
        }

        // The pause before the next poll: the CA's Retry-After, else the
        // client's interval, never past the deadline
        SGCL_INLINE_HOT duration poll_pause(duration retry_after, duration interval) noexcept {
            duration d = retry_after > duration::zero() ? retry_after : interval;
            return d < 50 * millisecond ? duration(50 * millisecond) : d;
        }

        inline io::error poll_timed_out(const char* op, const string& url) noexcept {
            return io::error(std::make_error_code(std::errc::timed_out), op, net::detail::url_in_message(url));
        }

        // The reverse-DNS name of an address (RFC 8738 §6): tls-alpn-01's SNI
        SGCL_API string reverse_name(const net::ip_address& a);
    }
}

namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct ClientState {
            string directory_url;
            // rules-lint: ok no secret: the credentials of this copy of the program's client are reset when the state is made
            // (client::client); its settings, cfg, hold them, closed by close() or the manager that made the client
            // The program's http::client as given, its credentials moved to
            // cfg below; its pool alone serves
            http::client http;
            // http's settings, taken once and shared by the client's requests
            // (send_with): every request may answer a 401 with their
            // credentials until the client's close() or that of the manager
            // that made it closes them (close_http_settings, package 1340;
            // DESIGN 1351), or, for a client never closed, until secret_text's
            // destructor zeroes them when the handle goes
            tracked_ptr<http::detail::ClientSettings> cfg;
            string user_agent;
            int bad_nonce_retries = 5;
            duration max_retry_after;
            duration poll_interval;
            duration poll_timeout;

            std::mutex lock;
            account_key key;
            string kid;
            optional<acme::directory> dir;
            vector<string> nonces;
            bool closed = false;   // close(), under the lock: a nonce an answer brings after it is not kept

            ClientState(const string& url, const account_key& k) noexcept
            : directory_url(url), key(k) {
            }

            account_key current_key() noexcept {
                std::lock_guard<std::mutex> g(lock);
                return key;
            }

            string current_kid() noexcept {
                std::lock_guard<std::mutex> g(lock);
                return kid;
            }

            void set_kid(const string& k) noexcept {
                std::lock_guard<std::mutex> g(lock);
                kid = k;
            }

            void keep_nonce(const string& n) noexcept {
                if (n.empty()) {
                    return;
                }
                std::lock_guard<std::mutex> g(lock);
                if (closed) {
                    return;   // the answer of a request in flight at close() (DESIGN 1351)
                }
                if (nonces.size() >= 16) {
                    nonces.erase(nonces.begin());
                }
                nonces.push_back(n);
            }

            optional<string> take_nonce() noexcept {
                std::lock_guard<std::mutex> g(lock);
                if (nonces.empty()) {
                    return nullopt;
                }
                string n = nonces.back();
                nonces.pop_back();
                return n;
            }
        };

        // The end of the client's work with its HTTP credentials, for the
        // manager that made it, at its close() (RULES 3.17, package 1340):
        // the settings closed, the pool's spaces answered with them dropped
        // (http::detail::close_settings); a request after it fails closed
        SGCL_API void close_http_settings(ClientState& s) noexcept;
    }
}
