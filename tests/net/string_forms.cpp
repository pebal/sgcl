//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The text forms of the headers directly under sgcl/net/ (DESIGN 962, 971):
// what only reads its text takes a string_view, so every text a caller
// holds passes as it is — a literal, a pointer, a std::string, a view, a
// string, a piece of one, a text of the program's with a view — and a text
// built per call (a document node, a class with as_string() alone) passes
// through its as_string(), spelled at the call. What keeps its text (a
// query's pair, a TXT key alone, a SAML assertion's relay state, the name a
// SRV lookup hands its task, a presigned URL given back as it came, the
// coroutines' and the tasks' texts) stays const string&, which takes every
// text but a std::string_view, whose copy is spelled at the call, string(sv)
// (DESIGN 985). The literal constructors refuse nullptr and the literal 0,
// which C++20's string_view would take and read, and read a char array to
// its first NUL or its end, never past (DESIGN 980). connection::write of a
// text is a string_view beside the bytes' span, the template that broke a
// literal's tie between a string and bytes gone; its async form keeps the
// text.
#include <sgcl/async.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/encoding/json.h>
#include <sgcl/net/arc.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/dkim.h>
#include <sgcl/net/dmarc.h>
#include <sgcl/net/dns.h>
#include <sgcl/net/dtls.h>
#include <sgcl/net/interface.h>
#include <sgcl/net/ip.h>
#include <sgcl/net/ip_set.h>
#include <sgcl/net/mdns.h>
#include <sgcl/net/mta_sts.h>
#include <sgcl/net/proxy_protocol.h>
#include <sgcl/net/saml.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/sigv4.h>
#include <sgcl/net/simulated_network.h>
#include <sgcl/net/socket.h>
#include <sgcl/net/tls.h>
#include <sgcl/net/url.h>
#include <tests/common/text_kinds.h>
#include <tests/expected_access.h>
#include <tests/source_root.h>
#include <tests/types.h>

