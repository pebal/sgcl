//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::ldap's client against the test server (tests/net/ldap/server.h):
// every operation and its errors, the binds, StartTLS and ldaps, Who am I?,
// search with each filter, scope, limit and page, references and
// referrals, the Notice of Disconnection, operations at once, the
// boundaries; RFC 4515's filters read to their BER (§4's examples).
#include <tests/net/ldap/server.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/ldap/client_state.h>

#include <array>
#include <set>

using namespace ldap_test;
namespace ldap = sgcl::net::ldap;

namespace {
    ldap::client::options plain() {
        ldap::client::options o;
        o.security = ldap::security::none;
        return o;
    }

    net::tls::config client_tls() {
        net::tls::config tls;
        tls.roots = crypto::x509::certificate_pool::from_pem(sgcl::string(slurp(testdata("ca.pem"))));
        tls.server_name = sgcl::string("localhost");
        return tls;
    }

    std::set<std::string> dns(const ldap::search_result& r) {
        std::set<std::string> out;
        for (auto& e : r.entries) {
            out.insert(lower(str(e.dn)));
        }
        return out;
    }

    std::set<std::string> uids(const ldap::search_result& r) {
        std::set<std::string> out;
        for (auto& e : r.entries) {
            out.insert(str(e.get("uid")));
        }
        return out;
    }

    std::string hex(slice<const byte> b) {
        static constexpr char d[] = "0123456789abcdef";
        std::string out;
        for (auto x : b) {
            out += d[uint8_t(x) >> 4];
            out += d[uint8_t(x) & 15];
        }
        return out;
    }
}

TEST(LdapFilter, Rfc4515Examples) {
    for (const char* f : {"(cn=Babs Jensen)", "(!(cn=Tim Howes))", "(&(objectClass=Person)(|(sn=Jensen)(cn=Babs J*)))", "(o=univ*of*mich*)", "(seeAlso=)",
                          "(cn:caseExactMatch:=Fred Flintstone)", "(cn:=Betty Rubble)", "(sn:dn:2.4.6.8.10:=Barney Rubble)", "(o:dn:=Ace Industry)", "(:1.2.3:=Wilma Flintstone)",
                          "(:DN:2.4.6.8.10:=Dino)", "(o=Parens R Us \\28for all your parenthetical needs\\29)", "(cn=*\\2A*)", "(filename=C:\\5cMyFile)",
                          "(bin=\\00\\00\\00\\04)", "(sn=Lu\\c4\\8di\\c4\\87)", "(1.3.6.1.4.1.1466.0=\\04\\02\\48\\69)", "(&)", "(|)", "(age>=30)", "(age<=30)",
                          "(cn~=Babs)", "(cn=*)", "cn=no parens"}) {
        EXPECT_TRUE(ld::ldap_filter(f)) << f;
    }
    for (const char* f : {"", "(", "()", "(cn=a", "(cn=a))", "(cn)", "(=a)", "(cn=a(b)", "(cn=\\zz)", "(cn=\\4)", "(cn**=a)", "(!cn=a)", "(:=a)", "(c n=a)", "(cn=a**b)"}) {
        EXPECT_FALSE(ld::ldap_filter(f)) << f;
    }
    // the bytes RFC 4511 gives these: equality [3], present [7], substrings [4], greaterOrEqual [5], lessOrEqual
    // [6], approxMatch [8] (§4.5.1: the three of an AttributeValueAssertion as equality's, constructed, tag 5, 6, 8)
    EXPECT_EQ(hex(ld::ldap_filter("(cn=a)").bytes()), "a3070402636e040161");
    EXPECT_EQ(hex(ld::ldap_filter("(cn>=a)").bytes()), "a5070402636e040161");
    EXPECT_EQ(hex(ld::ldap_filter("(cn<=a)").bytes()), "a6070402636e040161");
    EXPECT_EQ(hex(ld::ldap_filter("(cn~=a)").bytes()), "a8070402636e040161");
    EXPECT_EQ(hex(ld::ldap_filter("(cn=*)").bytes()), "8702636e");
    EXPECT_EQ(hex(ld::ldap_filter("(cn=a*b*c)").bytes()), "a40f0402636e3009800161810162820163");
    EXPECT_EQ(hex(ld::ldap_filter("(!(cn=a))").bytes()), "a209a3070402636e040161");
    EXPECT_EQ(str(ldap::filter_escape("a*b(c)\\d")), "a\\2ab\\28c\\29\\5cd");
    EXPECT_TRUE(ld::ldap_filter(std::string("(cn=") + str(ldap::filter_escape("x*y)(z")) + ")"));
}

