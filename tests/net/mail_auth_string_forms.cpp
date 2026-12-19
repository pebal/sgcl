//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of smtp, pop3, tls_rpt, oidc, oauth2 and acme (DESIGN 962,
// 975): what only reads its text takes a string_view, so every text a caller
// holds passes as it is — a literal, a pointer, a std::string, a view, a
// string, a piece of one, a text of the program's with a view — and a text
// built per call (a document node, a class with as_string() alone) passes
// through its as_string(), spelled at the call. What keeps its text (an
// error's code and description, a recorder's organization, a URL or an
// address a session or a listener is made of, the coroutines' and the
// tasks' texts and the synchronous entries over them) stays const string&,
// which takes every text but a std::string_view, whose copy is spelled at
// the call, string(sv) (DESIGN 985). The literal constructors
// (authentication_results, tls_rpt::record) refuse nullptr and the literal
// 0, which C++20's string_view would take and read, and read a char array to
// its first NUL or its end, never past (DESIGN 980). tls_rpt::report::parse
// takes a text as a view and bytes as a span, the template that broke a
// literal's tie between a string and bytes gone.
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/email.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/acme.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/tls_rpt.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <cstddef>
#include <string>
#include <string_view>
#include <type_traits>

namespace {
    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "example.com";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("example.com"); }
    };

    // ---- the forms that only read their text: every text, nothing built ----
    template<class A>
    concept ReadsSmtp = requires(const net::smtp::client& c, const A& a) {
        c.has(a); c.extension(a); c.verify(a); c.async_verify(a);
        net::smtp::authentication_results::parse(a);
    };

    template<class A>
    concept ReadsPop3 = requires(const net::pop3::client& c, const A& a) {
        c.has(a);
    };

    template<class A>
    concept ReadsTlsRpt = requires(const net::tls_rpt::report& r, const A& a) {
        net::tls_rpt::record::parse(a); net::tls_rpt::report::parse(a); r.to_email(a, a);
    };

    template<class A>
    concept ReadsAcme = requires(const net::acme::client& c, const net::acme::account_key& k, const string& name, const A& a) {
        c.key_authorization(a); net::acme::client::http01_path(a); net::acme::client::dns01_name(a); c.dns01_value(a);
        c.tls_alpn01_identity(a, name);                              // the token read; the name kept in the certificate's template
        k.key_authorization(a);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<template<class> class C>
    constexpr bool nothing_built = !C<Built>::value && !C<encoding::json>::value && !C<int*>::value;

    template<class A> struct RS { static constexpr bool value = ReadsSmtp<A>; };
    template<class A> struct RP { static constexpr bool value = ReadsPop3<A>; };
    template<class A> struct RT { static constexpr bool value = ReadsTlsRpt<A>; };
    template<class A> struct RA { static constexpr bool value = ReadsAcme<A>; };

    // ---- the forms that keep their text: const string& ----
    template<class A>
    concept KeepsSmtp = requires(const net::smtp::client& c, const net::smtp::envelope& e, const net::smtp::sender_verdict& v,
                                 const net::smtp::server& s, const net::tls::config& tc, const encoding::email& m, const A& a) {
        net::smtp::client::connect(a);                               // the session's URL, handed to its task
        c.send(e, a); c.async_send(e, a);                            // the message's data, handed to its task
        net::smtp::send(a, m);                                       // the URL, handed to the task
        v.results(a);                                                // the authserv-id, kept in the results
        net::smtp::check_sender(a, e);                               // the message, handed to its task
        s.async_serve(a); s.async_serve_tls(a, tc);                  // the listener's address, handed to its task
    };

    template<class A>
    concept KeepsPop3 = requires(const net::pop3::server& s, const net::tls::config& tc, const A& a) {
        net::pop3::client::connect(a); net::pop3::client::connect(a, net::pop3::client::options());
        s.async_serve(a); s.async_serve_tls(a, tc);
    };

    template<class A>
    concept KeepsTlsRpt = requires(const net::tls_rpt::recorder& rec, const net::tls_rpt::report& r, const A& a) {
        rec.take(a, a);                                              // kept in each report
        net::tls_rpt::lookup(a);                                     // handed to its task
        net::tls_rpt::send(r, a);                                    // handed to its task
    };

    template<class A>
    concept KeepsAuth = requires(const net::oauth2::config& oc, const net::oauth2::pkce& p, const net::oauth2::token& t,
                                 const net::oidc::provider& op, const net::oidc::provider::verify_options& vo, const crypto::jose::jwk_set& keys,
                                 const net::oidc::bearer_auth::options& bo, const A& a) {
        net::oauth2::error(a, a, a);                                 // kept in the error
        oc.authorization_url(a, p);                                  // the state, kept in the request's parameters
        oc.exchange(a, p); oc.revoke("token", a);                    // handed to their tasks
        net::oidc::provider::discover(a); op.verify(a, vo); op.userinfo(t, a);
        op.config(a, "secret", a);                                   // the client id and the redirect, kept in the config
        net::oidc::bearer_auth(keys, a, bo);                         // the issuer, kept
    };

    template<class A>
    concept KeepsAcme = requires(const net::acme::client& c, const net::acme::account_key& k, const net::acme::manager& m,
                                 const net::acme::test_server& ts, const A& a) {
        net::acme::client(a, k);                                     // the directory's URL, kept in the client's state
        c.order(a); c.wait_order(a); c.authorization(a); c.wait_authorization(a);
        c.deactivate_authorization(a); c.challenge(a); c.certificate(a);
        c.tls_alpn01_identity("token", a);                           // the name, kept in the certificate's template
        m.certificate(a);                                            // handed to its task
        ts.fail_next(net::acme::errc::rate_limited, 1, a);           // kept until the request it fails
    };

    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct KS { static constexpr bool value = KeepsSmtp<A>; };
    template<class A> struct KP { static constexpr bool value = KeepsPop3<A>; };
    template<class A> struct KT { static constexpr bool value = KeepsTlsRpt<A>; };
    template<class A> struct KO { static constexpr bool value = KeepsAuth<A>; };
    template<class A> struct KA { static constexpr bool value = KeepsAcme<A>; };

    // ---- the literal constructors: nullptr and 0 refused, every text taken ----
    template<class T> concept FromNull = requires { T(nullptr); };
    template<class T> concept FromZero = requires { T(0); };
    template<class T, class A> concept From = requires(const A& a) { T(a); };

    template<class T>
    constexpr bool literal_guarded() {
        return !FromNull<T> && !FromZero<T> && From<T, char[3]> && From<T, const char*> && From<T, string>
            && From<T, string_slice> && From<T, std::string> && From<T, std::string_view> && From<T, Viewed>
            && !From<T, Built> && !std::is_convertible_v<const char*, T> && !std::is_convertible_v<string, T>;
    }

    // report::parse: text by a view, bytes by a span, neither ambiguous
    template<class A> concept ParsesReport = requires(const A& a) { net::tls_rpt::report::parse(a); };

    // A char array with no NUL, followed in memory by more text: what the
    // array holds, never what strlen would read past it
    template<size_t N, size_t M>
    struct NoNul {
        char text[N];
        char after[M];
    };

    template<size_t N, size_t M>
    NoNul<N, M> no_nul(std::string_view text, const char (&after)[M]) {
        NoNul<N, M> m{};
        for (size_t i = 0; i < N; ++i) {
            m.text[i] = text[i];
        }
        for (size_t i = 0; i < M; ++i) {
            m.after[i] = after[i];
        }
        return m;
    }

    const char* const ReportJson = R"({"organization-name":"Org","date-range":{"start-datetime":"2026-01-01T00:00:00Z","end-datetime":"2026-01-02T00:00:00Z"},)"
                                   R"("contact-info":"c@example.com","report-id":"r1","policies":[{"policy":{"policy-type":"no-policy-found","policy-domain":"example.com"},)"
                                   R"("summary":{"total-successful-session-count":3,"total-failure-session-count":0}}]})";
}

