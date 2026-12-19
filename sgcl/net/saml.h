//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/time/datetime.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

// SAML 2.0 for a Service Provider (OASIS SAML 2.0 Core, Bindings, Profiles,
// Metadata): sign-in through an organization's identity provider (Okta,
// Entra ID, ADFS, Keycloak, Shibboleth) by the Web Browser SSO profile —
// an AuthnRequest sent by the HTTP-Redirect or the HTTP-POST binding, the
// Response taken back at the Assertion Consumer Service and its assertion
// verified — and Single Logout both ways; the SP's metadata written, the
// IdP's read. What is read of a response is only the node its XML
// signature covers (crypto::xmldsig::verify gives it): the defence against
// signature wrapping
namespace sgcl::inline v1::net::saml {
    // An identity provider as its metadata describes it (SAML Metadata
    // §2.4.3): its entity id, where it takes requests by binding, the
    // certificates it signs with
    struct identity_provider {
        string entity_id;
        string sso_redirect_url;                     // SingleSignOnService, HTTP-Redirect; "" when not offered
        string sso_post_url;                         // SingleSignOnService, HTTP-POST
        string slo_redirect_url;                     // SingleLogoutService, HTTP-Redirect
        string slo_post_url;                         // SingleLogoutService, HTTP-POST
        vector<crypto::x509::certificate> signing;   // KeyDescriptor use="signing" (or of no use)
        bool want_requests_signed = false;           // WantAuthnRequestsSigned

        // The metadata's XML: an EntityDescriptor, or the first of an
        // EntitiesDescriptor that has an IDPSSODescriptor;
        // net::errc::malformed_saml for one that is not, or has no
        // SingleSignOnService or no certificate
        SGCL_API static expected<identity_provider, io::error> parse(string_view metadata_xml);

        // The metadata fetched over HTTPS (with the program's client: its
        // roots, its proxy) and parsed
        SGCL_API static expected<identity_provider, io::error> fetch(const string& url, const net::http::client& c = {});
        SGCL_API static async::task<expected<identity_provider, io::error>> async_fetch(string url, net::http::client c = {}) noexcept;
    };

    // This SP's settings: its entity id, where the IdP posts responses
    // (the ACS) and sends logouts, the IdP, the SP's certificate and key
    // as a tls::identity (an RSA or a P-256 key: its requests and logouts
    // signed, the certificate in its metadata; copies share the key, which
    // is never copied), the NameID format asked, ForceAuthn, the clock's skew taken,
    // whether the assertion itself must be signed (a signed Response
    // enclosing an unsigned assertion refused)
    struct config {
        string entity_id;
        string acs_url;
        string slo_url;
        identity_provider idp;
        optional<net::tls::identity> identity;
        string name_id_format;
        bool force_authn = false;
        duration clock_skew = 3 * minute;
        bool want_assertions_signed = true;
    };

    // What a sign-in gives: the assertion's issuer, subject, session and
    // attributes, every one read from the node the signature covers, which
    // is kept as signed_node
    struct assertion {
        string id;
        string issuer;
        string name_id;
        string name_id_format;
        string session_index;
        optional<time::datetime> session_not_on_or_after;
        time::datetime authn_instant;
        string authn_context;
        vector<pair<string, vector<string>>> attributes;   // Name → its values, in the document's order
        string in_response_to;                             // the request it answers; "" for an IdP-initiated one
        string relay_state;
        encoding::xml signed_node;

        // The values of an attribute by its Name (or FriendlyName); empty when there is none
        SGCL_API vector<string> attribute(string_view name) const;
    };

    // A message to send through the browser: the URL to redirect it to
    // (HTTP-Redirect) or the page whose form posts itself (HTTP-POST), and
    // the id of the request, to keep in the user's session until the
    // answer comes
    struct outgoing {
        string url;
        string form_html;
        string request_id;
    };

    // A LogoutRequest of the IdP's: whose session to end, and where to send
    // the browser afterwards (the LogoutResponse, signed when the SP has a key)
    struct logout_request {
        string id;
        string name_id;
        vector<string> session_indexes;
        string response_url;
        string form_html;                                  // the response by HTTP-POST, when the IdP takes only that
    };