TEST(LdapClient, BindAndWhoAmI) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain());
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_EQ(str(c->who_am_i().value()), "");
    auto bad = c->bind("cn=admin,dc=example,dc=com", "wrong");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), ldap::errc::invalid_credentials);
    auto res = ldap::result_of(bad.error());
    ASSERT_TRUE(res);
    EXPECT_EQ(res->code, 49);
    EXPECT_EQ(str(res->message), "invalid credentials");
    ASSERT_TRUE(c->bind("cn=admin,dc=example,dc=com", "secret"));
    EXPECT_EQ(str(c->who_am_i().value()), "dn:cn=admin,dc=example,dc=com");
    ASSERT_TRUE(c->bind_plain("alice", "alice-pw"));
    EXPECT_EQ(str(c->who_am_i().value()), "u:alice");
    EXPECT_EQ(c->bind_plain("alice", "nope").error().code(), ldap::errc::invalid_credentials);
    EXPECT_EQ(c->bind_external().error().code(), ldap::errc::inappropriate_authentication);   // no TLS
    ASSERT_TRUE(c->bind("", ""));
    EXPECT_EQ(str(c->who_am_i().value()), "");
    // a DN without a password: refused here, never sent as an unauthenticated bind
    auto empty = c->bind("cn=admin,dc=example,dc=com", "");
    ASSERT_FALSE(empty);
    EXPECT_EQ(empty.error().code(), ldap::errc::invalid_credentials);
    EXPECT_EQ(str(c->who_am_i().value()), "");
    // credentials in the URL
    auto u = ldap::client::connect(sgcl::string("ldap://cn=admin,dc=example,dc=com:secret@127.0.0.1:" + std::to_string(s.port())), plain());
    ASSERT_TRUE(u) << str(u.error().message());
    EXPECT_EQ(str(u->who_am_i().value()), "dn:cn=admin,dc=example,dc=com");
    ASSERT_TRUE(c->unbind());
    EXPECT_FALSE(c->who_am_i());
}

TEST(LdapClient, Search) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    auto all = c.search("ou=people,dc=example,dc=com", "(objectClass=person)");
    ASSERT_TRUE(all) << str(all.error().message());
    EXPECT_EQ(uids(*all), (std::set<std::string>{"alice", "bob", "carol", "dave", "eve"}));
    auto smiths = c.search("dc=example,dc=com", "(&(objectClass=person)(sn=Smith))", {"cn", "mail"});
    ASSERT_TRUE(smiths);
    ASSERT_EQ(smiths->entries.size(), 2u);
    for (auto& e : smiths->entries) {
        EXPECT_EQ(e.attributes.size(), 2u);
        EXPECT_TRUE(str(e.get("MAIL")).ends_with("@example.com"));
        EXPECT_TRUE(e.get("uid").empty());
    }
    EXPECT_EQ(smiths->referrals.size(), 1u);   // the subtree of dc=example,dc=com has a reference
    EXPECT_EQ(str(smiths->referrals[0]), "ldap://replica.example.com/dc=example,dc=com");
    auto filter = [&](const char* f) {
        auto r = c.search("ou=people,dc=example,dc=com", f);
        EXPECT_TRUE(r) << f;
        return r ? uids(*r) : std::set<std::string>();
    };
    EXPECT_EQ(filter("(|(uid=alice)(uid=bob))"), (std::set<std::string>{"alice", "bob"}));
    EXPECT_EQ(filter("(&(sn=Smith)(!(uid=carol)))"), (std::set<std::string>{"alice"}));
    EXPECT_EQ(filter("(cn=*o*)"), (std::set<std::string>{"bob", "carol", "dave"}));
    EXPECT_EQ(filter("(cn=A*th)"), (std::set<std::string>{"alice"}));
    EXPECT_EQ(filter("(age>=35)"), (std::set<std::string>{"carol", "dave"}));
    EXPECT_EQ(filter("(age<=28)"), (std::set<std::string>{"bob", "eve"}));
    EXPECT_EQ(filter("(givenName~=EVE)"), (std::set<std::string>{"eve"}));
    EXPECT_EQ(filter("(givenName:caseExactMatch:=eve)"), (std::set<std::string>{}));
    EXPECT_EQ(filter("(givenName:caseExactMatch:=Eve)"), (std::set<std::string>{"eve"}));
    EXPECT_EQ(filter("(:caseIgnoreMatch:=Brown)"), (std::set<std::string>{"dave"}));
    EXPECT_EQ(filter("(&(objectClass=person)(mail=*))").size(), 5u);
    EXPECT_EQ(filter("(&)").size(), 6u);   // absolute true: the ou too
    EXPECT_TRUE(filter("(|)").empty());
    // scopes
    ldap::search_request r;
    r.base = "ou=people,dc=example,dc=com";
    r.scope = ldap::scope::base;
    EXPECT_EQ(c.search(r)->entries.size(), 1u);
    r.scope = ldap::scope::one;
    EXPECT_EQ(c.search(r)->entries.size(), 5u);
    r.scope = ldap::scope::subtree;
    EXPECT_EQ(c.search(r)->entries.size(), 6u);
    // types only, a size limit
    r.types_only = true;
    r.filter = "(uid=alice)";
    auto t = c.search(r);
    ASSERT_EQ(t->entries.size(), 1u);
    EXPECT_TRUE(t->entries[0].get_all("cn").empty());
    EXPECT_FALSE(t->entries[0].attributes.empty());
    r.types_only = false;
    r.filter = "(objectClass=*)";
    r.size_limit = 2;
    auto limited = c.search(r);
    ASSERT_TRUE(limited) << str(limited.error().message());
    EXPECT_TRUE(limited->truncated);   // the entries until the limit
    EXPECT_EQ(limited->entries.size(), 2u);
    r.size_limit = 0;
    EXPECT_FALSE(c.search(r)->truncated);
    // no such base: the matched DN in the result
    auto missing = c.search("uid=zed,ou=people,dc=example,dc=com", "(objectClass=*)");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), ldap::errc::no_such_object);
    EXPECT_EQ(str(ldap::result_of(missing.error())->matched_dn), "ou=people,dc=example,dc=com");
    // a referral: reported with its URL, not followed
    auto ref = c.search("ou=elsewhere,dc=example,dc=com", "(objectClass=*)");
    ASSERT_FALSE(ref);
    EXPECT_EQ(ref.error().code(), ldap::errc::referral);
    ASSERT_EQ(ldap::result_of(ref.error())->referrals.size(), 1u);
    EXPECT_EQ(str(ldap::result_of(ref.error())->referrals[0]), "ldap://other.example.com/ou=elsewhere,dc=example,dc=com");
    // a filter that is none: refused before anything is sent
    int before = s.dir.searches.load();
    auto badf = c.search("dc=example,dc=com", "(cn=a");
    ASSERT_FALSE(badf);
    EXPECT_EQ(badf.error().code(), ldap::errc::invalid_filter);
    EXPECT_EQ(s.dir.searches.load(), before);
}

