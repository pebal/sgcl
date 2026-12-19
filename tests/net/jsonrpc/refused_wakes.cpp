//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A peer's close() where the workers cannot start (DESIGN 1130): the close
// ends the peer through one walk of wakes (rpc_end: every call waiting for
// its answer, every method running, the end), which stopped at the first
// wake that threw (rule 5 of async: the workers stopped and their start
// refused) and left the calls after it waiting for good. Now the walk
// finishes and the first error is thrown after it, the close done all the
// same
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/refused_start.h>
#include <sgcl/net/jsonrpc.h>

#include <array>
#include <atomic>
#include <string>
#include <system_error>

namespace {
    namespace rpc = sgcl::net::jsonrpc;

    async::task<bool> call_fails(rpc::peer p, std::atomic<int>* waiting) {
        ++*waiting;
        auto r = co_await p.async_call(sgcl::string("never_answered"), rpc::json(), rpc::call_options{.timeout = duration::zero()});   // no timeout: only the close ends it
        co_return !r;
    }
}

TEST(JsonRpcRefusedWakes, ACloseWhereTheWorkersCannotStartEndsEveryCall) {
    auto [near, far] = net::connection::in_memory();   // nobody reads far: the calls wait for answers
    auto p = rpc::peer::connect(near);
    std::atomic<int> waiting = {0};
    auto c1 = async::spawn(call_fails(p, &waiting));
    auto c2 = async::spawn(call_fails(p, &waiting));
    ASSERT_TRUE(test_wait::eventually([&] { return waiting.load() == 2; }));
    // both requests on the wire: each call is in the peer's table, waiting for its answer
    std::string sent;
    far.set_read_deadline(sgcl::clock::now() + 20 * second);   // a net; the requests come in milliseconds
    for (size_t at = 0, seen = 0; seen < 2;) {
        std::array<byte, 512> buf;
        auto n = far.read(span<byte>(buf));
        ASSERT_TRUE(n) << n.error().message();
        sent.append(reinterpret_cast<const char*>(buf.data()), *n);
        for (; (at = sent.find("never_answered", at)) != std::string::npos; at += 14) {
            ++seen;
        }
        at = sent.size() >= 14 ? sent.size() - 13 : 0;
    }
    int threw = 0;
    {
        sgcl_test::RefusedStart refused;   // the workers stopped after the calls' steps: both wait for their answers
        try {
            (void)p.close();
        } catch (const std::system_error&) {
            ++threw;   // rule 5 of async: the close done all the same, its first refused wake thrown after it
        }
        EXPECT_GE(sgcl_test::refused_starts.load(), 1) << "the close woke nobody: the case was not reached";
    }
    EXPECT_EQ(threw, 1);
    (void)async::scheduler::workers();
    EXPECT_TRUE(test_wait::eventually([&] { return c1.done() && c2.done(); })) << "a call the close's walk skipped was never woken";
    if (c1.done() && c2.done()) {
        EXPECT_TRUE(c1.wait());
        EXPECT_TRUE(c2.wait());
    }
    (void)far.close();
    async::scheduler::stop();
}
