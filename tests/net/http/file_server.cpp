//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// file_server's single-page app and asset serving: precompressed variants
// (made and decoded by /usr/bin/gzip, brotli and zstd, run as programs) by
// Accept-Encoding with q-values, Vary, an ETag per variant, 304 and ranges
// on a variant, immutable caching of fingerprinted names, cache_control,
// the fallback of client routes; the disk's directory and io::fs trees
// (dir_fs by sendfile, memory_fs, an overlay), names a tree refuses.
#include <tests/types.h>
#include <tests/net/capped_starts.h>
#include <tests/common/temp_dir.h>
#include <sgcl/net/http/http.h>
#include <sgcl/io/virtual_fs.h>
// the library's own (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/response_writer_state.h>
#include <src/net/http/file_server_state.h>
#include <src/net/http/detail/wire_state.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;
    namespace fsys = std::filesystem;

    const char* Gzip = "/usr/bin/gzip";
    const char* Brotli = "/opt/homebrew/bin/brotli";
    const char* Zstd = "/opt/homebrew/bin/zstd";

    bool tools() {
        return fsys::exists(Gzip) && fsys::exists(Brotli) && fsys::exists(Zstd);
    }

    void write(const fsys::path& p, const std::string& data) {
        fsys::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << data;
    }

    std::string read(const fsys::path& p) {
        std::ifstream in(p, std::ios::binary);
        std::stringstream b;
        b << in.rdbuf();
        return b.str();
    }

    // a compressor's run under the query's cap (tests/net/capped_starts.h)
    int run(const std::string& cmd) {
        return test_helpers::status_of(cmd, test_helpers::QueryCap);
    }

    std::string text(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    // A served directory: app.js with its three variants made by the tools,
    // index.html, a fingerprinted name, an image
    struct Site {
        sgcl_test::TempDir dir{"sgcl-files"};
        std::string js;

        Site() {
            for (int i = 0; i < 300; ++i) {
                js += "export function f" + std::to_string(i) + "() { return " + std::to_string(i * 7) + "; }\n";
            }
            write(dir / "app.js", js);
            write(dir / "index.html", "<!doctype html><title>app</title>");
            write(dir / "app.k3j9q2m1xa.js", "fingerprinted");
            write(dir / "pic.png", "png");
            write(dir / "sub/index.html", "sub");
            const std::string q = "'" + (dir / "app.js").string() + "'";
            EXPECT_EQ(run(std::string(Gzip) + " -k -9 -n " + q), 0);
            EXPECT_EQ(run(std::string(Brotli) + " -k -q 11 " + q), 0);
            EXPECT_EQ(run(std::string(Zstd) + " -q -k -19 " + q), 0);
        }

        sgcl::string path() const {
            return sgcl::string(dir.str());
        }
    };

    struct Got {
        int status;
        std::string body;
        std::string encoding, vary, etag, cache, type, range;
    };

    Got get(const http::file_server& fs, const char* target, std::initializer_list<std::pair<const char*, std::string>> fields = {},
            const char* method = "GET") {
        auto r = http::test_request(method, target);
        for (auto& f : fields) {
            r.headers().add(f.first, sgcl::string(f.second));
        }
        http::response_recorder rec;
        fs(r, rec.writer());
        return {rec.status(), text(rec.body()), text(rec.header("Content-Encoding")), text(rec.header("Vary")), text(rec.header("ETag")),
                text(rec.header("Cache-Control")), text(rec.header("Content-Type")), text(rec.header("Content-Range"))};
    }

    // the bytes decoded by the tool
    std::string decoded(const sgcl_test::TempDir& dir, const std::string& bytes, const char* tool, const char* suffix) {
        const fsys::path in = dir / (std::string("served") + suffix);
        const fsys::path out = dir / "served.out";
        write(in, bytes);
        EXPECT_EQ(run(std::string(tool) + " -d -c '" + in.string() + "' > '" + out.string() + "'"), 0);
        return read(out);
    }
}