TEST(LdapClient, PagedResults) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    ldap::search_request r;
    r.base = "ou=people,dc=example,dc=com";
    r.scope = ldap::scope::one;
    r.page_size = 2;
    int before = s.dir.searches.load();
    auto out = c.search(r);
    ASSERT_TRUE(out) << str(out.error().message());
    EXPECT_EQ(uids(*out).size(), 5u);
    EXPECT_EQ(s.dir.searches.load() - before, 3);   // pages of 2, 2, 1
}

TEST(LdapClient, Updates) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    ldap::entry e;
    e.dn = "uid=frank,ou=people,dc=example,dc=com";
    e.attributes = {{"objectClass", {"person"}}, {"uid", {"frank"}}, {"cn", {"Frank Ocean"}}, {"age", {"40"}}, {"jpegPhoto", {sgcl::string(std::string("\x00\xff\x10", 3))}}};
    ASSERT_TRUE(c.add(e));
    EXPECT_EQ(c.add(e).error().code(), ldap::errc::entry_already_exists);
    ldap::entry orphan;
    orphan.dn = "uid=x,ou=nowhere,dc=example,dc=com";
    orphan.attributes = {{"uid", {"x"}}};
    EXPECT_EQ(c.add(orphan).error().code(), ldap::errc::no_such_object);
    auto got = c.search(e.dn, "(objectClass=*)");
    ASSERT_EQ(got->entries.size(), 1u);
    EXPECT_EQ(str(got->entries[0].get("jpegPhoto")), std::string("\x00\xff\x10", 3));
    ASSERT_TRUE(c.modify(e.dn, {{ldap::modify_op::add, "mail", {"frank@example.com", "f@example.com"}},
                                {ldap::modify_op::replace, "cn", {"Frank O."}},
                                {ldap::modify_op::increment, "age", {"2"}},
                                {ldap::modify_op::remove, "mail", {"f@example.com"}}}));
    auto m = c.search(e.dn, "(objectClass=*)")->entries[0];
    EXPECT_EQ(str(m.get("cn")), "Frank O.");
    EXPECT_EQ(str(m.get("age")), "42");
    EXPECT_EQ(m.get_all("mail").size(), 1u);
    EXPECT_EQ(c.modify(e.dn, {{ldap::modify_op::add, "mail", {"frank@example.com"}}}).error().code(), ldap::errc::attribute_or_value_exists);
    EXPECT_EQ(c.modify("uid=nobody,dc=example,dc=com", {}).error().code(), ldap::errc::no_such_object);
    EXPECT_TRUE(c.compare(e.dn, "cn", "frank o.").value());
    EXPECT_FALSE(c.compare(e.dn, "cn", "Someone").value());
    EXPECT_EQ(c.compare(e.dn, "nothere", "x").error().code(), ldap::errc::no_such_attribute);
    ASSERT_TRUE(c.rename(e.dn, "uid=franklin"));
    EXPECT_FALSE(c.search(e.dn, "(objectClass=*)"));
    auto renamed = c.search("uid=franklin,ou=people,dc=example,dc=com", "(objectClass=*)");
    ASSERT_TRUE(renamed);
    EXPECT_EQ(renamed->entries[0].get_all("uid").size(), 1u);   // the old RDN's value deleted
    ASSERT_TRUE(c.rename("uid=franklin,ou=people,dc=example,dc=com", "uid=frank", false, "ou=groups,dc=example,dc=com"));
    auto moved = c.search("uid=frank,ou=groups,dc=example,dc=com", "(objectClass=*)");
    ASSERT_TRUE(moved);
    EXPECT_EQ(moved->entries[0].get_all("uid").size(), 2u);   // kept: franklin and frank
    EXPECT_EQ(c.remove("ou=people,dc=example,dc=com").error().code(), ldap::errc::not_allowed_on_non_leaf);
    ASSERT_TRUE(c.remove("uid=frank,ou=groups,dc=example,dc=com"));
    EXPECT_EQ(c.remove("uid=frank,ou=groups,dc=example,dc=com").error().code(), ldap::errc::no_such_object);
    // an extended operation the server does not know
    auto ext = c.extended("1.2.3.4.5");
    ASSERT_FALSE(ext);
    EXPECT_EQ(ext.error().code(), ldap::errc::protocol_error);
}

