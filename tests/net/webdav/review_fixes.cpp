//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav: the module review's fixes (DESIGN 1003). C3, the lock table:
// its index by path and its deadline queue make a lock operation's work
// independent of the table's size (counted, and the thread's CPU time of
// 4096 locks against 16384), and a client's share of it
// (max_locks_per_client) refuses one client past it while another locks.
// D3, server and client in the handle protocol, a cycle through the
// server's authorize and principal collected. D4, an empty handle throws
// logic_error at the call; a moved-from one is the same handle. D8,
// if_token keeps its string, read whole by a call on another thread. D9,
// server::close() gives back the directory's descriptor of a server made
// of a root. DESIGN 1045 (WebDavRequestPath): LOCK, UNLOCK and OPTIONS of
// the server's own directory done on the worker when the tree's lock is
// free, every other request on the blocking pool, counted by path.
#include <tests/types.h>
#include <tests/common/temp_dir.h>
#include <tests/net/sftp/tree_helpers.h>
#include <tests/common/memory_meter.h>
#include <src/net/webdav/server_state.h>
#include <sgcl/core/atomic.h>
#include <sgcl/core/thread.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/io/virtual_fs.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <ctime>
#include <dirent.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <string>
#include <map>
#include <unistd.h>
#include <vector>

using namespace sgcl;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    // Options open to every client: these tests are not of who is served
    // (DESIGN 1465)
    dav::server_options anyone() {
        dav::server_options o;
        o.allow_anonymous = true;
        return o;
    }

    static_assert(req::handle<dav::server>);
    static_assert(req::handle<dav::client>);

    const std::string LockBody = R"(<?xml version="1.0" encoding="utf-8"?><D:lockinfo xmlns:D="DAV:"><D:lockscope><D:exclusive/></D:lockscope>)"
                                 R"(<D:locktype><D:write/></D:locktype><D:owner>test</D:owner></D:lockinfo>)";

    // The handler over a tree in memory (no bound on its entries: 16384
    // lock-null files), request by request, as the server calls it (prefix /dav)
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

    bool locked(int status) {
        return status == 200 || status == 201;
    }

    // n locks taken on new paths under 64 collections (lock-null files),
    // by 64 principals, so that no one's share stops them
    void fill(Tree& t, size_t from, size_t to) {
        for (size_t i = from; i < to; ++i) {
            const std::string dir = "d" + std::to_string(i % 64);
            if (i < 64) {
                ASSERT_EQ(t({.method = "MKCOL", .path = "/dav/" + dir}).status, 201);
            }
            auto o = t({.method = "LOCK", .path = "/dav/" + dir + "/l" + std::to_string(i), .body = LockBody, .principal = "p" + std::to_string(i % 64)});
            ASSERT_TRUE(locked(o.status)) << i << " " << o.status;
        }
    }

    // A batch of lock operations on a collection apart, the same paths each
    // time (the first batch makes them): LOCK, PUT with the token, UNLOCK,
    // PUT of a file no lock covers, as one client
    void batch(Tree& t) {
        for (size_t j = 0; j < 128; ++j) {
            const std::string path = "/dav/m/x" + std::to_string(j);
            auto o = t({.method = "LOCK", .path = path, .body = LockBody, .depth = "0", .principal = "worker"});
            ASSERT_TRUE(locked(o.status)) << o.status;
            const std::string token = header(o, "Lock-Token");
            ASSERT_TRUE(t({.method = "PUT", .path = path, .body = "x", .if_h = "(" + token + ")", .principal = "worker"}).status / 100 == 2);
            ASSERT_EQ(t({.method = "UNLOCK", .path = path, .lock_token = token, .principal = "worker"}).status, 204);
            ASSERT_EQ(t({.method = "PUT", .path = "/dav/m/free.txt", .body = "f", .principal = "worker"}).status, 204);
        }
    }

    double thread_cpu_seconds() {
        timespec ts{};
        ::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
        return double(ts.tv_sec) + double(ts.tv_nsec) / 1e9;
    }

    // The descriptors the process holds: the entries of /dev/fd (the
    // listing's own among them, the same in every count)
    int descriptors() {
        int n = 0;
        DIR* d = ::opendir("/dev/fd");
        if (!d) {
            return -1;
        }
        while (::readdir(d)) {
            ++n;
        }
        ::closedir(d);
        return n;
    }

    http::server served(const dav::server& d) {
        http::server s;
        s.route("/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
        return s;
    }

    int status_of(const http::server& s, const char* method, const char* path, string_view body = {}) {
        http::response_recorder rec;
        rec.serve(s, http::test_request(method, path, body));
        return rec.status();
    }

    // A WebDAV server of a tree in memory behind a test server, for the client
    struct Site {
        io::fs tree = io::memory_fs();
        dav::server dav{tree, anyone()};
        http::test_server srv{[d = dav](http::request r, http::response_writer w) { return d.async_serve(r, w); }};

        Site() {
            (void)tree.write_file("f.txt", as_bytes(string("file").as_slice()));
        }
    };
}

// C3: the work of a lock operation does not grow with the table. On the
// old code every LOCK, UNLOCK and change walked the whole table (dav_expire,
// dav_locks_on, dav_lock_check), several times: the review's probe took
// 4096 locks in 0.67 s, 16384 in 10.64 s. Batches of LOCK, PUT, UNLOCK and
// PUT (each leaves the table as it found it) are timed by the thread's CPU
// time with 4096 locks held and again with 16384: the ratio stays under 2
// (the index: log L more; the old walk: 4x). A sample is as many batches as
// take at least 50 ms at 4096 locks, the same count at 16384, and the least
// of three samples a size counts (DESIGN 1140: two batches, about 4 ms a
// sample, read 2.30 once on a machine at load 29, the counted work the same
// at both sizes). This test's line, printed at load 24: 27 batches a
// sample, 0.052 s and 0.058 s, ratio 1.12. On the old code (b47e0c8d2) one
// batch took 0.05 s at 4096 locks and 0.26 s at 16384 (ratio 5.21, the line
// of two batches a size then printed 0.101 s and 0.524 s), so a sample there
// is one or two batches and the ratio stays near 5. The same batch's work counted by the table
// (steps) is the same at both sizes: the next test. A failed ASSERT of
// fill or batch (which only leaves that function) ends the test at once:
// the calibration's loop ran on after one, a batch failing at its first
// operation taking almost no time, until 50 ms of such batches had passed
// (the review of DESIGN 1140, N2; DESIGN 1146)
TEST(WebDavReviewFixes, TheCostOfALockDoesNotGrowWithTheTable) {
    Tree t;
    sftp_test::put(*t.fs, "m/free.txt", "f");
    ASSERT_NO_FATAL_FAILURE(fill(t, 0, 4096));
    ASSERT_NO_FATAL_FAILURE(batch(t));   // warm
    constexpr double SampleSeconds = 0.05;
    constexpr int Samples = 3;
    int batches = 0;
    double small = thread_cpu_seconds();
    do {
        ASSERT_NO_FATAL_FAILURE(batch(t));
        ++batches;
    } while (thread_cpu_seconds() - small < SampleSeconds);
    small = thread_cpu_seconds() - small;
    auto sample = [&] {
        const double at = thread_cpu_seconds();
        for (int i = 0; i < batches && !::testing::Test::HasFatalFailure(); ++i) {
            batch(t);
        }
        return thread_cpu_seconds() - at;
    };
    for (int i = 1; i < Samples; ++i) {
        small = std::min(small, sample());
        ASSERT_FALSE(::testing::Test::HasFatalFailure());
    }
    ASSERT_NO_FATAL_FAILURE(fill(t, 4096, 16384));
    ASSERT_NO_FATAL_FAILURE(batch(t));   // warm at the new size
    double large = sample();
    ASSERT_FALSE(::testing::Test::HasFatalFailure());
    for (int i = 1; i < Samples; ++i) {
        large = std::min(large, sample());
        ASSERT_FALSE(::testing::Test::HasFatalFailure());
    }
    std::printf("webdav lock batches: %d a sample, the least of %d: 4096 locks %.3f s, 16384 locks %.3f s, ratio %.2f\n",
                batches, Samples, small, large, large / small);
    EXPECT_LT(large, 2 * small);
}

