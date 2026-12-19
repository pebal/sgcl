//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// ssh::agent: what a call's frame holds of the agent's answer while the
// agent is still sending it (DESIGN 1433; the loop of tests/net/
// client_frames.h). The call reads the answer into a counted local
// (AgentMaxMessage, 256 KiB, at most), across the read; on 6578f7a08 it was
// a std::vector the collector's count does not see. The
// agent is the test's own, by hand, on a unix socket: list()'s request
// read, then an answer that declares 200 000 bytes and brings 120 000 of
// them (the control: one that declares 16 and brings none), never ended;
// the call and the agent let go of by the program. Since DESIGN 1485 the
// local grows with what arrived (IngressReserve: 64 KiB, then twice the
// bytes here, up to the length): an answer that declares AgentMaxMessage and
// sends nothing holds 64 KiB, where on 5725e452a it held the 256 KiB the
// length declared.
#include <tests/net/ssh/helpers.h>
#include <tests/net/client_frames.h>
#include <tests/net/held_plain.h>
#include <sgcl/net/socket.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl_ssh_test;

namespace {
    constexpr size_t Declared = 200000;   // the answer's length, as the agent declares it
    constexpr size_t Sent = 120000;       // its bytes sent

    std::string be32(uint32_t v) {
        return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    constexpr size_t MaxMessage = 256 * 1024;   // AgentMaxMessage (src/net/ssh/agent_state.h)

    std::string ssh_string(const std::string& v) {
        return be32(uint32_t(v.size())) + v;
    }

    // An identities answer (draft-miller-ssh-agent §4.4: byte 12, uint32
    // the count, then each key's string blob and string comment) of `count`
    // copies of the tests' ed25519 key, `size` bytes in all: the comments
    // of 'c' share what the blobs leave, the last one taking the rest
    std::string identities(size_t count, size_t size) {
        const auto blob = net::ssh::public_key(sgcl::string(read_data("ed25519.pub"))).bytes();
        const std::string b(reinterpret_cast<const char*>(blob.data()), blob.size());
        const size_t fixed = 1 + 4 + count * (4 + b.size() + 4);
        // the comments' bytes spread evenly, the first ones a byte longer
        // (the agent's reader keeps 256 bytes of a comment: each stays under)
        const size_t each = (size - fixed) / count;
        const size_t longer = (size - fixed) % count;
        std::string out = std::string(1, char(12)) + be32(uint32_t(count));
        for (size_t i = 0; i < count; ++i) {
            out += ssh_string(b) + ssh_string(std::string(each + (i < longer ? 1 : 0), 'c'));
        }
        return out;
    }

    // The agent's answer to one list() whose length the agent declares and
    // whose bytes it sends in three pieces, read by list() and returned
    expected<vector<net::ssh::public_key>, io::error> listed(const std::string& path, uint32_t declared, const std::string& answer) {
        auto l = net::unix_domain::listen(path);
        if (!l) {
            return unexpected(l.error());
        }
        auto connecting = async::spawn(net::ssh::agent::async_connect(string(path)));
        sgcl_test::ServerEnd s(l->accept().value());
        auto a = connecting.wait();
        if (!a) {
            return unexpected(a.error());
        }
        auto listing = async::spawn(a->async_list());
        bool ok = s.fill(4);
        const size_t n = ok ? size_t(uint8_t(s.in[0])) << 24 | size_t(uint8_t(s.in[1])) << 16 | size_t(uint8_t(s.in[2])) << 8 | uint8_t(s.in[3]) : 0;
        ok = ok && s.fill(4 + n) && s.send(be32(declared));
        const size_t third = answer.size() / 3;
        ok = ok && s.send(std::string_view(answer).substr(0, third)) && s.send(std::string_view(answer).substr(third, third)) && s.send(std::string_view(answer).substr(2 * third));
        EXPECT_TRUE(ok);
        auto r = listing.wait();
        (void)s.c.close();
        (void)a->close();
        (void)l->close();
        std::filesystem::remove(path);
        return r;
    }

    void one(const net::listener& l, const std::string& path, sgcl_test::HeldEnds& held, bool input) {
        auto connecting = async::spawn(net::ssh::agent::async_connect(string(path)));
        sgcl_test::ServerEnd s(l.accept().value());
        auto a = connecting.wait();
        ASSERT_TRUE(a.has_value()) << a.error().message();
        held.let_go(a->async_list());   // let go of: it runs to its end, at the end of the connection, which the loop waits for
        ASSERT_TRUE(s.fill(4));
        const size_t n = size_t(uint8_t(s.in[0])) << 24 | size_t(uint8_t(s.in[1])) << 16 | size_t(uint8_t(s.in[2])) << 8 | uint8_t(s.in[3]);
        ASSERT_TRUE(s.fill(4 + n));   // the request
        ASSERT_TRUE(s.send(be32(uint32_t(input ? Declared : 16))));
        if (input) {
            static const std::string answer(Sent, 'a');   // the test's own: a managed copy would bring cycles
            ASSERT_TRUE(s.send(answer));
        }
        held.keep(s);
    }
}

// The bounds, a client: the count's rise at least half the declared 200 000
// bytes (the local grown to 131 072 B once 65 536 of the 120 000 sent are
// here, and waiting in that step for the rest; the count lags the truth by up
// to 64 KB a thread, tests/common/plain_bytes.h) and under 262 144 B
// (AgentMaxMessage at most); everything given back once the agent's
// end closes. At k 8 and 32. The wait asks for the bound it checks: it asked
// for three quarters of the declared bytes, which the local of 131 072 B
// never reaches, and ended at its net of 30 s at both k (DESIGN 1669). On
// 6578f7a08 the answer was a std::vector: the rise is about 0
TEST(SshAgentFrames, ACallInsideTheAgentsAnswerHoldsItCounted) {
    const std::filesystem::path dir = temp_dir("agent_frames");
    const std::string path = (dir / "a").string();
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l.has_value());
    for (size_t k : {size_t(8), size_t(32)}) {
        auto f = sgcl_test::held_frames("ssh agent answer", k, Declared / 2, [&](bool input, sgcl_test::HeldEnds& held) { one(*l, path, held, input); });
        EXPECT_GE(f.per_client(k), double(Declared) / 2) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LT(f.per_client(k), 262144.0) << "k " << k;
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
    std::filesystem::remove_all(dir);
}

// The lying length against the truthful answer above: an agent declares
// AgentMaxMessage (262 144 B) and sends none of it (the control: one that
// declares 16 and sends none). The call's local is 64 KiB, the slack of what
// is here, not the declared size: 64 KiB a client within the count's slack
// either way (1 KiB, tests/net/held_plain.h; the count read whole,
// tests/net/client_frames.h); on 5725e452a it is 262 144 B a client. The
// bounds stood at 48 and 96 KiB while the count was read with each worker's
// lag of up to 64 KB: the address sanitizer's repeated pass read 49 150 B a
// client at k 8, six locals of eight (DESIGN 1669). At k 8 and 32
TEST(SshAgentFrames, ALyingLengthReservesOnlyWhatArrived) {
    const std::filesystem::path dir = temp_dir("agent_frames_lying");
    const std::string path = (dir / "a").string();
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l.has_value());
    auto lying = [&](bool input, sgcl_test::HeldEnds& held) {
        auto connecting = async::spawn(net::ssh::agent::async_connect(string(path)));
        sgcl_test::ServerEnd s(l->accept().value());
        auto a = connecting.wait();
        ASSERT_TRUE(a.has_value()) << a.error().message();
        held.let_go(a->async_list());
        ASSERT_TRUE(s.fill(4));
        const size_t n = size_t(uint8_t(s.in[0])) << 24 | size_t(uint8_t(s.in[1])) << 16 | size_t(uint8_t(s.in[2])) << 8 | uint8_t(s.in[3]);
        ASSERT_TRUE(s.fill(4 + n));
        ASSERT_TRUE(s.send(be32(uint32_t(input ? MaxMessage : 16))));
        held.keep(s);
    };
    for (size_t k : {size_t(8), size_t(32)}) {
        constexpr size_t Local = 64 * 1024;
        auto f = sgcl_test::held_frames("ssh agent lying length", k, Local - size_t(sgcl_test::count_slack), lying);
        EXPECT_GE(f.per_client(k), double(Local) - sgcl_test::count_slack) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_LE(f.per_client(k), double(Local) + sgcl_test::count_slack) << "k " << k << ": control " << f.control << " B, input " << f.input << " B";
        EXPECT_TRUE(f.given_back) << "k " << k;
    }
    (void)l->close();
    std::filesystem::remove_all(dir);
}