TEST(MailAuthStringForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RS> && every_text<RP> && every_text<RT> && every_text<RA>);
    static_assert(nothing_built<RS> && nothing_built<RP> && nothing_built<RT> && nothing_built<RA>);
    // a text built per call reaches them through its as_string(), spelled
    static_assert(requires(const Built& b, const encoding::json& j) {
        net::acme::client::dns01_name(b.as_string()); net::tls_rpt::record::parse(j.as_string());
    });
    const auto j = value_of(encoding::json::parse(R"({"d": "*.example.com"})"));
    EXPECT_EQ(net::acme::client::dns01_name(j["d"].as_string()), "_acme-challenge.example.com");
    EXPECT_EQ(net::acme::client::dns01_name(Built().as_string()), "_acme-challenge.example.com");
}

// Every kind of text gives the answer the string gives
TEST(MailAuthStringForms_Tests, EveryTextAnswersAsTheString) {
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("mx.example.org; spf=pass smtp.mailfrom=example.com", [](const auto& t) {
        return value_of(net::smtp::authentication_results::parse(t)).to_string();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("v=TLSRPTv1; rua=mailto:r@example.com", [](const auto& t) {
        return value_of(net::tls_rpt::record::parse(t)).to_string();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("*.example.com", [](const auto& t) { return net::acme::client::dns01_name(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("tok", [](const auto& t) { return net::acme::client::http01_path(t); }));
    const net::acme::account_key key;
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("tok", [&](const auto& t) { return key.key_authorization(t); }));
    EXPECT_EQ(key.key_authorization("tok"), string::concat("tok.", key.thumbprint()));
    const auto r = value_of(net::tls_rpt::report::parse(ReportJson));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("a@example.com", [&](const auto& t) {
        return r.to_email(t, "b@example.org").from()->to_string();
    }));
    // the report's text and its bytes: the same report
    const string text(ReportJson);
    EXPECT_EQ(value_of(net::tls_rpt::report::parse(text.as_span())), r);
    EXPECT_EQ(value_of(net::tls_rpt::report::parse(r.to_gzip())), r);
    static_assert(ParsesReport<vector<byte>> && ParsesReport<span<const byte>> && ParsesReport<slice<const byte>> && ParsesReport<string>
                  && ParsesReport<string_slice> && ParsesReport<char[3]> && ParsesReport<std::string> && ParsesReport<std::string_view>);
}

// What keeps its text takes const string&: every text a string converts
// from implicitly; a std::string_view's copy spelled at the call (DESIGN
// 985), and no null pointer
TEST(MailAuthStringForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KS> && kept_text<KP> && kept_text<KT> && kept_text<KO> && kept_text<KA>);
    static_assert(!KeepsSmtp<std::string_view> && !KeepsPop3<std::string_view> && !KeepsTlsRpt<std::string_view> && !KeepsAuth<std::string_view>
                  && !KeepsAcme<std::string_view>);
    static_assert(KeepsSmtp<string> && !KeepsSmtp<std::nullptr_t> && !KeepsAcme<std::nullptr_t>);
    // the error keeps the caller's string, no copy
    const string code("invalid_grant");
    const net::oauth2::error e(code, string("bad"));
    EXPECT_EQ(e.code().data(), code.data());
}

TEST(MailAuthStringForms_Tests, LiteralConstructorsRefuseNullAndReadEveryText) {
    static_assert(literal_guarded<net::smtp::authentication_results>());
    static_assert(literal_guarded<net::tls_rpt::record>());
    // the literal and its parse agree, from every kind
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("mx.example.org; none", [](const auto& t) {
        return net::smtp::authentication_results(t).to_string();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("v=TLSRPTv1; rua=mailto:r@example.com", [](const auto& t) {
        return net::tls_rpt::record(t).to_string();
    }));
}

// A char array without a NUL, more text after it in memory: each literal
// constructor reads the array alone, as string's constructor does (DESIGN
// 980); strlen would have read the text after it, a different value
TEST(MailAuthStringForms_Tests, ACharArrayIsReadToItsEnd) {
    {
        const auto m = no_nul<20, 13>("mx.example.org; none", " dkim=pass_x");
        EXPECT_EQ(net::smtp::authentication_results(m.text).results.size(), 0u);   // not a dkim result
        EXPECT_EQ(net::smtp::authentication_results(m.text).authserv_id, "mx.example.org");
    }
    {
        const auto m = no_nul<36, 17>("v=TLSRPTv1; rua=mailto:r@example.com", ",mailto:s@x.test");
        EXPECT_EQ(net::tls_rpt::record(m.text).rua.size(), 1u);   // not two destinations
    }
}