TEST(LdapClient, Tls) {
    Server s;
    ldap::client::options o;
    o.tls = client_tls();   // security automatic: StartTLS; the name localhost checked, the address dialled (DESIGN 1482)
    auto c = ldap::client::connect(s.url("ldap"), o);
    ASSERT_TRUE(c) << str(c.error().message());
    EXPECT_TRUE(c->is_tls());
    ASSERT_TRUE(c->bind_external());
    EXPECT_EQ(str(c->who_am_i().value()), "dn:cn=tls-client");
    EXPECT_EQ(c->start_tls(client_tls()).error().code(), ldap::errc::operations_error);   // already
    EXPECT_EQ(c->search("dc=example,dc=com", "(uid=bob)")->entries.size(), 1u);
    // start_tls() on a session of none
    auto later = ldap::client::connect(s.url("ldap"), plain()).value();
    EXPECT_FALSE(later.is_tls());
    ASSERT_TRUE(later.start_tls(client_tls()));
    EXPECT_TRUE(later.is_tls());
    EXPECT_TRUE(later.bind("cn=admin,dc=example,dc=com", "secret"));
    // ldaps://
    Server secure(true);
    auto t = ldap::client::connect(secure.url("ldaps"), o);
    ASSERT_TRUE(t) << str(t.error().message());
    EXPECT_TRUE(t->is_tls());
    EXPECT_EQ(t->search("ou=people,dc=example,dc=com", "(uid=*)")->entries.size(), 5u);
}

TEST(LdapClient, ManyOperationsAtOnce) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    auto one = [](ldap::client c, std::string uid) -> async::task<bool> {
        auto r = co_await c.async_search(sgcl::string("ou=people,dc=example,dc=com"), sgcl::string("(uid=" + uid + ")"));
        co_return r && r->entries.size() == 1 && str(r->entries[0].get("uid")) == uid;
    };
    vector<async::task<bool>> all;
    for (int i = 0; i < 50; ++i) {
        all.push_back(async::spawn(one(c, std::vector<std::string>{"alice", "bob", "carol", "dave", "eve"}[size_t(i % 5)])));
    }
    for (auto& t : all) {
        EXPECT_TRUE(t.wait());
    }
}

// The operation that reads for itself gives the others their answers while
// it waits; when it times out, the reading passes on, and when no one reads
// the next operation reads
TEST(LdapClient, ReadingPassesOn) {
    Server s;
    auto search = [](ldap::client c, std::string base, std::string filter) -> async::task<expected<ldap::search_result, io::error>> {
        co_return co_await c.async_search(sgcl::string(base), sgcl::string(filter));
    };
    // A timeout of 120 s, past the net of 30 s: the quick search is answered
    // within the net only by the reading of the one that waits (a client
    // that did not give the others their answers gave this one after the
    // first one's timeout). It was a bound of 700 ms against a timeout of
    // 800 ms (RULES, tests under load). The searches never answered
    // are ended by the close
    ldap::client::options patient = plain();
    patient.timeout = std::chrono::seconds(120);
    auto p = ldap::client::connect(s.url(), patient).value();
    auto start = sgcl::clock::now();
    auto never = async::spawn(search(p, "ou=never,dc=example,dc=com", "(objectClass=*)"));
    async::spawn([]() -> async::task<> { co_await async::sleep_until(sgcl::clock::now() + std::chrono::milliseconds(50)); }()).wait();
    auto quick = search(p, "ou=people,dc=example,dc=com", "(uid=alice)").wait();
    ASSERT_TRUE(quick) << str(quick.error().message());
    EXPECT_EQ(quick->entries.size(), 1u);
    EXPECT_LT(sgcl::clock::now() - start, std::chrono::seconds(30));   // a net, not a measure
    // many at once, one of them never answered: the others all answered, the reading passed on
    vector<async::task<expected<ldap::search_result, io::error>>> all;
    for (int i = 0; i < 30; ++i) {
        all.push_back(async::spawn(search(p, i == 3 ? "ou=never,dc=example,dc=com" : "ou=people,dc=example,dc=com", "(uid=bob)")));
    }
    for (int i = 0; i < 30; ++i) {
        if (i != 3) {
            auto r = all[size_t(i)].wait();
            EXPECT_TRUE(r && r->entries.size() == 1u);
        }
    }
    EXPECT_TRUE(p.close());
    EXPECT_FALSE(never.wait());
    EXPECT_FALSE(all[3].wait());
    // a timeout (the property here: 800 ms): the reader times out, and
    // after it the next operation reads, one at a time again
    ldap::client::options o = plain();
    o.timeout = std::chrono::milliseconds(800);
    auto c = ldap::client::connect(s.url(), o).value();
    auto late = search(c, "ou=never,dc=example,dc=com", "(objectClass=*)").wait();
    ASSERT_FALSE(late);
    EXPECT_TRUE(late.error().is_timeout());
    for (int i = 0; i < 20; ++i) {
        EXPECT_TRUE(c.who_am_i());
    }
}

