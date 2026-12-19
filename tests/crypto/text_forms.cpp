//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of crypto (DESIGN 962, 968): the functions that only read
// their text take a string_view, so every text a caller holds passes as it
// is, and a text built per call (a document node, a class with as_string()
// alone) passes through its as_string(), spelled at the call. A secret's
// text (a private JWK, a key's PEM, an otpauth URI) is read where it lies: a
// secret_bytes takes its own overload beside the view, a secret_text is
// given as as_string_view(), neither becomes a string. A literal
// constructor refuses a null pointer and a literal 0, which a string_view
// takes in C++20. The functions that keep their text, or hand it to a
// callee that keeps it (a coroutine; xml::reader and the canonical form of
// a whole document, which read a string), keep const string&. The nine
// that waited for xml::parse and json::parse to take a view take one since
// (DESIGN 1001).
#include <sgcl/core/mixin/text.h>
#include <sgcl/crypto/age.h>
#include <sgcl/crypto/argon2.h>
#include <sgcl/crypto/bcrypt.h>
#include <sgcl/crypto/error.h>
#include <sgcl/crypto/hash_id.h>
#include <sgcl/crypto/jades.h>
#include <sgcl/crypto/jose.h>
#include <sgcl/crypto/keyring.h>
#include <sgcl/crypto/otp.h>
#include <sgcl/crypto/pkcs11.h>
#include <sgcl/crypto/pkcs12.h>
#include <sgcl/crypto/read_secret.h>
#include <sgcl/crypto/sealer.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/webauthn.h>
#include <sgcl/crypto/x509.h>
#include <sgcl/crypto/x509_revocation.h>
#include <sgcl/crypto/xades.h>
#include <sgcl/crypto/xmldsig.h>
#include <sgcl/encoding/json.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <type_traits>

namespace {
    using namespace sgcl::crypto;

