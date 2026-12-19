//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav: the audit's package P10b, the cases that need its options and
// its handler's request (server_options::principal, max_copy_bytes,
// max_copy_entries, max_property_bytes; detail::DavRequest). These do not
// build against the server before the package; each shows its defect there
// with the package's hunk of the server taken back (the lock owner's check
// in dav_lock_check, the COPY budget, the property limit, the If parser's
// caps). Locks are their taker's (net-msg 9): another principal's token 403,
// none 423, the token shown to its taker alone; a COPY past its bytes or
// entries 507 with nothing made (net-msg 8); dead properties at most 256 a
// resource and max_property_bytes in all, a COPY that would pass them 507
// (net-msg 14); the If header's caps; a depth-0 lock of a collection guards
// its members' names (RFC 4918 §7.4); the handler lets go of every path it
// held.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/net/sftp/tree_helpers.h>
#include <src/net/webdav/server_state.h>
#include <src/io/detail/dir_walk.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <unistd.h>
#include <vector>

using namespace sgcl;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // The handler over a tree in memory, request by request, as the server
    // calls it (prefix /dav); after each, no path held and no bytes held
    struct Tree {
        wd::DavState state;
        wd::DavSettings cfg;
        sd::Tree* fs = nullptr;

        Tree() {
            state.fs = sd::Tree(sftp_test::memory_tree());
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
            EXPECT_LE(state.dead_bytes, cfg.max_property_bytes);
            if (o.stream >= 0) {
                wd::dav_close_stream(state, o);
            }
            return o;
        }
    };

    std::string header(const wd::DavOutcome& o, const std::string& name) {
        for (auto& [k, v] : o.headers) {
            if (k == name) {
                return v;
            }
        }
        return std::string();
    }

    const std::string LockBody = R"(<?xml version="1.0" encoding="utf-8"?><D:lockinfo xmlns:D="DAV:"><D:lockscope><D:exclusive/></D:lockscope>)"
                                 R"(<D:locktype><D:write/></D:locktype><D:owner>test</D:owner></D:lockinfo>)";

    std::string proppatch(const std::string& name, const std::string& value) {
        return R"(<?xml version="1.0"?><D:propertyupdate xmlns:D="DAV:" xmlns:x="urn:example"><D:set><D:prop><x:)" + name + ">" + value + "</x:" + name +
               R"(></D:prop></D:set></D:propertyupdate>)";
    }
}

// A lock is its taker's (net-msg 9, decision 40: server_options::principal
// beside authorize): another principal that submits the token gets 403 for
// PUT, DELETE, PROPPATCH, a refresh and UNLOCK, one without it 423; the
// token shows in lockdiscovery to its taker alone. Without a principal
// callback every request is the same principal (the old behaviour)
TEST(WebDavAuditOptions, LocksAreTheirTakers) {
    Tree t;
    sftp_test::put(*t.fs, "doc.txt", "text");
    auto lock = t({.method = "LOCK", .path = "/dav/doc.txt", .body = LockBody, .principal = "alice"});
    ASSERT_EQ(lock.status, 200);
    const std::string token = header(lock, "Lock-Token");   // "<urn:uuid:...>"
    ASSERT_GE(token.size(), 2u);
    const std::string bare = token.substr(1, token.size() - 2);
    EXPECT_NE(lock.body.find(bare), std::string::npos);   // the taker sees its token
    const std::string with = "(" + token + ")";
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/doc.txt", .body = "bob's", .if_h = with, .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/doc.txt", .body = "bob's", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/doc.txt", .if_h = with, .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "PROPPATCH", .path = "/dav/doc.txt", .body = proppatch("color", "red"), .if_h = with, .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/doc.txt", .if_h = with, .timeout = "Second-60", .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "UNLOCK", .path = "/dav/doc.txt", .lock_token = token, .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "MOVE", .path = "/dav/doc.txt", .destination = "/dav/moved.txt", .if_h = with, .principal = "bob"}).status, 403);
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/doc.txt", .destination = "/dav/doc.txt.bak", .principal = "bob"}).status, 201);   // reading is anyone's
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/doc.txt.bak", .destination = "/dav/doc.txt", .if_h = with, .principal = "bob"}).status, 403);
    // lockdiscovery: the lock to everyone, its token to alice alone
    const std::string ask = R"(<?xml version="1.0"?><D:propfind xmlns:D="DAV:"><D:prop><D:lockdiscovery/></D:prop></D:propfind>)";
    auto seen_by_bob = t({.method = "PROPFIND", .path = "/dav/doc.txt", .body = ask, .depth = "0", .principal = "bob"});
    ASSERT_EQ(seen_by_bob.status, 207);
    EXPECT_NE(seen_by_bob.body.find("<D:activelock>"), std::string::npos);
    EXPECT_EQ(seen_by_bob.body.find(bare), std::string::npos);
    auto seen_by_alice = t({.method = "PROPFIND", .path = "/dav/doc.txt", .body = ask, .depth = "0", .principal = "alice"});
    EXPECT_NE(seen_by_alice.body.find(bare), std::string::npos);
    // alice: refresh, write, unlock
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/doc.txt", .if_h = with, .timeout = "Second-60", .principal = "alice"}).status, 200);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/doc.txt", .body = "alice's", .if_h = with, .principal = "alice"}).status, 204);
    EXPECT_EQ(t({.method = "UNLOCK", .path = "/dav/doc.txt", .lock_token = token, .principal = "alice"}).status, 204);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/doc.txt", .body = "bob's", .principal = "bob"}).status, 204);
}