    namespace detail {
        struct ReplayState;   // src/net/saml_state.h (the library's alone)

        struct ReplayAccess;
    }

    // The ids of the assertions taken, each kept until it expires, so that
    // the same assertion is not taken twice (Profiles §4.1.4.5); and of the
    // IdP's LogoutRequests taken, so that one is not taken twice. A handle of
    // one word; copies are the same cache, safe from many threads; a
    // service provider without one has its own. A full cache (its expired
    // ids gone first) refuses a new id, net::errc::saml_replay_cache_full,
    // and drops none it holds: a dropped id's message could be taken again
    class replay_cache {
    public:
        SGCL_API explicit replay_cache(size_t capacity = 100000);

        SGCL_API size_t size() const noexcept;

        SGCL_API void clear() const noexcept;

        friend bool operator==(const replay_cache& a, const replay_cache& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::ReplayAccess;
        friend struct sgcl::detail::HandleWord;

        replay_cache(sgcl::detail::FromWord, const tracked_ptr<detail::ReplayState>& w) noexcept
        : _s(w) {
        }

        tracked_ptr<detail::ReplayState>& _handle_word() noexcept {
            return _s;
        }

        const tracked_ptr<detail::ReplayState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::ReplayState> _s;
    };

    namespace detail {
        using namespace sgcl::net::detail;

        struct ReplayAccess {
            static ReplayState& state(const replay_cache& c) noexcept {
                return *c._s;
            }
        };
    }

    namespace detail {
        struct SpState;   // src/net/saml_state.h (the library's alone)
    }

    // A Service Provider of SAML 2.0: its metadata, its requests of sign-in
    // and logout, the IdP's answers verified. A handle of one word whose
    // state is made by the constructor; copies are the same SP
    class service_provider {
    public:
        // invalid_argument for an identity whose key is neither RSA nor P-256
        SGCL_API explicit service_provider(const config& c, optional<replay_cache> replays = nullopt);

        // The SP's metadata (SAML Metadata §2.4.4): its entity id, its ACS
        // (HTTP-POST), its SLO (HTTP-Redirect), its certificate, the NameID
        // format; what the IdP's administrator imports
        SGCL_API string metadata() const;

        // A sign-in: an AuthnRequest by the IdP's HTTP-Redirect binding (by
        // HTTP-POST when it offers no redirect), signed with the SP's key
        // when there is one
        SGCL_API outgoing login(string_view relay_state = {}) const;

        // A sign-in by HTTP-POST: the page whose form posts the request
        // (enveloped-signed with the SP's key when there is one)
        SGCL_API outgoing login_post(string_view relay_state = {}) const;

        // The IdP's Response posted to the ACS (its SAMLResponse field, the
        // RelayState) verified (Profiles §4.1.4): the signature of the
        // assertion (and/or of the Response) under one of the IdP's
        // certificates, and from then on only the node it covers read; the
        // status; the issuer; the destination (required of a signed
        // Response); InResponseTo among request_ids (an IdP-initiated
        // response, of none, only when request_ids is empty); the
        // assertion's conditions (its times, an AudienceRestriction naming
        // the SP required), its NameID (required, not empty), a bearer
        // confirmation for the ACS in time; the assertion not taken before.
        // net::errc::malformed_saml or saml_rejected with the reason;
        // saml_replay_cache_full when the replay cache has no room for it
        SGCL_API expected<assertion, io::error> accept(string_view saml_response, const string& relay_state = {}, const vector<string>& request_ids = {}) const;

        // The same from the request the ACS route got: its form read up to the
        // form's bound of 10 MB (body_too_large past it), the decoded message 1 MB at most
        // `accept(req, ...)` on this thread, `co_await async_accept(req, ...)` in a task
        expected<assertion, io::error> accept(const net::http::request& req, const vector<string>& request_ids = {}) const {
            return _co_accept(_s, req, request_ids).wait();
        }

        async::task<expected<assertion, io::error>> async_accept(net::http::request req, vector<string> request_ids = {}) const noexcept {
            return _co_accept(_s, std::move(req), std::move(request_ids));
        }