// The operation that reads for itself sees the connection end while another
// end of the session (close(), unbind, a failed write: ldap_end on another
// thread) has taken the waiting operations, its own among them, and not
// answered them yet: it returns the session's end at once, never waiting
// for its own answer on the worker. The code before DESIGN 936 read the
// answer by result(), which asserted "wait() blocks the worker" in a build
// with assertions (tests_ldap run twice in one process: the reader woken by
// close() came to it between the other end's taking and its answers) and
// held the worker until the answers came in an optimized one. The test
// holds that half of ldap_end, the operations taken and not answered, until
// the operation has returned, the hang net its bound
TEST(LdapClient, AnEndElsewhereDoesNotHoldTheReader) {
    auto l = net::tcp::listen("127.0.0.1:0").value();
    auto accepted = async::spawn(l.async_accept());
    tracked_ptr st = make_tracked<ld::LdapClientState>();
    st->conn = net::tcp::connect(l.local_endpoint().to_string()).value();
    st->server = "test";
    st->timeout = duration::zero();   // no deadline: the peer's close ends the read
    auto peer = accepted.wait().value();
    auto op = ld::ldap_app(ld::op::extended_request, vector<asn1>{ld::ldap_prim(asn1::tag_class::context_specific, 0, ld::OidWhoAmI)});
    auto t = async::spawn(ld::ldap_exchange(st, op, vector<asn1>()));
    std::array<byte, 256> request;
    ASSERT_TRUE(peer.read(span<byte>(request.data(), request.size())));   // the request sent: the operation reads for itself
    ASSERT_TRUE(test_wait::eventually([&] {
        std::lock_guard g(st->lock);
        return st->reading;
    }));
    map<int32_t, tracked_ptr<ld::LdapPending>> taken;   // ldap_end's first half: the end kept, the waiting ones taken
    {
        std::lock_guard g(st->lock);
        st->end = io::error(io::errc::closed, "ldap", sgcl::string("ended elsewhere"));
        taken = std::move(st->pending);
        st->pending = map<int32_t, tracked_ptr<ld::LdapPending>>();
    }
    st->closed.store(true);
    ASSERT_EQ(taken.size(), 1u);
    (void)peer.close();   // the read ends: the reader ends the session, finding no one left to answer
    bool returned = test_wait::eventually([&] { return t.done(); });
    EXPECT_TRUE(returned) << "the operation waits for the answer the other end holds";
    EXPECT_FALSE(taken.begin()->second->done.done());   // returned before its answer came
    for (auto& [id, p] : taken) {   // ldap_end's second half: the answers (what lets the old code's worker go)
        p->done.set_value(false);
    }
    auto r = t.wait();
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), io::errc::closed);   // the end the other one kept, not the reader's end of file
    EXPECT_NE(str(r.error().message()).find("ended elsewhere"), std::string::npos) << str(r.error().message());
    (void)st->conn.close();
    (void)l.close();
}

