//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::webdav: the audit's package P10b (net-msg 3, 8, 14, 18, 19, 20, 31)
// through HTTP, with the options every version of the server has, so that
// this file also builds against the server before the package and shows
// each case failing there. A GET of 200 MB streamed a block at a time (the
// managed bytes it takes while the client does not read, its file's handle
// closed when the client goes away); Range (206, 416, several ranges, HEAD,
// If-Range); a PROPFIND and a GET answered while a long COPY or PUT gives
// the lock up, a PUT into the COPY's destination refused meanwhile (423) and
// a GET during a PUT seeing the old file whole; lock tokens of RFC 4122;
// paths outside the prefix (404) and Destinations outside it (502); COPY's
// Depth; dead properties that follow MOVE, COPY and DELETE of a collection;
// the If header (state tokens, Not, entity tags, one that does not read);
// lockroot under the prefix; a MOVE whose rename fails keeping the
// destination; the client's credentials cut at the authority's last '@' and
// its if_token on a path the lock does not cover. The cases that need the
// package's options are in audit_options.cpp.
#include <tests/types.h>
#include <tests/common/eventually.h>
#include <tests/common/temp_dir.h>
#include <src/net/sftp/detail/protocol.h>
#include <tests/net/sftp/tree_helpers.h>
#include <sgcl/net/http.h>
#include <sgcl/net/webdav.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <regex>
#include <string>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace dav = sgcl::net::webdav;
    namespace http = sgcl::net::http;
    namespace wd = sgcl::net::webdav::detail;
    namespace sd = sgcl::net::sftp::detail;

    std::string str(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // The managed bytes of the live buffers (strings' and vectors'), after
    // a full cycle (as tests/net/http/limits.cpp)
    size_t buffer_bytes() {
        collector::force_collect(true);
        size_t n = 0;
        for (auto& s : collector::get_type_statistics()) {
            if (s.buffers) {
                n += s.live_bytes;
            }
        }
        return n;
    }

    // A tree in memory behind calls a test may change (an io::fs of the
    // test's, DESIGN 625: sftp_test::TreeHooks)
    using ForwardFs = sftp_test::TreeHooks;

    // A file of 200 MB that is nowhere: "big.bin", its bytes made as they
    // are read (byte i is i * 131 + 7); the handles of it open counted
    struct BigFs : ForwardFs {
    public:
        using families = sgcl::families<io::family::closer>;

        static constexpr uint64_t Size = uint64_t(200) << 20;
        std::atomic<int> open_big{0};

        static uint8_t at(uint64_t i) {
            return uint8_t(i * 131 + 7);
        }

        struct BigFile final : io::detail::FsFileState {
        public:
            using families = sgcl::families<io::family::closer>;

            BigFile(std::atomic<int>* open) noexcept
            : FsFileState(sgcl::string("big.bin"))
            , open(open) {
            }

            expected<size_t, io::error> read_at(span<byte> b, uint64_t offset) override {
                const size_t got = offset >= Size ? 0 : size_t(std::min<uint64_t>(b.size(), Size - offset));
                for (size_t i = 0; i < got; ++i) {
                    b.data()[i] = byte(at(offset + i));
                }
                return got;
            }
            expected<size_t, io::error> write_at(span<const byte>, uint64_t) override {
                return io::detail::fs_fail(std::errc::bad_file_descriptor, "write_at", name);
            }
            expected<io::file_info, io::error> stat() override {
                io::file_info i;
                i.name = sgcl::string("big.bin");
                i.size = Size;
                i.type = io::file_type::regular;
                i.mode = io::permissions(0644);
                i.modified = io::file_time(std::chrono::seconds(1700000000));
                i.accessed = i.modified;
                return i;
            }
            expected<void, io::error> set_info(const io::info_change&) override {
                return io::detail::fs_fail(std::errc::read_only_file_system, "set_info", name);
            }
            expected<void, io::error> sync() override {
                return {};
            }
            expected<void, io::error> close() override {
                if (!closed) {
                    closed = true;
                    --*open;
                }
                return {};
            }

            std::atomic<int>* open;   // the BigFs's count: the tree lives while the server does
            bool closed = false;
        };

        info lstat(const S& n) override {
            if (n.as_string_view() != "big.bin") {
                return ForwardFs::lstat(n);
            }
            return BigFile(nullptr).stat();
        }
        info stat(const S& n) override {
            return lstat(n);
        }
        expected<io::fs_file, io::error> open_file(const S& n, const io::open_mode& m) override {
            if (n.as_string_view() != "big.bin") {
                return ForwardFs::open_file(n, m);
            }
            ++open_big;
            return sftp_test::file_of<BigFile>(&open_big);
        }
    };

    // A tree whose writes take their time (a slow disk): a long COPY or PUT
    struct SlowFs : ForwardFs {
        std::atomic<int> per_write_ms{10};
        std::atomic<int> writes{0};

        struct SlowFile final : sftp_test::ForwardFile {
            SlowFile(io::fs_file f, const sgcl::string& n, SlowFs* t) noexcept
            : ForwardFile(std::move(f), n)
            , tree(t) {
            }

            expected<size_t, io::error> write_at(span<const byte> d, uint64_t off) override {
                ++tree->writes;
                std::this_thread::sleep_for(std::chrono::milliseconds(tree->per_write_ms.load()));
                return ForwardFile::write_at(d, off);
            }

            SlowFs* tree;   // lives while the server does
        };

        expected<io::fs_file, io::error> open_file(const S& n, const io::open_mode& m) override {
            auto f = ForwardFs::open_file(n, m);
            if (!f) {
                return f;
            }
            return sftp_test::file_of<SlowFile>(*f, n, this);
        }
    };

    // A tree whose rename of one path fails (a disk that refuses it)
    struct FailFs : ForwardFs {
        std::string refuse;

        done rename(const S& from, const S& to, bool replace) override {
            if (from.as_string_view() == refuse) {
                return io::detail::fs_fail(std::errc::io_error, "rename", from);
            }
            return ForwardFs::rename(from, to, replace);
        }
    };

    // A server served over HTTP: under /dav, or every path to it ("/")
    struct Served {
        dav::server dav;
        http::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit Served(dav::server d, bool everything = false)
        : dav(d) {
            if (everything) {
                srv.route("/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
            } else {
                srv.route("/dav/", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
                srv.route("/dav", [d](http::request r, http::response_writer w) { return d.async_serve(r, w); });
            }
            listener = net::tcp::listen("127.0.0.1:0").value();
            serving = async::spawn(srv.async_serve(listener));
        }

        ~Served() {
            srv.close();
            (void)serving.wait();
            dav.close();   // pitfall 17: a server made of a root gives its directory's descriptor back here, not at a collection
        }

        std::string base() const {
            return "http://127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // A directory on disk for a server of it
    struct TempTree {
        std::filesystem::path root;

        TempTree() {
            root = sgcl_test::temp_root() / ("sgcl-webdav-audit-" + std::to_string(::getpid()) + "-" + std::to_string(std::rand()));
            std::filesystem::create_directories(root);
            std::ofstream(root / "hello.txt") << "hello, world";
        }

        ~TempTree() {
            std::error_code e;
            std::filesystem::remove_all(root, e);
        }
    };

    struct Reply {
        int status = 0;
        std::string body;
        std::map<std::string, std::string> headers;
    };

    // A request by hand: its status, body and the headers asked for
    Reply send(const std::string& base, const char* method, const std::string& path, const std::string& body = "",
               std::vector<std::pair<std::string, std::string>> headers = {}, std::vector<std::string> want = {}) {
        http::request r{sgcl::string(method), sgcl::string(base + path)};
        for (auto& [k, v] : headers) {
            r.set_header(sgcl::string(k), sgcl::string(v));
        }
        if (!body.empty()) {
            r.set_body(sgcl::string(body));
        }
        Reply out;
        auto res = http::client().send(r);
        if (!res) {
            out.body = str(res.error().message());
            return out;
        }
        out.status = res->status();
        out.body = str(res->text().value_or(sgcl::string()));
        for (auto& w : want) {
            out.headers[w] = str(res->header(sgcl::string(w)));
        }
        return out;
    }

    // The same in a task, for a request that runs while the test makes others
    async::task<int> send_async(std::string url, std::string method, std::string body, std::vector<std::pair<std::string, std::string>> headers = {}) {
        http::request r{sgcl::string(method), sgcl::string(url)};
        for (auto& [k, v] : headers) {
            r.set_header(sgcl::string(k), sgcl::string(v));
        }
        if (!body.empty()) {
            r.set_body(sgcl::string(body));
        }
        http::client hc;
        auto res = co_await hc.async_send(r);
        if (!res) {
            co_return 0;
        }
        (void)co_await res->async_text();
        co_return res->status();
    }

    std::string proppatch(const std::string& value) {
        return R"(<?xml version="1.0"?><D:propertyupdate xmlns:D="DAV:" xmlns:x="urn:example"><D:set><D:prop><x:color>)" + value +
               R"(</x:color></D:prop></D:set></D:propertyupdate>)";
    }

    const std::string PropfindColor = R"(<?xml version="1.0"?><D:propfind xmlns:D="DAV:"><D:prop><x:color xmlns:x="urn:example"/></D:prop></D:propfind>)";

    const std::string LockBody = R"(<?xml version="1.0" encoding="utf-8"?><D:lockinfo xmlns:D="DAV:"><D:lockscope><D:exclusive/></D:lockscope>)"
                                 R"(<D:locktype><D:write/></D:locktype><D:owner>test</D:owner></D:lockinfo>)";
}

// A GET of 200 MB (net-msg 3): the file read and sent a block at a time,
// so that a client that reads nothing leaves the server holding one block
// of it, not the file; its length declared; its handle closed when the
// client goes away. Before: the whole file read into memory and written
// into the response under the server's lock
TEST(WebDavAudit, AGetIsStreamed) {
    tracked_ptr<BigFs> fs = make_tracked<BigFs>();
    Served s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .allow_anonymous = true}));
    const size_t before = buffer_bytes();
    auto c = net::tcp::connect(s.listener.local_endpoint());
    ASSERT_TRUE(c);
    ASSERT_TRUE(c->write(sgcl::string("GET /dav/big.bin HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n")));
    std::string got;
    std::vector<char> buf(16384);
    size_t head_end = std::string::npos;
    while (head_end == std::string::npos || got.size() < head_end + 4 + 4096) {
        auto r = c->read(span<byte>(reinterpret_cast<byte*>(buf.data()), buf.size()));
        ASSERT_TRUE(r && *r > 0);
        got.append(buf.data(), *r);
        head_end = got.find("\r\n\r\n");
    }
    const std::string head = got.substr(0, head_end);
    EXPECT_NE(head.find("200"), std::string::npos) << head;
    EXPECT_NE(head.find("Content-Length: 209715200"), std::string::npos) << head;
    EXPECT_NE(head.find("Accept-Ranges: bytes"), std::string::npos) << head;
    for (size_t i = 0; i < 4096; ++i) {
        ASSERT_EQ(uint8_t(got[head_end + 4 + i]), BigFs::at(i)) << i;
    }
    std::this_thread::sleep_for(300ms);   // the server writes until the socket is full, then waits
    const size_t now_bytes = buffer_bytes();
    const size_t during = now_bytes > before ? now_bytes - before : 0;
    EXPECT_LT(during, size_t(1) << 20) << "a GET of 200 MB nobody reads holds " << during << " managed bytes";
    EXPECT_EQ(fs->open_big.load(), 1);
    (void)c->close();
    // the handle closed when the client went away (waited for within the
    // hang net, RULES tests under load: 5 s was short of it)
    EXPECT_TRUE(test_wait::eventually([fs] { return fs->open_big.load() == 0; })) << fs->open_big.load();
}

// Range (RFC 9110 §14, net-msg 3): one range 206 with its Content-Range, a
// suffix range, a range past the end 416 with "bytes */size", several
// ranges and a HEAD the whole file, an If-Range of another validator the
// whole file, an If-Range of the file's ETag the range
TEST(WebDavAudit, Ranges) {
    TempTree t;
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    auto first = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=0-4"}}, {"Content-Range", "Accept-Ranges", "ETag"});
    EXPECT_EQ(first.status, 206);
    EXPECT_EQ(first.body, "hello");
    EXPECT_EQ(first.headers["Content-Range"], "bytes 0-4/12");
    EXPECT_EQ(first.headers["Accept-Ranges"], "bytes");
    const std::string etag = first.headers["ETag"];
    ASSERT_FALSE(etag.empty());
    auto suffix = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=-5"}});
    EXPECT_EQ(suffix.status, 206);
    EXPECT_EQ(suffix.body, "world");
    auto past = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=20-30"}}, {"Content-Range"});
    EXPECT_EQ(past.status, 416);
    EXPECT_EQ(past.headers["Content-Range"], "bytes */12");
    auto several = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=0-1,4-5"}});
    EXPECT_EQ(several.status, 200);
    EXPECT_EQ(several.body, "hello, world");
    auto other = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=0-4"}, {"If-Range", "\"another\""}});
    EXPECT_EQ(other.status, 200);
    EXPECT_EQ(other.body, "hello, world");
    auto same = send(b, "GET", "/dav/hello.txt", "", {{"Range", "bytes=7-11"}, {"If-Range", etag}});
    EXPECT_EQ(same.status, 206);
    EXPECT_EQ(same.body, "world");
    auto head = send(b, "HEAD", "/dav/hello.txt", "", {{"Range", "bytes=0-4"}}, {"Content-Range"});
    EXPECT_EQ(head.status, 200);   // a HEAD's Range ignored (§14.2)
    EXPECT_EQ(head.headers["Content-Range"], "");
}

