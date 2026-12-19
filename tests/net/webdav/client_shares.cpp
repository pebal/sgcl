//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav::server: a client's share of the dead properties' bytes
// (max_property_bytes_per_client, DESIGN 1248; RULES §5 "The group rules",
// DESIGN 1040). The client is the one the locks' share counts
// (max_locks_per_client): principal's answer where it gives one, else the
// authenticated user, else the remote address. A property counts for the
// client that set it, or that made it by a COPY, until another client sets
// it, it is removed or its resource goes; a MOVE keeps its client. Past the
// share a PROPPATCH or a COPY is 507, as past max_property_bytes. The bytes
// of a property are its name's ("{ns}name") and its element's, as the
// server's limit counts them.
#include <tests/common/memory_meter.h>
#include <tests/types.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/net/webdav/server_state.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <gtest/gtest.h>

#include <cstdio>
#include <string>

using namespace sgcl;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    // The handler over a tree in memory, request by request, as the server
    // calls it (prefix /dav); after each, nothing held
    struct Tree {
        wd::DavState state;
        wd::DavSettings cfg;
        sd::Tree* fs = nullptr;

        Tree() {
            state.fs = sd::Tree(io::memory_fs());
            fs = &state.fs;
            cfg.prefix = "/dav";
        }

        wd::DavOutcome operator()(wd::DavRequest q) {
            if (q.host.empty()) {
                q.host = "127.0.0.1";
            }
            auto o = wd::dav_handle(state, cfg, q);
            EXPECT_TRUE(state.busy.empty());
            EXPECT_EQ(state.dead_held, 0u);
            if (o.stream >= 0) {
                wd::dav_close_stream(state, o);
            }
            return o;
        }

        // What a client holds of the dead properties
        size_t held(const std::string& client) const {
            auto it = state.dead_clients.find(client);
            return it != state.dead_clients.end() ? it->second.bytes : 0;
        }
    };

    std::string set_body(const std::string& name, const std::string& value) {
        return R"(<?xml version="1.0"?><D:propertyupdate xmlns:D="DAV:" xmlns:x="urn:example"><D:set><D:prop><x:)" + name + ">" + value + "</x:" + name +
               R"(></D:prop></D:set></D:propertyupdate>)";
    }

    std::string remove_body(const std::string& name) {
        return R"(<?xml version="1.0"?><D:propertyupdate xmlns:D="DAV:" xmlns:x="urn:example"><D:remove><D:prop><x:)" + name +
               R"(/></D:prop></D:remove></D:propertyupdate>)";
    }

    // The bytes a property counts, from the server's form of it: its name
    // "{urn:example}<name>" and its element <x:<name> xmlns:x="urn:example">
    // <value></x:<name>> (the value escaped; the tests' values need none)
    size_t bytes_of(const std::string& name, const std::string& value) {
        return std::string("{urn:example}" + name).size() + std::string("<x:" + name + " xmlns:x=\"urn:example\">" + value + "</x:" + name + ">").size();
    }

    // A PROPPATCH's outcome: 200 when set, 507 past a limit or a share
    int patch(Tree& t, const std::string& path, const std::string& body, const std::string& client) {
        auto o = t({.method = "PROPPATCH", .path = path, .body = body, .client = client});
        if (o.status != 207) {
            return o.status;
        }
        return o.body.find("200 OK") != std::string::npos ? 200 : o.body.find("507") != std::string::npos ? 507 : -1;
    }

    http::server served(const dav::server& d) {
        http::server s;
        s.route("/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
        return s;
    }

    // A PROPPATCH through the server, its client given by the request's
    // fields (X-Forwarded-For for the address through real_ip, a basic
    // Authorization, X-User for a principal)
    int patch_served(const http::server& s, const char* path, const std::string& body, const char* forwarded, const char* user = "", const char* principal = "") {
        http::request q = http::test_request("PROPPATCH", path, body);
        if (*forwarded) {
            q.set_header("X-Forwarded-For", forwarded);
        }
        if (*user) {
            q.set_basic_auth(user, "pw");
        }
        if (*principal) {
            q.set_header("X-User", principal);
        }
        http::response_recorder rec;
        rec.serve(s, q);
        if (rec.status() != 207) {
            return rec.status();
        }
        const std::string text(rec.body().as_string_view());
        return text.find("200 OK") != std::string::npos ? 200 : text.find("507") != std::string::npos ? 507 : -1;
    }
}