TEST(HttpFileServer_Tests, PrecompressedVariantsByAcceptEncoding) {
    if (!tools()) {
        GTEST_SKIP() << "gzip, brotli and zstd are the oracles of this test: " << Gzip << ", " << Brotli << ", " << Zstd;
    }
    Site site;
    http::file_server fs(site.path());
    auto plain = get(fs, "/app.js");
    EXPECT_EQ(plain.status, 200);
    EXPECT_EQ(plain.encoding, "");
    EXPECT_EQ(plain.vary, "Accept-Encoding");   // always: the answer depends on the field
    EXPECT_EQ(plain.body, site.js);
    // a browser's field: br at equal q
    auto br = get(fs, "/app.js", {{"Accept-Encoding", "gzip, deflate, br, zstd"}});
    EXPECT_EQ(br.encoding, "br");
    EXPECT_EQ(br.vary, "Accept-Encoding");
    EXPECT_EQ(br.type, plain.type);
    EXPECT_EQ(br.body, read(site.dir / "app.js.br"));
    EXPECT_EQ(decoded(site.dir, br.body, Brotli, ".br"), site.js);
    EXPECT_NE(br.etag, plain.etag);
    auto z = get(fs, "/app.js", {{"Accept-Encoding", "gzip, zstd"}});
    EXPECT_EQ(z.encoding, "zstd");
    EXPECT_EQ(decoded(site.dir, z.body, Zstd, ".zst"), site.js);
    auto gz = get(fs, "/app.js", {{"Accept-Encoding", "br;q=0, gzip;q=0.8, zstd;q=0.5"}});
    EXPECT_EQ(gz.encoding, "gzip");
    EXPECT_EQ(decoded(site.dir, gz.body, Gzip, ".gz"), site.js);
    EXPECT_NE(gz.etag, br.etag);
    EXPECT_NE(gz.etag, z.etag);
    // identity named heavier: the file itself
    EXPECT_EQ(get(fs, "/app.js", {{"Accept-Encoding", "gzip;q=0.5, identity"}}).encoding, "");
    // a file without variants: itself, Vary still
    auto png = get(fs, "/pic.png", {{"Accept-Encoding", "br"}});
    EXPECT_EQ(png.encoding, "");
    EXPECT_EQ(png.body, "png");
    // the same again from the table of variants
    EXPECT_EQ(get(fs, "/app.js", {{"Accept-Encoding", "br"}}).body, br.body);
    // a variant removed since: the file itself
    fsys::remove(site.dir / "app.js.br");
    auto after = get(fs, "/app.js", {{"Accept-Encoding", "br"}});
    EXPECT_EQ(after.encoding, "");
    EXPECT_EQ(after.body, site.js);
    // precompressed off: no variant, no Vary
    http::file_server off(site.path(), {.precompressed = false});
    auto o = get(off, "/app.js", {{"Accept-Encoding", "gzip"}});
    EXPECT_EQ(o.encoding, "");
    EXPECT_EQ(o.vary, "");
}

TEST(HttpFileServer_Tests, ConditionalsAndRangesOnAVariant) {
    if (!tools()) {
        GTEST_SKIP() << "gzip is this test's oracle: " << Gzip;
    }
    Site site;
    http::file_server fs(site.path());
    auto gz = get(fs, "/app.js", {{"Accept-Encoding", "gzip"}});
    auto plain = get(fs, "/app.js");
    // the variant's tag answers 304 to its own coding only
    EXPECT_EQ(get(fs, "/app.js", {{"Accept-Encoding", "gzip"}, {"If-None-Match", gz.etag}}).status, 304);
    EXPECT_EQ(get(fs, "/app.js", {{"Accept-Encoding", "gzip"}, {"If-None-Match", plain.etag}}).status, 200);
    EXPECT_EQ(get(fs, "/app.js", {{"If-None-Match", gz.etag}}).status, 200);
    EXPECT_EQ(get(fs, "/app.js", {{"If-None-Match", plain.etag}}).status, 304);
    // a range of the variant's bytes
    auto part = get(fs, "/app.js", {{"Accept-Encoding", "gzip"}, {"Range", "bytes=0-9"}});
    EXPECT_EQ(part.status, 206);
    EXPECT_EQ(part.encoding, "gzip");
    EXPECT_EQ(part.body, gz.body.substr(0, 10));
    EXPECT_EQ(part.range, "bytes 0-9/" + std::to_string(gz.body.size()));
    // HEAD: the head alone
    auto head = get(fs, "/app.js", {{"Accept-Encoding", "gzip"}}, "HEAD");
    EXPECT_EQ(head.status, 200);
    EXPECT_EQ(head.encoding, "gzip");
    EXPECT_EQ(head.body, "");
}