// The lock is given up between the steps of a long COPY and PUT (net-msg
// 8): a PROPFIND and a GET are answered meanwhile, a PUT into the COPY's
// destination is refused (423) instead of mixing into it, and a GET during
// a PUT sees the old file whole. Before: one lock for the whole request
TEST(WebDavAudit, RequestsGoOnDuringALongCopyAndPut) {
    tracked_ptr<SlowFs> fs = make_tracked<SlowFs>();
    sftp_test::put(fs->in, "src/big.bin", std::string(size_t(8) << 20, 'c'));   // 128 blocks of 64 KB
    sftp_test::put(fs->in, "dst/old.txt", "the destination before");
    sftp_test::put(fs->in, "small.txt", "v1");
    Served s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    // 30 ms a write: the COPY's 128 writes take 3.8 s. Whether the PROPFIND
    // waited for the whole COPY is what it counted then, not the clock
    // (RULES, tests under load; the bound was 500 ms of 1.3 s): the
    // lock is held for one write at a time (30 ms), so the answer comes
    // with writes left unless the machine stalled for most of 3.8 s
    fs->per_write_ms = 30;
    auto copying = async::spawn(send_async(b + "/dav/src", "COPY", "", {{"Destination", b + "/dav/dst"}}));
    for (auto start = std::chrono::steady_clock::now(); fs->writes.load() < 2 && std::chrono::steady_clock::now() - start < 30s;) {
        std::this_thread::sleep_for(2ms);
    }
    ASSERT_GE(fs->writes.load(), 2) << "the copy did not start";
    auto pf = send(b, "PROPFIND", "/dav/small.txt", "", {{"Depth", "0"}});
    EXPECT_EQ(pf.status, 207);
    EXPECT_LT(fs->writes.load(), 128) << "a PROPFIND waited for the whole COPY";
    EXPECT_EQ(send(b, "GET", "/dav/small.txt").body, "v1");
    EXPECT_EQ(send(b, "PUT", "/dav/dst/new.txt", "mixed").status, 423);   // the COPY's destination is held
    EXPECT_EQ(send(b, "DELETE", "/dav/src").status, 423);                  // and its source
    EXPECT_EQ(send(b, "GET", "/dav/dst/old.txt").body, "the destination before");   // the old one whole until the new one is
    EXPECT_EQ(copying.wait(), 204);
    EXPECT_EQ(send(b, "GET", "/dav/dst/old.txt").status, 404);
    EXPECT_EQ(send(b, "GET", "/dav/dst/new.txt").status, 404);
    auto made = send(b, "GET", "/dav/dst/big.bin");
    EXPECT_EQ(made.status, 200);
    EXPECT_EQ(made.body.size(), size_t(8) << 20);
    EXPECT_EQ(made.body.find_first_not_of('c'), std::string::npos);
    // a PUT of 4 blocks of 1 MB, 500 ms a write: a GET meanwhile sees the
    // old file whole (2 s for the GET to come in; it was 200 ms)
    fs->per_write_ms = 500;
    const int at = fs->writes.load();
    auto putting = async::spawn(send_async(b + "/dav/small.txt", "PUT", std::string(size_t(4) << 20, 'n')));
    for (auto start = std::chrono::steady_clock::now(); fs->writes.load() < at + 1 && std::chrono::steady_clock::now() - start < 30s;) {
        std::this_thread::sleep_for(2ms);
    }
    ASSERT_GE(fs->writes.load(), at + 1) << "the PUT did not start";
    EXPECT_EQ(send(b, "GET", "/dav/small.txt").body, "v1");
    EXPECT_EQ(putting.wait(), 204);
    auto after = send(b, "GET", "/dav/small.txt");
    EXPECT_EQ(after.body.size(), size_t(4) << 20);
    EXPECT_EQ(after.body.find_first_not_of('n'), std::string::npos);
}