#include <cstddef>
#include <fstream>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
    struct Viewed : mixin::text<Viewed> {   // a text of the program's with a view
        using families = sgcl::families<family::text>;
        char chars[16] = "10.0.0.1";
        string_view as_string_view() const noexcept { return chars; }
    };

    struct Built : mixin::text<Built> {   // a text built per call: no view
        using families = sgcl::families<family::text>;
        string as_string() const { return string("10.0.0.1"); }
    };

    // ---- the forms that only read their text: every text, nothing built ----
    template<class A>
    concept ReadsUrl = requires(const net::url& u, net::query_params& q, const A& a) {
        net::url::parse(a); net::url::parse(a, u); u.resolve(a);
        u.with_scheme(a); u.with_username(a); u.with_password(a); u.with_host(a); u.with_hostname(a);
        u.with_path(a); u.with_query(a); u.with_fragment(a);
        net::query_params::parse(a); net::query_params::first(a, a);
        q.get(a); q.get_all(a); q.contains(a); q.erase(a);
    };

    template<class A>
    concept ReadsIp = requires(const net::ip_address& ip, const A& a) {
        net::ip_address::parse(a); net::ip_network::parse(a); net::endpoint::parse(a); ip.with_zone(a);
        net::ip_set::parse(a); net::interface_by_name(a);
    };

    template<class A>
    concept ReadsDns = requires(const net::dns::dnskey& k, const net::dns::ds& d, const net::dns::tlsa& t, const string& name, const A& a) {
        net::dns::lookup(a); net::dns::record::parse(a); net::dns::tsig_key::parse(a);
        k.to_record(a, 300u); net::dns::ds::of(a, k); d.to_record(a, 300u); t.to_record(a, 300u);
        net::dns::lookup_srv(a, a, name); net::dns::lookup_srv(a, a, name, net::dns::options());
        net::dns::async_lookup_srv(a, a, name); net::dns::async_lookup_srv(a, a, name, net::dns::options());
    };

    template<class A>
    concept ReadsMdns = requires(net::dns_sd::txt_record& t, const A& a) {
        t.set(a, a); t.contains(a); t.get(a); t.remove(a); net::dns_sd::browse(a);
    };

    template<class A>
    concept ReadsSockets = requires(const net::connection& c, net::simulated_network& n, const net::tls::config& cfg, const A& a) {
        net::tcp::listen(a); net::tcp::listen(a, net::reuse_port);
        net::udp::bind(a); net::udp::connect(a); net::udp::listen_multicast(a);
        net::tls::listen(a, cfg); net::proxy_protocol::listen(a);
        c.write(a); n.add_host(a); n.add_host(a, net::ip_address());
        net::tls::ech_key::generate(a); net::tls::export_keying_material(c, a, span<const byte>(), size_t(16));
    };

    template<class A>
    concept ReadsMail = requires(const net::dkim::signer& s, const net::smtp::authentication_results& r, const net::mta_sts::policy& p,
                                 const net::mta_sts::cache& cache, const A& a) {
        net::dkim::signer::from_pem(a, a, span<const byte>()); net::dkim::signer::generate(a, a); s.sign(a); s.sign(a, net::dkim::sign_options());
        net::dkim::signer(a, a, span<const byte>());                 // the names read, their lowered forms kept
        net::arc::seal(a, s, r, net::arc::status::none);
        net::dmarc::record::parse(a); net::mta_sts::record::parse(a); net::mta_sts::policy::parse(a);
        net::dmarc::report::parse(a);                                // handed to xml::parse(string_view)
        p.matches(a); cache.find(a); cache.erase(a);
    };

    template<class A>
    concept ReadsAuth = requires(net::sasl::scram_client& c, net::sasl::scram_server& s, const net::saml::assertion& as,
                                 const net::saml::service_provider& sp, const net::dtls::connection& d, const crypto::secret_text& key,
                                 const time::datetime& day, const net::sigv4::credentials& cr, const io::reader& body, const string& url, const A& a) {
        net::sasl::scram_credentials::parse(a); c.final(a); c.verify(a); s.first(a); s.final(a);
        net::sasl::scram_client(net::sasl::scram_hash::sha256, a, "pencil");   // the user read, its prepared form kept
        as.attribute(a); sp.login(a); sp.login_post(a); sp.logout(a, a, a); sp.accept(a);
        net::saml::identity_provider::parse(a);                      // handed to xml::parse(string_view)
        d.export_keying_material(a, span<const byte>(), size_t(16));
        net::tls::identity::from_pem(a, span<const byte>()); net::tls::identity::from_pem(a, span<const byte>(), span<const byte>());
        net::tls::identity(a, span<const byte>()); net::tls::identity(a, span<const byte>(), span<const byte>());   // the chain's PEM read (DESIGN 999)
        net::sigv4::signing_key(key, day, a, a); net::sigv4::presign(a, url, cr, second); net::sigv4::chunked_writer(body, a, cr, net::sigv4::options());
        net::proxy_protocol::tlv(uint8_t(1), a);
    };

    template<template<class> class C>
    constexpr bool every_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                             && C<std::string_view>::value && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<template<class> class C>
    constexpr bool nothing_built = !C<Built>::value && !C<encoding::json>::value && !C<int*>::value;

    template<class A> struct RU { static constexpr bool value = ReadsUrl<A>; };
    template<class A> struct RI { static constexpr bool value = ReadsIp<A>; };
    template<class A> struct RD { static constexpr bool value = ReadsDns<A>; };
    template<class A> struct RM { static constexpr bool value = ReadsMdns<A>; };
    template<class A> struct RS { static constexpr bool value = ReadsSockets<A>; };
    template<class A> struct RL { static constexpr bool value = ReadsMail<A>; };
    template<class A> struct RA { static constexpr bool value = ReadsAuth<A>; };

    // ---- the forms that keep their text: const string& ----
    template<class A>
    concept KeepsText = requires(net::query_params& q, net::dns_sd::txt_record& t, const net::saml::service_provider& sp,
                                 const net::sigv4::credentials& cr, const A& a) {
        q.add(a, a); q.set(a, a);                                    // the pair kept in the list
        t.set(a);                                                    // the key alone, the entry
        net::dns::lookup_srv("", "", a);                             // the name itself, given to the task
        net::dns::lookup_mx(a); net::dns::lookup_txt(a);             // the task's text
        sp.accept("r", a);                                           // the relay state, kept in the assertion
        net::sigv4::presign("GET", a, cr, second);              // the URL given back as it came
        net::tcp::connect(a); net::unix_domain::listen(a);
    };

    template<template<class> class C>
    constexpr bool kept_text = C<const char*>::value && C<char*>::value && C<char[8]>::value && C<std::string>::value
                            && C<string>::value && C<string_slice>::value && C<Viewed>::value;

    template<class A> struct KT { static constexpr bool value = KeepsText<A>; };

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

    // the URL's form with a base, and the TLV's with its type
    template<class B> concept UrlFrom2 = requires(const net::url& base, const B& b) { net::url(b, base); };
    template<class B> concept TlvFrom2 = requires(const B& b) { net::proxy_protocol::tlv(uint8_t(1), b); };
    template<class T> concept UrlFrom2Zero = requires(const net::url& base) { T(0, base); };
    template<class T> concept TlvFrom2Zero = requires { T(uint8_t(1), 0); };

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
}