// The default: a tenth of max_property_bytes
TEST(WebDavClientShares, TheDefault) {
    dav::server_options o;
    EXPECT_EQ(o.max_property_bytes_per_client, (size_t(16) << 20) / 10);
    EXPECT_EQ(o.max_property_bytes, size_t(16) << 20);
    wd::DavSettings cfg;
    EXPECT_EQ(cfg.max_property_bytes_per_client, o.max_property_bytes_per_client);
}

// One client fills its share: its next PROPPATCH is 507, nothing set, as past
// max_property_bytes, and another client's is set. The boundary: the share
// set to two properties' bytes, the second taken, one byte more refused
TEST(WebDavClientShares, OneClientAtItsShareAnotherServed) {
    Tree t;
    const std::string v1(1000, 'a'), v2(2000, 'b');
    t.cfg.max_property_bytes_per_client = bytes_of("p1", v1) + bytes_of("p2", v2);
    sftp_test::put(*t.fs, "a.txt", "a");
    sftp_test::put(*t.fs, "b.txt", "b");
    EXPECT_EQ(patch(t, "/dav/a.txt", set_body("p1", v1), "mallory"), 200);
    EXPECT_EQ(patch(t, "/dav/a.txt", set_body("p2", v2), "mallory"), 200);   // the share's last byte
    EXPECT_EQ(t.held("mallory"), t.cfg.max_property_bytes_per_client);
    EXPECT_EQ(patch(t, "/dav/b.txt", set_body("p3", "x"), "mallory"), 507);   // past it (before: 200)
    EXPECT_EQ(t.state.dead.count("b.txt"), 0u);                               // nothing set
    EXPECT_EQ(patch(t, "/dav/b.txt", set_body("p3", "x"), "alice"), 200);     // another client set
    EXPECT_EQ(t.held("alice"), bytes_of("p3", "x"));
    // a value of its own made shorter: within the share again
    EXPECT_EQ(patch(t, "/dav/a.txt", set_body("p2", "short"), "mallory"), 200);
    EXPECT_EQ(patch(t, "/dav/b.txt", set_body("p4", "x"), "mallory"), 200);
}

// What a client's properties free returns to its share: a property removed,
// one another client sets (its bytes move to that client), a resource
// deleted
TEST(WebDavClientShares, WhatAClientFreesCountsAgain) {
    Tree t;
    const std::string v(1000, 'a');
    t.cfg.max_property_bytes_per_client = bytes_of("p1", v);
    for (const char* n : {"a.txt", "b.txt", "c.txt"}) {
        sftp_test::put(*t.fs, n, "x");
    }
    ASSERT_EQ(patch(t, "/dav/a.txt", set_body("p1", v), "mallory"), 200);
    EXPECT_EQ(patch(t, "/dav/b.txt", set_body("p1", v), "mallory"), 507);
    ASSERT_EQ(patch(t, "/dav/a.txt", remove_body("p1"), "mallory"), 200);   // removed: back
    EXPECT_EQ(t.held("mallory"), 0u);
    EXPECT_EQ(t.state.dead_clients.count("mallory"), 0u);                   // its row gone at zero
    ASSERT_EQ(patch(t, "/dav/b.txt", set_body("p1", v), "mallory"), 200);
    // another client sets the same property: the bytes are that client's now
    ASSERT_EQ(patch(t, "/dav/b.txt", set_body("p1", "theirs"), "alice"), 200);
    EXPECT_EQ(t.held("mallory"), 0u);
    EXPECT_EQ(t.held("alice"), bytes_of("p1", "theirs"));
    ASSERT_EQ(patch(t, "/dav/c.txt", set_body("p1", v), "mallory"), 200);
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/c.txt", .client = "mallory"}).status, 204);   // the resource gone: back
    EXPECT_EQ(t.held("mallory"), 0u);
    EXPECT_EQ(patch(t, "/dav/a.txt", set_body("p1", v), "mallory"), 200);
}