// Lock tokens are RFC 4122 UUIDs of version 4 (net-msg 18), and lockroot is
// the locked resource's URL under the prefix (net-msg 20)
TEST(WebDavAudit, LockTokensAndLockroot) {
    TempTree t;
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}));
    const std::regex uuid("^urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-4[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}$");
    for (int i = 0; i < 20; ++i) {
        auto l = send(s.base(), "LOCK", "/dav/hello.txt", LockBody, {{"Timeout", "Second-60"}}, {"Lock-Token"});
        ASSERT_EQ(l.status, 200);
        std::string token = l.headers["Lock-Token"];
        ASSERT_GE(token.size(), 2u);
        token = token.substr(1, token.size() - 2);
        EXPECT_TRUE(std::regex_match(token, uuid)) << token;
        EXPECT_NE(l.body.find("<D:lockroot><D:href>/dav/hello.txt</D:href></D:lockroot>"), std::string::npos) << l.body;
        ASSERT_EQ(send(s.base(), "UNLOCK", "/dav/hello.txt", "", {{"Lock-Token", "<" + token + ">"}}).status, 204);
    }
}

// A path outside the prefix is not the server's (net-msg 19): 404, nothing
// made in the root; a Destination outside it 502. Before: "/x/y" under the
// prefix "/dav" made "x/y" in the root
TEST(WebDavAudit, PathsOutsideThePrefix) {
    TempTree t;
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}), true);
    const std::string b = s.base();
    std::filesystem::create_directories(t.root / "x");
    EXPECT_EQ(send(b, "PUT", "/x/y", "outside").status, 404);
    EXPECT_FALSE(std::filesystem::exists(t.root / "x" / "y"));
    EXPECT_EQ(send(b, "PUT", "/davx/y", "outside").status, 404);
    EXPECT_FALSE(std::filesystem::exists(t.root / "y"));
    EXPECT_EQ(send(b, "MKCOL", "/other").status, 404);
    EXPECT_FALSE(std::filesystem::exists(t.root / "other"));
    EXPECT_EQ(send(b, "GET", "/hello.txt").status, 404);
    EXPECT_EQ(send(b, "GET", "/dav/hello.txt").status, 200);
    EXPECT_EQ(send(b, "MOVE", "/dav/hello.txt", "", {{"Destination", b + "/x/moved.txt"}}).status, 502);
    EXPECT_EQ(send(b, "COPY", "/dav/hello.txt", "", {{"Destination", "/davx/copied.txt"}}).status, 502);
    EXPECT_TRUE(std::filesystem::exists(t.root / "hello.txt"));
    EXPECT_FALSE(std::filesystem::exists(t.root / "x" / "moved.txt"));
    EXPECT_EQ(send(b, "COPY", "/dav/hello.txt", "", {{"Destination", b + "/dav/x/copied.txt"}}).status, 201);
}