TEST(WebDavReviewFixes, TheWorkOfALockIsCountedTheSameAtEverySize) {
    Tree t;
    sftp_test::put(*t.fs, "m/free.txt", "f");
    fill(t, 0, 4096);
    batch(t);   // the paths made: the batches after it the same work
    uint64_t at = t.state.locks.steps();
    batch(t);
    const uint64_t small = t.state.locks.steps() - at;
    fill(t, 4096, 16384);
    EXPECT_EQ(t.state.locks.size(), 16384u);
    at = t.state.locks.steps();
    batch(t);
    const uint64_t large = t.state.locks.steps() - at;
    EXPECT_GT(small, 0u);
    EXPECT_EQ(large, small);
}

// C3: one client past its share (max_locks_per_client, 1024 by default)
// is refused with 507 while another client still locks; one lock given
// back, the first locks again. On the old code one client could take the
// whole table (65536) for a week
TEST(WebDavReviewFixes, AClientPastItsShareIsRefusedWhileAnotherLocks) {
    Tree t;
    ASSERT_EQ(t({.method = "MKCOL", .path = "/dav/m"}).status, 201);
    std::string first;
    for (int i = 0; i < 1024; ++i) {
        auto o = t({.method = "LOCK", .path = "/dav/m/x" + std::to_string(i), .body = LockBody, .principal = "mallory"});
        ASSERT_TRUE(locked(o.status)) << i << " " << o.status;
        if (i == 0) {
            first = header(o, "Lock-Token");
        }
    }
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/m/past", .body = LockBody, .principal = "mallory"}).status, 507);
    EXPECT_TRUE(locked(t({.method = "LOCK", .path = "/dav/m/alice", .body = LockBody, .principal = "alice"}).status));
    ASSERT_EQ(t({.method = "UNLOCK", .path = "/dav/m/x0", .lock_token = first, .principal = "mallory"}).status, 204);
    EXPECT_TRUE(locked(t({.method = "LOCK", .path = "/dav/m/past", .body = LockBody, .principal = "mallory"}).status));
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/m/past2", .body = LockBody, .principal = "mallory"}).status, 507);
}

// The share as the options set it: 0 counts as 1 (as uploads'
// max_uploads_per_client); the client is principal's answer where it
// gives one, else the remote address: requests without a principal share
// the address's, one with its own principal still locks
TEST(WebDavReviewFixes, TheShareFollowsTheOptionAndTheClient) {
    {
        Tree t;
        t.cfg.max_locks_per_client = 0;
        sftp_test::put(*t.fs, "a.txt", "a");
        sftp_test::put(*t.fs, "b.txt", "b");
        EXPECT_TRUE(locked(t({.method = "LOCK", .path = "/dav/a.txt", .body = LockBody}).status));
        EXPECT_EQ(t({.method = "LOCK", .path = "/dav/b.txt", .body = LockBody}).status, 507);
    }
    io::fs tree = io::memory_fs();
    dav::server d(tree, {.principal = [](const http::request& r) { return string(r.header("X-User")); }, .max_locks_per_client = 2, .allow_anonymous = true});
    auto s = served(d);
    auto lock = [&](const char* path, const char* user) {
        http::request q = http::test_request("LOCK", path, LockBody);
        if (*user) {
            q.set_header("X-User", user);
        }
        http::response_recorder rec;
        rec.serve(s, q);
        return rec.status();
    };
    EXPECT_TRUE(locked(lock("/a", "")));
    EXPECT_TRUE(locked(lock("/b", "")));
    EXPECT_EQ(lock("/c", ""), 507);   // the address's share of 2 held
    EXPECT_TRUE(locked(lock("/d", "bob")));
    EXPECT_TRUE(locked(lock("/e", "bob")));
    EXPECT_EQ(lock("/f", "bob"), 507);
    EXPECT_TRUE(locked(lock("/g", "carol")));
}

// Expiry pops the deadline queue: a lock whose deadline passed goes at the
// next lock operation, the others stay; a refresh moves a lock's deadline
TEST(WebDavReviewFixes, ExpiryPopsTheLocksWhoseDeadlinePassed) {
    Tree t;
    for (const char* n : {"a.txt", "b.txt", "c.txt"}) {
        sftp_test::put(*t.fs, n, "x");
    }
    auto a = t({.method = "LOCK", .path = "/dav/a.txt", .body = LockBody});
    auto b = t({.method = "LOCK", .path = "/dav/b.txt", .body = LockBody});
    auto c = t({.method = "LOCK", .path = "/dav/c.txt", .body = LockBody});
    ASSERT_TRUE(locked(a.status) && locked(b.status) && locked(c.status));
    auto bare = [](const wd::DavOutcome& o) {
        std::string tok = header(o, "Lock-Token");
        return tok.substr(1, tok.size() - 2);
    };
    const wd::DavLock* lb = t.state.locks.find(bare(b));
    ASSERT_NE(lb, nullptr);
    t.state.locks.renew(*lb, lb->timeout, 1);   // b's deadline passed
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/b.txt", .body = "free"}).status, 204);
    EXPECT_EQ(t.state.locks.size(), 2u);
    EXPECT_EQ(t.state.locks.find(bare(b)), nullptr);
    EXPECT_NE(t.state.locks.find(bare(a)), nullptr);
    // a's refresh: its deadline later than c's, which is then made to pass
    ASSERT_EQ(t({.method = "LOCK", .path = "/dav/a.txt", .if_h = "(<" + bare(a) + ">)", .timeout = "Second-7200"}).status, 200);
    EXPECT_EQ(t.state.locks.find(bare(a))->timeout, 7200);
    const wd::DavLock* lc = t.state.locks.find(bare(c));
    t.state.locks.renew(*lc, lc->timeout, 1);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/c.txt", .body = "free"}).status, 204);
    EXPECT_EQ(t.state.locks.size(), 1u);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/a.txt", .body = "no"}).status, 423);
}