    struct Viewed : sgcl::mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<sgcl::family::text>;
        char chars[16] = "label";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : sgcl::mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<sgcl::family::text>;
        string as_string() const { return string("label"); }
    };

    template<class A>
    concept JoseReads = requires(const A& a, const jose::jwk& k, const jose::jwk_set& ks, span<const byte> b) {
        jose::jwk::parse(a); jose::jwk(a); jose::jwk::from_pem(a); jose::jwk::from_pem(a, b);
        jose::jwk_set::parse(a); jose::jwk_set(a); ks.find(a);
        jose::jws::parse(a); jose::jws(a); jose::jws::verify(a, k); jose::jws::verify(a, ks);
        jose::jwe::parse(a); jose::jwe(a); jose::jwe::decrypt(a, k); jose::jwe::decrypt(a, ks);
        jose::jwt::verify(a, k); jose::jwt::verify(a, k, jose::jwt::verify_options()); jose::jwt::verify(a, ks);
        jose::jwt::verify(a, ks, jose::jwt::verify_options()); jose::jwt::parse_unverified(a);
    };

    template<class A>
    concept SealerReads = requires(const A& a, const sealer& s, span<const byte> b, const io::reader& in, const io::writer& out) {
        s.seal(b, a); s.open(b, a); s.open_secret(b, a); s.sign_token(a, a, minute); s.verify_token(a, a);
        s.seal_token(a, a, minute); s.open_token(a, a); s.seal_stream(in, out, a); s.open_stream(in, out, a);
        sealer::from_keyring(a, a); s.to_keyring(a, a);
        keyring::get(a, a); keyring::set(a, a, b); keyring::remove(a, a);
    };

    template<class A>
    concept OtherReads = requires(const A& a, span<const byte> b, const otp_key& key, const x509::certificate& c, x509::certificate_pool& pool,
                                  const x509::ocsp_request& req, const pkcs11::module& m, const pkcs11::session& ss, const pkcs12& p,
                                  const rsa::private_key& rk, const webauthn::relying_party& rp) {
        hotp::verify(b, 0, a); totp::verify(b, a); totp::verify(b, a, time::datetime()); key.verify(a); otp_key::parse(a); otp_key(a);
        x509::certificate::from_pem(a); x509::certificate_request::from_pem(a); c.verify_hostname(a); x509::certificate_pool::from_pem(a); x509::certificate_pool::from_file(a);
        pool.append_pem(a); req.url(a); x509::revocation_list::from_pem(a);
        m.open(a); ss.key(a); ss.certificate(a); ss.store(c, a, b); pkcs11::private_key::from_uri(a, b); p.secret(a);
        digest_file(hash_id::sha256, a); age::recipient::parse(a); age::recipient(a);
        bcrypt::verify(b, a); bcrypt::cost(a); argon2::verify(b, a);
        read_secret(a); read_password(a); webauthn::request_options(rp, b, {}, a); xmldsig::sign_detached(b, a, rk);
    };

    // The nine that waited for a parse taking a view (DESIGN 968 point 3,
    // 1001): they only read their text, through xml::parse or json::parse
    template<class A>
    concept ParsesRead = requires(const A& a, span<const byte> b, const webauthn::relying_party& rp, const webauthn::credential& cr,
                                  const x509::certificate& c, const rsa::public_key& rpk, const p256::public_key& ppk) {
        xmldsig::verify_detached(a, b, rpk); xmldsig::verify_detached(a, b, ppk); xmldsig::verify_detached(a, b, c);
        jades::verify(a); jades::verify_detached(a, b); sealer::import_keys(a, b);
        webauthn::verify_registration(rp, a, b); webauthn::credential_id(a); webauthn::verify_authentication(rp, a, b, cr);
    };

    // What keeps its text, or hands it to a callee that keeps it, takes
    // const string&: a text built per call reaches it through its string.
    // xmldsig's sign_enveloped and verify and xades' verify forms give the
    // whole document to xml::reader and to the canonical form of a whole
    // document (encoding::detail::xml_canonical_document), which take a
    // string (DESIGN 1001)
    template<class A>
    concept KeptForms = requires(const A& a, span<const byte> b, const x509::certificate& c, const x509::signing_key& sk,
                                 const rsa::public_key& rpk, const p256::public_key& ppk, const rsa::private_key& rk, const p256::private_key& pk) {
        otp_key::generate(a, a); error(errc::malformed, a); pkcs11::module::load(a); pkcs11::module(a);
        async_digest_file(hash_id::sha256, a); xmldsig::sign_enveloped(a, rk); xmldsig::sign_enveloped(a, pk);
        xmldsig::verify(a, rpk); xmldsig::verify(a, ppk); xmldsig::verify(a, c); xades::sign_enveloped(a, c, sk); xades::verify(a);
        xades::verify_detached(a, b); xades::extend(a, esig::sign_options()); jades::extend(a, esig::sign_options());
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    // the texts a const string& takes implicitly: every one but a
    // std::string_view, which DESIGN 985 makes explicit (string(sv) spelled
    // at the call)
    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct JR { static constexpr bool value = JoseReads<A>; };
    template<class A> struct SR { static constexpr bool value = SealerReads<A>; };
    template<class A> struct OR { static constexpr bool value = OtherReads<A>; };
    template<class A> struct KF { static constexpr bool value = KeptForms<A>; };
    template<class A> struct PR { static constexpr bool value = ParsesRead<A>; };

    template<class T>
    concept FromZero = requires { T(0); };

    template<class T>
    concept FromNull = requires { T(nullptr); };

    template<class T, class A>
    concept ParsesJwk = requires(const A& a) { jose::jwk::parse(a); };

    template<class T, class A>
    concept ParsesOtp = requires(const A& a) { otp_key::parse(a); };

    template<class D>
    concept NodeVerifies = requires(const D& j, const jose::jwk& k) { jose::jwt::verify(j, k); };

    // The kinds of a text made at run time, in each_text_and_view's order
    // where the kind exists (no literal, no array): a pointer, a mutable
    // pointer, a std::string, a string, a piece of a string, a view
    template<class F>
    auto each_run_time_text(const string& text, F&& f) {
        using R = decltype(f(text));
        vector<R> out;
        std::string std_text(text.data(), text.size());
        std::string mutable_copy = std_text;
        const string wrapped = string::concat("<<", text, ">>");
        const string_slice piece = wrapped.substr(2, text.size());
        out.push_back(f(std_text.c_str()));
        out.push_back(f(mutable_copy.data()));
        out.push_back(f(std_text));
        out.push_back(f(text));
        out.push_back(f(piece));
        out.push_back(f(std::string_view(std_text)));
        return out;
    }

    template<class R>
    void all_alike(const vector<R>& answers) {
        ASSERT_EQ(answers.size(), 6u);
        for (size_t i = 0; i < answers.size(); ++i) {
            EXPECT_EQ(answers[i], answers[3]) << "kind " << i;
        }
    }

    span<const byte> bytes_of(string_view s) {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }
}