// Through the server (http::server and the handler's async_serve): the
// principal callback's answer is the request's principal, so Bob's PUT
// with Alice's token is 403, his without it 423, Alice's 204
TEST(WebDavAuditOptions, ThePrincipalThroughTheServer) {
    auto root = sgcl_test::temp_root() / ("sgcl-webdav-principal-" + std::to_string(::getpid()));
    std::filesystem::create_directories(root);
    std::ofstream(root / "doc.txt") << "text";
    {
        dav::server_options o;
        o.prefix = "/dav";
        o.principal = [](const http::request& r) { return r.header("X-User"); };
        o.allow_anonymous = true;   // open: not a test of who is served (DESIGN 1465)
        dav::server d(sgcl::string(root.string()), o);
        http::server srv;
        srv.route("/dav/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
        net::listener l = net::tcp::listen("127.0.0.1:0").value();
        auto serving = async::spawn(srv.async_serve(l));
        const std::string base = "http://127.0.0.1:" + std::to_string(l.local_endpoint().port());
        auto send = [&](const char* method, const char* user, const std::string& body, const std::string& if_h) {
            http::request r{sgcl::string(method), sgcl::string(base + "/dav/doc.txt")};
            r.set_header(sgcl::string("X-User"), sgcl::string(user));
            if (!if_h.empty()) {
                r.set_header(sgcl::string("If"), sgcl::string(if_h));
            }
            if (!body.empty()) {
                r.set_body(sgcl::string(body));
            }
            auto res = http::client().send(r);
            return std::pair<int, std::string>(res ? res->status() : 0, res ? str(res->header(sgcl::string("Lock-Token"))) : std::string());
        };
        auto [locked, token] = send("LOCK", "alice", LockBody, "");
        ASSERT_EQ(locked, 200);
        ASSERT_FALSE(token.empty());
        EXPECT_EQ(send("PUT", "bob", "bob's", "(" + token + ")").first, 403);
        EXPECT_EQ(send("PUT", "bob", "bob's", "").first, 423);
        EXPECT_EQ(send("PUT", "alice", "alice's", "(" + token + ")").first, 204);
        srv.close();
        (void)serving.wait();
        d.close();   // pitfall 17: the root's descriptor given back here, not at a collection
    }
    std::error_code e;
    std::filesystem::remove_all(root, e);
}

// A depth-0 lock of a collection guards the names of its members (RFC 4918
// §7.4): another principal cannot add or remove one, nor move one in or out
TEST(WebDavAuditOptions, ACollectionsLockGuardsItsMembers) {
    Tree t;
    sftp_test::put(*t.fs, "c/m.txt", "member");
    sftp_test::put(*t.fs, "other.txt", "other");
    auto lock = t({.method = "LOCK", .path = "/dav/c", .body = LockBody, .depth = "0", .principal = "alice"});
    ASSERT_EQ(lock.status, 200);
    const std::string with = "(" + header(lock, "Lock-Token") + ")";
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/c/new.txt", .body = "x", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "MKCOL", .path = "/dav/c/sub", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/c/m.txt", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "MOVE", .path = "/dav/other.txt", .destination = "/dav/c/other.txt", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "MOVE", .path = "/dav/c/m.txt", .destination = "/dav/m.txt", .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/c/null.txt", .body = LockBody, .principal = "bob"}).status, 423);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/c/m.txt", .body = "changed", .principal = "bob"}).status, 204);   // a member's content is not its name
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/c/new.txt", .body = "x", .if_h = with, .principal = "alice"}).status, 201);
}