// The index finds the locks of ancestors and under a path: a deep lock
// covers its members, a DELETE of a collection takes the locks under it,
// a MOVE takes the source's and those under the destination it replaces
TEST(WebDavReviewFixes, TheIndexFindsAncestorsAndMembers) {
    Tree t;
    sftp_test::put(*t.fs, "c/d/m.txt", "m");
    sftp_test::put(*t.fs, "c/n.txt", "n");
    sftp_test::put(*t.fs, "cx.txt", "x");   // a sibling whose name begins with the collection's
    auto deep = t({.method = "LOCK", .path = "/dav/c", .body = LockBody});
    ASSERT_EQ(deep.status, 200);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/c/d/m.txt", .body = "no"}).status, 423);
    EXPECT_EQ(t({.method = "PUT", .path = "/dav/cx.txt", .body = "yes"}).status, 204);
    const std::string with = "(" + header(deep, "Lock-Token") + ")";
    ASSERT_EQ(t({.method = "UNLOCK", .path = "/dav/c", .lock_token = header(deep, "Lock-Token")}).status, 204);
    auto m = t({.method = "LOCK", .path = "/dav/c/d/m.txt", .body = LockBody});
    auto n = t({.method = "LOCK", .path = "/dav/c/n.txt", .body = LockBody});
    auto x = t({.method = "LOCK", .path = "/dav/cx.txt", .body = LockBody});
    ASSERT_TRUE(locked(m.status) && locked(n.status) && locked(x.status));
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/c", .body = LockBody}).status, 423);   // locks under it
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/c"}).status, 423);
    const std::string both = "(" + header(m, "Lock-Token") + ") (" + header(n, "Lock-Token") + ")";
    EXPECT_EQ(t({.method = "DELETE", .path = "/dav/c", .if_h = both}).status, 204);
    EXPECT_EQ(t.state.locks.size(), 1u);   // cx.txt's alone
    EXPECT_NE(t.state.locks.find(header(x, "Lock-Token").substr(1, header(x, "Lock-Token").size() - 2)), nullptr);
    (void)with;
}