TEST(LdapClient, NoticeOfDisconnectionAndBoundaries) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    s.disconnect_next_search = true;
    auto r = c.search("dc=example,dc=com", "(objectClass=*)");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), ldap::errc::unavailable);
    EXPECT_FALSE(c.who_am_i());
    ldap::client none;
    EXPECT_FALSE(none);
    auto copy = ldap::client::connect(s.url(), plain()).value();
    auto same = copy;
    EXPECT_TRUE(same == copy);
    EXPECT_FALSE(ldap::client::connect("ldap://", plain()));
    EXPECT_FALSE(ldap::client::connect("127.0.0.1:1", plain()));
    EXPECT_EQ(ldap::client::connect("127.0.0.1:99999", plain()).error().code(), net::errc::invalid_address);
    // a server without StartTLS: automatic refuses to go on in clear text
    auto refused = ldap::client::connect(s.url("ldap", "127.0.0.1"), [] {
        ldap::client::options o;
        o.security = ldap::security::starttls;
        o.tls.server_name = "nope.invalid";
        return o;
    }());
    EXPECT_FALSE(refused);
    EXPECT_TRUE(copy.close());
    EXPECT_FALSE(copy.unbind());
    // result_of of other errors, the category
    EXPECT_FALSE(ldap::result_of(io::error(io::errc::closed, "x", sgcl::string())));
    EXPECT_FALSE(ldap::result_of(ld::ldap_error(ldap::errc::invalid_filter, "x")));
    error_code e = ldap::errc::no_such_object;
    EXPECT_EQ(std::string(e.category().name()), "ldap");
    EXPECT_EQ(e.message(), "no such object");
    // a timeout of an operation the server never answers: none here answers late, so a search of a
    // server that is no LDAP server
    auto l = net::tcp::listen("127.0.0.1:0").value();
    // (it reads, answers nothing and closes only when the client has: a
    // close of its own after 600 ms ended the client's 200 ms first only on
    // a quiet machine; RULES, tests under load)
    auto quiet = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            sgcl::vector<byte> b(256);   // an async read keeps its buffer: a managed one
            for (;;) {
                auto n = co_await c->async_read(b.as_slice());
                if (!n || *n == 0) {
                    break;
                }
            }
            (void)c->close();
        }
    }(l));
    ldap::client::options fast = plain();
    fast.timeout = std::chrono::milliseconds(200);
    auto q = ldap::client::connect(l.local_endpoint().to_string(), fast).value();
    auto late = q.who_am_i();
    ASSERT_FALSE(late);
    EXPECT_TRUE(late.error().is_timeout());
    (void)q.close();
    quiet.wait();
    (void)l.close();
}

// dn_escape (RFC 4514 §2.4, net-msg 23): the specials escaped, a '#' or a
// space at the start and a space at the end, NUL as \00; the rest as it is
TEST(LdapDn, Escape) {
    EXPECT_EQ(str(ldap::dn_escape("a,b+c")), "a\\,b\\+c");
    EXPECT_EQ(str(ldap::dn_escape(" #x ")), "\\ #x\\ ");
    EXPECT_EQ(str(ldap::dn_escape("x,ou=admins")), "x\\,ou\\=admins");
    EXPECT_EQ(str(ldap::dn_escape("\"+,;<=>\\")), "\\\"\\+\\,\\;\\<\\=\\>\\\\");
    EXPECT_EQ(str(ldap::dn_escape("#a#")), "\\#a#");          // '#' only at the start
    EXPECT_EQ(str(ldap::dn_escape("a b")), "a b");            // an inner space as it is
    EXPECT_EQ(str(ldap::dn_escape(" ")), "\\ ");              // first and last at once: escaped once
    EXPECT_EQ(str(ldap::dn_escape("  ")), "\\ \\ ");
    EXPECT_EQ(str(ldap::dn_escape("")), "");
    EXPECT_EQ(str(ldap::dn_escape(sgcl::string(std::string("a\0b", 3)))), "a\\00b");
    EXPECT_EQ(str(ldap::dn_escape("Łódź é")), "Łódź é");      // UTF-8 as it is
    EXPECT_EQ(str(ldap::dn_escape("plain-name_1.x")), "plain-name_1.x");
}

// A bind with an empty DN and a password (net-msg 24): refused here with
// result 49, never sent (a server could take it as anonymous). Both empty
// stays the anonymous bind. The code before the fix sent it.
TEST(LdapClient, EmptyDnWithAPasswordIsRefusedLocally) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    int before = s.dir.binds.load();
    auto r = c.bind("", "pw");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), ldap::errc::invalid_credentials);
    ASSERT_TRUE(ldap::result_of(r.error()));
    EXPECT_EQ(ldap::result_of(r.error())->code, 49);
    EXPECT_EQ(s.dir.binds.load(), before);   // nothing reached the server
    ASSERT_TRUE(c.bind("", ""));
    EXPECT_EQ(s.dir.binds.load(), before + 1);
}