// A COPY's properties are the COPY's client's: within its share, else 507
// and nothing copied; a MOVE keeps the properties' clients
TEST(WebDavClientShares, ACopyCountsForItsClientAMoveKeepsTheClients) {
    Tree t;
    const std::string v(1000, 'a');
    t.cfg.max_property_bytes_per_client = bytes_of("p1", v) + 10;
    sftp_test::put(*t.fs, "a.txt", "a");
    ASSERT_EQ(patch(t, "/dav/a.txt", set_body("p1", v), "alice"), 200);
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/a.txt", .destination = "/dav/b.txt", .client = "bob"}).status, 201);
    EXPECT_EQ(t.held("alice"), bytes_of("p1", v));   // alice's own, not doubled
    EXPECT_EQ(t.held("bob"), bytes_of("p1", v));     // the copy bob's
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/a.txt", .destination = "/dav/c.txt", .client = "bob"}).status, 507);
    sd::Attrs a;
    EXPECT_NE(t.fs->lstat("c.txt", a), 0);
    EXPECT_EQ(t({.method = "MOVE", .path = "/dav/b.txt", .destination = "/dav/d.txt", .client = "carol"}).status, 201);
    EXPECT_EQ(t.held("bob"), bytes_of("p1", v));   // still bob's
    EXPECT_EQ(t.held("carol"), 0u);
    EXPECT_EQ(t.state.dead.count("d.txt"), 1u);
}

// Zero is no share; a share at or past max_property_bytes is the bound alone
TEST(WebDavClientShares, ZeroIsNoShare) {
    for (size_t share : {size_t(0), size_t(64) << 10}) {
        Tree t;
        t.cfg.max_property_bytes = 64 << 10;
        t.cfg.max_property_bytes_per_client = share;
        sftp_test::put(*t.fs, "a.txt", "a");
        sftp_test::put(*t.fs, "b.txt", "b");
        EXPECT_EQ(patch(t, "/dav/a.txt", set_body("big", std::string(60 << 10, 'v')), "mallory"), 200) << share;
        EXPECT_EQ(patch(t, "/dav/b.txt", set_body("big", std::string(8 << 10, 'v')), "alice"), 507) << share;   // the bound alone
    }
}

// The client's forms through the server, as the locks count them: the
// remote address (after real_ip), an IPv4-mapped address as its IPv4
// address, the authenticated user, principal's answer
TEST(WebDavClientShares, TheClientsForms) {
    const std::string v(1000, 'a');
    const size_t share = bytes_of("p", v);
    io::fs tree = io::memory_fs();
    for (const char* n : {"a1", "a2", "m", "b", "u1", "u2", "w", "p1", "p2"}) {
        ASSERT_TRUE(tree.write_file(n, as_bytes(string("x").as_slice())));
    }
    dav::server d(tree, {.principal = [](const http::request& r) { return string(r.header("X-User")); }, .max_property_bytes_per_client = share, .allow_anonymous = true});
    http::server s = served(d);
    s.use(http::basic_auth("dav", [](const string&, string_view) { return true; }));
    // basic_auth refuses a request without credentials: the address's
    // requests go through a server of their own
    http::server by_address = served(d);
    by_address.use(http::real_ip(net::ip_set("192.0.2.0/24")));
    EXPECT_EQ(patch_served(by_address, "/a1", set_body("p", v), "203.0.113.5"), 200);
    EXPECT_EQ(patch_served(by_address, "/a2", set_body("p", v), "203.0.113.5"), 507);          // the address's share
    EXPECT_EQ(patch_served(by_address, "/m", set_body("p", v), "::ffff:203.0.113.5"), 507);    // the same client
    EXPECT_EQ(patch_served(by_address, "/b", set_body("p", v), "203.0.113.6"), 200);           // another address
    EXPECT_EQ(patch_served(s, "/u1", set_body("p", v), "", "ann"), 200);
    EXPECT_EQ(patch_served(s, "/u2", set_body("p", v), "", "ann"), 507);                        // the user's share
    EXPECT_EQ(patch_served(s, "/w", set_body("p", v), "", "bob"), 200);
    EXPECT_EQ(patch_served(s, "/p1", set_body("p", v), "", "ann", "carol"), 200);              // principal's answer first
    EXPECT_EQ(patch_served(s, "/p2", set_body("p", v), "", "bob", "carol"), 507);
}

