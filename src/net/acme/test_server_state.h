//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/acme/test_server.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/clock.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/map.h>
#include <sgcl/core/set.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/key.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/zone.h>
#include <src/net/acme/detail/parse.h>

#include <sgcl/net/acme/test_server.h>
#include <src/net/acme/detail/jws_verify.h>
#include <sgcl/net/http/server.h>
#include <sgcl/encoding/pem.h>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct TsAccount {
            string id;
            JwkKey key;
            status st = status::valid;
            vector<string> contact;
            bool terms = false;
            vector<string> orders;
        };

        struct TsChallenge {
            string id, authz, type, token;
            status st = status::pending;
            optional<problem> error;
            optional<time::datetime> validated;
        };

        struct TsAuthz {
            string id, account;
            identifier ident;
            bool wildcard = false;
            status st = status::pending;
            time::datetime expires;
            vector<string> challenges;
        };

        struct TsOrder {
            string id, account;
            status st = status::pending;
            vector<identifier> ids;
            vector<string> authzs;
            optional<time::datetime> not_before, not_after;
            optional<problem> error;
            string cert;
            time::datetime expires;
            string replaces, profile;
            time_point ready_at;
            optional<crypto::x509::certificate_request> csr;
        };

        struct TsCert {
            string id, account;
            optional<crypto::x509::certificate> leaf;
            vector<string> chains;          // [0] the main chain, then the alternates
            bool revoked = false;
            string ari_id;
            bool replaced = false;
        };

        struct TsFault {
            errc code = errc::server_internal;
            int count = 0;
            string resource;
            duration retry_after = duration::zero();
        };

        // The CA: a root and an intermediate, the intermediate cross-signed
        // by each further root for the alternate chains; the keys unmanaged
        struct TsKeys {
            std::vector<crypto::p256::private_key> roots;
            optional<crypto::p256::private_key> intermediate;
        };

        // A problem to answer with
        struct TsProblem {
            errc code = errc::malformed;
            string detail;
            int status = 400;
            duration retry_after = duration::zero();
            string location;                 // a 409 of key-change
        };

        SGCL_API const char* problem_name(errc c) noexcept;

        SGCL_API int status_of_code(errc c) noexcept;

        SGCL_INLINE_HOT TsProblem ts_problem(errc c, const string& detail) noexcept {
            return TsProblem{c, detail, status_of_code(c), duration::zero(), string()};
        }

        SGCL_API void ts_common(TestServerState& s, http::response_writer& w);

        SGCL_API void ts_answer_problem(TestServerState& s, http::response_writer& w, const TsProblem& p);

        SGCL_API void ts_answer_json(TestServerState& s, http::response_writer& w, int status_code, const json& body, const string& location = {});

        inline json ts_time(const time::datetime& t) {
            return json(time::datetime::from_unix(t.unix_seconds(), time::zone::utc()).format(time::rfc3339));
        }

        SGCL_API json ts_problem_json(const problem& p);

        inline json ts_identifier_json(const identifier& i) {
            return json::object({{"type", i.type}, {"value", i.value}});
        }

        // The objects as JSON (the lock held)
        SGCL_API json ts_account_json(const TestServerState& s, const TsAccount& a);

        SGCL_API json ts_challenge_json(const TestServerState& s, const TsChallenge& c);

        SGCL_API json ts_authz_json(const TestServerState& s, const TsAuthz& a);

        SGCL_API json ts_order_json(const TestServerState& s, const TsOrder& o);

        // What a verified request is: the account (none for a jwk request),
        // the key, the payload
        struct TsRequest {
            string account;
            JwkKey key;
            string payload;
            ParsedJws jws;
        };

        enum class TsAuth : uint8_t { kid, jwk, either };

        // A signed request checked (RFC 8555 §6.2, §6.3): a fault due, the
        // content type, the JWS, the URL, the nonce (taken once), the key
        // (kid of a valid account, or jwk), the algorithm, the signature
        SGCL_API expected<TsRequest, TsProblem> ts_verify(TestServerState& s, const http::request& req, const string& body, std::string_view resource, TsAuth auth);

        inline bool ts_post_as_get(const TsRequest& r) noexcept {
            return r.payload.empty();
        }

        // The key authorization of a challenge for an account
        inline string ts_key_authorization(const TsChallenge& c, const TsAccount& a) {
            return string::concat(c.token, ".", a.key.thumbprint);
        }

        // An order's status after its authorizations changed (the lock held)
        SGCL_API void ts_update_order(TestServerState& s, TsOrder& o);

        // A challenge's result into it, its authorization and the orders
        // (the lock held)
        SGCL_API void ts_settle_locked(TestServerState& s, const string& chall_id, bool ok, const problem& why);

        SGCL_API void ts_settle(TestServerState& s, const string& chall_id, bool ok, const problem& why);

        inline problem ts_failure(const char* type, const string& detail, const identifier& id) {
            return problem{string::concat(problem_prefix, type), detail, 403, string(), id, {}};
        }

        // One challenge validated (§8.3, §8.4, RFC 8737 §3), its result
        // settled into the challenge, the authorization and the orders
        SGCL_API async::task<> ts_validate(tracked_ptr<TestServerState> s, string chall_id) noexcept;

        inline string ts_pem(const crypto::x509::certificate& c) {
            return encoding::pem(string("CERTIFICATE"), vector<byte>(c.raw().begin(), c.raw().end())).to_string();
        }

        // The certificate of a finalized order issued (the lock held)
        SGCL_API void ts_issue(TestServerState& s, TsOrder& o);

        // Whether the CSR asks for the order's identifiers, no more, no
        // fewer (RFC 8555 §7.4), by another key than the account's
        SGCL_API optional<string> ts_csr_mismatch(const TsOrder& o, const crypto::x509::certificate_request& csr, const TsAccount& a);
    }
}