TEST(HttpFileServer_Tests, ImmutableFingerprintsAndCacheControl) {
    Site site;
    http::file_server fs(site.path(), {.cache_control = "no-cache"});
    EXPECT_EQ(get(fs, "/app.k3j9q2m1xa.js").cache, "public, max-age=31536000, immutable");
    EXPECT_EQ(get(fs, "/app.js").cache, "no-cache");
    EXPECT_EQ(get(fs, "/index.html").cache, "no-cache");
    http::file_server none(site.path(), {.immutable_fingerprints = false});
    EXPECT_EQ(get(none, "/app.k3j9q2m1xa.js").cache, "");
    // what is no fingerprint: letters only, too short, upper case, no stem
    using http::detail::fingerprinted;
    EXPECT_TRUE(fingerprinted("a/app.0123456789abcdef.css"));
    EXPECT_TRUE(fingerprinted("x.1234abcd.js"));
    EXPECT_FALSE(fingerprinted("app.javascript.js"));
    EXPECT_FALSE(fingerprinted("app.123.js"));
    EXPECT_FALSE(fingerprinted("app.K3J9Q2M1XA.js"));
    EXPECT_FALSE(fingerprinted(".k3j9q2m1xa.js"));
    EXPECT_FALSE(fingerprinted("k3j9q2m1xa.js"));
    EXPECT_FALSE(fingerprinted(std::string("a.") + std::string(65, '1') + ".js"));
}

TEST(HttpFileServer_Tests, FallbackOfClientRoutes) {
    Site site;
    http::file_server fs(site.path(), {.fallback = "index.html", .cache_control = "no-cache"});
    auto route = get(fs, "/dashboard/users/7", {{"Accept", "text/html,application/xhtml+xml,*/*;q=0.8"}});
    EXPECT_EQ(route.status, 200);
    EXPECT_EQ(route.body, "<!doctype html><title>app</title>");
    EXPECT_EQ(route.cache, "no-cache");
    EXPECT_EQ(get(fs, "/settings").status, 200);                                            // no Accept: any type
    EXPECT_EQ(get(fs, "/missing.png").status, 404);                                         // an extension: 404
    EXPECT_EQ(get(fs, "/settings", {{"Accept", "application/json"}}).status, 404);         // no HTML wanted
    EXPECT_EQ(get(fs, "/settings", {}, "POST").status, 404);
    EXPECT_EQ(get(fs, "/settings", {}, "HEAD").status, 200);
    EXPECT_EQ(get(fs, "/sub/").body, "sub");                                                // a directory's index first
    // no fallback: 404
    http::file_server plain(site.path());
    EXPECT_EQ(get(plain, "/dashboard").status, 404);
}

TEST(HttpFileServer_Tests, TreesOfIoFs) {
    // a tree in memory: read by read_at, a weak tag of its size and time
    auto mem = io::memory_fs();
    ASSERT_TRUE(mem.write_file("a.txt", string("alpha")));   // a file keeps its bytes: a string holds them
    ASSERT_TRUE(mem.mkdir_all("dir"));
    ASSERT_TRUE(mem.write_file("dir/index.html", string("<p>")));
    ASSERT_TRUE(mem.write_file("a.txt.gz", string("GZ")));
    http::file_server fs(mem);
    auto a = get(fs, "/a.txt");
    EXPECT_EQ(a.status, 200);
    EXPECT_EQ(a.body, "alpha");
    EXPECT_EQ(a.type, "text/plain; charset=utf-8");
    EXPECT_TRUE(a.etag.starts_with("W/\""));
    EXPECT_EQ(get(fs, "/a.txt", {{"If-None-Match", a.etag}}).status, 304);
    EXPECT_EQ(get(fs, "/a.txt", {{"Range", "bytes=1-2"}}).body, "lp");
    auto gz = get(fs, "/a.txt", {{"Accept-Encoding", "gzip"}});
    EXPECT_EQ(gz.encoding, "gzip");
    EXPECT_EQ(gz.body, "GZ");
    EXPECT_EQ(gz.type, a.type);
    // a directory: redirected, then its index
    auto d = get(fs, "/dir");
    EXPECT_EQ(d.status, 301);
    EXPECT_EQ(get(fs, "/dir/").body, "<p>");
    // names no tree has
    EXPECT_EQ(get(fs, "/missing").status, 404);
    EXPECT_EQ(get(fs, "/a.txt/").status, 404);
    // a route's value, unescaped: "/a.txt", "dir//index.html" are no names of a tree
    http::server routed;
    routed.route("GET /f/{path...}", fs);
    for (const char* bad : {"/f/%2Fa.txt", "/f/dir%2F%2Findex.html", "/f/dir%2F.%2Findex.html", "/f/%2E%2E%2Fa.txt"}) {
        http::response_recorder rec;
        rec.serve(routed, http::test_request("GET", bad));
        EXPECT_EQ(rec.status(), 404) << bad;
    }
    http::response_recorder good;
    good.serve(routed, http::test_request("GET", "/f/a.txt"));
    EXPECT_EQ(good.status(), 200);
    EXPECT_EQ(get(fs, "/%2e%2e/x").status, 404);
    // a strong tag of the bytes
    http::file_server strong(mem, {.etag = http::etag_kind::strong});
    auto s1 = get(strong, "/a.txt");
    EXPECT_EQ(s1.etag.size(), 34u);   // "<32 hex>"
    EXPECT_EQ(get(strong, "/a.txt", {{"If-None-Match", s1.etag}}).status, 304);
    // an overlay: the upper's names first
    auto upper = io::memory_fs();
    ASSERT_TRUE(upper.write_file("a.txt", string("upper")));
    http::file_server over(io::overlay(upper, mem));
    EXPECT_EQ(get(over, "/a.txt").body, "upper");
    EXPECT_EQ(get(over, "/dir/").body, "<p>");
}