// COPY within its budget (net-msg 8): max_copy_bytes and max_copy_entries
// measured before anything is made; past them 507 and no destination, no
// hidden name left; exactly at them it goes
TEST(WebDavAuditOptions, CopyLimits) {
    Tree t;
    t.cfg.max_copy_bytes = 1000;
    t.cfg.max_copy_entries = 4;
    sftp_test::put(*t.fs, "tree/a.bin", std::string(400, 'a'));
    sftp_test::put(*t.fs, "tree/b.bin", std::string(600, 'b'));   // the collection and two files: 3 entries, 1000 bytes
    sftp_test::put(*t.fs, "big.bin", std::string(1001, 'x'));
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/big.bin", .destination = "/dav/big2.bin"}).status, 507);
    sd::Attrs a;
    EXPECT_NE(t.fs->lstat("big2.bin", a), 0);
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/tree", .destination = "/dav/copy"}).status, 201);   // 1000 bytes, 3 entries: at the limits
    EXPECT_EQ(t.fs->lstat("copy/b.bin", a), 0);
    sftp_test::put(*t.fs, "tree/c.bin", "c");   // 1001 bytes
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/tree", .destination = "/dav/copy2"}).status, 507);
    EXPECT_NE(t.fs->lstat("copy2", a), 0);
    t.cfg.max_copy_bytes = 1 << 20;
    sftp_test::put(*t.fs, "tree/d.bin", "d");   // 5 entries
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/tree", .destination = "/dav/copy3"}).status, 507);
    EXPECT_NE(t.fs->lstat("copy3", a), 0);
    // over a destination there: past the limits it stays as it was
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/tree", .destination = "/dav/copy"}).status, 507);
    EXPECT_EQ(t.fs->lstat("copy/b.bin", a), 0);
    EXPECT_NE(t.fs->lstat("copy/d.bin", a), 0);
    std::vector<sd::DirEntry> names;
    ASSERT_EQ(t.fs->list("", names), 0);
    for (auto& n : names) {
        EXPECT_EQ(n.name.find(".dav-"), std::string::npos) << n.name;
    }
}

// Dead properties bounded (net-msg 14): 256 on a resource, the 257th 507
// with nothing set; max_property_bytes over the server, a PROPPATCH past
// it 507; a COPY whose properties would pass it 507, nothing copied
TEST(WebDavAuditOptions, PropertyLimits) {
    Tree t;
    t.cfg.max_property_bytes = 64 << 10;
    sftp_test::put(*t.fs, "a.txt", "a");
    std::string many = R"(<?xml version="1.0"?><D:propertyupdate xmlns:D="DAV:" xmlns:x="urn:example"><D:set><D:prop>)";
    for (int i = 0; i < 256; ++i) {
        many += "<x:p" + std::to_string(i) + ">v</x:p" + std::to_string(i) + ">";
    }
    many += "</D:prop></D:set></D:propertyupdate>";
    auto ok = t({.method = "PROPPATCH", .path = "/dav/a.txt", .body = many});
    ASSERT_EQ(ok.status, 207);
    EXPECT_NE(ok.body.find("200 OK"), std::string::npos);
    auto one_more = t({.method = "PROPPATCH", .path = "/dav/a.txt", .body = proppatch("extra", "v")});
    EXPECT_NE(one_more.body.find("507"), std::string::npos);
    EXPECT_EQ(t.state.dead.at("a.txt").size(), 256u);
    // bytes: a value of 40 KB, then another past the 64 KB in all
    sftp_test::put(*t.fs, "b.txt", "b");
    EXPECT_NE(t({.method = "PROPPATCH", .path = "/dav/b.txt", .body = proppatch("big", std::string(40 << 10, 'v'))}).body.find("200 OK"), std::string::npos);
    sftp_test::put(*t.fs, "c.txt", "c");
    EXPECT_NE(t({.method = "PROPPATCH", .path = "/dav/c.txt", .body = proppatch("big", std::string(30 << 10, 'v'))}).body.find("507"), std::string::npos);
    EXPECT_EQ(t.state.dead.count("c.txt"), 0u);
    // a COPY of b.txt would double its 40 KB: 507, no copy
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/b.txt", .destination = "/dav/b2.txt"}).status, 507);
    sd::Attrs a;
    EXPECT_NE(t.fs->lstat("b2.txt", a), 0);
    // a DELETE gives the bytes back
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/b.txt"}).status, 204);
    EXPECT_NE(t({.method = "PROPPATCH", .path = "/dav/c.txt", .body = proppatch("big", std::string(30 << 10, 'v'))}).body.find("200 OK"), std::string::npos);
}