TEST(CryptoTextForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<JR> && every_text<SR> && every_text<OR> && every_text<PR>);
    static_assert(!JoseReads<Built> && !SealerReads<Built> && !OtherReads<Built> && !ParsesRead<Built>);
    static_assert(!JoseReads<int*> && !OtherReads<double>);
    // a document node is a text built per call: its as_string() at the call
    static_assert(!NodeVerifies<encoding::json>);
    static_assert(requires(const encoding::json& j, const jose::jwk& k) { jose::jwt::verify(j.as_string(), k); otp_key::parse(j.as_string()); });
}

TEST(CryptoTextForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KF> && KeptForms<Built>);
    // a std::string_view reaches them through string(sv), a copy spelled at
    // the call: string converts from a view only explicitly (DESIGN 985)
    static_assert(!KeptForms<std::string_view> && !std::is_convertible_v<std::string_view, string>);
    static_assert(requires(std::string_view sv) { requires KeptForms<decltype(string(sv))>; });
    static_assert(!KeptForms<std::nullptr_t>);
}

// A secret's text: a secret_bytes takes its own overload (it converts to no
// view), a secret_text converts to nothing and is read through its view
TEST(CryptoTextForms_Tests, SecretsReachTheViewByName) {
    static_assert(!std::is_convertible_v<const secret_bytes&, string_view> && !std::is_convertible_v<const secret_text&, string_view>);
    static_assert(ParsesJwk<jose::jwk, secret_bytes> && ParsesJwk<jose::jwk, string_view> && ParsesJwk<jose::jwk, string_slice>);
    static_assert(!ParsesJwk<jose::jwk, secret_text> && !ParsesOtp<otp_key, secret_text> && !ParsesOtp<otp_key, secret_bytes>);
    static_assert(requires(const secret_text& t, const secret_bytes& b, span<const byte> pw) {
        jose::jwk::parse(t.as_string_view()); jose::jwk::from_pem(b); jose::jwk::from_pem(b, pw); jose::jwk::from_pem(t.as_string_view());
        jose::jwk_set::parse(b); jose::jwk_set::parse(t.as_string_view()); otp_key::parse(t.as_string_view());
    });
    const char* text = R"({"kty":"oct","k":"AAECAwQFBgcICQoLDA0ODw"})";
    const secret_text st(text);
    secret_bytes sb(st.as_span().size());
    sgcl::detail::copy_bytes(sb.as_span().data(), st.as_span().data(), sb.size());
    const auto from_view = value_of(jose::jwk::parse(st.as_string_view()));
    EXPECT_EQ(value_of(jose::jwk::parse(sb)), from_view);
    EXPECT_EQ(value_of(jose::jwk::parse(text)), from_view);
    EXPECT_EQ(value_of(jose::jwk::parse(string(text))), from_view);
    EXPECT_EQ(value_of(jose::jwk::parse(std::string(text))), from_view);
    const string wrapped = string::concat("[", string(text), "]");
    EXPECT_EQ(value_of(jose::jwk::parse(wrapped.substr(1, wrapped.size() - 2))), from_view);
    const secret_text uri("otpauth://totp/Example:alice@google.com?secret=JBSWY3DPEHPK3PXP&issuer=Example");
    const auto key = value_of(otp_key::parse(uri.as_string_view()));
    EXPECT_EQ(key.issuer, string("Example"));
    EXPECT_EQ(key.account, string("alice@google.com"));
}