// The table of the clients holds a row only while a client holds something
// (RULES §14 point 20): 2000 clients each set a property and remove it, and
// the table is empty again; with the properties kept, a row a client
TEST(WebDavClientShares, TheTableDoesNotGrowWithClientsThatLeft) {
    Tree t;
    sftp_test::put(*t.fs, "a.txt", "a");
    for (int i = 0; i < 2000; ++i) {
        const std::string c = "a:10.0." + std::to_string(i / 250) + "." + std::to_string(i % 250 + 1);
        ASSERT_EQ(patch(t, "/dav/a.txt", set_body("p" + std::to_string(i), "v"), c), 200) << i;
        ASSERT_EQ(patch(t, "/dav/a.txt", remove_body("p" + std::to_string(i)), c), 200) << i;
    }
    EXPECT_EQ(t.state.dead_clients.size(), 0u);
    for (int i = 0; i < 100; ++i) {
        ASSERT_EQ(patch(t, "/dav/a.txt", set_body("k" + std::to_string(i), "v"), "c" + std::to_string(i)), 200) << i;
    }
    EXPECT_EQ(t.state.dead_clients.size(), 100u);
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/a.txt"}).status, 204);
    EXPECT_EQ(t.state.dead_clients.size(), 0u);
}

// ---- what a client's row and a property cost (review D1, D2)

namespace {
    // n resources, f0 … f<n-1>, before any property is set
    struct Resources {
        Tree t;
        size_t n = 0;

        explicit Resources(size_t count)
        : n(count) {
            for (size_t i = 0; i < n; ++i) {
                sftp_test::put(*t.fs, "f" + std::to_string(i), "x");
            }
        }
    };

    // A client's key of the longest form the server makes: "u:#" and 64
    // hex digits (net::detail::client_key), the i-th of its kind
    std::string long_key(size_t i) {
        char digits[65];
        std::snprintf(digits, sizeof digits, "%064zx", i);
        return "u:#" + std::string(digits);
    }

    // The unmanaged bytes f costs over n resources, at n and 4n
    template<class F>
    memory_linearity::Result per_unit(F f, double peak, double allocated) {
        return memory_linearity::measure([](size_t n) { return Resources(n); }, f,
                                         memory_linearity::Options{.peak_per_unit = peak, .allocated_per_unit = allocated, .which = memory_linearity::memory::unmanaged});
    }

    // Each resource's property p set by its client
    template<class Client>
    size_t set_each(Resources& in, Client client) {
        size_t set = 0;
        for (size_t i = 0; i < in.n; ++i) {
            set += patch(in.t, "/dav/f" + std::to_string(i), set_body("p", "v"), client(i)) == 200 ? 1 : 0;
        }
        return set;
    }
}

// The bytes a PROPPATCH allocates and frees by the time it returns (the
// request's body, the parsed XML's text, the answer): 2.5 KB measured, a
// bound of 4 KB, which is no part of what the tests below decide (what is
// held after a request)
constexpr double RequestWork = 4096;