namespace {
    // A call of the helper's test below: a counted block of `n` bytes held
    // by its frame until its connection ends
    async::task<> hold_counted(net::connection c, size_t n) {
        sgcl::detail::CountedVector<std::byte> block(n);
        sgcl::vector<byte> one(1);
        (void)co_await c.async_read(one.as_slice());
        co_return;
    }
}

// The helper itself (tests/net/client_frames.h, DESIGN 1669): the count is
// read whole. Four calls each hold a counted block of 60 KiB in a frame on
// a worker of the scheduler, under the 64 KB a worker's word may lag: on the
// helper before, which read the count as it stood, a block alone on its
// worker was not in the figure, the wait ended at its net of 30 s and the
// figure fell short of 56 KiB a call
TEST(SshAgentFrames, TheHelperReadsTheCountWhole) {
    const std::filesystem::path dir = temp_dir("agent_frames_whole");
    const std::string path = (dir / "a").string();
    auto l = net::unix_domain::listen(path);
    ASSERT_TRUE(l.has_value());
    constexpr size_t Block = 60 * 1024;
    auto f = sgcl_test::held_frames("a counted block a call", 4, 56 * 1024, [&](bool input, sgcl_test::HeldEnds& held) {
        auto c = net::unix_domain::connect(path);
        ASSERT_TRUE(c.has_value()) << c.error().message();
        held.keep(l->accept().value());
        held.let_go(hold_counted(*c, input ? Block : 1));
    });
    EXPECT_GE(f.per_client(4), 56.0 * 1024) << "control " << f.control << " B, input " << f.input << " B";
    EXPECT_LE(f.per_client(4), double(Block) + sgcl_test::count_slack);
    EXPECT_TRUE(f.given_back);
    (void)l->close();
    std::filesystem::remove_all(dir);
}