namespace sgcl::inline v1::net::acme {
    namespace detail {
        struct TestServerState {
            // rules-lint: ok zeroed by close(): test_server::close() and its destructor clear every external account's hmac_key
            // under lock (a range-for the lint does not follow; NetCloseSecrets_Tests.AcmeTestServerCloseLetsTheMacKeysGo)
            test_server::options o;
            http::server srv;
            net::listener listener;
            string base;                     // "http://127.0.0.1:port/acme"
            string origin;                   // "http://127.0.0.1:port"
            std::unique_ptr<TsKeys> keys;   // plain: the test server's keys (a secret its holder zeroes, RULES 3.17), a fixed few (DESIGN 886)
            vector<crypto::x509::certificate> root_certs;
            vector<crypto::x509::certificate> intermediates;   // [0] by root 0, [i] cross-signed by root i
            crypto::x509::certificate_pool pool;
            // rules-lint: ok no secret: the test server's own client for http-01, made in test_server's constructor with no
            // credentials (its dial, timeout and proxy set there, nothing else)
            http::client validator;          // http-01's requests, every name dialed at validation_host

            std::mutex lock;                 // the objects below but the nonces
            std::mutex nonce_lock;           // the nonces alone: answered under `lock` too
            set<string> nonces;
            map<string, TsAccount> accounts;
            map<string, TsOrder> orders;
            map<string, TsAuthz> authzs;
            map<string, TsChallenge> challenges;
            map<string, TsCert> certs;
            vector<TsFault> faults;
            optional<time::datetime> window_start, window_end;
            uint64_t next_id = 1;
            uint64_t nonce_counter = 0;
            std::atomic<size_t> order_count = 0;
            std::atomic<size_t> cert_count = 0;

            string id() noexcept {
                return string(std::to_string(next_id++));
            }

            string new_nonce() {
                std::lock_guard<std::mutex> g(nonce_lock);
                auto r = crypto::random::bytes(12);
                // rules-lint: ok K6: a nonce, sent in clear
                string n = string::concat(b64(r.as_slice()), string(std::to_string(++nonce_counter)));
                nonces.insert(n);
                return n;
            }

            string url(std::string_view resource, const string& id = {}) const {
                return id.empty() ? string::concat(base, "/", resource) : string::concat(base, "/", resource, "/", id);
            }
        };
    }
}
