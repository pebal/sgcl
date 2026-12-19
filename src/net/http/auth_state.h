//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/auth.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/function.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response_writer.h>
#include <sgcl/net/http/server.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/http/auth.h>
#include <src/net/http/detail/auth.h>
#include <sgcl/crypto/secret.h>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>

#include <cstddef>
#include <cstdint>
#include <functional>

namespace sgcl::inline v1::net::http {
    namespace detail {
        // The 401 of an authentication: its challenges, a text body
        SGCL_API void unauthorized(response_writer& w, const vector<string>& challenges);

        inline int64_t auth_now_ms() noexcept {
            return time::now().unix_milli();
        }

        // The request-target as it came (Digest's uri must be it): the
        // head's, or of a request made by test_request, its URL's path and
        // query
        SGCL_API std::string request_target(const RequestImpl& req);

        // The verdict of a Digest's credentials
        struct DigestVerdict {
            bool ok = false;
            bool stale = false;
            std::string user;
        };

        // The credentials of an Authorization: Digest as far as they are
        // checked without the user's password (RFC 7616 §3.4): the realm
        // ours, the nonce ours (its MAC), the uri the request's target, the
        // algorithm and the qop offered, the count and the cnonce well
        // formed. What auth-int checks before it reads the body (DESIGN 540:
        // a client without a nonce of the server's makes it read nothing),
        // and what check_digest goes on from. The user is looked up after
        // the body, for every name alike: a known name answered later than
        // an unknown one would tell which names exist
        // What the credentials hold beside the user's name: fixed, so
        // auth-int keeps them across the body's read, the name apart in a
        // counted string (RULES 3.6 e, DESIGN 1429)
        struct DigestTerms {
            DigestAlgorithm algorithm;
            int64_t made_ms = 0;          // the nonce's time
            uint64_t nc = 0;
        };

        // one call's working memory, the name plain (RULES 3.6 d)
        struct DigestCredentials {
            std::string user;
            DigestTerms terms;
        };

        SGCL_API optional<DigestCredentials> digest_credentials(DigestAuthState& st, const AuthChallenge& c, std::string_view target);

        // The credentials of an Authorization: Digest checked whole (RFC
        // 7616 §3.4), once digest_credentials holds: the user's password,
        // the response it makes (compared in constant time), the nonce
        // young, the count above the last. `sent` carries what the peer
        // sent (user, nonce, cnonce, nc, qop), the rest is filled here;
        // `body_hash` is H(body) for auth-int, computed by the caller when
        // the qop asks for it
        SGCL_API DigestVerdict check_digest(DigestAuthState& st, DigestInput sent, std::string_view response, const DigestTerms& terms,
                                          std::string_view method, std::string_view target, std::string_view body_hash);

        // digest_credentials, then the check above, of one challenge
        SGCL_API DigestVerdict check_digest(DigestAuthState& st, const AuthChallenge& c, std::string_view method, std::string_view target,
                                          std::string_view body_hash);

        // auth-int: the body read whole (within the server's limit) and
        // hashed, then put back as the request's body for the handler. The
        // challenge the middleware parsed is moved out of the parameter
        // before the body's read; what the check after the body reads of it
        // waits across the read (the terms, nonce and nc fixed, the user's
        // name, cnonce and response counted), so nothing is parsed again
        // (DESIGN 1429)
        SGCL_API async::task<> digest_with_body(tracked_ptr<DigestAuthState> st, Step next, request r, response_writer w, AuthChallenge c,
                                                DigestAlgorithm a);
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct BasicAuthState {
            string realm;
            string challenge;
            function<bool(const string&, string_view)> verify;
        };
    }
}
namespace sgcl::inline v1::net::http {
    namespace detail {
        struct DigestAuthState {
            string realm;
            vector<DigestAlgorithm> algorithms;
            bool auth_int = false;
            int64_t lifetime_ms = 300000;
            function<optional<crypto::secret_text>(const string&)> password;
            // rules-lint: ok whole-life use (DESIGN 759 point 3): the nonces' HMAC key serves every challenge of the middleware,
            // zeroed by secret_bytes' destructor when the state goes (NetSecretsFreed_Tests.DigestAuthsNonceKeyIsZeroedAsItGoes)
            // plain: the nonces' HMAC key (32 random bytes), the middleware's whole-life secret used by every
            // challenge, zeroed when its holder goes (RULES 3.17; csrf's key the same, DESIGN 1002)
            std::unique_ptr<crypto::secret_bytes> key = std::make_unique<crypto::secret_bytes>(32);   // filled with random bytes by the constructor
            string opaque;
            std::mutex lock;
            // plain: the counts of the server's own nonces within their lifetime, swept once a lifetime (take_count) (DESIGN 886)
            std::unordered_map<std::string, uint64_t, sgcl::detail::KeyedHash, std::equal_to<>> counts;   // nonce -> the highest nc seen; keyed: the client picks which of its nonces to send
            int64_t swept_ms = 0;