// The If header's bounds (net-msg 20 and the review's m4): at most 64 lists
// and 64 conditions a list, one of white space alone 400; a header that holds
// for a request to any path: (Not <DAV:no-lock>), as the module's client sends
TEST(WebDavAuditOptions, IfHeaderBounds) {
    Tree t;
    sftp_test::put(*t.fs, "a.txt", "a");
    auto lists = [](int n) {
        std::string h;
        for (int i = 0; i < n; ++i) {
            h += "(Not <urn:uuid:" + std::to_string(i) + ">) ";
        }
        return h;
    };
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/a.txt", .body = "x", .if_h = lists(64)}).status, 204);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/a.txt", .body = "x", .if_h = lists(65)}).status, 400);
    std::string conditions = "(";
    for (int i = 0; i < 65; ++i) {
        conditions += "Not <urn:uuid:" + std::to_string(i) + "> ";
    }
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/a.txt", .body = "x", .if_h = conditions + ")"}).status, 400);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/a.txt", .body = "x", .if_h = "   "}).status, 400);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/elsewhere.txt", .body = "x", .if_h = "(<urn:uuid:gone>) (Not <DAV:no-lock>)"}).status, 201);
    EXPECT_EQ(t({.method = "OPTIONS", .path = "/dav/", .if_h = "(("}).status, 200);   // OPTIONS reads no If
}

// A GET's first block short of the length (the file shrank under the
// server): the bytes there sent and the response cut, never a complete
// response of the wrong length; a HEAD's Range ignored
TEST(WebDavAuditOptions, GetBoundaries) {
    Tree t;
    sftp_test::put(*t.fs, "empty.txt", "");
    auto e = t({.method = "GET", .path = "/dav/empty.txt"});
    EXPECT_EQ(e.status, 200);
    EXPECT_TRUE(e.body.empty());
    EXPECT_EQ(header(e, "Content-Length"), "0");
    sftp_test::put(*t.fs, "f.txt", std::string(70000, 'f'));
    auto whole = t({.method = "GET", .path = "/dav/f.txt"});
    EXPECT_EQ(whole.status, 200);
    EXPECT_EQ(header(whole, "Content-Length"), "70000");
    EXPECT_EQ(whole.body.size(), wd::DavChunk);   // the first block; the rest streamed
    EXPECT_FALSE(whole.cut);
    auto last = t({.method = "GET", .path = "/dav/f.txt", .range = "bytes=69999-"});
    EXPECT_EQ(last.status, 206);
    EXPECT_EQ(last.body, "f");
    auto head = t({.method = "HEAD", .path = "/dav/f.txt", .range = "bytes=0-1"});
    EXPECT_EQ(head.status, 200);
    EXPECT_EQ(header(head, "Content-Range"), "");
    EXPECT_EQ(header(head, "Content-Length"), "70000");
    auto bad = t({.method = "GET", .path = "/dav/f.txt", .range = "bytes=70000-"});
    EXPECT_EQ(bad.status, 416);
    EXPECT_EQ(header(bad, "Content-Range"), "bytes */70000");
}

