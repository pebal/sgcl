//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/acme/detail/parse.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/net/acme/error.h>
#include <sgcl/net/acme/types.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <src/net/acme/detail/parse.h>
#include <src/encoding/detail/kind_values.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::acme::detail {
    bool text_field(const json& o, const char* key, string& out, bool required) noexcept {
        const json& v = o[key];
        if (v.is_null()) {
            return !required;
        }
        if (!v.is_string()) {
            return false;
        }
        auto s = v.as_string();
        out = s;
        return true;
    }

    bool time_field(const json& o, const char* key, optional<time::datetime>& out) noexcept {
        const json& v = o[key];
        if (v.is_null()) {
            return true;
        }
        if (!v.is_string()) {
            return false;
        }
        auto s = v.as_string();
        auto t = time::datetime::parse(s, time::rfc3339);
        if (!t) {
            return false;
        }
        out = *t;
        return true;
    }

    bool strings_field(const json& o, const char* key, vector<string>& out, bool required) noexcept {
        const json& v = o[key];
        if (v.is_null()) {
            return !required;
        }
        if (!v.is_array()) {
            return false;
        }
        for (const json& e : v.elements()) {
            if (!e.is_string()) {
                return false;
            }
            auto s = e.as_string();
            out.push_back(s);
        }
        return true;
    }

    optional<status> status_of(std::string_view s) noexcept {
        static constexpr std::string_view names[] = {"pending", "ready", "processing", "valid", "invalid", "revoked", "deactivated", "expired"};
        for (size_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
            if (names[i] == s) {
                return status(i);
            }
        }
        return nullopt;
    }

    bool status_field(const json& o, status& out) noexcept {
        if (!o["status"].is_string()) {
            return false;
        }
        auto s = o["status"].as_string();
        auto st = status_of(s.as_string_view());
        if (!st) {
            return false;
        }
        out = *st;
        return true;
    }

    expected<problem, io::error> parse_problem(const json& v) noexcept {
        if (!v.is_object()) {
            return unexpected(malformed("a problem document that is not an object"));
        }
        problem p;
        if (!text_field(v, "type", p.type, false) || !text_field(v, "detail", p.detail, false) || !text_field(v, "instance", p.instance, false)) {
            return unexpected(malformed("a problem document with a field of the wrong kind"));
        }
        if (p.type.empty()) {
            p.type = string("about:blank");
        }
        if (const json& s = v["status"]; !s.is_null()) {
            auto n = encoding::detail::number_int(s);
            if (!n || *n < 0 || *n > 999) {
                return unexpected(malformed("a problem document whose status is not an HTTP status"));
            }
            p.status = int(*n);
        }
        if (const json& id = v["identifier"]; !id.is_null()) {
            identifier i;
            if (!identifier_of(id, i)) {
                return unexpected(malformed("a problem document with a malformed identifier"));
            }
            p.identifier = i;
        }
        if (const json& subs = v["subproblems"]; !subs.is_null()) {
            if (!subs.is_array()) {
                return unexpected(malformed("subproblems that are not an array"));
            }
            for (const json& s : subs.elements()) {
                subproblem sp;
                if (!s.is_object() || !text_field(s, "type", sp.type, false) || !text_field(s, "detail", sp.detail, false)) {
                    return unexpected(malformed("a malformed subproblem"));
                }
                if (const json& id = s["identifier"]; !id.is_null() && !identifier_of(id, sp.identifier)) {
                    return unexpected(malformed("a subproblem with a malformed identifier"));
                }
                p.subproblems.push_back(std::move(sp));
            }
        }
        return p;
    }

    bool problem_field(const json& o, const char* key, optional<problem>& out) noexcept {
        const json& v = o[key];
        if (v.is_null()) {
            return true;
        }
        auto p = parse_problem(v);
        if (!p) {
            return false;
        }
        out = std::move(*p);
        return true;
    }

    expected<directory, io::error> parse_directory(const json& v) noexcept {
        if (!v.is_object()) {
            return unexpected(malformed("a directory that is not an object"));
        }
        directory d;
        if (!text_field(v, "newNonce", d.new_nonce, true) || !text_field(v, "newAccount", d.new_account, true) || !text_field(v, "newOrder", d.new_order, true)
            || !text_field(v, "newAuthz", d.new_authz, false) || !text_field(v, "revokeCert", d.revoke_cert, false) || !text_field(v, "keyChange", d.key_change, false)
            || !text_field(v, "renewalInfo", d.renewal_info, false)) {
            return unexpected(malformed("a directory without newNonce, newAccount or newOrder, or with a resource that is not a string"));
        }
        if (const json& m = v["meta"]; !m.is_null()) {
            if (!m.is_object() || !text_field(m, "termsOfService", d.terms_of_service, false) || !text_field(m, "website", d.website, false)
                || !strings_field(m, "caaIdentities", d.caa_identities, false)) {
                return unexpected(malformed("a directory's meta with a field of the wrong kind"));
            }
            if (const json& e = m["externalAccountRequired"]; !e.is_null()) {
                auto b = encoding::detail::boolean_of(e);
                if (!b) {
                    return unexpected(malformed("a directory's externalAccountRequired that is not a boolean"));
                }
                d.external_account_required = *b;
            }
            if (const json& p = m["profiles"]; !p.is_null()) {
                if (!p.is_object()) {
                    return unexpected(malformed("a directory's profiles that are not an object"));
                }
                for (const auto& member : p.members()) {
                    d.profiles[member.key] = encoding::detail::string_or(member.value);
                }
            }
        }
        return d;
    }

    expected<account, io::error> parse_account(const json& v, const string& url) noexcept {
        account a;
        a.url = url;
        if (!v.is_object() || !status_field(v, a.status) || !strings_field(v, "contact", a.contact, false) || !text_field(v, "orders", a.orders, false)) {
            return unexpected(malformed("an account without its status, or with a field of the wrong kind"));
        }
        if (const json& t = v["termsOfServiceAgreed"]; !t.is_null()) {
            auto b = encoding::detail::boolean_of(t);
            if (!b) {
                return unexpected(malformed("an account's termsOfServiceAgreed that is not a boolean"));
            }
            a.terms_agreed = *b;
        }
        return a;
    }

    bool token_ok(std::string_view t) noexcept {
        size_t bad = 0;
        for (char ch : t) {
            const auto u = uint8_t(ch);
            bad += !((u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || (u >= '0' && u <= '9') || u == '-' || u == '_');
        }
        return t.size() >= 22 && bad == 0;
    }

    expected<challenge, io::error> challenge_fields(const json& v) noexcept {
        challenge c;
        if (!v.is_object() || !text_field(v, "type", c.type, true) || !text_field(v, "url", c.url, true) || !status_field(v, c.status)
            || !text_field(v, "token", c.token, false) || !time_field(v, "validated", c.validated) || !problem_field(v, "error", c.error)
            || c.type.empty() || c.url.empty()) {
            return unexpected(malformed("a challenge without its type, url or status, or with a field of the wrong kind"));
        }
        return c;
    }

    expected<challenge, io::error> parse_challenge(const json& v) noexcept {
        auto c = challenge_fields(v);
        if (!c) {
            return c;
        }
        if (has_token(c->type) && c->token.empty()) {
            return unexpected(malformed("a challenge of RFC 8555 §8 without a token"));
        }
        if (has_token(c->type) && !token_ok(c->token.as_string_view())) {
            return unexpected(malformed("a challenge's token that is not 22 or more characters of base64url"));
        }
        return c;
    }

    expected<authorization, io::error> parse_authorization(const json& v, const string& url) noexcept {
        authorization a;
        a.url = url;
        if (!v.is_object() || !identifier_of(v["identifier"], a.identifier) || !status_field(v, a.status) || !time_field(v, "expires", a.expires)) {
            return unexpected(malformed("an authorization without its identifier or status, or with a field of the wrong kind"));
        }
        const json& list = v["challenges"];
        if (!list.is_array()) {
            return unexpected(malformed("an authorization without challenges"));
        }
        for (const json& c : list.elements()) {
            auto ch = challenge_fields(c);
            if (!ch) {
                return unexpected(ch.error());
            }
            if (has_token(ch->type) && !token_ok(ch->token.as_string_view())) {
                continue;   // not one the client can answer
            }
            a.challenges.push_back(std::move(*ch));
        }
        if (const json& w = v["wildcard"]; !w.is_null()) {
            auto b = encoding::detail::boolean_of(w);
            if (!b) {
                return unexpected(malformed("an authorization's wildcard that is not a boolean"));
            }
            a.wildcard = *b;
        }
        return a;
    }

    expected<order, io::error> parse_order(const json& v, const string& url) noexcept {
        order o;
        o.url = url;
        if (!v.is_object() || !status_field(v, o.status) || !time_field(v, "expires", o.expires) || !time_field(v, "notBefore", o.not_before)
            || !time_field(v, "notAfter", o.not_after) || !problem_field(v, "error", o.error) || !strings_field(v, "authorizations", o.authorizations, true)
            || !text_field(v, "finalize", o.finalize, true) || !text_field(v, "certificate", o.certificate, false) || !text_field(v, "replaces", o.replaces, false)
            || !text_field(v, "profile", o.profile, false)) {
            return unexpected(malformed("an order without its status, authorizations or finalize, or with a field of the wrong kind"));
        }
        const json& ids = v["identifiers"];
        if (!ids.is_array()) {
            return unexpected(malformed("an order without identifiers"));
        }
        for (const json& i : ids.elements()) {
            identifier id;
            if (!identifier_of(i, id)) {
                return unexpected(malformed("an order with a malformed identifier"));
            }
            o.identifiers.push_back(std::move(id));
        }
        return o;
    }

    expected<renewal_info, io::error> parse_renewal_info(const json& v) noexcept {
        if (!v.is_object()) {
            return unexpected(malformed("renewal information that is not an object"));
        }
        const json& w = v["suggestedWindow"];
        optional<time::datetime> start, end;
        if (!w.is_object() || !time_field(w, "start", start) || !time_field(w, "end", end) || !start || !end || end->unix_nano() < start->unix_nano()) {
            return unexpected(malformed("renewal information without a suggested window whose start is not after its end"));
        }
        renewal_info r;
        r.start = *start;
        r.end = *end;
        if (!text_field(v, "explanationURL", r.explanation_url, false)) {
            return unexpected(malformed("renewal information whose explanationURL is not a string"));
        }
        return r;
    }

    expected<json, io::error> parse_json(const string& text) noexcept {
        auto v = json::parse(text);
        if (!v) {
            return unexpected(acme_error(errc::malformed_response, "acme", string::concat("a response that is not JSON: ", v.error().message())));
        }
        return std::move(*v);
    }
}
