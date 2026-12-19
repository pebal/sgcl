//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav::client's requests (RFC 4918) read by an independent server:
// golang.org/x/net/webdav of the Go module cache (v0.61.0), run, never read,
// through a helper of the test's own (go_webdav/main.go) serving a directory
// of the test's, so what each request did is read from the directory itself
// and from the package's own line per request (the path as it decoded it,
// Depth, If, Lock-Token, Destination, Overwrite). PROPFIND at depth 0 and 1,
// PUT, GET, MKCOL, COPY, MOVE (overwriting and not), DELETE, LOCK and UNLOCK
// with the lock token presented on the writes between (If, §10.4), and
// names that need escaping in a path and in Destination (a space, '%', '#',
// '?', '+', '&', ';', text past ASCII). The helper runs under the time cap
// of tests/common/capped_run.h; skipped, with the reason, where go or the
// module is absent.
#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/net/go_module.h>
#include <tests/net/helper_process.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    std::string slurp(const std::filesystem::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    // The package's lines of the requests, read until the one that names
    // `method`: what the server read of the last request
    std::string request_line(test_helpers::helper_process& p, const std::string& method) {
        std::string line;
        while (p.read_line(line)) {
            if (line.rfind("req " + method + " ", 0) == 0) {
                return line;
            }
        }
        return {};
    }
}

TEST(WebDavGoServer_Tests, EveryRequestAgainstThePackagesServer) {
    std::string why;
    const std::string go = go_module::build("tests/net/webdav/go_webdav/main.go", "go_webdav", "\tgolang.org/x/net v0.61.0\n", &why);
    if (go.empty()) {
        GTEST_SKIP() << "golang.org/x/net/webdav not available: " << why;
    }
    const std::filesystem::path root = sgcl_test::scratch_dir("go_webdav_root");
    const go_module::cap_clock cap{"go_webdav", 120};
    test_helpers::helper_process p("'" + go + "' '" + root.string() + "'", cap.seconds);
    ASSERT_TRUE(p);
    const int port = p.read_port();
    ASSERT_GT(port, 0) << cap.note();
    http::client direct;
    direct.proxy = http::proxy();
    dav::client c(sgcl::string("http://127.0.0.1:" + std::to_string(port) + "/dav/"), direct);
    // MKCOL
    ASSERT_TRUE(c.mkdir("/docs"));
    std::string mkcol = request_line(p, "MKCOL");
    EXPECT_EQ(mkcol.rfind("req MKCOL \"/dav/docs", 0), 0u) << mkcol;
    EXPECT_NE(mkcol.find("error=\"none\""), std::string::npos) << mkcol;
    EXPECT_TRUE(std::filesystem::is_directory(root / "docs"));
    // PUT of a name that needs escaping: the package decodes it to the name
    const std::string odd = "a b%#?+&;ü.txt";
    ASSERT_TRUE(c.write(sgcl::string("/docs/" + odd), "hello"));
    std::string put = request_line(p, "PUT");
    EXPECT_NE(put.find("\"/dav/docs/" + odd + "\""), std::string::npos) << put;
    EXPECT_EQ(slurp(root / "docs" / odd), "hello");
    // GET
    auto got = c.read(sgcl::string("/docs/" + odd));
    ASSERT_TRUE(got) << str(got.error().message());
    EXPECT_EQ(str(*got), "hello");
    // PROPFIND at depth 0 (stat) and 1 (list): the names read back decoded
    auto st = c.stat(sgcl::string("/docs/" + odd));
    ASSERT_TRUE(st) << str(st.error().message());
    EXPECT_EQ(str(st->path), "/docs/" + odd);
    EXPECT_FALSE(st->collection);
    EXPECT_EQ(st->size, 5u);
    EXPECT_NE(request_line(p, "PROPFIND").find("depth=\"0\""), std::string::npos);
    auto ls = c.list("/docs");
    ASSERT_TRUE(ls) << str(ls.error().message());
    std::vector<std::string> names;
    for (const auto& r : *ls) {
        names.push_back(str(r.path));
    }
    EXPECT_EQ(names, (std::vector<std::string>{"/docs/" + odd})) << ::testing::PrintToString(names);
    EXPECT_NE(request_line(p, "PROPFIND").find("depth=\"1\""), std::string::npos);
    auto missing = c.stat("/docs/none.txt");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), std::errc::no_such_file_or_directory);
    // COPY to a name of escapes, then over it without overwriting: refused
    const std::string other = "copy #2 ü.txt";
    ASSERT_TRUE(c.copy(sgcl::string("/docs/" + odd), sgcl::string("/docs/" + other)));
    std::string copy = request_line(p, "COPY");
    EXPECT_NE(copy.find("error=\"none\""), std::string::npos) << copy;
    EXPECT_NE(copy.find("overwrite=\"T\""), std::string::npos) << copy;
    EXPECT_EQ(slurp(root / "docs" / other), "hello");
    auto again = c.copy(sgcl::string("/docs/" + odd), sgcl::string("/docs/" + other), false);
    ASSERT_FALSE(again);
    EXPECT_EQ(again.error().code(), std::errc::file_exists) << str(again.error().message());
    EXPECT_NE(request_line(p, "COPY").find("overwrite=\"F\""), std::string::npos);
    // MOVE out of the collection
    ASSERT_TRUE(c.move(sgcl::string("/docs/" + other), sgcl::string("/moved ü.txt")));
    EXPECT_NE(request_line(p, "MOVE").find("error=\"none\""), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(root / "docs" / other));
    EXPECT_EQ(slurp(root / "moved ü.txt"), "hello");
    // LOCK: a write without the token refused (423, EBUSY), with it taken;
    // UNLOCK with the token
    auto token = c.lock(sgcl::string("/docs/" + odd), std::chrono::minutes(5));
    ASSERT_TRUE(token) << str(token.error().message());
    EXPECT_FALSE(token->empty());
    EXPECT_NE(request_line(p, "LOCK").find("error=\"none\""), std::string::npos);
    auto locked = c.write(sgcl::string("/docs/" + odd), "not taken");
    ASSERT_FALSE(locked);
    EXPECT_EQ(locked.error().code(), std::errc::device_or_resource_busy) << str(locked.error().message());
    (void)request_line(p, "PUT");
    c.if_token(*token);
    ASSERT_TRUE(c.write(sgcl::string("/docs/" + odd), "with the token"));
    std::string with = request_line(p, "PUT");
    EXPECT_NE(with.find(str(*token)), std::string::npos) << with;   // the If header carries it
    EXPECT_EQ(slurp(root / "docs" / odd), "with the token");
    ASSERT_TRUE(c.unlock(sgcl::string("/docs/" + odd), *token));
    std::string unlock = request_line(p, "UNLOCK");
    EXPECT_NE(unlock.find("lock=\"<" + str(*token) + ">\""), std::string::npos) << unlock;
    EXPECT_NE(unlock.find("error=\"none\""), std::string::npos) << unlock;
    c.if_token("");
    ASSERT_TRUE(c.write(sgcl::string("/docs/" + odd), "unlocked"));
    EXPECT_EQ(slurp(root / "docs" / odd), "unlocked");
    // DELETE of the collection with what it holds
    ASSERT_TRUE(c.remove("/docs"));
    EXPECT_NE(request_line(p, "DELETE").find("error=\"none\""), std::string::npos);
    EXPECT_FALSE(std::filesystem::exists(root / "docs"));
    c.close();
    std::printf("[ webdav go ] dropped queries: %d\n", cap.dropped());
    EXPECT_EQ(cap.dropped(), 0) << cap.note();
}