        // A logout of the user's session at the IdP: a LogoutRequest by
        // HTTP-Redirect (signed with the SP's key when there is one); by
        // HTTP-POST (form_html) to an IdP whose SLO takes that alone
        SGCL_API outgoing logout(string_view name_id, string_view session_index, string_view relay_state = {}) const;

        // A LogoutRequest of the IdP's (HTTP-Redirect: its signature over the
        // query, each parameter of SAML once; HTTP-POST: its enveloped
        // signature over the whole message) verified and read: whom to log
        // out, and the LogoutResponse to send the browser to. Its
        // Destination the SLO, a NameID, its IssueInstant within the time a
        // message is taken, its id once (the replay cache; full of ids not
        // yet expired: net::errc::saml_replay_cache_full)
        expected<logout_request, io::error> accept_logout(const net::http::request& req) const {
            return _co_accept_logout(_s, req).wait();
        }

        async::task<expected<logout_request, io::error>> async_accept_logout(net::http::request req) const noexcept {
            return _co_accept_logout(_s, std::move(req));
        }

        // The IdP's LogoutResponse to the SP's logout (its Destination the
        // SLO): success, or the status
        expected<void, io::error> accept_logout_response(const net::http::request& req, const vector<string>& request_ids = {}) const {
            return _co_logout_response(_s, req, request_ids).wait();
        }

        async::task<expected<void, io::error>> async_accept_logout_response(net::http::request req, vector<string> request_ids = {}) const noexcept {
            return _co_logout_response(_s, std::move(req), std::move(request_ids));
        }

        SGCL_API const config& settings() const noexcept;

        friend bool operator==(const service_provider& a, const service_provider& b) noexcept {
            return a._s == b._s;
        }

    private:
        SGCL_API std::string _authn_request(std::string_view id, std::string_view destination) const;

        SGCL_API static expected<assertion, io::error> _accept(detail::SpState& s, std::string_view b64response, const string& relay_state, const vector<string>& request_ids, int64_t now);

        SGCL_API static async::task<expected<assertion, io::error>> _co_accept(tracked_ptr<detail::SpState> s, net::http::request req, vector<string> ids) noexcept;

        // The raw query of a request: what its target holds after "?"
        SGCL_API static std::string _raw_query(const net::http::request& req);

        // A message of the IdP's by either binding: its signature checked,
        // then the node read from the bytes it covers (net-mail-cloud 1, 7).
        // HTTP-POST: the document element's enveloped signature, whose one
        // Reference is the document element itself — a signature over
        // another node leaves the root's own content unsigned, and is
        // refused. HTTP-Redirect: the query read once, its signature over
        // the items read, the message inflated from that same item
        struct Incoming {
            encoding::xml node;
            string relay_state;
            bool post = false;
        };

        SGCL_API static async::task<expected<Incoming, io::error>> _incoming(tracked_ptr<detail::SpState> s, net::http::request req, const char* field) noexcept;

        SGCL_API static async::task<expected<logout_request, io::error>> _co_accept_logout(tracked_ptr<detail::SpState> s, net::http::request req) noexcept;

        SGCL_API static async::task<expected<void, io::error>> _co_logout_response(tracked_ptr<detail::SpState> s, net::http::request req, vector<string> ids) noexcept;

        tracked_ptr<detail::SpState> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::saml::identity_provider) == 72);
    static_assert(alignof(sgcl::net::saml::identity_provider) == 8);
    static_assert(sizeof(sgcl::net::saml::config) == 144);
    static_assert(alignof(sgcl::net::saml::config) == 8);
    static_assert(sizeof(sgcl::net::saml::assertion) == 136);
    static_assert(alignof(sgcl::net::saml::assertion) == 8);
    static_assert(sizeof(sgcl::net::saml::outgoing) == 24);
    static_assert(alignof(sgcl::net::saml::outgoing) == 8);
    static_assert(sizeof(sgcl::net::saml::logout_request) == 56);
    static_assert(alignof(sgcl::net::saml::logout_request) == 8);
    static_assert(sizeof(sgcl::net::saml::replay_cache) == 8);
    static_assert(alignof(sgcl::net::saml::replay_cache) == 8);
    static_assert(sizeof(sgcl::net::saml::service_provider) == 8);
    static_assert(alignof(sgcl::net::saml::service_provider) == 8);
}
#endif
// ABI layout end