// COPY's Depth is 0 or infinity alone (RFC 4918 §9.8.3, net-msg 8): 1 is
// 400; 0 copies the collection without its members
TEST(WebDavAudit, CopyDepth) {
    TempTree t;
    std::filesystem::create_directories(t.root / "c");
    std::ofstream(t.root / "c" / "m.txt") << "member";
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    EXPECT_EQ(send(b, "COPY", "/dav/c", "", {{"Destination", "/dav/one"}, {"Depth", "1"}}).status, 400);
    EXPECT_FALSE(std::filesystem::exists(t.root / "one"));
    EXPECT_EQ(send(b, "COPY", "/dav/c", "", {{"Destination", "/dav/zero"}, {"Depth", "0"}}).status, 201);
    EXPECT_TRUE(std::filesystem::is_directory(t.root / "zero"));
    EXPECT_FALSE(std::filesystem::exists(t.root / "zero" / "m.txt"));
    EXPECT_EQ(send(b, "COPY", "/dav/c", "", {{"Destination", "/dav/all"}, {"Depth", "infinity"}}).status, 201);
    EXPECT_TRUE(std::filesystem::exists(t.root / "all" / "m.txt"));
    EXPECT_EQ(send(b, "COPY", "/dav/c", "", {{"Destination", "/dav/c/inside"}}).status, 403);   // into itself
    EXPECT_EQ(send(b, "COPY", "/dav/c/m.txt", "", {{"Destination", "/dav/c"}}).status, 403);     // onto its own ancestor
    EXPECT_TRUE(std::filesystem::exists(t.root / "c" / "m.txt"));
}

