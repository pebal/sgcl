//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The walks over a collection's tree (COPY's measure and copy, DELETE's and
// MOVE's removal), loops over the collections open since package 1213
// (DESIGN 545, 1213; the rules lint's G2 rows of server.cpp), on a thread of
// exactly 128 KB (tests/common/small_stack.h): a client's collections, made
// by MKCOL as deep as it likes, are walked to 64 levels below the resource
// and refused past them (ELOOP, 403), as before; 300 levels refused alike.
// The handler runs on the small thread whole, its tree and its state made
// there; only statuses come back (RULES §14, 11).
#include <tests/types.h>
#include <tests/common/small_stack.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/net/webdav/server_state.h>
#include <sgcl/net/webdav.h>

#include <string>
#include <vector>

using namespace sgcl;

namespace {
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    // A request as plain data (a DavRequest holds a string of the library's,
    // which lives only on a stack: RULES 3.1)
    struct Ask {
        std::string method;
        std::string path;
        std::string depth;
        std::string destination;
    };

    // /dav/a and `levels` collections under it, a file in the deepest; then
    // the requests, their statuses in order
    std::vector<int> run(int levels, const std::vector<Ask>& requests) {
        std::vector<int> out;
        small_stack::on_stack([&] {
            wd::DavState state;
            wd::DavSettings cfg;
            state.fs = sd::Tree(sftp_test::memory_tree());
            cfg.prefix = "/dav";
            auto ask = [&](wd::DavRequest q) {
                q.host = "127.0.0.1";
                auto o = wd::dav_handle(state, cfg, q);
                if (o.stream >= 0) {
                    wd::dav_close_stream(state, o);
                }
                EXPECT_TRUE(state.busy.empty());
                return o.status;
            };
            std::string path = "/dav/a";
            bool made = ask({.method = "MKCOL", .path = path}) == 201;
            for (int i = 0; i < levels && made; ++i) {
                path += "/d";
                made = ask({.method = "MKCOL", .path = path}) == 201;
            }
            made = made && ask({.method = "PUT", .path = path + "/f.txt", .body = "deep"}) / 100 == 2;
            out.push_back(made ? 1 : 0);
            for (const auto& q : requests) {
                out.push_back(ask({.method = q.method, .path = q.path, .depth = q.depth, .destination = q.destination}));
            }
        }, 128 * 1024);
        return out;
    }

    std::string deep_path(const std::string& root, int levels) {
        std::string p = root;
        for (int i = 0; i < levels; ++i) {
            p += "/d";
        }
        return p;
    }
}

// The file 64 levels below /dav/a (63 collections over it): copied, read in
// the copy, the copy and the tree removed
TEST(WebDavRecursionRows, TreesAtTheLimitOnASmallStack) {
    const auto s = run(63, {{.method = "COPY", .path = "/dav/a", .destination = "/dav/b"},
                            {.method = "GET", .path = deep_path("/dav/b", 63) + "/f.txt"},
                            {.method = "DELETE", .path = "/dav/b"},
                            {.method = "GET", .path = deep_path("/dav/b", 63) + "/f.txt"},
                            {.method = "MOVE", .path = "/dav/a", .destination = "/dav/c"},
                            {.method = "DELETE", .path = "/dav/c"}});
    ASSERT_EQ(s.size(), 7u);
    EXPECT_EQ(s[0], 1);
    EXPECT_EQ(s[1], 201);
    EXPECT_EQ(s[2], 200);
    EXPECT_EQ(s[3], 204);
    EXPECT_EQ(s[4], 404);
    EXPECT_EQ(s[5], 201);
    EXPECT_EQ(s[6], 204);
}

// One level more, and 300: the copy and the removal refused, nothing of a
// copy left behind
TEST(WebDavRecursionRows, TreesPastTheLimitOnASmallStack) {
    for (int levels : {64, 300}) {
        SCOPED_TRACE(levels);
        const auto s = run(levels, {{.method = "COPY", .path = "/dav/a", .destination = "/dav/b"},
                                    {.method = "PROPFIND", .path = "/dav/b", .depth = "0"},
                                    {.method = "DELETE", .path = "/dav/a"},
                                    {.method = "GET", .path = deep_path("/dav/a", levels) + "/f.txt"}});
        ASSERT_EQ(s.size(), 5u);
        EXPECT_EQ(s[0], 1);
        EXPECT_EQ(s[1], 403);
        EXPECT_EQ(s[2], 404);
        EXPECT_EQ(s[3], 403);
        EXPECT_EQ(s[4], 200);   // what a refused removal did not reach stays
    }
}
