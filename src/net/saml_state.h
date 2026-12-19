//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/saml.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/p256.h>
#include <sgcl/crypto/rsa.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/error.h>
#include <sgcl/net/error.h>
#include <sgcl/net/tls.h>
#include <sgcl/time/datetime.h>

#include <sgcl/net/saml.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/crypto/xmldsig.h>
#include <src/net/detail/mail_auth.h>
#include <map>
#include <mutex>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::saml {
    namespace detail {

        inline constexpr std::string_view NsProtocol = "urn:oasis:names:tc:SAML:2.0:protocol";
        inline constexpr std::string_view NsAssertion = "urn:oasis:names:tc:SAML:2.0:assertion";
        inline constexpr std::string_view NsMetadata = "urn:oasis:names:tc:SAML:2.0:metadata";
        inline constexpr std::string_view NsDsig = "http://www.w3.org/2000/09/xmldsig#";
        inline constexpr std::string_view BindingRedirect = "urn:oasis:names:tc:SAML:2.0:bindings:HTTP-Redirect";
        inline constexpr std::string_view BindingPost = "urn:oasis:names:tc:SAML:2.0:bindings:HTTP-POST";
        inline constexpr std::string_view StatusSuccess = "urn:oasis:names:tc:SAML:2.0:status:Success";
        inline constexpr std::string_view Bearer = "urn:oasis:names:tc:SAML:2.0:cm:bearer";
        inline constexpr std::string_view RsaSha256 = "http://www.w3.org/2001/04/xmldsig-more#rsa-sha256";
        inline constexpr std::string_view EcdsaSha256 = "http://www.w3.org/2001/04/xmldsig-more#ecdsa-sha256";
        inline constexpr size_t MaxMessage = size_t(1) << 20;
        // How long after its IssueInstant a logout message is taken (beside
        // the clock's skew), Shibboleth's default messageLifetime
        inline constexpr int64_t MessageLifetime = 180;

        inline io::error malformed(const char* why) noexcept {
            return net_error(net::errc::malformed_saml, "saml", string(why));
        }

        inline io::error rejected(std::string_view why) noexcept {
            return net_error(net::errc::saml_rejected, "saml", string(why));
        }

        // A message refused because the replay cache holds its capacity of
        // unexpired ids (DESIGN 1248)
        inline io::error replay_cache_full(std::string_view why) noexcept {
            return net_error(net::errc::saml_replay_cache_full, "saml", string(why));
        }

        SGCL_API std::string q(std::string_view ns, std::string_view local);

        inline encoding::xml child(const encoding::xml& e, std::string_view ns, std::string_view local) {
            return e.child(string(q(ns, local)));
        }

        inline std::string text(const encoding::xml& e) {
            return std::string(mail_trim(e.text().as_string_view()));
        }

        SGCL_API std::string attr(const encoding::xml& e, const char* name);

        inline bool is(const encoding::xml& e, std::string_view ns, std::string_view local) {
            return e.exists() && e.is_element() && e.local_name().as_string_view() == local && e.namespace_uri().as_string_view() == ns;
        }

        SGCL_API void escape(std::string& out, std::string_view s);

        SGCL_API std::string escaped(std::string_view s);

        SGCL_API std::string new_id();

        // xs:dateTime in UTC: "2026-09-01T12:00:00Z"
        SGCL_API std::string instant(const time::datetime& t);

        SGCL_API optional<int64_t> time_of(std::string_view s);

        inline const encoding::base64& b64() {
            return encoding::base64::standard;
        }

        // base64 with the white space of a form or a line break taken out
        SGCL_API expected<std::string, io::error> unbase64(std::string_view s);

        // HTTP-Redirect's encoding: DEFLATE (raw), base64 (Bindings §3.4.4.1)
        SGCL_API std::string deflated64(std::string_view xml);

        SGCL_API expected<std::string, io::error> inflated(std::string_view b);

        inline std::string url_encoded(std::string_view s) {
            return sigv4::detail::uri_encoded(s, false);
        }

        // The query of HTTP-Redirect: the message, the relay state, and,
        // with a key, SigAlg and the signature over the three (§3.4.4.1)
        // The SP's key from its identity: RSA or P-256, or none
        struct SpKey {
            const crypto::rsa::private_key* rsa = nullptr;
            const crypto::p256::private_key* p256 = nullptr;

            explicit operator bool() const noexcept {
                return rsa || p256;
            }
        };

        // The key of the identity's state: read under a use of its gate
        // (the pointers live while the use does)
        SGCL_API SpKey sp_key(const net::tls::detail::IdentityState& st) noexcept;

        // Whether the SP signs: an identity of an RSA or P-256 key (its
        // leaf's public key, a public fact: open or closed)
        SGCL_API bool sp_signs(const optional<net::tls::identity>& id) noexcept;

        // The SP's identity closed (tls::identity::close(), DESIGN 1101):
        // nothing is signed, nothing goes out unsigned in its place
        SGCL_API io::error sp_closed() noexcept;

        // The message enveloped-signed with the key (its certificate in
        // KeyInfo); as it was without an identity; sp_closed() for an
        // identity closed
        SGCL_API expected<std::string, io::error> signed_enveloped(std::string xml, std::string_view id, const optional<net::tls::identity>& identity);

        // The query of HTTP-Redirect: the message, the relay state, and,
        // with a key, SigAlg and the signature over the three (§3.4.4.1):
        // rsa-sha256, or ecdsa-sha256 (r || s, as XML Signature has it);
        // sp_closed() for an identity closed
        SGCL_API expected<std::string, io::error> redirect_query(std::string_view field, std::string_view xml, std::string_view relay_state,
                                                                 const optional<net::tls::identity>& identity);

        // An outgoing message's text, or its error thrown as
        // std::logic_error (login, login_post and logout have no error
        // channel: a closed identity is a call outside their contract)
        SGCL_API std::string or_throw(expected<std::string, io::error> r);

        SGCL_API std::string with_query(std::string_view url, std::string_view qs);

        SGCL_API std::string post_form(std::string_view url, std::string_view field, std::string_view value, std::string_view relay_state);

        // The query of HTTP-Redirect read once, on the names as they came
        // (Bindings §3.4.4.1): the message (SAMLRequest or SAMLResponse, one
        // of the two, once), RelayState, SigAlg and Signature at most once
        // each. One of these names written with an escape, or given twice,
        // is refused: the item the signature covers is the item read, never
        // another of the same name (net-mail-cloud 1). Each view is the item
        // as it came ("SAMLRequest=..."), empty when absent
        struct RedirectQuery {
            std::string_view field;       // "SAMLRequest" or "SAMLResponse"
            std::string_view message;
            std::string_view relay;
            std::string_view alg;
            std::string_view signature;

            // An item's value as it came, after its '='
            SGCL_API static std::string_view value(std::string_view item) noexcept;
        };

        // A value of a form decoded: a '+' a space, the escapes their bytes
        // (what URLSearchParams gives)
        SGCL_API std::string form_decoded(std::string_view s);

        SGCL_API expected<RedirectQuery, io::error> redirect_query_of(std::string_view raw);

        // A signature of HTTP-Redirect checked: over the items as they
        // came, SAMLRequest (or SAMLResponse), RelayState, SigAlg in that
        // order, under one of the IdP's certificates
        SGCL_API expected<void, io::error> check_redirect_signature(const RedirectQuery& q, const identity_provider& idp, bool required);

        // The same over a raw query: read once, then checked
        SGCL_API expected<void, io::error> check_redirect_signature(std::string_view raw_query, const identity_provider& idp, bool required);

        // A message's enveloped signature verified under one of the IdP's
        // certificates: the node it covers; signature_of the ID of the
        // element whose Signature is checked ("" the document element's)
        SGCL_API optional<crypto::xmldsig::verified> verified_by(const std::string& xml, const identity_provider& idp, const std::string& signature_of);

        inline bool has_signature(const encoding::xml& e) {
            return child(e, NsDsig, "Signature").exists();
        }

        SGCL_API bool among(const vector<string>& ids, std::string_view id);

        // The status of a response: Success, or the codes as the error's reason
        SGCL_API expected<void, io::error> success(const encoding::xml& response);
    }
}