// Dead properties follow their resources (net-msg 14): a MOVE of a
// collection takes its members' along, a COPY copies them, a DELETE drops
// them, and a new resource made where an old one was starts with none
TEST(WebDavAudit, DeadPropertiesFollowTheTree) {
    TempTree t;
    std::filesystem::create_directories(t.root / "c");
    std::ofstream(t.root / "c" / "m.txt") << "member";
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    auto color = [&](const std::string& path) {
        auto r = send(b, "PROPFIND", path, PropfindColor, {{"Depth", "0"}});
        return r.status == 207 && r.body.find(">blue<") != std::string::npos;
    };
    ASSERT_EQ(send(b, "PROPPATCH", "/dav/c/m.txt", proppatch("blue")).status, 207);
    ASSERT_TRUE(color("/dav/c/m.txt"));
    ASSERT_EQ(send(b, "MOVE", "/dav/c", "", {{"Destination", "/dav/d"}}).status, 201);
    EXPECT_TRUE(color("/dav/d/m.txt"));   // moved with the collection
    ASSERT_EQ(send(b, "MKCOL", "/dav/c").status, 201);
    ASSERT_EQ(send(b, "PUT", "/dav/c/m.txt", "new").status, 201);
    EXPECT_FALSE(color("/dav/c/m.txt"));   // a new resource where the old one was
    ASSERT_EQ(send(b, "COPY", "/dav/d", "", {{"Destination", "/dav/e"}}).status, 201);
    EXPECT_TRUE(color("/dav/e/m.txt"));
    EXPECT_TRUE(color("/dav/d/m.txt"));   // the source keeps its own
    ASSERT_EQ(send(b, "DELETE", "/dav/d").status, 204);
    ASSERT_EQ(send(b, "MKCOL", "/dav/d").status, 201);
    ASSERT_EQ(send(b, "PUT", "/dav/d/m.txt", "again").status, 201);
    EXPECT_FALSE(color("/dav/d/m.txt"));   // dropped with the deleted collection
    // a COPY over a destination with properties: the destination's are gone, the source's came
    ASSERT_EQ(send(b, "PROPPATCH", "/dav/c/m.txt", proppatch("green")).status, 207);
    ASSERT_EQ(send(b, "COPY", "/dav/e/m.txt", "", {{"Destination", "/dav/c/m.txt"}}).status, 204);
    EXPECT_TRUE(color("/dav/c/m.txt"));
}

