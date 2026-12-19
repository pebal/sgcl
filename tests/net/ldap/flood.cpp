//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// An operation answered by one message (bind, modify, add, delete, modify
// DN, compare: RFC 4511 §4.2-4.10) that a server sends an entry, a
// reference or an intermediate response under its id (DESIGN 1017, review
// R1): the session ends with errc::malformed at the first such message and
// nothing of it is kept. On 16af6c4e0 the reader kept every one of them
// until the operation's last message: a remove answered with 4 000 entries
// of 16 KB raised the client's peak RSS from 13 to 78 MB (the review's probe
// p2), the server deciding how much of the client's memory one operation
// takes.
#include <tests/net/ldap/peer.h>
#include <tests/common/memory_meter.h>

#include <cstdio>
#include <string>

using namespace ldap_test;

namespace {
    // `n` copies of the message `op` under `id`, then the final answer
    std::string flood(int32_t id, const std::string& op, size_t n, const std::string& last) {
        const std::string one = message(id, op);
        std::string out;
        out.reserve(one.size() * n + 64);
        for (size_t i = 0; i < n; ++i) {
            out += one;
        }
        return out + message(id, last);
    }

    // The operation started on the peer's client, its request read, the
    // flood written (the client may close before it is all written), the
    // operation's outcome
    template<class Start>
    io::error refused(Peer& p, Start start, uint32_t request, const std::string& op, size_t n, uint32_t response) {
        auto running = async::spawn(start(p.client));
        Request r = p.read();
        EXPECT_EQ(r.tag, request);
        (void)p.write(flood(r.id, op, n, final_op(response)));
        auto outcome = running.wait();
        EXPECT_FALSE(outcome);
        return outcome ? io::error() : outcome.error();
    }

    async::task<expected<void, io::error>> as_void(async::task<expected<bool, io::error>> t) {
        auto r = co_await std::move(t);
        if (!r) {
            co_return unexpected(r.error());
        }
        co_return expected<void, io::error>();
    }

    ldap::entry an_entry() {
        return ldap::entry{sgcl::string("cn=x,dc=example,dc=com"), {ldap::attribute{sgcl::string("cn"), {sgcl::string("x")}}}};
    }
}

// The reviewer's shape: a remove, a modify and a bind (its request in wiping
// storage) each answered with 1 000 entries of 16 KB before the last
// message: malformed at once, the session ended, a further call refused
TEST(LdapFlood, OneMessageOperationsEndTheSessionAtAnEntry) {
    const std::string entry = entry_op(16000);
    {
        Peer p;
        auto e = refused(p, [](const ldap::client& c) { return c.async_remove(sgcl::string("cn=x")); }, ld::op::del_request, entry, 1000,
                         ld::op::del_response);
        EXPECT_EQ(e.code(), ldap::errc::malformed);
        EXPECT_NE(str(e.message()).find("operation answered by one message"), std::string::npos) << str(e.message());
        auto after = p.client.who_am_i();
        ASSERT_FALSE(after);
        EXPECT_EQ(after.error().code(), ldap::errc::malformed);   // the session's end, kept
    }
    {
        Peer p;
        auto e = refused(p,
                         [](const ldap::client& c) {
                             return c.async_modify(sgcl::string("cn=x"), {ldap::modification{ldap::modify_op::replace, sgcl::string("cn"), {sgcl::string("y")}}});
                         },
                         ld::op::modify_request, entry, 1000, ld::op::modify_response);
        EXPECT_EQ(e.code(), ldap::errc::malformed);
    }
    {
        Peer p;
        auto e = refused(p, [](const ldap::client& c) { return c.async_bind(sgcl::string("cn=x"), crypto::secret_text("pw")); }, ld::op::bind_request,
                         entry, 1000, ld::op::bind_response);
        EXPECT_EQ(e.code(), ldap::errc::malformed);
    }
}