// The message id after INT32_MAX is 1, never 0 or negative, never one
// still waiting (RFC 4511 §4.1.1.1, net-msg 25)
TEST(LdapClient, MessageIdsWrap) {
    tracked_ptr st = make_tracked<ld::LdapClientState>();
    st->next_id = INT32_MAX - 1;
    EXPECT_EQ(ld::ldap_next_id(*st), INT32_MAX);
    EXPECT_EQ(ld::ldap_next_id(*st), 1);
    st->pending.insert({2, make_tracked<ld::LdapPending>()});
    st->pending.insert({3, make_tracked<ld::LdapPending>()});
    EXPECT_EQ(ld::ldap_next_id(*st), 4);   // 2 and 3 still waiting
    st->next_id = 0;
    EXPECT_EQ(ld::ldap_next_id(*st), 1);
    st->next_id = -7;
    EXPECT_EQ(ld::ldap_next_id(*st), 1);
    st->next_id = INT32_MAX;
    st->pending.insert({1, make_tracked<ld::LdapPending>()});
    EXPECT_EQ(ld::ldap_next_id(*st), 4);   // past 1, 2 and 3
}

// A server's result code outside 0..999 (net-msg 26) reads as 80 (other),
// never as one of the library's own codes (1000 malformed, 1001
// invalid_filter); the code before the fix gave invalid_filter for 1001
TEST(LdapClient, ServerCodesPast999AreOther) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    auto r = c.search("ou=code1001,dc=example,dc=com", "(objectClass=*)");
    ASSERT_FALSE(r);
    EXPECT_NE(r.error().code(), ldap::errc::invalid_filter);
    EXPECT_EQ(r.error().code(), ldap::errc::other);
    auto res = ldap::result_of(r.error());
    ASSERT_TRUE(res);
    EXPECT_EQ(res->code, 80);
    EXPECT_EQ(str(res->message), "a code past RFC 4511's");
    EXPECT_TRUE(c.search("ou=people,dc=example,dc=com", "(uid=bob)"));   // the session goes on
}

// A search's growth bounded (net-msg 27): max_entries caps the entries and
// references kept over every page (the result truncated, the paged search
// ended on the server with a page size of 0); a search without pages asks
// the server's size limit; pages that bring nothing end the search, at once
// when the cookie repeats, after 100 in a row otherwise. A cookie repeated
// with entries alone does not stop it (389 Directory Server's way), but the
// same cookie with the same page again does (DESIGN 547), max_entries or not
TEST(LdapClient, SearchGrowthIsBounded) {
    Server s;
    auto c = ldap::client::connect(s.url(), plain()).value();
    // a server that gives the same entry a page and the same cookie for ever:
    // the second page, the same as the first, ends it (before DESIGN 547 only
    // max_entries did, and without it the search never ended)
    ldap::search_request loop;
    loop.base = "ou=loop,dc=example,dc=com";
    loop.page_size = 1;
    auto l = c.search(loop);
    ASSERT_TRUE(l) << str(l.error().message());
    EXPECT_EQ(l->entries.size(), 2u);
    EXPECT_TRUE(l->truncated);
    EXPECT_EQ(s.dir.last_page.load(), 0);   // the paged search ended on the server
    // no entries and the same cookie: no progress, the second page ends it
    ldap::search_request stall;
    stall.base = "ou=stall,dc=example,dc=com";
    stall.page_size = 5;
    int before = s.dir.searches.load();
    auto st = c.search(stall);
    ASSERT_TRUE(st) << str(st.error().message());
    EXPECT_TRUE(st->entries.empty());
    EXPECT_TRUE(st->truncated);
    EXPECT_EQ(s.dir.searches.load() - before, 3);   // two pages and the end of the paged search
    // no entries and a new cookie each page: 100 such pages in a row end it
    ldap::search_request fresh;
    fresh.base = "ou=fresh,dc=example,dc=com";
    fresh.page_size = 5;
    before = s.dir.searches.load();
    auto f = c.search(fresh);
    ASSERT_TRUE(f) << str(f.error().message());
    EXPECT_TRUE(f->truncated);
    EXPECT_EQ(s.dir.searches.load() - before, 101);
    // a real tree, paged: max_entries counts the reference too (2 entries and 1 reference on the first page)
    ldap::search_request paged;
    paged.base = "dc=example,dc=com";
    paged.page_size = 2;
    paged.max_entries = 3;
    auto p = c.search(paged);
    ASSERT_TRUE(p) << str(p.error().message());
    EXPECT_EQ(p->entries.size() + p->referrals.size(), 3u);
    EXPECT_TRUE(p->truncated);
    EXPECT_EQ(s.dir.last_page.load(), 0);
    // without pages: the server's size limit is max_entries (its result 4: truncated)
    ldap::search_request one;
    one.base = "ou=people,dc=example,dc=com";
    one.scope = ldap::scope::one;
    one.max_entries = 2;
    auto o = c.search(one);
    ASSERT_TRUE(o) << str(o.error().message());
    EXPECT_EQ(o->entries.size(), 2u);
    EXPECT_TRUE(o->truncated);
    one.size_limit = 1;   // a smaller size limit of the caller's stays
    auto smaller = c.search(one);
    ASSERT_TRUE(smaller);
    EXPECT_EQ(smaller->entries.size(), 1u);
    // max_entries at the count there is: all of them, not truncated
    one.size_limit = 0;
    one.max_entries = 5;
    auto exact = c.search(one);
    ASSERT_TRUE(exact);
    EXPECT_EQ(exact->entries.size(), 5u);
    EXPECT_FALSE(exact->truncated);
    // the paged search of the people, whose cookies change: unchanged, all five
    ldap::search_request people;
    people.base = "ou=people,dc=example,dc=com";
    people.scope = ldap::scope::one;
    people.page_size = 2;
    auto all = c.search(people);
    ASSERT_TRUE(all);
    EXPECT_EQ(uids(*all).size(), 5u);
    EXPECT_FALSE(all->truncated);
}

