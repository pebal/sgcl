//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server makes no store of its own: a serve makes its settings with the
// server's backend, never a default imap::backend (a memory_backend of its
// own) first that the next line replaces (review of net-slog-families,
// 2026-10-28, D1). Counted in managed objects on the test's thread
// (memory_meter: Debug builds; elsewhere skipped). Fails on 43cc8695d: a
// serve made one more object (the default backend's store).
#include <tests/net/pop3/helpers.h>
#include <tests/common/memory_meter.h>


using namespace sgcl;

namespace {
    // The managed objects f makes on this thread
    template<class F>
    SGCL_NOINLINE size_t managed_objects_of(F&& f) {
        memory_meter m;
        f();
        m.stop();
        return m.managed().allocations;
    }
}

// A serve (async_serve, its task dropped before it starts) makes the
// server's settings and the task's frame, and nothing else: no field of the
// settings that allocates is set (the hostname given, shared), the address
// is a string made before; the frame counted as async_shutdown's, the
// server's other task
TEST(Pop3StoreState, AServeMakesNoStoreOfItsOwn) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    net::imap::memory_backend mail;
    net::pop3::server srv;
    srv.backend = mail;
    srv.hostname = string("test.example");
    const string address("127.0.0.1:0");
    for (int round = 0; round < 3; ++round) {
        const size_t frame = managed_objects_of([&] { (void)srv.async_shutdown(); });
        const size_t serve = managed_objects_of([&] { (void)srv.async_serve(address); });
        EXPECT_EQ(serve, 1 + frame);   // the settings, the frame
    }
}