// A literal constructor refuses a null pointer and a literal 0, as it did
// before the view; a literal and a string construct, explicitly
TEST(CryptoTextForms_Tests, LiteralConstructorsRefuseNull) {
    static_assert(!FromNull<jose::jwk> && !FromNull<jose::jwk_set> && !FromNull<jose::jws> && !FromNull<jose::jwe>);
    static_assert(!FromNull<otp_key> && !FromNull<age::recipient>);
    static_assert(!FromZero<jose::jwk> && !FromZero<jose::jwk_set> && !FromZero<jose::jws> && !FromZero<jose::jwe>);
    static_assert(!FromZero<otp_key> && !FromZero<age::recipient>);
    static_assert(std::is_constructible_v<jose::jwk, const char*> && std::is_constructible_v<jose::jwk, string> && std::is_constructible_v<jose::jwk, const char (&)[3]>);
    static_assert(std::is_constructible_v<jose::jwk_set, string> && std::is_constructible_v<jose::jws, string> && std::is_constructible_v<jose::jwe, string>);
    static_assert(std::is_constructible_v<otp_key, string> && std::is_constructible_v<otp_key, const char*> && std::is_constructible_v<age::recipient, string>);
    static_assert(!std::is_convertible_v<string_view, jose::jwk> && !std::is_convertible_v<const char*, jose::jws> && !std::is_convertible_v<string, otp_key>);
    static_assert(!std::is_convertible_v<string_view, age::recipient> && !std::is_convertible_v<const char*, jose::jwk_set>);
    // pkcs11::module keeps the path (io::open_library keeps it): const string&, no null pointer either
    static_assert(!FromNull<pkcs11::module> && std::is_constructible_v<pkcs11::module, const char*>);
    const jose::jwk k(R"({"kty":"oct","k":"AAECAwQFBgcICQoLDA0ODw"})");
    EXPECT_EQ(k, jose::jwk(string(R"({"kty":"oct","k":"AAECAwQFBgcICQoLDA0ODw"})")));
    const otp_key o("otpauth://totp/Example:alice@google.com?secret=JBSWY3DPEHPK3PXP&issuer=Example");
    EXPECT_EQ(o.account, string("alice@google.com"));
}