TEST(NetStringForms_Tests, ReadOnlyFormsTakeEveryText) {
    static_assert(every_text<RU> && every_text<RI> && every_text<RD> && every_text<RM> && every_text<RS> && every_text<RL> && every_text<RA>);
    static_assert(nothing_built<RU> && nothing_built<RI> && nothing_built<RD> && nothing_built<RM> && nothing_built<RS> && nothing_built<RL>
                  && nothing_built<RA>);
    // a text built per call reaches them through its as_string(), spelled
    static_assert(ReadsIp<string> && requires(const Built& b, const encoding::json& j) { net::ip_address::parse(b.as_string()); net::url::parse(j.as_string()); });
    const auto j = value_of(encoding::json::parse(R"({"host": "10.0.0.1"})"));
    EXPECT_EQ(value_of(net::ip_address::parse(j["host"].as_string())), value_of(net::ip_address::parse(Viewed().as_string_view())));
    EXPECT_EQ(value_of(net::ip_address::parse(Built().as_string())), net::ip_address::v4(10, 0, 0, 1));
}

// Every kind of text gives the answer the string gives
TEST(NetStringForms_Tests, EveryTextAnswersAsTheString) {
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("fe80::1%en0", [](const auto& t) { return value_of(net::ip_address::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("10.0.0.0/8", [](const auto& t) { return value_of(net::ip_network::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("[::1]:8080", [](const auto& t) { return value_of(net::endpoint::parse(t)); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("https://a.example/b?q=1#f", [](const auto& t) {
        return value_of(net::url::parse(t)).to_string();
    }));
    const net::url base("http://h.example/a/b");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("../c?x", [&](const auto& t) { return value_of(base.resolve(t)).to_string(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("/p q", [&](const auto& t) { return value_of(base.with_path(t)).to_string(); }));
    const net::query_params q("a=1&b=2&a=3");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("a", [&](const auto& t) { return q.get(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("a", [&](const auto& t) { return q.get_all(t).size(); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("x=1&y=2", [](const auto& t) { return value_of(net::query_params::first(t, "y")); }));
    net::dns_sd::txt_record txt;
    txt.set("Path", "/api");
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("path", [&](const auto& t) { return *txt.get(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("10.0.0.0/8, 192.0.2.1", [](const auto& t) {
        return value_of(net::ip_set::parse(t)).to_string();
    }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("v=DMARC1; p=reject; pct=50", [](const auto& t) {
        return value_of(net::dmarc::record::parse(t)).percent;
    }));
}

// tls::identity reads its chain's PEM where it lies (DESIGN 999 D5): every
// text a caller holds gives the same identity, the leaf's DER the same;
// a literal without a certificate is the same refusal
TEST(NetStringForms_Tests, IdentityReadsTheChainWhereItLies) {
    std::ifstream cf((source_root() / "tests/net/tls_testdata/ecdsa.pem").string());
    std::ifstream kf((source_root() / "tests/net/tls_testdata/ecdsa.key").string());
    std::stringstream cs, ks;
    cs << cf.rdbuf();
    ks << kf.rdbuf();
    const std::string chain = cs.str(), key = ks.str();
    ASSERT_FALSE(chain.empty());
    const span<const byte> key_pem(reinterpret_cast<const byte*>(key.data()), key.size());
    const string kept(chain);
    const auto der = [](const net::tls::identity& id) {
        const auto r = id.certificates()[0].raw();
        return std::vector<uint8_t>(reinterpret_cast<const uint8_t*>(r.data()), reinterpret_cast<const uint8_t*>(r.data()) + r.size());
    };
    const auto leaf = [&](const auto& text) {
        auto id = net::tls::identity::from_pem(text, key_pem);
        EXPECT_TRUE(id.has_value());
        return id ? der(*id) : std::vector<uint8_t>();
    };
    const auto want = leaf(kept);
    ASSERT_FALSE(want.empty());
    EXPECT_EQ(leaf(chain), want);                                   // a std::string
    EXPECT_EQ(leaf(std::string_view(chain)), want);                 // a view
    EXPECT_EQ(leaf(chain.c_str()), want);                           // C text
    EXPECT_EQ(leaf(kept.as_slice()), want);                         // a piece of a string: the whole
    EXPECT_EQ(der(net::tls::identity(chain, key_pem)), want);
    auto none = net::tls::identity::from_pem("no certificate here", key_pem);
    ASSERT_FALSE(none.has_value());
    EXPECT_EQ(none.error().code(), crypto::errc::malformed);
}

// What keeps its text takes const string&: every text a string converts
// from implicitly; a std::string_view's copy spelled at the call (DESIGN
// 985), and no null pointer
TEST(NetStringForms_Tests, KeptFormsStayStrings) {
    static_assert(kept_text<KT>);
    static_assert(!KeepsText<std::string_view> && KeepsText<string> && !KeepsText<std::nullptr_t>);
    // the pair the list keeps: the caller's string is the pair's, no copy
    net::query_params q;
    const string name("key");
    ASSERT_TRUE(q.add(name, string("v")));
    EXPECT_EQ((*q.begin()).first.data(), name.data());
}

TEST(NetStringForms_Tests, LiteralConstructorsRefuseNullAndReadEveryText) {
    static_assert(literal_guarded<net::url>());
    static_assert(literal_guarded<net::query_params>());
    static_assert(literal_guarded<net::ip_address>());
    static_assert(literal_guarded<net::ip_network>());
    static_assert(literal_guarded<net::endpoint>());
    static_assert(literal_guarded<net::ip_set>());
    static_assert(literal_guarded<net::dns::tsig_key>());
    static_assert(literal_guarded<net::dmarc::record>());
    static_assert(literal_guarded<net::mta_sts::record>());
    static_assert(literal_guarded<net::mta_sts::policy>());
    static_assert(UrlFrom2<char[3]> && UrlFrom2<const char*> && UrlFrom2<string> && UrlFrom2<std::string_view> && UrlFrom2<std::string>);
    static_assert(!UrlFrom2<std::nullptr_t> && !UrlFrom2Zero<net::url> && !UrlFrom2<Built>);
    static_assert(TlvFrom2<char[3]> && TlvFrom2<const char*> && TlvFrom2<string> && TlvFrom2<std::string_view> && TlvFrom2<std::string>);
    static_assert(!TlvFrom2<std::nullptr_t> && !TlvFrom2Zero<net::proxy_protocol::tlv> && !TlvFrom2<Built>);
    // the literal and its parse agree, from every kind
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("192.0.2.7", [](const auto& t) { return net::ip_address(t); }));
    sgcl_test::same_as_string_and_view(sgcl_test::each_text_and_view("http://x.example/", [](const auto& t) { return net::url(t).to_string(); }));
}

// A char array without a NUL, more text after it in memory: each
// constructor reads the array alone, as string's constructor does (DESIGN
// 980); strlen would have read the text after it, a different value or none.
// proxy_protocol::tlv, no literal constructor, reads its array to the NUL
// as std does (DESIGN 988), shown on a NUL-terminated array
TEST(NetStringForms_Tests, ACharArrayIsReadToItsEnd) {
    {
        const auto m = no_nul<8, 2>("10.0.0.1", "5");
        EXPECT_EQ(net::ip_address(m.text), net::ip_address::v4(10, 0, 0, 1));   // not 10.0.0.15
    }
    {
        const auto n = no_nul<9, 2>("0.0.0.0/1", "6");
        EXPECT_EQ(net::ip_network(n.text).to_string(), "0.0.0.0/1");   // not /16
    }
    {
        const auto m = no_nul<9, 2>("1.2.3.4:5", "6");
        EXPECT_EQ(net::endpoint(m.text).port(), 5);   // not 56
    }
    {
        const auto m = no_nul<8, 2>("10.0.0.1", "5");
        const net::ip_set s(m.text);
        EXPECT_TRUE(s.contains(net::ip_address::v4(10, 0, 0, 1)));
        EXPECT_FALSE(s.contains(net::ip_address::v4(10, 0, 0, 15)));
    }
    {
        const auto m = no_nul<10, 2>("http://a/b", "c");
        EXPECT_EQ(net::url(m.text).path(), "/b");   // not /bc
        const net::url base("http://h.example/");
        const auto r = no_nul<1, 2>("x", "y");
        EXPECT_EQ(net::url(r.text, base).path(), "/x");
    }
    {
        const auto m = no_nul<3, 5>("a=1", "&b=2");
        EXPECT_EQ(net::query_params(m.text).size(), 1u);   // not two pairs
    }
    {
        const auto m = no_nul<11, 5>("k.:AAAAAAAA", "BBBB");
        EXPECT_EQ(net::dns::tsig_key(m.text).to_string().as_string_view(), net::dns::tsig_key("k.:AAAAAAAA").to_string().as_string_view());
    }
    {
        const auto m = no_nul<16, 9>("v=DMARC1; p=none", "; pct=50");
        EXPECT_EQ(net::dmarc::record(m.text).percent, 100);
    }
    {
        const auto m = no_nul<13, 2>("v=STSv1; id=1", "2");
        EXPECT_EQ(net::mta_sts::record(m.text).id, "1");
    }
    {
        // tlv is no literal constructor (DESIGN 988): its view reads a NUL-terminated array to its first NUL, as std does
        const char text[] = "h2\0c";
        EXPECT_EQ(net::proxy_protocol::tlv(net::proxy_protocol::tlv_type::alpn, text).value.size(), 2u);
    }
}

// connection::write of a text: the view's bytes from every kind, one write
// each, the bytes the peer reads in their order
TEST(NetStringForms_Tests, ConnectionWritesEveryTextsBytes) {
    auto [a, b] = net::connection::in_memory();
    auto writer = async::spawn([](net::connection c) -> async::task<size_t> {
        size_t total = 0;
        for (auto& r : sgcl_test::each_text_and_view("abc", [&](const auto& t) { return value_of(c.write(t)); })) {
            total += r;
        }
        co_return total;
    }(a));
    std::vector<std::byte> got(9 * 3);
    ASSERT_TRUE(b.read_full(span<byte>(got.data(), got.size())));
    EXPECT_EQ(writer.wait(), got.size());
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(got.data()), got.size()), std::string("abcabcabcabcabcabcabcabcabc"));
    (void)a.close();
    (void)b.close();
    async::scheduler::stop();
}