// An empty tree is a mistake of the program, refused where it is made
// (RULES 4, DESIGN 781): on 63320a20d the constructor took it (noexcept)
// and every request met the empty fs afterwards
TEST(HttpFileServer_Tests, AnEmptyFsThrowsInvalidArgument) {
    try {
        http::file_server fs(io::fs{}, {.fallback = "index.html"});
        ADD_FAILURE() << "an empty fs was taken";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "sgcl::net::http::file_server: an empty fs");
    }
    EXPECT_THROW((void)http::file_server(io::fs{}), std::invalid_argument);
    EXPECT_FALSE((std::is_nothrow_constructible_v<http::file_server, const io::fs&>));
    EXPECT_TRUE((std::is_nothrow_constructible_v<http::file_server, const sgcl::string&>));
}

TEST(HttpFileServer_Tests, DirFsGoesBySendfile) {
    Site site;
    auto tree = io::dir_fs(site.path());
    ASSERT_TRUE(tree);
    http::file_server fs(*tree, {.fallback = "index.html"});
    auto r = http::test_request("GET", "/app.js");
    http::response_recorder rec;
    // a writer with a wire (a recorder has none): the body kept as the file
    // the tree opened, for sendfile after the head, as the disk's directory
    auto& wi = *http::detail::WriterAccess::impl(rec.writer());
    wi.wire = make_tracked<http::detail::Wire>(net::connection());
    fs(r, rec.writer());
    EXPECT_TRUE(wi.has_file);
    EXPECT_EQ(wi.file_n, site.js.size());
    EXPECT_EQ(text(rec.body()), site.js);
    EXPECT_EQ(get(fs, "/route/x").body, "<!doctype html><title>app</title>");
    // a link out of the tree is never followed
    fsys::create_symlink("/etc/hosts", site.dir / "out.txt");
    EXPECT_EQ(get(fs, "/out.txt").status, 404);
    fsys::create_symlink("/etc/hosts", site.dir / "out");
    EXPECT_EQ(get(fs, "/out").body, "<!doctype html><title>app</title>");   // the fallback's, never the link's
    // a tree in memory: read into the body
    auto mem = io::memory_fs();
    ASSERT_TRUE(mem.write_file("m", string("m")));
    http::file_server fm(mem);
    http::response_recorder r2;
    fm(http::test_request("GET", "/m"), r2.writer());
    EXPECT_FALSE(http::detail::WriterAccess::impl(r2.writer())->has_file);
    EXPECT_EQ(text(r2.body()), "m");
}

TEST(HttpFileServer_Tests, OverAServer) {
    if (!tools()) {
        GTEST_SKIP() << "brotli is this test's oracle: " << Brotli;
    }
    Site site;
    http::server s;
    s.route("GET /static/{path...}", http::file_server(site.path()));
    http::test_server ts(s);
    auto c = ts.client();
    http::request r(sgcl::string("GET"), ts.url() + "/static/app.js");
    r.set_header(sgcl::string("Accept-Encoding"), sgcl::string("br"));
    auto resp = c.send(r);
    ASSERT_TRUE(resp);
    EXPECT_EQ(resp->status(), 200);
    EXPECT_EQ(resp->header("Content-Encoding"), "br");
    // the client decodes what it asked for itself: the bytes as the tool wrote them
    auto body = resp->bytes();
    ASSERT_TRUE(body);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(body->data()), body->size()), read(site.dir / "app.js.br"));
}