TEST(CryptoTextForms_Tests, EveryKindReadsAlike) {
    const auto key = jose::jwk::symmetric(bytes_of("0123456789abcdef0123456789abcdef"));
    const string token = jose::jwt::sign(value_of(encoding::json::parse(R"({"sub":"alice","exp":4102444800})")), key);
    all_alike(each_run_time_text(token, [&](const auto& t) { return value_of(jose::jwt::verify(t, key)).subject(); }));
    all_alike(each_run_time_text(token, [&](const auto& t) { return value_of(jose::jwt::parse_unverified(t)).subject(); }));
    all_alike(each_run_time_text(token, [&](const auto& t) { return value_of(jose::jws::verify(t, key)).size(); }));
    const auto s = sealer::generate();
    const string signed_token = s.sign_token("payload", "purpose", minute);
    const string sealed_token = s.seal_token("payload", "purpose", minute);
    all_alike(each_run_time_text(signed_token, [&](const auto& t) { return value_of(s.verify_token(t, "purpose")); }));
    all_alike(each_run_time_text(sealed_token, [&](const auto& t) { return value_of(s.open_token(t, "purpose")); }));
    all_alike(each_run_time_text(string("purpose"), [&](const auto& p) { return value_of(s.verify_token(signed_token, p)); }));
    const auto sealed = s.seal(bytes_of("data"), "purpose");
    all_alike(each_run_time_text(string("purpose"), [&](const auto& p) { return value_of(s.open(sealed, p)).size(); }));
    // the nine of DESIGN 1001: an exported key set, a detached XML signature, a WebAuthn credential
    const string wrapping("0123456789abcdef0123456789abcdef");
    const string exported = s.export_keys(bytes_of(wrapping));
    all_alike(each_run_time_text(exported, [&](const auto& t) { return value_of(sealer::import_keys(t, bytes_of(wrapping))).keys().front().id; }));
    EXPECT_EQ(value_of(sealer::import_keys(exported, bytes_of(wrapping))).keys().front().id, s.keys().front().id);
    const auto signing = p256::private_key::generate();
    const string detached = xmldsig::sign_detached(bytes_of("data"), "#data", signing);
    all_alike(each_run_time_text(detached, [&](const auto& t) { return xmldsig::verify_detached(t, bytes_of("data"), signing.public_key()).has_value(); }));
    EXPECT_TRUE(xmldsig::verify_detached(detached, bytes_of("data"), signing.public_key()).has_value());
    EXPECT_FALSE(xmldsig::verify_detached(detached, bytes_of("date"), signing.public_key()).has_value());
    const string credential(R"({"type":"public-key","id":"AQID","rawId":"AQID","response":{}})");
    all_alike(each_run_time_text(credential, [&](const auto& t) { return value_of(webauthn::credential_id(t)).size(); }));
    EXPECT_EQ(value_of(webauthn::credential_id(credential)).size(), 3u);
    // a cut token (no base64url of its bytes), a changed one and one of another purpose fail as before
    EXPECT_EQ(error_of(s.verify_token(string_view(signed_token).substr(0, signed_token.size() - 1), "purpose")).code(), errc::malformed);
    std::string changed(signed_token.as_string_view());
    changed[10] = changed[10] == 'A' ? 'B' : 'A';   // a byte of the expiry: still base64url, the MAC no longer its
    EXPECT_EQ(error_of(s.verify_token(changed, "purpose")).code(), errc::verification);
    EXPECT_EQ(error_of(s.verify_token(signed_token, "other")).code(), errc::verification);
    EXPECT_EQ(error_of(s.verify_token("not base64url!", "purpose")).code(), errc::malformed);
    EXPECT_EQ(error_of(s.verify_token(std::string(65537, 'A'), "purpose")).code(), errc::malformed);
    EXPECT_EQ(error_of(s.open_token(string_view(), "purpose")).code(), errc::malformed);
    // RFC 6238 Appendix B: 59 s, SHA-1, 8 digits
    const auto secret = bytes_of("12345678901234567890");
    otp_options eight;
    eight.digits = 8;
    const auto at = time::datetime::from_unix(59, time::zone::utc());
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("94287082", [&](const auto& c) { return totp::verify(secret, c, at, eight); }));
    EXPECT_EQ(totp::verify(secret, string_view("94287082"), at, eight), optional<uint64_t>(1));
    EXPECT_EQ(totp::verify(secret, string_view("9428708"), at, eight), nullopt);
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("$2a$10$N9qo8uLOickgx2ZMRZoMyeIjZAgcfl7p92ldGxad68LJZdL17lhWy",
                                                                       [](const auto& h) { return value_of(bcrypt::cost(h)); }));
    EXPECT_EQ(value_of(bcrypt::cost("$2a$10$N9qo8uLOickgx2ZMRZoMyeIjZAgcfl7p92ldGxad68LJZdL17lhWy")), 10);
}