// A LOCK's Timeout: past a week clamped to a week, none or nonsense an hour;
// an expired lock under a collection refuses no deep LOCK of it
TEST(WebDavAuditOptions, LockTimeouts) {
    Tree t;
    sftp_test::put(*t.fs, "c/m.txt", "m");
    auto week = t({.method = "LOCK", .path = "/dav/c/m.txt", .body = LockBody, .timeout = "Second-99999999"});
    ASSERT_EQ(week.status, 200);
    EXPECT_NE(week.body.find("Second-604800"), std::string::npos);
    const std::string token = header(week, "Lock-Token");
    // the lock made to have expired
    const wd::DavLock* made = t.state.locks.find(token.substr(1, token.size() - 2));
    ASSERT_NE(made, nullptr);
    t.state.locks.renew(*made, made->timeout, 1);
    auto deep = t({.method = "LOCK", .path = "/dav/c", .body = LockBody, .timeout = "Second-60"});
    EXPECT_EQ(deep.status, 200);
    auto under = t({.method = "LOCK", .path = "/dav/c/m.txt", .body = LockBody, .timeout = "Second-60"});
    EXPECT_EQ(under.status, 423);   // under the deep lock
    EXPECT_EQ(t.state.locks.find(token.substr(1, token.size() - 2)), nullptr);
    // a Timeout that does not read: an hour, on a path no lock covers
    sftp_test::put(*t.fs, "free.txt", "f");
    auto nonsense = t({.method = "LOCK", .path = "/dav/free.txt", .body = LockBody, .timeout = "Second-x"});
    ASSERT_EQ(nonsense.status, 200);
    EXPECT_NE(nonsense.body.find("Second-3600"), std::string::npos);
    // Depth's "infinity" in any case (RFC 5234 §2.3), on LOCK and COPY
    sftp_test::put(*t.fs, "d/n.txt", "n");
    auto upper = t({.method = "LOCK", .path = "/dav/d", .body = LockBody, .depth = "INFINITY"});
    ASSERT_EQ(upper.status, 200);
    EXPECT_NE(upper.body.find("<D:depth>infinity</D:depth>"), std::string::npos);
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/d", .depth = "InFiNiTy", .destination = "/dav/e"}).status, 201);
    sd::Attrs a;
    EXPECT_EQ(t.fs->lstat("e/n.txt", a), 0);
    EXPECT_EQ(t({.method = "COPY", .path = "/dav/d", .depth = "infinit", .destination = "/dav/f"}).status, 400);
}

// The lock table bounded (every request looks through it): Timeout
// Infinite clamped to a week, an owner past 4 KiB 400, Depth other than 0
// or infinity 400 ("Infinity" is infinity), the table full 507
TEST(WebDavAuditOptions, TheLockTableIsBounded) {
    Tree t;
    sftp_test::put(*t.fs, "a.txt", "a");
    sftp_test::put(*t.fs, "c/m.txt", "m");
    auto forever = t({.method = "LOCK", .path = "/dav/a.txt", .body = LockBody, .timeout = "Infinite"});
    ASSERT_EQ(forever.status, 200);
    EXPECT_NE(forever.body.find("Second-604800"), std::string::npos);
    const std::string forever_token = header(forever, "Lock-Token");
    const wd::DavLock* kept = t.state.locks.find(forever_token.substr(1, forever_token.size() - 2));
    ASSERT_NE(kept, nullptr);
    EXPECT_NE(kept->expires, 0);
    std::string big_owner = R"(<?xml version="1.0"?><D:lockinfo xmlns:D="DAV:"><D:lockscope><D:exclusive/></D:lockscope><D:locktype><D:write/></D:locktype><D:owner>)" +
                            std::string(4097, 'o') + "</D:owner></D:lockinfo>";
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/c/m.txt", .body = big_owner}).status, 400);
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/c", .body = LockBody, .depth = "1"}).status, 400);
    auto deep = t({.method = "LOCK", .path = "/dav/c", .body = LockBody, .depth = "Infinity"});
    ASSERT_EQ(deep.status, 200);
    EXPECT_NE(deep.body.find("<D:depth>infinity</D:depth>"), std::string::npos);
    // the table full: no new lock, an existing one still refreshed
    for (size_t i = t.state.locks.size(); i < wd::DavMaxLocks; ++i) {
        std::string token = "urn:uuid:filler-" + std::to_string(i);
        t.state.locks.insert(wd::DavLock{token, "filler" + std::to_string(i), false, std::string(), 0, 0, std::string(), "filler-client"});
    }
    sftp_test::put(*t.fs, "b.txt", "b");
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/b.txt", .body = LockBody}).status, 507);
    const std::string with = "(" + header(forever, "Lock-Token") + ")";
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/a.txt", .if_h = with, .timeout = "Second-60"}).status, 200);
}