// The If header read as RFC 4918 §10.4 (net-msg 20): a state token that
// names no lock fails (412), its Not holds, an entity tag holds when it is
// the resource's, a header that does not read is 400. Before: the header
// was searched for a token, nothing else
TEST(WebDavAudit, TheIfHeader) {
    TempTree t;
    Served s(dav::server(sgcl::string(t.root.string()), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    const std::string none = "<urn:uuid:00000000-0000-4000-8000-000000000000>";
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "x", {{"If", "(" + none + ")"}}).status, 412);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "y", {{"If", "(Not " + none + ")"}}).status, 204);
    const std::string etag = send(b, "GET", "/dav/hello.txt", "", {}, {"ETag"}).headers["ETag"];
    ASSERT_FALSE(etag.empty());
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "zzz", {{"If", "([" + etag + "])"}}).status, 204);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "w", {{"If", "([" + etag + "])"}}).status, 412);   // the ETag changed with the PUT (its size)
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "w", {{"If", "([\"stale\"]) (Not " + none + ")"}}).status, 204);   // one list of two holds
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "v", {{"If", "<"}}).status, 400);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "v", {{"If", "(<urn:uuid:x>"}}).status, 400);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "v", {{"If", "()"}}).status, 400);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "v", {{"If", "(<a>) <" + b + "/dav/hello.txt> (<b>)"}}).status, 400);   // no-tag and tagged lists mixed
    // a lock's token in a tagged list of its resource, from a request to another URL
    auto l = send(b, "LOCK", "/dav/hello.txt", LockBody, {}, {"Lock-Token"});
    ASSERT_EQ(l.status, 200);
    const std::string token = l.headers["Lock-Token"];
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "locked").status, 423);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "mine", {{"If", "<" + b + "/dav/hello.txt> (" + token + ")"}}).status, 204);
    EXPECT_EQ(send(b, "PUT", "/dav/hello.txt", "mine", {{"If", "(" + token + ")"}}).status, 204);
    EXPECT_EQ(send(b, "GET", "/dav/hello.txt", "", {{"If", "(" + none + ")"}}).status, 412);   // GET too (§10.4)
}