// Every kind of message that is not an operation's last, to every
// operation answered by one, one message of it: malformed
TEST(LdapFlood, EveryKindToEveryOneMessageOperation) {
    struct Case {
        const char* name;
        async::task<expected<void, io::error>> (*start)(const ldap::client&);
        uint32_t request, response;
    };
    const Case cases[] = {
        {"add", [](const ldap::client& c) { return c.async_add(an_entry()); }, ld::op::add_request, ld::op::add_response},
        {"rename", [](const ldap::client& c) { return c.async_rename(sgcl::string("cn=x"), sgcl::string("cn=y")); }, ld::op::moddn_request,
         ld::op::moddn_response},
        {"compare",
         [](const ldap::client& c) { return as_void(c.async_compare(sgcl::string("cn=x"), sgcl::string("cn"), sgcl::string("x"))); },
         ld::op::compare_request, ld::op::compare_response},
        {"bind_plain", [](const ldap::client& c) { return c.async_bind_plain(sgcl::string("u"), crypto::secret_text("pw")); }, ld::op::bind_request,
         ld::op::bind_response},
        {"remove", [](const ldap::client& c) { return c.async_remove(sgcl::string("cn=x")); }, ld::op::del_request, ld::op::del_response},
    };
    const std::string kinds[] = {entry_op(10), reference_op(), intermediate_op()};
    for (const Case& k : cases) {
        for (const std::string& op : kinds) {
            Peer p;
            auto e = refused(p, k.start, k.request, op, 1, k.response);
            EXPECT_EQ(e.code(), ldap::errc::malformed) << k.name << " " << int(uint8_t(op[0]));
        }
    }
}

// The control: the same operations answered by their last message alone
// succeed, and a search takes entries, references and intermediate
// responses under its id as before
TEST(LdapFlood, TheLastMessageAloneAndASearchsMessagesAreTaken) {
    Peer p;
    auto removing = async::spawn(p.client.async_remove(sgcl::string("cn=x")));
    Request r = p.read();
    ASSERT_EQ(r.tag, ld::op::del_request);
    ASSERT_TRUE(p.write(message(r.id, final_op(ld::op::del_response))));
    EXPECT_TRUE(removing.wait());
    ldap::search_request q;
    q.base = sgcl::string("dc=example,dc=com");
    auto searching = async::spawn(p.client.async_search(q));
    r = p.read();
    ASSERT_EQ(r.tag, ld::op::search_request);
    ASSERT_TRUE(p.write(message(r.id, entry_op(10)) + message(r.id, reference_op()) + message(r.id, intermediate_op()) +
                        message(r.id, final_op(ld::op::search_done))));
    auto found = searching.wait();
    ASSERT_TRUE(found) << str(found.error().message());
    EXPECT_EQ(found->entries.size(), 1u);
    EXPECT_EQ(found->referrals.size(), 1u);
}

// What a flooded remove leaves in the client: nothing that grows with the
// flood (managed memory of the whole process: the client's reader runs on
// the workers; the test's own writes are plain memory, not counted). The
// client reads a block of 16 KB, refuses the first entry and ends. Printed
// by this test (agent-debug, 2026-11-06, two runs): 57 to 59 KB at 64
// entries and at 256, nothing a unit; on 16af6c4e0, which kept every entry until the
// last message, 16 576 B a unit (1.1 MB at 64, 4.3 MB at 256). The bound of
// 1 KB a unit lies far below one entry and far above the fixed code
TEST(LdapFlood, MemoryDoesNotGrowWithTheFlood) {
    const memory_linearity::Result r = memory_linearity::measure(
        [](size_t n) { return n; },
        [](size_t n) {
            Peer p;
            auto e = refused(p, [](const ldap::client& c) { return c.async_remove(sgcl::string("cn=x")); }, ld::op::del_request, entry_op(16000), n,
                             ld::op::del_response);
            EXPECT_EQ(e.code(), ldap::errc::malformed);
            return n;
        },
        memory_linearity::Options{.n = 64, .peak_per_unit = 1024, .allocated_per_unit = 1024, .which = memory_linearity::memory::managed,
                                  .process_wide = true});
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    std::printf("LdapFlood memory: %s\n", r.describe().c_str());
    EXPECT_TRUE(r.ok) << r.describe();
}