// A PUT over a file asks the file's own permission first (it is renamed
// into place from a hidden name, which needs only the directory's); the
// hidden names of the work in progress are never listed
TEST(WebDavAuditOptions, PutKeepsAReadOnlyFileAndHidesItsWork) {
    auto root = sgcl_test::temp_root() / ("sgcl-webdav-ro-" + std::to_string(::getpid()));
    std::filesystem::create_directories(root);
    std::ofstream(root / "ro.txt") << "read only";
    std::filesystem::permissions(root / "ro.txt", std::filesystem::perms::owner_read | std::filesystem::perms::group_read |
                                                      std::filesystem::perms::others_read);
    std::ofstream(root / ".dav-part-0011223344556677") << "half";
    std::ofstream(root / ".dav-aside-8899aabbccddeeff") << "old";
    std::ofstream(root / "seen.txt") << "s";
    {
        Tree t;
        t.state.fs = sd::Tree(io::dir_fs(sgcl::string(root.string())).value());
        t.fs = &t.state.fs;
        if (::geteuid() != 0) {   // root writes a 0444 file all the same
            EXPECT_EQ(t({.method = "PUT", .path = "/dav/ro.txt", .body = "changed"}).status, 403);
            EXPECT_EQ(t({.method = "GET", .path = "/dav/ro.txt"}).body, "read only");
        }
        auto list = t({.method = "PROPFIND", .path = "/dav/", .depth = "1"});
        ASSERT_EQ(list.status, 207);
        EXPECT_EQ(list.body.find(".dav-"), std::string::npos);
        EXPECT_NE(list.body.find("seen.txt"), std::string::npos);
        auto names = t({.method = "GET", .path = "/dav/"});
        EXPECT_EQ(names.body.find(".dav-"), std::string::npos);
        EXPECT_NE(names.body.find("seen.txt"), std::string::npos);
    }
    std::error_code e;
    std::filesystem::remove_all(root, e);
}

// A path longer than a name may be (review c1-g1 R2: past PATH_MAX dir_fs
// walked it a level at a time, O(d^2) in this kernel) is refused before any
// system call: 414 (URI Too Long, RFC 9110 §15.5.15) for each method, on the
// disk and in memory, the walk's system calls not one more; within the
// bound the request is answered as before
TEST(WebDavAuditOptions, APathLongerThanANameIs414) {
    sgcl_test::TempDir dir("sgcl-dav-too-long");
    for (int disk = 0; disk < 2; ++disk) {
        Tree t;
        if (disk) {
            t.state.fs = sd::Tree(io::dir_fs(sgcl::string(dir.path().string())).value());
            t.fs = &t.state.fs;
        }
        std::string deep = "/dav";
        while (deep.size() <= io::detail::FsMaxResolved + 8) {
            deep += "/a";
        }
        const std::string long_part = "/dav/" + std::string(256, 'n');
        const uint64_t before = io::detail::dir_walk_calls.load();
        for (const std::string& p : {deep, long_part}) {
            EXPECT_EQ(t({.method = "GET", .path = p}).status, 414) << p.size();
            EXPECT_EQ(t({.method = "PUT", .path = p, .body = "x"}).status, 414);
            EXPECT_EQ(t({.method = "MKCOL", .path = p}).status, 414);
            EXPECT_EQ(t({.method = "PROPFIND", .path = p, .depth = "0"}).status, 414);
            EXPECT_EQ(t({.method = "DELETE", .path = p}).status, 414);
        }
        EXPECT_EQ(io::detail::dir_walk_calls.load(), before);
        EXPECT_EQ(t({.method = "PUT", .path = "/dav/" + std::string(255, 'n'), .body = "x"}).status, 201);
        EXPECT_EQ(t({.method = "GET", .path = "/dav/" + std::string(255, 'n')}).status, 200);
    }
}