// A char array is read up to its first NUL or its end, never past (DESIGN
// 980), as the const string& of these constructors read it before the
// view: an array filled to the brim, with no NUL, followed in memory by
// more text that would change the answer (or refuse it) if a strlen read
// on into it. Each answers as the array's N characters do
namespace {
    template<size_t N>
    struct Unterminated {
        char text[N];      // the text, no NUL
        char after[16];    // what lies after it in memory, NUL-terminated
    };

    template<size_t M>
    Unterminated<M - 1> unterminated(const char (&text)[M], const char* after) {
        Unterminated<M - 1> u{};
        for (size_t i = 0; i + 1 < M; ++i) {
            u.text[i] = text[i];
        }
        for (size_t i = 0; after[i] != 0 && i + 1 < sizeof u.after; ++i) {
            u.after[i] = after[i];
        }
        return u;
    }

    template<class T, size_t N>
    constexpr bool from_array = std::is_constructible_v<T, const char (&)[N]> && std::is_constructible_v<T, char (&)[N]>
                             && !std::is_convertible_v<const char (&)[N], T>;
}

TEST(CryptoTextForms_Tests, ArraysAreReadToTheirEnd) {
    static_assert(from_array<jose::jwk, 8> && from_array<jose::jwk_set, 8> && from_array<jose::jws, 8> && from_array<jose::jwe, 8>);
    static_assert(from_array<otp_key, 8> && from_array<age::recipient, 8>);
    // the reviewer's probe: "&digits=8" after the URI made it an 8-digit key
    auto uri = unterminated("otpauth://totp/a?secret=JBSWY3DPEHPK3PXP", "&digits=8");
    EXPECT_EQ(otp_key(uri.text).options.digits, 6u);
    EXPECT_EQ(otp_key(uri.text).options.digits, otp_key(string_view(uri.text, sizeof uri.text)).options.digits);
    // a closing brace, a part or a character more: a text parse refuses
    auto key = unterminated(R"({"kty":"oct","k":"AAECAwQFBgcICQoLDA0ODw"})", ",{}");
    EXPECT_EQ(jose::jwk(key.text), jose::jwk(string_view(key.text, sizeof key.text)));
    auto set = unterminated(R"({"keys":[{"kty":"oct","k":"AAECAwQFBgcICQoLDA0ODw"}]})", ",{}");
    EXPECT_EQ(jose::jwk_set(set.text).size(), 1u);
    // a JWS and a JWE of jws::sign and jwe::encrypt under the key below (the payload "hello")
    const char raw[] = "0123456789abcdef0123456789abcdef";
    const auto k = jose::jwk::symmetric(bytes_of(string_view(raw, 32)));
    auto signed_text = unterminated("eyJhbGciOiJIUzI1NiJ9.aGVsbG8.ULFwLb1cD5oZqHyojAgJ2UAFzuJmtvBKEuzL1qo2dYY", ".x");
    EXPECT_EQ(value_of(jose::jws(signed_text.text).verify(k)).size(), 5u);
    auto sealed = unterminated("eyJhbGciOiJBMjU2S1ciLCJlbmMiOiJBMjU2R0NNIn0.21qWrTxhSEQiGN5enHA-hQBXJWsPVvHLmPQQNgUqmYBhJ6nZn9b22g."
                               "Hw8FpuJVWz6-z_-c.9OU8cLQ.7tHqyvD8eNBJ9swqxUuKaA", ".x");
    EXPECT_EQ(value_of(jose::jwe(sealed.text).decrypt(k)).size(), 5u);
    auto recipient = unterminated("age1fud28cwrtv9ky2693erm5yrmh4r29gzcnne34ujee0zgenyam3pq0e8etf", "q");
    EXPECT_EQ(age::recipient(recipient.text).to_string(), string(string_view(recipient.text, sizeof recipient.text)));
    // a NUL inside the array ends the text, as before
    const char with_nul[] = "otpauth://totp/a?secret=JBSWY3DPEHPK3PXP\0&digits=8";
    EXPECT_EQ(otp_key(with_nul).options.digits, 6u);
}