// A property refers to its client's row and keeps no copy of the client's
// key (review D2): one client of a key longer than a std::string holds
// inside itself (102 bytes) sets a property on each of n resources, and one
// more resource's property costs (libc++'s std::map nodes, malloc's blocks
// as malloc_size gives them) the resource's node in the table of the dead
// properties (its links and colour, 32 B, the path's std::string, 24 B, and
// the resource's map, 24 B: 80 B), the property's node (32 B, the name's
// std::string, 24 B, the element's, 24 B, and the row's iterator, 8 B: 88 B
// in a block of 96) and the element's characters (<x:p
// xmlns:x="urn:example">v</x:p>, 34 and the terminator, in a block of 48):
// 224 B; the path f<i> and the name {urn:example}p fit inside their
// strings. With a copy of the key in each property (before), 352 B: a node
// of 112 and the key's 103 bytes in a block of 112. The bound adds 16 B, a
// block's step, for the slack
TEST(WebDavClientShares, APropertyKeepsNoCopyOfItsClientsKey) {
    const std::string client = "u:" + std::string(100, 'u');
    const auto r = per_unit([&](Resources& in) { return set_each(in, [&](size_t) { return client; }); }, 224 + 16, RequestWork);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
}

// What a client's row costs (RULES §7 "Memory per unit", review D1): n
// resources' properties set by n clients against the same set by one client,
// in the same run; the difference a unit is a client's row in the table of
// the shares: its node (links and colour, 32 B, the key's std::string, 24 B,
// and the two counts, 16 B: 72 B in a block of 80) and its key's characters
// (the server's longest key, "u:#" and 64 hex digits, and the terminator, 68
// B in a block of 80): 160 B (a key of at most 22 characters, as an IPv4
// address's "a:" form, fits inside its string: 80 B). Each side within the
// bound of the property (224 B, the test above) and, with a client each, its
// row; the difference within the row and 16 B of slack, and above zero
TEST(WebDavClientShares, AClientsRowMemory) {
    const auto one = per_unit([&](Resources& in) { return set_each(in, [](size_t) { return long_key(0); }); }, 224 + 16, RequestWork);
    const auto each = per_unit([&](Resources& in) { return set_each(in, [](size_t i) { return long_key(i); }); }, 224 + 160 + 16, RequestWork);
    if (one.skipped) {
        GTEST_SKIP() << one.reason;
    }
    EXPECT_TRUE(one.ok) << one.describe();
    EXPECT_TRUE(each.ok) << each.describe();
    if (each.bounds_checked) {
        EXPECT_GT(each.peak_per_unit - one.peak_per_unit, 0.0);
        EXPECT_LE(each.peak_per_unit - one.peak_per_unit, 160.0 + 16) << one.describe() << each.describe();
    }
}

// Clients that came and went leave nothing (RULES §14 point 20): n clients
// each set a property and remove it, and the peak does not grow with n (the
// rows, the properties and the resource's entry gone with each), the
// tables empty at the end
TEST(WebDavClientShares, ClientsThatLeftLeaveNothing) {
    size_t left = 0;
    const auto r = per_unit(
        [&](Resources& in) {
            for (size_t i = 0; i < in.n; ++i) {
                EXPECT_EQ(patch(in.t, "/dav/f0", set_body("p" + std::to_string(i), "v"), long_key(i)), 200);
                EXPECT_EQ(patch(in.t, "/dav/f0", remove_body("p" + std::to_string(i)), long_key(i)), 200);
            }
            left += in.t.state.dead_clients.size() + in.t.state.dead.size();
            return left;
        },
        1, 2 * RequestWork);
    if (r.skipped) {
        GTEST_SKIP() << r.reason;
    }
    EXPECT_TRUE(r.ok) << r.describe();
    EXPECT_EQ(left, 0u);
}