// The answer read whole across the growth's steps (64 KiB, 128 KiB, 256 KiB):
// 1000 keys in an answer of exactly AgentMaxMessage bytes, sent in three
// pieces, all listed with their comments; one byte more is refused before a
// byte of it is read
TEST(SshAgentFrames, AnAnswerAtTheLimitIsReadAcrossTheGrowth) {
    const std::filesystem::path dir = temp_dir("agent_frames_limit");
    const std::string answer = identities(1000, MaxMessage);
    ASSERT_EQ(answer.size(), MaxMessage);
    auto keys = listed((dir / "a").string(), uint32_t(MaxMessage), answer);
    ASSERT_TRUE(keys.has_value()) << keys.error().message();
    ASSERT_EQ(keys->size(), 1000u);
    const auto expected_key = net::ssh::public_key(sgcl::string(read_data("ed25519.pub")));
    EXPECT_TRUE(keys->front() == expected_key);
    EXPECT_TRUE(keys->back() == expected_key);
    const size_t fixed = 1 + 4 + 1000 * (4 + expected_key.bytes().size() + 4);
    EXPECT_EQ(keys->front().comment().size(), (MaxMessage - fixed) / 1000 + ((MaxMessage - fixed) % 1000 != 0));
    EXPECT_EQ(keys->back().comment().size(), (MaxMessage - fixed) / 1000);
    size_t comments = 0;
    for (const auto& k : *keys) {
        comments += k.comment().size();
    }
    EXPECT_EQ(comments, MaxMessage - fixed);
    auto past = listed((dir / "b").string(), uint32_t(MaxMessage + 1), std::string(1, char(5)));
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), net::errc::ssh_protocol);
    EXPECT_NE(text(past.error().message()).find("an answer of a length out of range"), std::string::npos) << text(past.error().message());
    // a small answer, one key, inside the first step
    auto one_key = listed((dir / "c").string(), uint32_t(identities(1, 100).size()), identities(1, 100));
    ASSERT_TRUE(one_key.has_value()) << one_key.error().message();
    EXPECT_EQ(one_key->size(), 1u);
    std::filesystem::remove_all(dir);
}