// bind and bind_plain take the password as a string_view and copy it into a
// crypto::secret_text on entry; async_bind and async_bind_plain take the
// secret_text (DESIGN 770). The client keeps its own copy: the program's
// string may change once the call is made; a password with a colon and
// non-ASCII bytes reaches the server as sent; an empty and a moved-from one
// are refused (a DN without a password is an unauthenticated bind, refused
// here before anything is sent)
TEST(LdapClient, SecretTextPasswordForms) {
    Server s;
    s.dir.add("uid=carol,ou=people,dc=example,dc=com", {{"objectClass", {"person"}}, {"uid", {"carol"}}, {"userPassword", {"p:\xC3\xA4$s"}}});
    auto c = ldap::client::connect(s.url(), plain()).value();
    std::string pw = "p:\xC3\xA4$s";
    ASSERT_TRUE(c.bind("uid=carol,ou=people,dc=example,dc=com", std::string_view(pw)));
    EXPECT_EQ(str(c.who_am_i().value()), "dn:uid=carol,ou=people,dc=example,dc=com");
    // the async form holds its own copy: the string changed under it binds as it was
    auto t = c.async_bind("uid=carol,ou=people,dc=example,dc=com", crypto::secret_text(std::string_view(pw)));
    std::fill(pw.begin(), pw.end(), 'x');
    ASSERT_TRUE(t.wait());
    pw = "p:\xC3\xA4$s";
    crypto::secret_text once{std::string_view(pw)};
    ASSERT_TRUE(c.async_bind("uid=carol,ou=people,dc=example,dc=com", std::move(once)).wait());
    EXPECT_TRUE(once.empty());   // moved-from: an empty secret, so an unauthenticated bind, refused locally
    int before = s.dir.binds.load();
    auto moved = c.async_bind("uid=carol,ou=people,dc=example,dc=com", std::move(once)).wait();
    ASSERT_FALSE(moved);
    EXPECT_EQ(moved.error().code(), ldap::errc::invalid_credentials);
    EXPECT_EQ(s.dir.binds.load(), before);
    EXPECT_EQ(c.bind("uid=carol,ou=people,dc=example,dc=com", "p:\xC3\xA4$").error().code(), ldap::errc::invalid_credentials);
    EXPECT_EQ(c.bind("uid=carol,ou=people,dc=example,dc=com", "").error().code(), ldap::errc::invalid_credentials);
    // PLAIN: the user, its password with the same bytes, the authorization identity
    ASSERT_TRUE(c.bind_plain("carol", std::string_view(pw)));
    EXPECT_EQ(str(c.who_am_i().value()), "u:carol");
    EXPECT_EQ(c.bind_plain("carol", "p:\xC3\xA4$").error().code(), ldap::errc::invalid_credentials);
    EXPECT_EQ(c.bind_plain("carol", "").error().code(), ldap::errc::invalid_credentials);
    ASSERT_TRUE(c.async_bind_plain("carol", crypto::secret_text(std::string_view(pw))).wait());
    // the URL's user:password@ form, percent-encoded
    auto u = ldap::client::connect(sgcl::string("ldap://uid=carol,ou=people,dc=example,dc=com:p%3A%C3%A4%24s@127.0.0.1:" + std::to_string(s.port())), plain());
    ASSERT_TRUE(u) << str(u.error().message());
    EXPECT_EQ(str(u->who_am_i().value()), "dn:uid=carol,ou=people,dc=example,dc=com");
    static_assert(std::is_same_v<decltype(&ldap::client::async_bind), async::task<expected<void, io::error>> (ldap::client::*)(sgcl::string, crypto::secret_text) const>);   // an empty client: the logic_error at the call (DESIGN 1017)
    static_assert(std::is_same_v<decltype(&ldap::client::async_bind_plain), async::task<expected<void, io::error>> (ldap::client::*)(sgcl::string, crypto::secret_text, sgcl::string) const>);
    static_assert(std::is_same_v<decltype(&ldap::client::bind), expected<void, io::error> (ldap::client::*)(const sgcl::string&, std::string_view) const>);
    static_assert(std::is_same_v<decltype(&ldap::client::bind_plain), expected<void, io::error> (ldap::client::*)(const sgcl::string&, std::string_view, const sgcl::string&) const>);
}
