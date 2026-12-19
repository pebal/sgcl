//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The server makes no store of its own: a SELECT of a mailbox no session has
// open and a serve make their hub and their settings with the server's
// backend, never a default imap::backend (a memory_backend of its own) first
// that the next line replaces (review of net-slog-families, 2026-10-28,
// D1). Counted in managed objects on the test's thread (memory_meter: Debug
// builds; elsewhere skipped); the expected count is assembled from pieces
// counted in the same run, so that a store made on the way shows as one
// object too many. Fails on 43cc8695d: a SELECT of a new hub and a serve
// each made one more object (the default backend's store).
#include <tests/net/imap/helpers.h>
#include <tests/common/memory_meter.h>
#include <src/net/imap/detail/session.h>
#include <src/net/imap/detail/server_state_state.h>


using namespace sgcl;
namespace imap = sgcl::net::imap;

namespace {
    namespace d = sgcl::net::imap::detail;

    // The managed objects f makes on this thread
    template<class F>
    SGCL_NOINLINE size_t managed_objects_of(F&& f) {
        memory_meter m;
        f();
        m.stop();
        return m.managed().allocations;
    }

    tracked_ptr<d::Session> session_of(const tracked_ptr<d::ServerImpl>& impl, const tracked_ptr<d::ServerSettings>& cfg, const net::connection& c) {
        tracked_ptr<d::Session> s = make_tracked<d::Session>(impl, cfg, c, false);
        s->state = d::Session::State::authenticated;
        s->user = "alice";
        return s;
    }
}

// A SELECT of a mailbox no session has open (Session::hub_of, as cmd_select
// calls it) against the same SELECT while another session holds the hub:
// the first makes, beyond the second, what the store's revision and open
// make, the record of the open in progress and the hub (one managed object
// each) and their entries in the server's two maps (openings, hubs), and
// nothing else
TEST(ImapStoreState, ASelectOfANewHubMakesNoStoreOfItsOwn) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    imap::memory_backend mail;
    mail.add_user("alice", "secret");
    for (const char* name : {"Kept", "A", "B", "C"}) {
        ASSERT_TRUE(mail.create("alice", name, ""));
    }
    tracked_ptr<d::ServerSettings> cfg = make_tracked<d::ServerSettings>(imap::backend(mail));
    tracked_ptr impl = make_tracked<d::ServerImpl>();
    auto [client, server] = net::connection::in_memory();
    tracked_ptr<d::Session> first = session_of(impl, cfg, server);
    tracked_ptr<d::Session> second = session_of(impl, cfg, server);
    // the server's maps hold an entry the whole time (no first growth counted)
    auto kept = first->hub_of(string("Kept"));
    ASSERT_TRUE(kept);
    // an entry of each map, made and dropped as hub_of does it
    const string key = d::ServerImpl::key(string("alice"), string("Elsewhere"));
    tracked_ptr<d::Opening> opening = make_tracked<d::Opening>();
    const size_t entries = managed_objects_of([&] {
        impl->openings[key] = opening;
        impl->openings.erase(key);
        impl->hubs[key] = *kept;
        impl->hubs.erase(key);
    });
    const string user("alice");
    for (const char* name : {"A", "B", "C"}) {
        const string n(name);
        const size_t read = managed_objects_of([&] {
            (void)cfg->backend.revision(user, n);
            (void)cfg->backend.open(user, n);
        });
        tracked_ptr<d::Hub> hub;
        const size_t made = managed_objects_of([&] {
            auto h = first->hub_of(n);
            ASSERT_TRUE(h);
            hub = *h;
        });
        const size_t reused = managed_objects_of([&] {
            auto h = second->hub_of(n);
            ASSERT_TRUE(h);
            EXPECT_EQ(*h, hub);
        });
        const size_t opening_and_hub = 2;
        EXPECT_EQ(made - reused, read + opening_and_hub + entries) << name;
        second->release_hub(hub);
        first->release_hub(hub);
    }
    first->release_hub(*kept);
    (void)client.close();
    (void)server.close();
}

// A serve (async_serve, its task dropped before it starts) makes the
// server's settings and the task's frame, and nothing else: no field of the
// settings that allocates is set (id empty), the address is a string made
// before; the frame counted as async_shutdown's, the server's other task
TEST(ImapStoreState, AServeMakesNoStoreOfItsOwn) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug builds only";
    }
    imap::memory_backend mail;
    net::imap::server srv;
    srv.backend = mail;
    srv.id = {};
    const string address("127.0.0.1:0");
    for (int round = 0; round < 3; ++round) {
        const size_t frame = managed_objects_of([&] { (void)srv.async_shutdown(); });
        const size_t serve = managed_objects_of([&] { (void)srv.async_serve(address); });
        EXPECT_EQ(serve, 1 + frame);   // the settings, the frame
    }
}