            // A nonce: the time it was made (8 bytes, milliseconds), 8 random
            // bytes (two challenges of one millisecond differ), and the first
            // 16 bytes of the HMAC-SHA256 of both and the realm under the key,
            // base64url: stateless, its age read back from it
            static constexpr size_t NonceBytes = 32;
            static constexpr size_t NonceText = (NonceBytes * 4 + 2) / 3;   // its base64url text, unpadded: 43 characters

            array<byte, 16> nonce_mac(const byte* head) const {
                std::string msg(reinterpret_cast<const char*>(head), 16);
                msg += realm.as_string_view();
                auto mac = crypto::hmac<crypto::sha256>::of(span<const byte>(reinterpret_cast<const byte*>(msg.data()), msg.size()),
                                                             key->as_span());
                array<byte, 16> out;
                for (size_t i = 0; i < 16; ++i) {
                    out[i] = mac[i];
                }
                return out;
            }

            string make_nonce(int64_t now_ms) const {
                byte raw[NonceBytes];
                for (int i = 0; i < 8; ++i) {
                    raw[i] = byte(uint64_t(now_ms) >> (8 * (7 - i)));
                }
                crypto::random::fill(span<byte>(raw + 8, 8));
                auto mac = nonce_mac(raw);
                for (size_t i = 0; i < 16; ++i) {
                    raw[16 + i] = mac[i];
                }
                // rules-lint: ok K6: the nonce (time, random bytes, a MAC), sent in clear
                return encoding::base64::raw_url.encode(span<const byte>(raw, sizeof raw));
            }

            // Whether a nonce is one of ours (its mac compared in constant
            // time), and the time it was made
            optional<int64_t> nonce_time(std::string_view nonce) const {
                auto raw = encoding::base64::raw_url.decode(string(nonce));
                if (!raw || raw->size() != NonceBytes) {
                    return nullopt;
                }
                int64_t t = 0;
                for (int i = 0; i < 8; ++i) {
                    t = (t << 8) | int64_t(uint8_t((*raw)[size_t(i)]));
                }
                auto mac = nonce_mac(raw->data());
                if (!crypto::constant_time::equal(span<const byte>(mac.data(), 16), span<const byte>(raw->data() + 16, 16))) {
                    return nullopt;
                }
                return t;
            }

            // The nonce's count taken: false when it is not above the last
            // one seen (a request replayed). Counts of nonces past their
            // lifetime are dropped now and then
            bool take_count(const std::string& nonce, uint64_t nc, int64_t now_ms) {
                std::lock_guard<std::mutex> g(lock);
                if (now_ms - swept_ms > lifetime_ms) {
                    for (auto it = counts.begin(); it != counts.end();) {
                        auto t = nonce_time(it->first);
                        if (!t || now_ms - *t > lifetime_ms) {
                            it = counts.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    swept_ms = now_ms;
                }
                auto& last = counts[nonce];
                if (nc <= last) {
                    return false;
                }
                last = nc;
                return true;
            }

            // The challenges of a 401: one a algorithm, in the options' order
            vector<string> challenges(int64_t now_ms, bool stale) const {
                vector<string> out;
                const string nonce = make_nonce(now_ms);
                for (auto& a : algorithms) {
                    std::string c = "Digest realm=";
                    append_quoted(c, realm.as_string_view());
                    c += auth_int ? ", qop=\"auth, auth-int\"" : ", qop=\"auth\"";
                    c += ", algorithm=";
                    c += digest_algorithm_name(a);
                    c += ", nonce=\"";
                    c += nonce.as_string_view();
                    c += "\", opaque=\"";
                    c += opaque.as_string_view();
                    c += "\", charset=UTF-8";
                    if (stale) {
                        c += ", stale=true";
                    }
                    out.push_back(string(std::string_view(c)));
                }
                return out;
            }
        };
    }
}