namespace sgcl::inline v1::net::saml {
    namespace detail {
        // What a replay cache answers an id: kept, seen before (a replay), or
        // refused because the cache holds its capacity of unexpired ids
        enum class ReplayTake : uint8_t { taken, seen, full };

        struct ReplayState {
            explicit ReplayState(size_t c) noexcept
            : capacity(c) {
            }

            // The expired ids leave first (by their expiry, the soonest at
            // the front); then an id seen and not expired is a replay; a new
            // one is kept when there is room, else refused: no unexpired id
            // ever leaves to make room, so its replay window never reopens
            // (DESIGN 1248)
            ReplayTake take(const std::string& id, int64_t expires, int64_t now) {
                std::lock_guard<std::mutex> g(lock);
                while (!by_expiry.empty() && by_expiry.begin()->first < now) {
                    seen.erase(by_expiry.begin()->second);
                    by_expiry.erase(by_expiry.begin());
                }
                if (seen.find(id) != seen.end()) {
                    return ReplayTake::seen;
                }
                if (seen.size() >= capacity) {
                    return ReplayTake::full;
                }
                seen[id] = by_expiry.emplace(expires, id);
                return ReplayTake::taken;
            }

            void clear() noexcept {
                seen.clear();
                by_expiry.clear();
            }

            const size_t capacity;
            mutable std::mutex lock;
            std::multimap<int64_t, std::string> by_expiry;   // plain: the assertion ids seen, at most capacity of them (DESIGN 886)
            std::map<std::string, std::multimap<int64_t, std::string>::iterator> seen;   // plain: the assertion ids seen, at most capacity of them (DESIGN 886)
        };
    }
}
namespace sgcl::inline v1::net::saml {
    namespace detail {
        struct SpState {
            config cfg;
            replay_cache replays;

            explicit SpState(const config& c, replay_cache r)
            : cfg(c), replays(std::move(r)) {
            }
        };
    }
}