// A MOVE over a destination whose rename fails (net-msg 20, RFC 4918
// §9.9.3): the destination there before stays, the source too. Before:
// the destination was removed first, then the rename failed
TEST(WebDavAudit, AFailedMoveKeepsTheDestination) {
    tracked_ptr<FailFs> fs = make_tracked<FailFs>();
    sftp_test::put(fs->in, "a.txt", "A");
    sftp_test::put(fs->in, "b.txt", "B");
    fs->refuse = "a.txt";
    Served s(dav::server(sftp_test::hooked(fs), {.prefix = "/dav", .allow_anonymous = true}));
    const std::string b = s.base();
    EXPECT_EQ(send(b, "MOVE", "/dav/a.txt", "", {{"Destination", "/dav/b.txt"}}).status, 500);
    EXPECT_EQ(send(b, "GET", "/dav/b.txt").body, "B");
    EXPECT_EQ(send(b, "GET", "/dav/a.txt").body, "A");
    auto names = fs->in.read_dir(sgcl::string("."));
    ASSERT_TRUE(names);
    for (auto& n : *names) {
        EXPECT_EQ(n.name.str().find(".dav-"), std::string::npos) << n.name.str();   // nothing set aside left behind
    }
    fs->refuse.clear();
    EXPECT_EQ(send(b, "MOVE", "/dav/a.txt", "", {{"Destination", "/dav/b.txt"}}).status, 204);
    EXPECT_EQ(send(b, "GET", "/dav/b.txt").body, "A");
    EXPECT_EQ(send(b, "GET", "/dav/a.txt").status, 404);
}

// The client (net-msg 31): a URL's password with a raw '@' read whole and
// the URL the requests go to without any of it; if_token sent with calls to
// paths the lock does not cover, which are not refused for it
TEST(WebDavAudit, TheClient) {
    TempTree t;
    std::atomic<int> seen{0};
    std::atomic<int> wrong{0};
    dav::server_options o;
    o.prefix = "/dav";
    // user:p@ss
    o.authorize = [&seen, &wrong](const http::request& r) {
        ++seen;
        bool ok = str(r.header("Authorization")) == "Basic dXNlcjpwQHNz";
        wrong += !ok;
        return ok;
    };
    Served s(dav::server(sgcl::string(t.root.string()), o));
    const std::string port = std::to_string(s.listener.local_endpoint().port());
    dav::client c(sgcl::string("http://user:p@ss@127.0.0.1:" + port + "/dav/"));
    auto list = c.list("/");
    ASSERT_TRUE(list) << str(list.error().message());
    EXPECT_EQ(list->size(), 1u);
    EXPECT_EQ(wrong.load(), 0);
    auto missing = c.read("/missing.txt");
    ASSERT_FALSE(missing);
    EXPECT_EQ(str(missing.error().message()).find("p@ss"), std::string::npos);
    EXPECT_EQ(str(missing.error().message()).find("ss@"), std::string::npos);
    // the options' user beside a URL's: the URL's taken out all the same
    dav::client both(sgcl::string("http://other:x@127.0.0.1:" + port + "/dav/"), {.user = "user", .password = "p@ss"});
    EXPECT_TRUE(both.list("/"));
    EXPECT_EQ(wrong.load(), 0);
    // if_token: the lock's token sent with a write elsewhere, which is not refused for it
    auto token = c.lock("/hello.txt", std::chrono::seconds(60));
    ASSERT_TRUE(token) << str(token.error().message());
    c.if_token(*token);
    EXPECT_TRUE(c.write("/other.txt", "elsewhere"));
    EXPECT_TRUE(c.mkdir("/dir"));
    EXPECT_TRUE(c.write("/hello.txt", "mine"));
    ASSERT_TRUE(c.unlock("/hello.txt", *token));
    EXPECT_TRUE(c.write("/hello.txt", "after the lock"));   // a token no longer a lock's gets in no one's way
    c.if_token(sgcl::string());
    EXPECT_EQ(str(c.read("/hello.txt").value()), "after the lock");
}
