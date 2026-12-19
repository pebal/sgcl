//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ldap::client's read buffer (LdapClientState::buf; DESIGN 1413): one
// message at most, LdapMessageCap (64 MiB) its bound, tested at the bound;
// and what a client leaves in plain memory for the collector's sweep when
// it ends, or is let go of, inside a large message (tests/net/dropped_plain.h).
// At f20a17078 the buffer was a std::string that no end of the client gave
// back: a session whose server went away inside a message, or that the
// program let go of after a timeout inside one, left the bytes read to the
// sweep of the client's state, uncounted (probe 1385's row). Now the buffer
// is counted and given back at every end of the client; a client let go of
// unclosed leaves its bytes to the sweep, counted.
#include <tests/net/ldap/peer.h>
#include <tests/net/dropped_plain.h>
#include <src/net/ldap/client_state.h>

#include <string>

using namespace ldap_test;

namespace {
    // ld::LdapMessageCap, spelled out: the test also builds on the code
    // before the name (the old-code check)
    constexpr size_t Cap = size_t(64) << 20;

    // An LDAPMessage holding an ExtendedResponse whose responseValue makes
    // it exactly `size` bytes long
    std::string extended_of(int32_t id, size_t size) {
        size_t value = size - 32;
        for (;;) {
            std::string m = message(id, extended_op(std::string(value, 'v')));
            if (m.size() == size) {
                return m;
            }
            value += size - m.size();   // the lengths' forms settle within two steps
        }
    }
}

// A message of LdapMessageCap bytes, its header included, is taken whole;
// one of a byte more is refused as soon as its header has come, the session
// ended (the bound of client.cpp's reader, named LdapMessageCap by package
// 1413 without a change of its value)
TEST(LdapBuffer, AMessageOf64MiBIsTakenAndOneByteMoreRefused) {
    {
        Peer p;
        auto asking = async::spawn(p.client.async_who_am_i());
        Request r = p.read();
        ASSERT_EQ(r.tag, ld::op::extended_request);
        const std::string m = extended_of(r.id, Cap);
        ASSERT_EQ(m.size(), size_t(64) << 20);
        ASSERT_TRUE(p.write(m));
        auto got = asking.wait();
        ASSERT_TRUE(got.has_value()) << got.error().message();
        EXPECT_GT(got->size(), (size_t(64) << 20) - 64) << "the whole value read";
    }
    {
        Peer p;
        auto asking = async::spawn(p.client.async_who_am_i());
        Request r = p.read();
        ASSERT_EQ(r.tag, ld::op::extended_request);
        const std::string m = extended_of(r.id, Cap + 1);
        (void)p.write(m.substr(0, 65536));   // its header and a start: the client refuses on the header
        auto got = asking.wait();
        ASSERT_FALSE(got.has_value());
        EXPECT_EQ(got.error().code(), ldap::errc::malformed);
        EXPECT_NE(std::string(got.error().message().as_string_view()).find("a message that is no BER element"), std::string::npos) << got.error().message();
    }
}

namespace {
    // One client whose server goes away inside a message of 1 MiB: with
    // input, 256 KiB of it sent first (the control: its first 16 bytes),
    // then the server's end of the connection. The reader appends what came
    // before it reads the end (one stream), then ends the client, which
    // gives the buffer back; the call's error comes after that end
    void ended_inside(bool input) {
        Peer p;
        auto asking = async::spawn(p.client.async_who_am_i());
        Request r = p.read();
        ASSERT_EQ(r.tag, ld::op::extended_request);
        ASSERT_TRUE(p.write(extended_of(r.id, size_t(1) << 20).substr(0, input ? size_t(256) << 10 : 16)));
        (void)p.served.close();
        auto got = asking.wait();
        ASSERT_FALSE(got.has_value());
    }

    // One client let go of unclosed after its operation timed out inside a
    // message of 1 MiB (with input, 256 KiB of it sent; the control: 16
    // bytes): the session goes on (the operation abandoned), the bytes of
    // the message begun are the buffer's until the client's sweep, counted
    void let_go_inside(bool input) {
        Peer p(std::chrono::seconds(1));   // the operation's wait (and the connect's bound: a second of loopback round trips)
        auto asking = async::spawn(p.client.async_who_am_i());
        Request r = p.read();
        ASSERT_EQ(r.tag, ld::op::extended_request);
        ASSERT_TRUE(p.write(extended_of(r.id, size_t(1) << 20).substr(0, input ? size_t(256) << 10 : 16)));
        auto got = asking.wait();
        ASSERT_FALSE(got.has_value());
        EXPECT_TRUE(got.error().is_timeout()) << got.error().message();
        p.client = ldap::client();   // let go of unclosed: the Peer's end closes nothing of it
    }
}

// The bounds: 4 096 B a client beyond the control (the heap's noise over a
// loop of a few dozen clients). A client whose server ended inside a
// message gives everything back (the heap's whole figure); one let go of
// unclosed leaves its buffer to the sweep, counted (the uncounted figure).
// At f20a17078 both fail: the buffer of each client, about 256 KiB and its
// growth's room, left to the sweep uncounted
TEST(LdapDroppedPlain, AClientEndedInsideAMessageLeavesNoPlainMemory) {
    auto d = sgcl_test::dropped_plain("ldap ended inside", 16, ended_inside);
    EXPECT_LT(d.heap_per_connection(), 4096.0) << "control " << d.control_heap << " B, input " << d.input_heap << " B over " << d.n << " clients";
    EXPECT_LT(d.per_connection(), 4096.0) << "uncounted: control " << d.control << " B, input " << d.input << " B";
}

// A client let go of unclosed: its buffer waits for the sweep, counted, so
// the bound is on the uncounted figure, which also takes what the sweeping
// threads freed and had not brought to the count yet (tests/net/dropped_plain.h:
// at most 64 KiB a thread, so two threads' words over 8 clients come to 16
// KiB a client, which a run over 8 showed): 32 768 B a client over 12,
// ssh's bound of the same form (tests/net/ssh/dropped_plain.cpp), against
// the 256 KiB a client sent
TEST(LdapDroppedPlain, AClientLetGoOfInsideAMessageLeavesItCounted) {
    auto d = sgcl_test::dropped_plain("ldap let go inside", 12, let_go_inside, 2);
    EXPECT_LT(d.per_connection(), 32768.0) << "uncounted: control " << d.control << " B, input " << d.input << " B over " << d.n << " clients";
}