// The table against a model (the old linear walk over every lock): 20000
// random operations (take, give back, a deadline passed, a refresh) on
// paths of a small tree, where prefixes of each other's names ("a" and
// "ab", "a/b" and "a/b!") meet; after each, the locks that cover a path
// and those under it are the model's, and each client's count is
TEST(WebDavReviewFixes, TheIndexAnswersAsTheWalkOfEveryLock) {
    wd::DavLockTable table;
    std::map<std::string, wd::DavLock> model;
    const char* names[] = {"", "a", "ab", "a/b", "a/b!", "a/b/c", "a/bc", "b", "b/a", "a!"};
    uint64_t seed = 0x9e3779b97f4a7c15ull;
    auto next = [&] {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return seed;
    };
    auto sorted_tokens = [](std::vector<const wd::DavLock*> v) {
        std::vector<std::string> out;
        for (auto* l : v) {
            out.push_back(l->token);
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    int64_t now = 100;
    for (int step = 0; step < 20000; ++step) {
        const uint64_t r = next();
        const std::string root = names[r % 10];
        switch ((r >> 8) % 5) {
            case 0:
            case 1: {
                wd::DavLock l{"urn:t" + std::to_string(step), root, bool((r >> 16) & 1), std::string(), now + int64_t((r >> 20) % 50), 60, std::string(),
                              "c" + std::to_string((r >> 32) % 4)};
                model[l.token] = l;
                table.insert(l);
                break;
            }
            case 2:
                if (!model.empty()) {
                    auto it = std::next(model.begin(), long((r >> 16) % model.size()));
                    table.erase(*table.find(it->first));
                    model.erase(it);
                }
                break;
            case 3:
                now += int64_t((r >> 16) % 8);
                table.expire(now);
                for (auto it = model.begin(); it != model.end();) {
                    it = it->second.expires && it->second.expires < now ? model.erase(it) : std::next(it);
                }
                break;
            default:
                if (!model.empty()) {
                    auto it = std::next(model.begin(), long((r >> 16) % model.size()));
                    const int64_t at = now + int64_t((r >> 24) % 50);
                    table.renew(*table.find(it->first), 30, at);
                    it->second.timeout = 30;
                    it->second.expires = at;
                }
        }
        ASSERT_EQ(table.size(), model.size());
        const std::string rel = names[(r >> 40) % 10];
        std::vector<const wd::DavLock*> covering, inside, want_covering, want_inside;
        table.each_covering(rel, [&](const wd::DavLock& l) {
            covering.push_back(&l);
            return true;
        });
        table.each_inside(rel, [&](const wd::DavLock& l) {
            inside.push_back(&l);
            return true;
        });
        std::map<std::string, size_t> held;
        for (auto& [t, l] : model) {
            if (wd::dav_covers(l, rel)) {
                want_covering.push_back(&l);
            }
            if (wd::dav_inside(l.root, rel)) {
                want_inside.push_back(&l);
            }
            ++held[l.client];
        }
        ASSERT_EQ(sorted_tokens(covering), sorted_tokens(want_covering)) << step << " " << rel;
        ASSERT_EQ(sorted_tokens(inside), sorted_tokens(want_inside)) << step << " " << rel;
        for (int c = 0; c < 4; ++c) {
            const std::string client = "c" + std::to_string(c);
            ASSERT_EQ(table.held_by(client), held[client]);
        }
        for (auto* l : covering) {
            ASSERT_EQ(table.find(l->token)->expires, model[l->token].expires);
        }
    }
}

// What a lock costs the table (plain memory: the table is the server's
// state's std containers, counted by the meter's operator new): per lock the
// map's node (the key and the DavLock: token, root, owner, principal,
// client), the token's two heap copies (45 characters: past the short
// string), the nodes of the two indexes, pointers alone. Derived: a node of
// 208 bytes in the allocator's class of 224, two tokens of 48, two index
// nodes of 48: 416 B a lock, measured in Debug 416.0 B in 5 allocations
// (the two index nodes, 96 B, are this package's; the rest was the old
// table's); bound 512. A root, owner, principal and client of the server's
// usual lengths fit the short strings
TEST(WebDavReviewFixes, MemoryPerLockMemoryLinear) {
    if (!memory_meter::unmanaged_counted()) {
        GTEST_SKIP() << "the program's operator new is not counted in this build";
    }
    auto gen = [](size_t n) {
        return n;
    };
    EXPECT_MEMORY_LINEAR(gen,
                         [](size_t n) {
                             wd::DavLockTable table;
                             for (size_t i = 0; i < n; ++i) {
                                 table.insert(wd::DavLock{wd::dav_new_token(), "d/l" + std::to_string(i), false, "test", 1000 + int64_t(i), 3600, std::string(),
                                                          "a:127.0.0.1"});
                             }
                             return table.size();
                         },
                         memory_linearity::Options{.n = 1000, .peak_per_unit = 512, .allocated_per_unit = 512});
}

// D3: the server and the client are handles: copies one handle, the word
// an atomic keeps gives the same back
TEST(WebDavReviewFixes, ServerAndClientAreHandles) {
    io::fs tree = io::memory_fs();
    dav::server a(tree);
    dav::server other(tree);
    const dav::server b = a;
    EXPECT_TRUE(a == b);
    EXPECT_FALSE(a == other);
    EXPECT_TRUE(sgcl::detail::HandleWord::make<dav::server>(sgcl::detail::HandleWord::word(a)) == a);
    sgcl::atomic<dav::server> shared(a);
    EXPECT_TRUE(shared.load() == a);
    dav::client c("http://127.0.0.1:1/dav");
    dav::client c2("http://127.0.0.1:1/dav");
    EXPECT_TRUE(dav::client(c) == c);
    EXPECT_FALSE(c == c2);
    EXPECT_TRUE(sgcl::detail::HandleWord::make<dav::client>(sgcl::detail::HandleWord::word(c)) == c);
}

// D3 (RULES 11.10): a program's object holding the server whose authorize
// and principal reach back to it: let go, the collector takes the cycle
TEST(WebDavReviewFixes, ACycleThroughAuthorizeAndPrincipalIsCollected) {
    struct Holder {
        optional<dav::server> dav;
        http::server server;
        int asked = 0;
    };
    weak_ptr<Holder> holder_gone;
    off_frame([&] {
        tracked_ptr<Holder> holder = make_tracked<Holder>();
        holder->dav.emplace(io::memory_fs(), dav::server_options{.authorize = [holder](const http::request&) {
                                                                      ++holder->asked;
                                                                      return true;
                                                                  },
                                                                  .principal = [holder](const http::request&) {
                                                                      ++holder->asked;
                                                                      return string("me");
                                                                  }});
        holder->server.route("/", [d = *holder->dav](http::request r, http::response_writer w) { return d.async_serve(r, w); });
        EXPECT_EQ(status_of(holder->server, "GET", "/"), 200);
        EXPECT_EQ(holder->asked, 2);
        holder_gone = holder;
    });
    collector::force_collect(true);
    EXPECT_TRUE(holder_gone.expired());
}

// D4: an empty server (default-constructed) throws logic_error at the
// call, before a task is made; on the old code async_serve's task read the
// null state (SIGSEGV). A moved-from server is the same handle: it serves
TEST(WebDavReviewFixes, AnEmptyServerThrowsLogicError) {
    dav::server empty;
    EXPECT_FALSE(empty);
    EXPECT_TRUE(empty == dav::server());
    http::response_recorder rec;
    try {
        (void)empty.async_serve(http::test_request("GET", "/"), rec.writer());
        ADD_FAILURE() << "an empty server served";
    } catch (const std::logic_error& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::webdav::server: an operation on an empty handle (default-constructed)");
    }
    EXPECT_THROW(empty.close(), std::logic_error);
    io::fs tree = io::memory_fs();
    (void)tree.write_file("f.txt", as_bytes(string("file").as_slice()));
    dav::server a(tree, anyone());
    dav::server b = std::move(a);
    EXPECT_TRUE(a == b);
    EXPECT_EQ(status_of(served(a), "GET", "/f.txt"), 200);
    a.close();
    EXPECT_EQ(status_of(served(b), "GET", "/f.txt"), 503);
}

// D4: every method of an empty client throws logic_error at the call; a
// moved-from client is the same handle and works
TEST(WebDavReviewFixes, AnEmptyClientThrowsLogicError) {
    dav::client e;
    EXPECT_FALSE(e);
    EXPECT_TRUE(e == dav::client());
    const string p("/f.txt");
    EXPECT_THROW((void)e.list(), std::logic_error);
    EXPECT_THROW((void)e.async_list(), std::logic_error);
    EXPECT_THROW((void)e.stat(p), std::logic_error);
    EXPECT_THROW((void)e.async_stat(p), std::logic_error);
    EXPECT_THROW((void)e.read(p), std::logic_error);
    EXPECT_THROW((void)e.async_read(p), std::logic_error);
    EXPECT_THROW((void)e.write(p, p), std::logic_error);
    EXPECT_THROW((void)e.async_write(p, p), std::logic_error);
    EXPECT_THROW((void)e.mkdir(p), std::logic_error);
    EXPECT_THROW((void)e.async_mkdir(p), std::logic_error);
    EXPECT_THROW((void)e.remove(p), std::logic_error);
    EXPECT_THROW((void)e.async_remove(p), std::logic_error);
    EXPECT_THROW((void)e.copy(p, p), std::logic_error);
    EXPECT_THROW((void)e.async_copy(p, p), std::logic_error);
    EXPECT_THROW((void)e.move(p, p), std::logic_error);
    EXPECT_THROW((void)e.async_move(p, p), std::logic_error);
    EXPECT_THROW((void)e.lock(p), std::logic_error);
    EXPECT_THROW((void)e.async_lock(p), std::logic_error);
    EXPECT_THROW((void)e.unlock(p, p), std::logic_error);
    EXPECT_THROW((void)e.async_unlock(p, p), std::logic_error);
    EXPECT_THROW(e.if_token(p), std::logic_error);
    try {
        (void)e.list();
    } catch (const std::logic_error& x) {
        EXPECT_STREQ(x.what(), "sgcl::net::webdav::client: an operation on an empty handle (default-constructed)");
    }
    Site s;
    dav::client a(s.srv.url(), s.srv.client());
    dav::client b = std::move(a);
    EXPECT_TRUE(a == b);
    auto r = a.read(p);
    ASSERT_TRUE(r) << std::string(r.error().message().as_string_view());
    EXPECT_EQ(std::string(r->as_string_view()), "file");
}

// D8: if_token keeps the string it is given (one store of its word) and a
// call on another thread reads it whole: the old token or the new one,
// never a mix. On the old code the client's std::string was written
// without a lock while the other thread's request copied it
TEST(WebDavReviewFixes, TheIfTokenIsReadWholeByAConcurrentCall) {
    io::fs tree = io::memory_fs();
    (void)tree.write_file("f.txt", as_bytes(string("file").as_slice()));
    dav::server d(tree, anyone());
    tracked_ptr<std::atomic<int>> bad = make_tracked<std::atomic<int>>(0);
    tracked_ptr<std::atomic<int>> seen = make_tracked<std::atomic<int>>(0);
    const std::string a = "(<urn:uuid:aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa>) (Not <DAV:no-lock>)";
    const std::string b = "(<urn:uuid:bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb>) (Not <DAV:no-lock>)";
    http::test_server srv([d, bad, seen, a, b](http::request r, http::response_writer w) {
        std::string h(r.header("If").as_string_view());
        if (!h.empty()) {
            ++*seen;
        }
        if (!h.empty() && h != a && h != b) {
            ++*bad;
        }
        return d.async_serve(r, w);
    });
    dav::client c(srv.url(), srv.client());
    const string ta("urn:uuid:aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa");
    const string tb("urn:uuid:bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb");
    c.if_token(ta);
    std::atomic<bool> done{false};
    sgcl::thread setter([c, ta, tb, &done] {
        for (int i = 0; !done.load(); ++i) {
            c.if_token(i % 2 ? ta : tb);
        }
    });
    int answered = 0;
    for (int i = 0; i < 200; ++i) {
        answered += bool(c.stat("/f.txt"));   // counted, not asserted: the setter is joined whatever happens
    }
    done = true;
    setter.join();
    EXPECT_EQ(answered, 200);
    EXPECT_EQ(seen->load(), 200);
    EXPECT_EQ(bad->load(), 0);
    c.if_token(string());
    ASSERT_TRUE(c.stat("/f.txt"));
    EXPECT_EQ(seen->load(), 200);   // empty: no If header
}

// D9 (RULES 3.13): a server made of a root holds its directory's
// descriptor (a dir_fs); close() gives it back at once, without a
// collection. 50 servers made, used and closed leave the count where it
// was (within 4); the old server had no close(): its descriptor went back
// only when the collector swept the server. After close() every request
// is 503; a tree the program gave stays open, the program's
TEST(WebDavReviewFixes, CloseGivesBackTheRootsDescriptor) {
    auto root = sgcl_test::temp_root() / ("sgcl-webdav-close-" + std::to_string(::getpid()));
    std::filesystem::create_directories(root);
    std::ofstream(root / "f.txt") << "file";
    const int before = descriptors();
    {
        vector<dav::server> kept;   // alive through the count: only close() can give their descriptors back
        for (int i = 0; i < 50; ++i) {
            dav::server d(string(root.string()), anyone());
            auto s = served(d);
            EXPECT_EQ(status_of(s, "GET", "/f.txt"), 200);
            d.close();
            d.close();   // again: nothing
            EXPECT_EQ(status_of(s, "GET", "/f.txt"), 503);
            kept.push_back(d);
        }
        EXPECT_LE(descriptors(), before + 4);
    }
    io::fs tree = io::memory_fs();
    (void)tree.write_file("g.txt", as_bytes(string("g").as_slice()));
    dav::server mine(tree, anyone());
    mine.close();
    EXPECT_EQ(status_of(served(mine), "GET", "/g.txt"), 503);
    EXPECT_TRUE(tree.stat("g.txt"));   // the program's tree, open
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

namespace {
    // The hidden entries of a PUT's or a COPY's work (.dav-part-, .dav-aside-) under root
    int hidden_entries(const std::filesystem::path& root) {
        int n = 0;
        std::error_code ec;
        for (auto it = std::filesystem::recursive_directory_iterator(root, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
            n += it->path().filename().string().rfind(".dav-", 0) == 0;
        }
        return n;
    }

    // Waits (a net of 30 s) until the request's hidden work shows under root
    bool work_shows(const std::filesystem::path& root, const std::atomic<int>& status) {
        for (int i = 0; i < 150000 && status.load() == 0; ++i) {
            if (hidden_entries(root) > 0) {
                return true;
            }
            ::usleep(200);
        }
        return false;
    }

    std::filesystem::path fresh_root(const char* name) {
        auto root = sgcl_test::temp_root() / (std::string("sgcl-webdav-") + name + "-" + std::to_string(::getpid()));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        std::filesystem::create_directories(root);
        return root;
    }
}

// Round 1, R1: close() beside requests at work. A request that passed the
// closed test ends its steps on an open tree, and the tree goes when the
// last request at work leaves. On round 0 (8b3014cb1) close() closed the
// tree at once: a PUT of 64 MB (1 MB steps) closed between its steps
// answered 500 and left its hidden part file for good, a COPY's part the
// same. Later requests 503
TEST(WebDavReviewFixes, CloseLetsTheRequestsAtWorkEnd) {
    const auto root = fresh_root("close-work");
    {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        std::atomic<int> status{0};
        sgcl::thread put([s, &status] {
            http::response_recorder rec;
            rec.serve(s, http::test_request("PUT", "/big.bin", std::string(size_t(64) << 20, 'x')));
            status = rec.status();
        });
        const bool shown = work_shows(root, status);
        d.close();
        put.join();
        EXPECT_TRUE(shown);   // closed between the PUT's steps
        EXPECT_EQ(status.load(), 201);
        EXPECT_EQ(hidden_entries(root), 0);
        std::error_code ec;
        EXPECT_EQ(std::filesystem::file_size(root / "big.bin", ec), uint64_t(64) << 20);
        EXPECT_EQ(status_of(s, "GET", "/big.bin"), 503);
    }
    {
        std::filesystem::create_directories(root / "src");
        for (int i = 0; i < 32; ++i) {
            std::ofstream(root / "src" / ("f" + std::to_string(i))) << std::string(size_t(2) << 20, char('a' + i % 26));
        }
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        std::atomic<int> status{0};
        sgcl::thread copy([s, &status] {
            http::request q = http::test_request("COPY", "/src");
            q.set_header("Destination", "/dst");
            http::response_recorder rec;
            rec.serve(s, q);
            status = rec.status();
        });
        const bool shown = work_shows(root, status);
        d.close();
        copy.join();
        EXPECT_TRUE(shown);
        EXPECT_EQ(status.load(), 201);
        EXPECT_EQ(hidden_entries(root), 0);
        int files = 0;
        for (auto& e : std::filesystem::directory_iterator(root / "dst")) {
            files += std::filesystem::file_size(e.path()) == (uint64_t(2) << 20);
        }
        EXPECT_EQ(files, 32);
        EXPECT_EQ(status_of(s, "PROPFIND", "/dst"), 503);
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// RULES 7 (DESIGN 1040): a server made of a root dropped without close()
// gives its directory's descriptor back at the collection that takes it
// (the dir_fs's own), counted around 50 servers made, used and dropped. The
// server starts no task of its own: a request's work runs in its caller's
// task and the blocking pool's job, both ended here
TEST(WebDavReviewFixes, AServerDroppedWithoutCloseIsCollected) {
    const auto root = fresh_root("drop");
    std::ofstream(root / "f.txt") << "file";
    const int before = descriptors();
    off_frame([&] {
        for (int i = 0; i < 50; ++i) {
            dav::server d(string(root.string()), anyone());
            EXPECT_EQ(status_of(served(d), "GET", "/f.txt"), 200);
        }
    });
    sgcl::collector::force_collect(true);
    sgcl::collector::force_collect(true);
    EXPECT_LE(descriptors(), before + 4);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// RULES 7: the root's text reaches the system. A NUL inside is refused by
// io (invalid_path), and the server of such a root answers every request
// with that error's status, 500, making nothing; a separator alone is the
// system's root, served read only here; a relative text is the working
// directory's
TEST(WebDavReviewFixes, TheRootsTextAtItsBoundaries) {
    const auto root = fresh_root("nul");
    const std::string with_nul = root.string() + std::string("/x\0y", 4);
    dav::server nul{string_view(with_nul), anyone()};
    auto s = served(nul);
    EXPECT_EQ(status_of(s, "GET", "/"), 500);   // the tree's error, invalid_path, has no status of its own (dav_status_of: 500)
    EXPECT_EQ(status_of(s, "PUT", "/new.txt", "x"), 500);
    EXPECT_FALSE(std::filesystem::exists(root / "x"));
    EXPECT_FALSE(std::filesystem::exists(root / "new.txt"));
    dav::server slash(string_view("/"), {.read_only = true, .allow_anonymous = true});
    EXPECT_EQ(status_of(served(slash), "GET", "/"), 200);
    EXPECT_EQ(status_of(served(slash), "PUT", "/x.txt", "x"), 403);
    slash.close();
    std::ofstream(root / "here.txt") << "here";
    const auto cwd = std::filesystem::current_path();
    std::filesystem::current_path(root);
    dav::server relative(string_view("."), anyone());
    EXPECT_EQ(status_of(served(relative), "GET", "/here.txt"), 200);
    relative.close();
    std::filesystem::current_path(cwd);
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// RULES 7, a limit at the type's maximum: max_locks_per_client at
// SIZE_MAX leaves the table's own bound (65536) as the only one
TEST(WebDavReviewFixes, TheShareAtTheTypesMaximum) {
    Tree t;
    t.cfg.max_locks_per_client = SIZE_MAX;
    for (int i = 0; i < 2048; ++i) {
        ASSERT_TRUE(locked(t({.method = "LOCK", .path = "/dav/x" + std::to_string(i), .body = LockBody, .principal = "one"}).status)) << i;
    }
    for (size_t i = t.state.locks.size(); i < wd::DavMaxLocks; ++i) {
        std::string token = "urn:uuid:filler-" + std::to_string(i);
        t.state.locks.insert(wd::DavLock{token, "filler" + std::to_string(i), false, std::string(), 0, 0, std::string(), "one"});
    }
    EXPECT_EQ(t({.method = "LOCK", .path = "/dav/past", .body = LockBody, .principal = "one"}).status, 507);
    EXPECT_EQ(t.state.locks.held_by("one"), wd::DavMaxLocks);
}

// --- DESIGN 1045: the short requests of the server's own directory on the worker

namespace {
    // The server's counts of the requests done on the worker and on the blocking pool
    struct Paths {
        uint64_t worker = 0;
        uint64_t pool = 0;

        friend bool operator==(const Paths&, const Paths&) = default;
    };

    Paths paths_of(const dav::server& d) {
        const auto& s = sgcl::detail::HandleWord::word(d);
        return Paths{s->on_worker.load(), s->on_pool.load()};
    }

    // One request with its headers; the recorder's status and its Lock-Token
    struct Answer {
        int status = 0;
        std::string token;
    };

    Answer ask(const http::server& s, const char* method, const char* path, string_view body = {}, const char* field = nullptr, const char* value = nullptr) {
        http::request q = http::test_request(method, path, body);
        if (field) {
            q.set_header(field, value);
        }
        http::response_recorder rec;
        rec.serve(s, q);
        return Answer{rec.status(), std::string(rec.header("Lock-Token").as_string_view())};
    }
}

// LOCK, UNLOCK and OPTIONS of a server made of a root run on the worker
// that serves the request (the tree's lock free): the worker's count goes
// up, the pool's does not; every other method goes to the pool, with the
// same answers as before
TEST(WebDavRequestPath, ShortRequestsOfTheOwnDirectoryRunOnTheWorker) {
    const auto root = fresh_root("short-worker");
    std::ofstream(root / "f.txt") << "file";
    {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        auto lk = ask(s, "LOCK", "/f.txt", LockBody);
        EXPECT_EQ(lk.status, 200);
        ASSERT_FALSE(lk.token.empty());
        EXPECT_EQ(ask(s, "UNLOCK", "/f.txt", {}, "Lock-Token", lk.token.c_str()).status, 204);
        EXPECT_EQ(ask(s, "OPTIONS", "/").status, 200);
        auto fresh = ask(s, "LOCK", "/new.txt", LockBody);   // a new name: an empty file made
        EXPECT_EQ(fresh.status, 201);
        EXPECT_TRUE(std::filesystem::exists(root / "new.txt"));
        EXPECT_EQ(ask(s, "UNLOCK", "/new.txt", {}, "Lock-Token", fresh.token.c_str()).status, 204);
        EXPECT_EQ(paths_of(d), (Paths{5, 0}));
        EXPECT_EQ(ask(s, "GET", "/f.txt").status, 200);
        EXPECT_EQ(ask(s, "PUT", "/g.txt", "g").status, 201);
        EXPECT_EQ(ask(s, "PROPFIND", "/", {}, "Depth", "1").status, 207);
        EXPECT_EQ(ask(s, "MKCOL", "/c").status, 201);
        const std::string patch = R"(<?xml version="1.0" encoding="utf-8"?><D:propertyupdate xmlns:D="DAV:" xmlns:Z="urn:z">)"
                                  R"(<D:set><D:prop><Z:a>1</Z:a></D:prop></D:set></D:propertyupdate>)";
        EXPECT_EQ(ask(s, "PROPPATCH", "/f.txt", patch).status, 207);   // PROPPATCH stays on the pool
        EXPECT_EQ(ask(s, "DELETE", "/g.txt").status, 204);
        EXPECT_EQ(paths_of(d), (Paths{5, 6}));
        d.close();
        EXPECT_EQ(ask(s, "LOCK", "/f.txt", LockBody).status, 503);   // after close(): 503, the tree untouched
        EXPECT_EQ(paths_of(d), (Paths{5, 6}));
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// A LOCK's body is parsed under the tree's lock: on the worker only up to
// DavInlineLockBody (8 KiB), a larger one (up to max_xml_body) on the pool,
// with the same answer. On ee20f948d every LOCK ran on the worker, a body of
// any size parsed there: with the bound's test taken out the larger LOCK
// counts Paths{3, 0} where Paths{2, 1} is expected
TEST(WebDavRequestPath, ALockBodyPastTheBoundGoesToThePool) {
    const auto root = fresh_root("lock-body");
    std::ofstream(root / "f.txt") << "file";
    {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        // an owner of text whose body lands just past the bound, and one at it
        const std::string head = R"(<?xml version="1.0" encoding="utf-8"?><D:lockinfo xmlns:D="DAV:"><D:lockscope><D:exclusive/></D:lockscope>)"
                                 R"(<D:locktype><D:write/></D:locktype><D:owner>)";
        const std::string tail = "</D:owner></D:lockinfo>";
        const size_t room = wd::DavInlineLockBody - head.size() - tail.size();
        // pad the body with whitespace after the owner (the owner itself stays under DavMaxLockOwner)
        const std::string at_bound = head + "o" + tail + std::string(room - 1, ' ');
        ASSERT_EQ(at_bound.size(), wd::DavInlineLockBody);
        auto lk = ask(s, "LOCK", "/f.txt", at_bound);
        EXPECT_EQ(lk.status, 200);
        EXPECT_EQ(ask(s, "UNLOCK", "/f.txt", {}, "Lock-Token", lk.token.c_str()).status, 204);
        EXPECT_EQ(paths_of(d), (Paths{2, 0}));
        const std::string past = at_bound + " ";
        auto big = ask(s, "LOCK", "/f.txt", past);
        EXPECT_EQ(big.status, 200);   // the same answer, from the pool
        EXPECT_FALSE(big.token.empty());
        EXPECT_EQ(paths_of(d), (Paths{2, 1}));
        EXPECT_EQ(ask(s, "UNLOCK", "/f.txt", {}, "Lock-Token", big.token.c_str()).status, 204);
        EXPECT_EQ(paths_of(d), (Paths{3, 1}));
        d.close();
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// The two path counters are written by different threads (the workers, the
// pool's) on every request: each lies on a cache line of its own, apart from
// the settings every request reads (RULES 6). On ee20f948d both shared one
// line with cfg.authorize and cfg.principal
TEST(WebDavRequestPath, TheCountersLieOnLinesOfTheirOwn) {
    io::fs tree = io::memory_fs();
    dav::server d(tree, anyone());
    const auto& st = *sgcl::detail::HandleWord::word(d);
    const auto line = [](const void* p) { return reinterpret_cast<uintptr_t>(p) / sgcl::config::cache_line_size; };
    const auto last = [](const auto& field) { return reinterpret_cast<const char*>(&field) + sizeof(field) - 1; };
    EXPECT_NE(line(&st.on_worker), line(&st.on_pool));
    EXPECT_NE(line(&st.on_worker), line(last(st.cfg)));
    EXPECT_NE(line(&st.on_pool), line(last(st.cfg)));
    EXPECT_GT(line(&st.on_worker), line(last(st.cfg)));
    // DESIGN 1085 (B2): the count of the requests at work, written twice by
    // every request, on a line apart from own_tree and closed, which every
    // request reads, and from the tree's state. On abe5693bd it lay between
    // closed and tree_released, at offset 32 of the state (closed at 24,
    // tree_released at 40): their line, unless a line began between them
    for (const void* other : {static_cast<const void*>(&st.own_tree), static_cast<const void*>(last(st.own_tree)), static_cast<const void*>(&st.closed),
                              static_cast<const void*>(&st.tree_released), static_cast<const void*>(&st.dav)}) {
        EXPECT_NE(line(&st.working), line(other));
        EXPECT_NE(line(last(st.working)), line(other));
    }
}

// A tree the program gave (here in memory) may block in any call: its
// requests go to the pool, the short ones too
TEST(WebDavRequestPath, AProgramsTreeKeepsThePool) {
    io::fs tree = io::memory_fs();
    (void)tree.write_file("f.txt", as_bytes(string("f").as_slice()));
    dav::server d(tree, anyone());
    auto s = served(d);
    auto lk = ask(s, "LOCK", "/f.txt", LockBody);
    EXPECT_EQ(lk.status, 200);
    EXPECT_EQ(ask(s, "UNLOCK", "/f.txt", {}, "Lock-Token", lk.token.c_str()).status, 204);
    EXPECT_EQ(ask(s, "OPTIONS", "/").status, 200);
    EXPECT_EQ(paths_of(d), (Paths{0, 3}));
}

// The worker never waits for the tree: a LOCK that finds the tree's lock
// held (as a pool job holds it) goes to the pool and is answered when the
// holder lets go; none is done on the worker meanwhile
TEST(WebDavRequestPath, AShortRequestFindingTheLockTakenGoesToThePool) {
    const auto root = fresh_root("short-taken");
    std::ofstream(root / "f.txt") << "file";
    {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        auto& lock = sgcl::detail::HandleWord::word(d)->dav.lock;
        lock.lock();   // the tree's lock, held as a job of the pool holds it
        std::atomic<int> status{0};
        sgcl::thread locker([s, &status] {
            status = ask(s, "LOCK", "/f.txt", LockBody).status;
        });
        // the request reached the pool (counted before its job waits for the lock); a net of 30 s
        for (int i = 0; i < 150000 && paths_of(d).pool == 0; ++i) {
            ::usleep(200);
        }
        EXPECT_EQ(paths_of(d), (Paths{0, 1}));
        EXPECT_EQ(status.load(), 0);   // waiting for the lock, on the pool
        lock.unlock();
        locker.join();
        EXPECT_EQ(status.load(), 200);
        EXPECT_EQ(paths_of(d), (Paths{0, 1}));
        EXPECT_EQ(ask(s, "OPTIONS", "/").status, 200);   // the lock free again: on the worker
        EXPECT_EQ(paths_of(d), (Paths{1, 1}));
        d.close();   // pitfall 17: the root's descriptor given back here, not at a collection
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// The tree's lock taken without a wait only when nobody holds it: held, a
// try fails and the holder keeps it; free, the try takes it
TEST(WebDavRequestPath, TheTreesLockIsTriedWithoutAWait) {
    wd::DavFairLock lock;
    EXPECT_TRUE(lock.try_lock());
    EXPECT_FALSE(lock.try_lock());   // held
    lock.unlock();
    lock.lock();
    EXPECT_FALSE(lock.try_lock());
    lock.unlock();
    EXPECT_TRUE(lock.try_lock());
    lock.unlock();
}

// close() while requests are done on the worker: each request answers as
// a whole (a lock taken and given back, or 503 after the close), none
// fails half-way (500), and the directory's descriptor goes back when the
// last request at work leaves, without a collection
TEST(WebDavRequestPath, CloseDuringTheWorkersRequests) {
    const auto root = fresh_root("close-worker");
    std::ofstream(root / "f.txt") << "file";
    const int before = descriptors();
    for (int round = 0; round < 8; ++round) {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        std::atomic<int> bad{0};
        std::atomic<int> done{0};
        vector<sgcl::thread> clients;
        for (int c = 0; c < 4; ++c) {
            clients.push_back(sgcl::thread([s, c, &bad, &done] {
                const std::string path = "/f" + std::to_string(c) + ".txt";
                for (;;) {
                    auto lk = ask(s, "LOCK", path.c_str(), LockBody);
                    if (lk.status == 503) {
                        break;
                    }
                    if (lk.status != 200 && lk.status != 201) {
                        ++bad;
                        break;
                    }
                    const int un = ask(s, "UNLOCK", path.c_str(), {}, "Lock-Token", lk.token.c_str()).status;
                    if (un == 503) {
                        break;   // closed between the two: the lock goes with the server
                    }
                    if (un != 204) {
                        ++bad;
                        break;
                    }
                    ++done;
                }
            }));
        }
        // some requests done on the worker before the close; a net of 30 s
        for (int i = 0; i < 150000 && paths_of(d).worker < 64; ++i) {
            ::usleep(200);
        }
        d.close();
        for (auto& t : clients) {
            t.join();
        }
        EXPECT_GE(paths_of(d).worker, 64u);
        EXPECT_EQ(bad.load(), 0);
        EXPECT_GT(done.load(), 0);
        EXPECT_LE(descriptors(), before + 4);   // the directory closed by the last one out
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}

// DESIGN 1085 (B3, the review of 1045): a COPY of a deep tree gives the
// tree's lock up between its steps (dav_yield), and a stream of OPTIONS,
// each a short request of the server's own directory that the worker tries
// first, is answered while the COPY runs: an OPTIONS that finds the lock
// held goes to the pool and takes its turn at the COPY's next step, never
// waiting on the worker and never for the COPY's end. The first OPTIONS is
// ordered by the lock's own turns alone (DavFairLock::queued): the test
// holds the lock until the COPY and that OPTIONS wait for it, then a helper
// thread queues behind them before the test lets go; the COPY takes one
// step and yields, the OPTIONS is answered, the helper takes the lock and
// the COPY's next turn waits behind it, so the OPTIONS is seen answered
// while the COPY has not (the review of 1085, F2: no read races the COPY's
// remaining steps). Of the stream that follows, one request at a time,
// every OPTIONS sent while the COPY ran is answered while it runs, but for
// the one in flight at its end. Counted by the paths (on_worker, on_pool)
// and by the copy's answer, never by time. Every hold and thread is ended
// by a guard, so a failed ASSERT neither blocks the COPY nor leaves a
// joinable thread
TEST(WebDavRequestPath, OptionsAnswerWhileAYieldingCopyRuns) {
    const auto root = fresh_root("copy-options");
    // eight levels of eight one-byte files and a directory: about 140 steps,
    // each ending in dav_yield
    std::filesystem::path dir = root / "src";
    for (int level = 0; level < 8; ++level) {
        std::filesystem::create_directories(dir);
        for (int i = 0; i < 8; ++i) {
            std::ofstream(dir / ("f" + std::to_string(i))) << char('a' + i);
        }
        dir /= "d";
    }
    {
        dav::server d(string(root.string()), anyone());
        auto s = served(d);
        auto& lock = sgcl::detail::HandleWord::word(d)->dav.lock;
        std::atomic<int> copied{0};
        std::atomic<int> first{0};
        std::atomic<bool> helper_holds{false};
        std::atomic<bool> helper_release{false};
        int sent_during = 0;
        int answered_during = 0;
        int answered = 0;
        int bad = 0;
        std::optional<sgcl::thread> copy, options, helper;
        // the test's hold and the helper's ended, then every thread joined,
        // on every way out of this scope
        struct Ending {
            std::remove_reference_t<decltype(lock)>& lock;
            std::atomic<bool>& helper_release;
            std::optional<sgcl::thread>* threads[3];
            bool held = true;

            void unlock() {
                if (held) {
                    held = false;
                    lock.unlock();
                }
            }

            ~Ending() {
                unlock();
                helper_release = true;
                for (auto* t : threads) {
                    if (*t && (*t)->joinable()) {
                        (*t)->join();
                    }
                }
            }
        } ending{lock, helper_release, {&copy, &options, &helper}};
        lock.lock();   // held until the COPY and the first OPTIONS wait for it
        copy.emplace([s, &copied] {
            http::request q = http::test_request("COPY", "/src");
            q.set_header("Destination", "/dst");
            http::response_recorder rec;
            rec.serve(s, q);
            copied = rec.status();
        });
        // the COPY's turn taken behind the test's hold; a net of 30 s
        for (int i = 0; i < 150000 && lock.queued() < 2; ++i) {
            ::usleep(200);
        }
        ASSERT_EQ(lock.queued(), 2u);
        options.emplace([s, &copied, &first, &helper_release, &sent_during, &answered_during, &answered, &bad] {
            first = ask(s, "OPTIONS", "/").status;
            for (int i = 0; i < 150000 && !helper_release.load(); ++i) {   // the stream once the test has looked
                ::usleep(200);
            }
            // the stream: one OPTIONS at a time until the COPY has answered
            for (int n = 0; n < 1000000 && copied.load() == 0; ++n) {
                const bool during = copied.load() == 0;
                const int status = ask(s, "OPTIONS", "/").status;
                sent_during += during;
                answered_during += during && copied.load() == 0;
                ++answered;
                bad += status != 200;
            }
        });
        for (int i = 0; i < 150000 && lock.queued() < 3; ++i) {
            ::usleep(200);
        }
        ASSERT_EQ(lock.queued(), 3u);   // the first OPTIONS waits behind the COPY
        EXPECT_EQ(paths_of(d), (Paths{0, 2}));   // the COPY and that OPTIONS on the pool, the worker never waiting
        helper.emplace([&lock, &helper_holds, &helper_release] {
            lock.lock();   // the turn after the first OPTIONS: the COPY's next step waits behind it
            helper_holds = true;
            for (int i = 0; i < 150000 && !helper_release.load(); ++i) {
                ::usleep(200);
            }
            lock.unlock();
        });
        for (int i = 0; i < 150000 && lock.queued() < 4; ++i) {
            ::usleep(200);
        }
        ASSERT_EQ(lock.queued(), 4u);   // the helper waits behind the first OPTIONS
        ending.unlock();
        for (int i = 0; i < 150000 && !(helper_holds.load() && first.load() != 0); ++i) {
            ::usleep(200);
        }
        ASSERT_TRUE(helper_holds.load());
        EXPECT_EQ(first.load(), 200);   // answered at the COPY's first yield
        EXPECT_EQ(copied.load(), 0);    // while the COPY waits behind the helper
        helper_release = true;
        helper->join();
        copy->join();
        options->join();
        EXPECT_EQ(copied.load(), 201);
        EXPECT_EQ(bad, 0);
        EXPECT_GE(answered_during, sent_during - 1);   // all but the one in flight at the COPY's end
        const Paths p = paths_of(d);
        EXPECT_EQ(p.worker + p.pool, uint64_t(2 + answered));   // every OPTIONS done once, on one path
        EXPECT_EQ(std::filesystem::exists(root / "dst" / "d" / "d" / "d" / "d" / "d" / "d" / "d" / "f7"), true);
        d.close();
    }
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
}
