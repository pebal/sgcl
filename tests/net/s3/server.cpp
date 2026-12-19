//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::s3::server on its own: the keys' permissions and the program's hook,
// anonymous requests; the body's promises checked (Content-MD5, the
// declared SHA-256, aws-chunked's chunks, the unsigned chunks with
// trailers); SSE-S3 and SSE-C at rest (the bytes on disk not the
// plaintext, ranges across blocks, the client's key never stored, TLS
// required); a directory's storage written durably and read back after a
// restart, what never committed swept; events after the commit, through
// the hook, the channel, a full queue; the lifecycle's rules; CORS; writes
// of one key from many tasks; serve() in one line.
#include <sgcl/crypto/md5.h>
#include <tests/net/s3/common.h>
#include <src/net/s3/server_state.h>
#include <sgcl/encoding/hex.h>
#include <tests/common/eventually.h>
#include <tests/net/hook_throw.h>
#include <tests/common/linearity.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/s3/detail/store_state.h>
#include <src/core/detail/collector_debug.h>   // sweep_first: the sweep's order in Debug builds, the library's own header

#include <atomic>
#include <chrono>
#include <cstdio>
#include <map>
#include <thread>
#include <type_traits>

using namespace s3_test;
using namespace std::chrono_literals;

namespace {
    net::sigv4::credentials demo() {
        net::sigv4::credentials c;
        c.access_key = "demo";
        c.secret_key = "demo-secret";
        return c;
    }

    // A request of the test's own, signed, sent
    http::response send_signed(const Fixture& f, http::request req) {
        net::sigv4::sign(req, demo());
        return f.ts->client().send(req).value();
    }

    std::string slurp_dir(const std::filesystem::path& root) {
        std::string all;
        for (auto& e : std::filesystem::recursive_directory_iterator(root)) {
            if (e.is_regular_file()) {
                std::ifstream in(e.path(), std::ios::binary);
                all.append((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            }
        }
        return all;
    }
}

TEST(S3Server, KeysAndTheHook) {
    Fixture f;
    f.so.keys.push_back(s3::key{"backup", "backup-secret", {{"backups", s3::access::read_write}}, false});
    sgcl::tracked_ptr<std::atomic<int>> asked = sgcl::make_tracked<std::atomic<int>>(0);
    f.so.authorize = [asked](const s3::request_info& r) {
        ++*asked;
        // nothing under secret/ read by anyone but demo
        return !(r.key.as_string_view().starts_with("secret/") && r.operation == s3::operation::get_object && r.access_key.as_string_view() != "demo");
    };
    f.start();
    auto admin = f.client();
    ASSERT_TRUE(admin.create_bucket("photos"));
    ASSERT_TRUE(admin.create_bucket("backups"));
    ASSERT_TRUE(admin.put("photos", "a.txt", "x"));
    ASSERT_TRUE(admin.put("photos", "secret/b.txt", "x"));
    EXPECT_GT(asked->load(), 0);
    // a reader reads, never writes
    auto reader = f.client("reader", "reader-secret");
    EXPECT_TRUE(reader.get("photos", "a.txt"));
    EXPECT_EQ(str(reader.put("photos", "c.txt", "x").error().code()), "AccessDenied");
    EXPECT_EQ(str(reader.remove("photos", "a.txt").error().code()), "AccessDenied");
    EXPECT_EQ(str(reader.create_bucket("mine").error().code()), "AccessDenied");
    EXPECT_EQ(str(reader.set_versioning("photos", true).error().code()), "AccessDenied");
    // the hook
    EXPECT_EQ(str(reader.get("photos", "secret/b.txt").error().code()), "AccessDenied");
    EXPECT_TRUE(admin.get("photos", "secret/b.txt"));
    // a key of one bucket
    auto backup = f.client("backup", "backup-secret");
    EXPECT_TRUE(backup.put("backups", "x", "y"));
    EXPECT_EQ(str(backup.get("photos", "a.txt").error().code()), "AccessDenied");
    auto listed = backup.buckets();
    ASSERT_TRUE(listed);
    ASSERT_EQ(listed->size(), 1u);
    EXPECT_EQ(str((*listed)[0]), "backups");
    // an unknown key, a wrong secret
    EXPECT_EQ(str(f.client("nobody", "x").get("photos", "a.txt").error().code()), "InvalidAccessKeyId");
    EXPECT_EQ(str(f.client("demo", "wrong").get("photos", "a.txt").error().code()), "SignatureDoesNotMatch");
}

TEST(S3Server, Anonymous) {
    Fixture f;
    f.so.allow_anonymous = true;
    f.so.authorize = [](const s3::request_info& r) {
        // the world reads public/, nothing else
        if (r.access_key.empty()) {
            return r.operation == s3::operation::get_object && r.key.as_string_view().starts_with("public/");
        }
        return true;
    };
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("www"));
    ASSERT_TRUE(s3.put("www", "public/index.html", "<p>hi</p>"));
    ASSERT_TRUE(s3.put("www", "private.txt", "x"));
    http::client anyone = f.ts->client();
    EXPECT_EQ(anyone.get(f.url() + sgcl::string("/www/public/index.html"))->status(), 200);
    EXPECT_EQ(anyone.get(f.url() + sgcl::string("/www/private.txt"))->status(), 403);
    EXPECT_EQ(anyone.send(http::request("PUT", f.url() + sgcl::string("/www/public/x")).set_body(sgcl::string("x")))->status(), 403);
    // without allow_anonymous no hook decides for them
    Fixture closed;
    closed.so.authorize = [](const s3::request_info&) { return true; };
    closed.start();
    EXPECT_EQ(closed.ts->client().get(closed.url() + sgcl::string("/www/x"))->status(), 403);
}

TEST(S3Server, TheBodysPromises) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    // Content-MD5 that differs: BadDigest, nothing written
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/md5"));
        req.set_header("Content-MD5", "AAAAAAAAAAAAAAAAAAAAAA==");
        req.set_body(sgcl::string("data"));
        auto r = send_signed(f, req);
        EXPECT_EQ(r.status(), 400);
        EXPECT_NE(str(*r.text()).find("BadDigest"), std::string::npos);
        EXPECT_EQ(str(s3.get("bkt", "md5").error().code()), "NoSuchKey");
    }
    // a declared SHA-256 other than the body's
    {
        http::request req("PUT", f.url() + sgcl::string("/bkt/sha"));
        req.set_header("X-Amz-Content-Sha256", "0000000000000000000000000000000000000000000000000000000000000000");
        req.set_body(sgcl::string("data"));
        auto r = send_signed(f, req);
        EXPECT_EQ(r.status(), 400);
        EXPECT_NE(str(*r.text()).find("XAmzContentSHA256Mismatch"), std::string::npos);
        EXPECT_FALSE(s3.get("bkt", "sha"));
    }
    // aws-chunked: good, and a chunk whose signature does not match
    auto dir = temp_dir("chunked");
    std::string path = (dir / "c.bin").string();
    std::string data = bytes_of(150000, 9);
    std::ofstream(path, std::ios::binary) << data;
    for (bool tamper : {false, true}) {
        net::sigv4::options o;
        o.time = time::now();
        http::request req("PUT", f.url() + sgcl::string(tamper ? "/bkt/chunked-bad" : "/bkt/chunked"));
        req.set_header("X-Amz-Content-Sha256", sgcl::string(net::sigv4::streaming_payload_hash));
        req.set_header("Content-Encoding", "aws-chunked");
        req.set_header("X-Amz-Decoded-Content-Length", sgcl::string(std::to_string(data.size())));
        req.set_header("Content-Length", sgcl::string(std::to_string(net::sigv4::chunked_length(data.size()))));
        net::sigv4::sign(req, demo(), o);
        auto seed = tamper ? sgcl::string(std::string(64, '0')) : net::sigv4::signature_of(req);
        req.headers().erase("Content-Length");
        io::reader file = io::open(sgcl::string(path)).value();
        req.set_body(net::sigv4::chunked_writer(file, seed, demo(), o), net::sigv4::chunked_length(data.size()));
        auto r = f.ts->client().send(req).value();
        if (tamper) {
            EXPECT_EQ(r.status(), 403);
            EXPECT_FALSE(s3.get("bkt", "chunked-bad"));
        } else {
            EXPECT_EQ(r.status(), 200) << str(*r.text());
            EXPECT_TRUE(str(*s3.get("bkt", "chunked")->bytes()) == data);
            EXPECT_TRUE(s3.head("bkt", "chunked")->content_encoding.empty());
        }
    }
    // unsigned chunks with trailers (what the SDKs send with checksums)
    {
        std::string body = "5;ext=1\r\nhello\r\n6\r\n world\r\n0\r\nx-amz-checksum-crc32:DUoRhQ==\r\n\r\n";
        http::request req("PUT", f.url() + sgcl::string("/bkt/trailer"));
        req.set_header("X-Amz-Content-Sha256", "STREAMING-UNSIGNED-PAYLOAD-TRAILER");
        req.set_header("Content-Encoding", "aws-chunked");
        req.set_header("X-Amz-Decoded-Content-Length", "11");
        req.set_header("X-Amz-Trailer", "x-amz-checksum-crc32");
        req.set_body(sgcl::string(body));
        auto r = send_signed(f, req);
        EXPECT_EQ(r.status(), 200) << str(*r.text());
        EXPECT_EQ(str(*s3.get("bkt", "trailer")->text()), "hello world");
    }
    // a declared length the body does not hold
    {
        std::string body = "5\r\nhello\r\n0\r\n\r\n";
        http::request req("PUT", f.url() + sgcl::string("/bkt/short"));
        req.set_header("X-Amz-Content-Sha256", "STREAMING-UNSIGNED-PAYLOAD-TRAILER");
        req.set_header("X-Amz-Decoded-Content-Length", "50");
        req.set_body(sgcl::string(body));
        EXPECT_EQ(send_signed(f, req).status(), 400);
    }
    std::filesystem::remove_all(dir);
}

TEST(S3Server, ServerSideEncryptionS3) {
    auto dir = temp_dir("sse-s3");
    Fixture f;
    crypto::secret_bytes master(32);
    crypto::random::fill(master);
    f.so.master_key = std::move(master);
    f.start(s3::storage::directory(sgcl::string(dir.string())).value());
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    std::string data = bytes_of(200000, 11);   // four blocks of 64 KB
    std::string marker = "PLAINTEXT-MARKER-" + std::string(32, 'Q');
    data.replace(70000, marker.size(), marker);
    auto w = s3.put("bkt", "enc.bin", as_bytes(data), {.server_side = s3::sse::s3});
    ASSERT_TRUE(w) << str(w.error().message());
    // the bytes on disk are not the plaintext
    EXPECT_EQ(slurp_dir(dir).find(marker), std::string::npos);
    auto g = s3.get("bkt", "enc.bin");
    ASSERT_TRUE(g);
    EXPECT_TRUE(str(*g->bytes()) == data);
    // ranges inside a block, across blocks, the last block
    for (auto [a, z] : {std::pair<uint64_t, uint64_t>{10, 20}, {65530, 65545}, {65536, 131072}, {199990, 199999}, {0, 199999}}) {
        auto part = s3.get("bkt", "enc.bin", {.range = s3::byte_range{a, z}});
        ASSERT_TRUE(part) << a;
        EXPECT_TRUE(str(*part->bytes()) == data.substr(a, z - a + 1)) << a << "-" << z;
    }
    // a plain object stays plain; encrypt_all needs the master key
    ASSERT_TRUE(s3.put("bkt", "plain.txt", "PLAIN-ONE"));
    EXPECT_NE(slurp_dir(dir).find("PLAIN-ONE"), std::string::npos);
    // multipart and copies of encrypted objects
    s3::put_options o;
    o.server_side = s3::sse::s3;
    o.part_size = 5 * 1024 * 1024;
    std::string big = bytes_of(11 * 1024 * 1024, 12);
    ASSERT_TRUE(s3.put("bkt", "big.enc", as_bytes(big), o));
    EXPECT_TRUE(str(*s3.get("bkt", "big.enc")->bytes()) == big);
    auto mid = s3.get("bkt", "big.enc", {.range = s3::byte_range{5 * 1024 * 1024 - 5, 5 * 1024 * 1024 + 5}});
    EXPECT_TRUE(str(*mid->bytes()) == big.substr(5 * 1024 * 1024 - 5, 11));
    ASSERT_TRUE(s3.copy("bkt", "enc.bin", "bkt", "copy.bin"));
    EXPECT_TRUE(str(*s3.get("bkt", "copy.bin")->bytes()) == data);
    // without the master key SSE-S3 is refused
    Fixture none;
    none.start();
    auto c = none.client();
    ASSERT_TRUE(c.create_bucket("bkt"));
    EXPECT_EQ(c.put("bkt", "x", "y", {.server_side = s3::sse::s3}).error().status(), 501);
    EXPECT_THROW(s3::server(s3::storage::memory(), [] {
        s3::server_options so;
        so.encrypt_all = true;
        return so;
    }()), std::invalid_argument);
    std::filesystem::remove_all(dir);
}

// The server's secrets (DESIGN 765, RULES 3.17): a key's secret is a
// crypto::secret_text, the SSE-C key and the master key of SSE-S3 are
// crypto::secret<32> (the master key was copied into an unzeroed array of
// the state before); the SSE-C key's copy is explicit, the options holding it
// stay copyable. None of the static_asserts compiles on fb9ee35e0
static_assert(std::is_same_v<decltype(s3::key::secret_key), crypto::secret_text>);
static_assert(std::is_same_v<decltype(s3::sse_customer_key::key), crypto::secret<32>>);
static_assert(std::is_same_v<decltype(s3::detail::MasterKey::key), optional<crypto::secret<32>>>);   // ServerState::master since DESIGN 1101
static_assert(!std::is_convertible_v<const s3::sse_customer_key&, s3::sse_customer_key>);
static_assert(std::is_copy_constructible_v<s3::sse_customer_key>);
static_assert(std::is_copy_constructible_v<s3::put_options> && std::is_copy_assignable_v<s3::get_options>);
static_assert(std::is_same_v<decltype(&s3::serve), expected<void, io::error> (*)(const sgcl::string&, const sgcl::string&, const vector<s3::key>&, async::stop_token)>);

TEST(S3Server, CloseZeroesTheKeysSecrets) {
    // close() ends the server's work with its keys: their secrets are zeroed
    // (under the lock a request's lookup takes), and a closed server knows
    // no key, so a signed request after it is refused, 403
    // InvalidAccessKeyId (SignatureDoesNotMatch before module review C1),
    // while the handler still answers
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("bkt", "k", "v"));
    EXPECT_EQ(str(*s3.get("bkt", "k")->text()), "v");
    f.server->close();
    auto after = s3.get("bkt", "k");
    ASSERT_FALSE(after);
    EXPECT_EQ(after.error().status(), 403) << str(after.error().message());
    EXPECT_EQ(str(after.error().code()), "InvalidAccessKeyId");
    f.server.reset();
}

// close() of a client and of the server's SSE-S3 master key (DESIGN 1101,
// RULES 3.17). The client: its secret and session token zeroed for every
// copy; then every operation answers io::errc::closed of the transport
// before a request is sent, and a presigned URL the same; a second close()
// does nothing. The server: close() zeroes the master key beside the keys'
// secrets; an anonymous read the hook lets through, which still reaches
// SSE-S3 after close() (no access key), answers 403 AccessDenied instead
// of a plaintext or a 500. On 347bf2d48 s3::client has no close(): the
// test does not compile
TEST(S3Server, CloseEndsTheClientsAndTheMasterKeysWork) {
    Fixture f;
    crypto::secret_bytes master(32);
    crypto::random::fill(master);
    f.so.master_key = std::move(master);
    f.so.allow_anonymous = true;
    f.so.authorize = [](const s3::request_info& r) {
        return !r.access_key.empty() || r.operation == s3::operation::get_object;   // the world reads, nothing else
    };
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("bkt", "enc", "SEALED-AT-REST", {.server_side = s3::sse::s3}));
    ASSERT_TRUE(s3.put("bkt", "plain", "PLAIN"));
    ASSERT_TRUE(s3.presign_get("bkt", "enc"));
    http::client anyone = f.ts->client();
    auto before = anyone.get(f.url() + sgcl::string("/bkt/enc"));
    ASSERT_TRUE(before);
    EXPECT_EQ(before->status(), 200);
    EXPECT_EQ(str(*before->text()), "SEALED-AT-REST");
    // the client, closed through a copy: every copy answers closed, nothing sent
    s3::client copy = s3;
    copy.close();
    copy.close();   // a second: nothing
    for (const s3::client* c : {&s3, &copy}) {
        auto g = c->get("bkt", "plain");
        ASSERT_FALSE(g);
        ASSERT_TRUE(g.error().transport()) << str(g.error().message());
        EXPECT_EQ(g.error().transport()->code(), io::errc::closed);
        auto p = c->put("bkt", "after", "x");
        ASSERT_FALSE(p);
        ASSERT_TRUE(p.error().transport());
        EXPECT_EQ(p.error().transport()->code(), io::errc::closed);
        auto url = c->presign_get("bkt", "plain");
        ASSERT_FALSE(url);
        ASSERT_TRUE(url.error().transport());
        EXPECT_EQ(url.error().transport()->code(), io::errc::closed);
        EXPECT_EQ(c->presign_put("bkt", "x").error().transport()->code(), io::errc::closed);
    }
    s3.close();   // the original after its copy: nothing
    // nothing was written by the closed client, and another client of the same credentials works
    auto fresh = f.client();
    EXPECT_EQ(str(fresh.get("bkt", "after").error().code()), "NoSuchKey");
    EXPECT_EQ(str(*fresh.get("bkt", "plain")->text()), "PLAIN");
    // the server: its master key zeroed by close(); an SSE-S3 read refused
    f.server->close();
    auto after = anyone.get(f.url() + sgcl::string("/bkt/enc"));
    ASSERT_TRUE(after);
    EXPECT_EQ(after->status(), 403);
    EXPECT_NE(str(*after->text()).find("AccessDenied"), std::string::npos);
    EXPECT_EQ(anyone.get(f.url() + sgcl::string("/bkt/plain"))->status(), 200);   // a plain object still read
    f.server->close();   // a second: nothing
    f.server.reset();
}

TEST(S3Server, AClosedServerRefusesARequestSignedWithAnEmptySecret) {
    // close() zeroes the keys' secrets, and an empty secret is a valid HMAC
    // key: a request signed with "" for a known access key passed with the
    // key's full rights, admin included (module review C1: GET 200, PUT
    // and create_bucket done on the old code). Now a closed server knows
    // no key: every signed request is refused 403, whatever its secret
    Fixture f;
    f.start();
    auto good = f.client();
    ASSERT_TRUE(good.create_bucket("bkt"));
    ASSERT_TRUE(good.put("bkt", "k", "v"));
    auto empty = f.client("demo", "");
    auto before = empty.get("bkt", "k");
    ASSERT_FALSE(before);
    EXPECT_EQ(before.error().status(), 403);
    f.server->close();
    auto get = empty.get("bkt", "k");
    ASSERT_FALSE(get);
    EXPECT_EQ(get.error().status(), 403) << str(get.error().message());
    auto put = empty.put("bkt", "written-after-close", "x");
    ASSERT_FALSE(put);
    EXPECT_EQ(put.error().status(), 403);
    auto admin = empty.create_bucket("another");
    ASSERT_FALSE(admin);
    EXPECT_EQ(admin.error().status(), 403);
    auto real = good.get("bkt", "k");
    ASSERT_FALSE(real);
    EXPECT_EQ(real.error().status(), 403);
    f.server.reset();
}

TEST(S3Server, AKeyWithAnEmptySecretIsRefusedAtConstruction) {
    // a key nobody needs a secret for: a mistake of the program knowable
    // before the call (RULES §4 "Errors"), refused before anything is made
    s3::server_options o;
    o.keys.push_back(s3::key{"demo", "demo-secret", {}, true});
    o.keys.push_back(s3::key{"open", "", {}, false});
    auto st = s3::storage::memory();
    try {
        s3::server s(st, o);
        ADD_FAILURE() << "a key with an empty secret was taken";
    } catch (const std::invalid_argument& e) {
        EXPECT_STREQ(e.what(), "s3::server: a key with an empty secret");
    }
    s3::key moved{"m", "m-secret", {}, false};
    s3::key taken = std::move(moved);   // a moved-from key's secret is empty
    o.keys = {moved};
    EXPECT_THROW(s3::server(st, o), std::invalid_argument);
    // serve and async_serve refuse it at the call, before a task is made
    EXPECT_THROW((void)s3::serve("127.0.0.1:0", "/nonexistent-root", {s3::key{"open", "", {}, false}}), std::invalid_argument);
    EXPECT_THROW((void)s3::async_serve("127.0.0.1:0", "/nonexistent-root", {s3::key{"open", "", {}, false}}), std::invalid_argument);
    // a key with its secret is taken
    o.keys = {taken};
    s3::server ok(st, o);
    ok.close();
}

TEST(S3Server, ServerSideEncryptionWithTheClientsKey) {
    Fixture f;
    f.tls = true;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    // the key is a crypto::secret<32> (DESIGN 765): made from 32 random
    // bytes of a secret_bytes, copied by name into the options
    crypto::secret_bytes kb(32);
    crypto::random::fill(kb);
    s3::sse_customer_key k(kb);
    EXPECT_TRUE(crypto::secret_bytes(k.key) == kb);
    EXPECT_THROW(s3::sse_customer_key(crypto::secret_bytes(16)), std::invalid_argument);
    EXPECT_TRUE(s3::sse_customer_key(k) == k);
    std::string data = bytes_of(100000, 13);
    auto w = s3.put("bkt", "c.bin", as_bytes(data), {.sse_customer = s3::sse_customer_key(k)});
    ASSERT_TRUE(w) << str(w.error().message());
    EXPECT_NE(str(w->etag), sgcl::net::sigv4::detail::hex(crypto::md5::of(as_bytes(data))));   // not the MD5
    s3::get_options with_key;
    with_key.sse_customer = k;   // an assignment copies it too
    EXPECT_TRUE(str(*s3.get("bkt", "c.bin", with_key)->bytes()) == data);
    EXPECT_TRUE(s3.head("bkt", "c.bin", with_key));
    auto part = s3.get("bkt", "c.bin", {.range = s3::byte_range{65000, 66000}, .sse_customer = s3::sse_customer_key(k)});
    EXPECT_TRUE(str(*part->bytes()) == data.substr(65000, 1001));
    // no key, another key
    EXPECT_EQ(s3.get("bkt", "c.bin").error().status(), 400);
    crypto::secret_bytes ob = kb.clone();
    ob.as_span()[0] = byte(uint8_t(ob.as_span()[0]) ^ 1);
    s3::sse_customer_key other(ob);
    EXPECT_FALSE(other == k);
    EXPECT_EQ(str(s3.get("bkt", "c.bin", {.sse_customer = s3::sse_customer_key(other)}).error().code()), "AccessDenied");
    // a copy under the same key, a part of a multipart upload under it
    ASSERT_TRUE(s3.copy("bkt", "c.bin", "bkt", "c2.bin", {.sse_customer = s3::sse_customer_key(k)}));
    EXPECT_TRUE(str(*s3.get("bkt", "c2.bin", with_key)->bytes()) == data);
    // over plain HTTP: refused
    Fixture plain;
    plain.start();
    auto p = plain.client();
    ASSERT_TRUE(p.create_bucket("bkt"));
    EXPECT_EQ(str(p.put("bkt", "x", "y", {.sse_customer = s3::sse_customer_key(k)}).error().code()), "InvalidRequest");
}

TEST(S3Server, DirectoryRestartAndSweep) {
    auto dir = temp_dir("restart");
    std::string root = dir.string();
    std::string upload_id;
    {
        Fixture f;
        f.start(s3::storage::directory(sgcl::string(root)).value());
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        ASSERT_TRUE(s3.create_bucket("ver"));
        ASSERT_TRUE(s3.set_versioning("ver", true));
        ASSERT_TRUE(s3.put("bkt", "a.txt", "first", {.metadata = {{"k", "v"}}}));
        ASSERT_TRUE(s3.put("bkt", "dir/b.txt", "second"));
        ASSERT_TRUE(s3.put("ver", "k", "one"));
        ASSERT_TRUE(s3.put("ver", "k", "two"));
        ASSERT_TRUE(s3.set_lifecycle("bkt", {s3::lifecycle_rule{"r", "tmp/", 3, {}, {}}}));
        auto id = s3.create_multipart("bkt", "m.bin").value();
        upload_id = str(id);
        ASSERT_TRUE(s3.upload_part("bkt", "m.bin", id, 1, sgcl::string("part")));
    }
    // what a crash would leave: a blob no description names, a temporary file
    auto objects = dir / "bkt" / "objects";
    ASSERT_TRUE(std::filesystem::exists(objects));
    std::ofstream(objects / "orphan.data") << "never committed";
    std::ofstream(objects / "x.meta.tmp1234") << "half";
    {
        Fixture f;
        auto st = s3::storage::directory(sgcl::string(root));
        ASSERT_TRUE(st) << str(st.error().message());
        f.start(*st);
        auto s3 = f.client();
        EXPECT_EQ(f.storage->buckets().size(), 2u);
        auto a = s3.get("bkt", "a.txt");
        ASSERT_TRUE(a);
        EXPECT_EQ(str(*a->text()), "first");
        EXPECT_EQ(str(a->info().metadata[0].second), "v");
        EXPECT_EQ(str(*s3.get("bkt", "dir/b.txt")->text()), "second");
        EXPECT_EQ(str(*s3.get("ver", "k")->text()), "two");
        EXPECT_EQ(s3.list_versions("ver").value().objects.size(), 2u);
        EXPECT_EQ(s3.lifecycle("bkt").value().size(), 1u);
        auto ups = s3.list_multipart_uploads("bkt").value();
        ASSERT_EQ(ups.size(), 1u);
        EXPECT_EQ(str(ups[0].upload_id), upload_id);
        EXPECT_EQ(s3.list_parts("bkt", "m.bin", ups[0].upload_id).value().size(), 1u);
        EXPECT_FALSE(std::filesystem::exists(objects / "orphan.data"));
        EXPECT_FALSE(std::filesystem::exists(objects / "x.meta.tmp1234"));
        // an overwrite leaves one blob of the key
        ASSERT_TRUE(s3.put("bkt", "a.txt", "third"));
        size_t blobs = 0;
        for (auto& e : std::filesystem::recursive_directory_iterator(objects)) {
            blobs += e.path().extension() == ".data";
        }
        EXPECT_EQ(blobs, 2u);   // a.txt and dir/b.txt
    }
    // a directory of another format
    auto other = temp_dir("other-format");
    std::ofstream(other / "format") << "something else\n";
    EXPECT_FALSE(s3::storage::directory(sgcl::string(other.string())));
    std::filesystem::remove_all(dir);
    std::filesystem::remove_all(other);
}

TEST(S3Server, EventsAfterTheCommit) {
    struct Seen {
        std::mutex m;
        std::vector<std::string> lines;
    };
    sgcl::tracked_ptr<Seen> seen = sgcl::make_tracked<Seen>();
    Fixture f;
    f.so.on_event = [seen](const s3::event& e) -> async::task<> {
        const char* kinds[] = {"created", "removed", "version_created", "delete_marker_created", "expired"};
        std::lock_guard g(seen->m);
        seen->lines.push_back(std::string(kinds[int(e.kind)]) + " " + str(e.bucket) + "/" + str(e.key) + " " + std::to_string(e.size) + " " + str(e.access_key));
        co_return;
    };
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("bkt", "a", "hello"));
    ASSERT_TRUE(s3.copy("bkt", "a", "bkt", "c"));
    ASSERT_TRUE(s3.remove("bkt", "a"));
    ASSERT_TRUE(s3.remove("bkt", "never"));
    ASSERT_FALSE(s3.put("bkt", "x", "y", {.if_match = "nope"}));   // never committed: no event
    ASSERT_TRUE(s3.set_versioning("bkt", true));
    ASSERT_TRUE(s3.put("bkt", "v", "1"));
    ASSERT_TRUE(s3.remove("bkt", "v"));
    // the five events waited for within the hang net (RULES, tests
    // under load: 2 s was short of it)
    (void)test_wait::eventually([&] {
        std::lock_guard g(seen->m);
        return seen->lines.size() >= 5;
    });
    std::lock_guard g(seen->m);
    ASSERT_EQ(seen->lines.size(), 5u);
    EXPECT_EQ(seen->lines[0], "created bkt/a 5 demo");
    EXPECT_EQ(seen->lines[1], "created bkt/c 5 demo");
    EXPECT_EQ(seen->lines[2], "removed bkt/a 5 demo");
    EXPECT_EQ(seen->lines[3], "version_created bkt/v 1 demo");
    EXPECT_EQ(seen->lines[4], "delete_marker_created bkt/v 0 demo");
}

// on_event throwing, both kinds (as a coroutine's exception and as a throw
// before its task): on_error told once an event, and the next event goes on
// to the handler; the requests were answered before (an event follows the
// commit); on_unhandled hears nothing. Before, the exception was dropped
// unseen (DESIGN 1244)
TEST(S3Server, AThrowingOnEventIsToldAndTheNextGoesOn) {
    hook_throw::CountUnhandled unhandled;
    tracked_ptr log = make_tracked<hook_throw::Log>();
    struct Seen {
        std::mutex m;
        std::vector<std::string> keys;
    };
    sgcl::tracked_ptr<Seen> seen = sgcl::make_tracked<Seen>();
    Fixture f;
    hook_throw::tell_into(f.so, log);
    f.so.on_event = [seen](const s3::event& e) -> async::task<> {
        if (e.key == "boom1") {
            hook_throw::raise(hook_throw::kind::other);   // before the task
        }
        return [](sgcl::tracked_ptr<Seen> seen, s3::event e) -> async::task<> {
            if (e.key == "boom0") {
                hook_throw::raise(hook_throw::kind::standard);   // inside it
            }
            std::lock_guard g(seen->m);
            seen->keys.push_back(str(e.key));
            co_return;
        }(seen, e);
    };
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.put("bkt", "boom0", "x"));
    ASSERT_TRUE(s3.put("bkt", "boom1", "x"));
    ASSERT_TRUE(s3.put("bkt", "fine", "x"));
    ASSERT_TRUE(test_wait::eventually([&] {
        std::lock_guard g(seen->m);
        return seen->keys.size() == 1 && log->size() == 2;
    }));
    {
        std::lock_guard g(seen->m);
        EXPECT_EQ(seen->keys[0], "fine");
    }
    for (size_t i = 0; i < 2; ++i) {
        EXPECT_TRUE(hook_throw::told(log->at(i), hook_throw::kinds[i])) << log->at(i);
        EXPECT_EQ(log->at(i).find("on_event threw"), 0u) << log->at(i);
    }
    EXPECT_EQ(hook_throw::unhandled.load(), 0);
}

TEST(S3Server, EventsThroughTheChannelAndAFullQueue) {
    {
        Fixture f;
        f.so.event_queue = 4;
        f.start();
        auto events = f.server->events();
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        for (int i = 0; i < 3; ++i) {
            ASSERT_TRUE(s3.put("bkt", sgcl::string("k" + std::to_string(i)), "x"));
        }
        for (int i = 0; i < 3; ++i) {
            auto e = events.try_receive();
            ASSERT_TRUE(e);
            EXPECT_EQ(str(e->key), "k" + std::to_string(i));
            EXPECT_EQ(str(e->etag), "9dd4e461268c8034f5c8564e155c67a6");
        }
        EXPECT_FALSE(events.try_receive());
        // a full queue holds the writes back until the program takes them
        for (int i = 0; i < 4; ++i) {
            ASSERT_TRUE(s3.put("bkt", "fill", "x"));
        }
        auto held = async::spawn(s3.async_put("bkt", "held", "x"));
        std::this_thread::sleep_for(200ms);
        EXPECT_FALSE(held.done());
        EXPECT_TRUE(events.try_receive());
        EXPECT_TRUE(held.wait());
        f.server->close();
        int left = 0;
        while (events.receive().wait()) {
            ++left;
        }
        EXPECT_EQ(left, 4);
    }
    {
        Fixture f;
        f.so.event_queue = 2;
        f.so.block_when_full = false;
        f.start();
        auto events = f.server->events();
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        for (int i = 0; i < 5; ++i) {
            ASSERT_TRUE(s3.put("bkt", "k", "x"));
        }
        EXPECT_EQ(f.server->events_dropped(), 3u);
    }
}

TEST(S3Server, Lifecycle) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.create_bucket("ver"));
    ASSERT_TRUE(s3.set_versioning("ver", true));
    ASSERT_TRUE(s3.put("bkt", "tmp/a", "x"));
    ASSERT_TRUE(s3.put("bkt", "keep/a", "x"));
    ASSERT_TRUE(s3.put("ver", "tmp/k", "1"));
    ASSERT_TRUE(s3.put("ver", "tmp/k", "2"));
    auto id = s3.create_multipart("bkt", "tmp/up").value();
    // rules of zero days: due at once
    ASSERT_TRUE(f.server->set_lifecycle("bkt", {s3::lifecycle_rule{"tmp", "tmp/", 0, {}, 0}}));
    ASSERT_TRUE(s3.set_lifecycle("ver", {s3::lifecycle_rule{"tmp", "tmp/", 0, 0, {}}}));
    EXPECT_EQ(s3.lifecycle("ver").value()[0].noncurrent_expire_days.value_or(-1), 0);
    f.server->apply_lifecycle();
    EXPECT_FALSE(s3.get("bkt", "tmp/a"));
    EXPECT_TRUE(s3.get("bkt", "keep/a"));
    EXPECT_EQ(s3.list_multipart_uploads("bkt").value().size(), 0u);
    EXPECT_EQ(str(s3.list_parts("bkt", "tmp/up", id).error().code()), "NoSuchUpload");
    // versioned: the current version gets a delete marker, the noncurrent one goes
    auto versions = s3.list_versions("ver").value();
    ASSERT_GE(versions.objects.size(), 1u);
    EXPECT_TRUE(versions.objects[0].delete_marker);
    f.server->async_apply_lifecycle().wait();
    // a marker left alone goes too
    f.server->apply_lifecycle();
    EXPECT_LE(s3.list_versions("ver").value().objects.size(), 1u);
    // rules removed
    ASSERT_TRUE(s3.set_lifecycle("bkt", {}));
    EXPECT_TRUE(s3.lifecycle("bkt").value().empty());
    EXPECT_EQ(str(f.server->set_lifecycle("nobucket", {}).error().code()), "NoSuchBucket");
}

TEST(S3Server, Cors) {
    Fixture f;
    f.so.cors_origins = {sgcl::string("https://app.example.com")};
    f.start();
    auto preflight = http::request("OPTIONS", f.url() + sgcl::string("/bkt/k"));
    preflight.set_header("Origin", "https://app.example.com");
    preflight.set_header("Access-Control-Request-Method", "PUT");
    preflight.set_header("Access-Control-Request-Headers", "content-type");
    auto r = f.ts->client().send(preflight).value();
    EXPECT_EQ(r.status(), 200);
    EXPECT_EQ(str(r.header("Access-Control-Allow-Origin")), "https://app.example.com");
    EXPECT_EQ(str(r.header("Access-Control-Allow-Headers")), "content-type");
    auto other = http::request("OPTIONS", f.url() + sgcl::string("/bkt/k"));
    other.set_header("Origin", "https://evil.example.com");
    auto o = f.ts->client().send(other).value();
    EXPECT_TRUE(o.header("Access-Control-Allow-Origin").empty());
}

TEST(S3Server, WritesOfOneKeyFromManyTasks) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    ASSERT_TRUE(s3.create_bucket("ver"));
    ASSERT_TRUE(s3.set_versioning("ver", true));
    vector<async::task<expected<s3::object_info, s3::error>>> tasks;
    for (int i = 0; i < 32; ++i) {
        auto t = s3.async_put(i % 2 ? "bkt" : "ver", "same", sgcl::string("writer " + std::to_string(i)));
        (void)t.spawn();
        tasks.push_back(std::move(t));
    }
    for (auto& t : tasks) {
        EXPECT_TRUE(t.wait());
    }
    auto b = s3.get("bkt", "same");
    ASSERT_TRUE(b);
    EXPECT_EQ(str(*b->text()).rfind("writer ", 0), 0u);
    EXPECT_EQ(s3.list_versions("bkt").value().objects.size(), 1u);
    EXPECT_EQ(s3.list_versions("ver").value().objects.size(), 16u);
}

TEST(S3Server, ServeInOneLine) {
    auto dir = temp_dir("serve");
    auto l = *net::tcp::listen("127.0.0.1:0");
    uint16_t port = l.local_endpoint().port();
    (void)l.close();
    async::stop_source stop;
    auto serving = async::spawn(s3::async_serve(sgcl::string("127.0.0.1:" + std::to_string(port)), sgcl::string(dir.string()), {{"minio", "minio123", {}, true}}, stop.token()));
    s3::options o;
    o.credentials.access_key = "minio";
    o.credentials.secret_key = "minio123";
    s3::client c(sgcl::string("http://127.0.0.1:" + std::to_string(port)), o);
    // the server up: asked until it answers, within the hang net
    // (RULES, tests under load: 2 s was short of it)
    ASSERT_TRUE(test_wait::eventually([&] { return c.create_bucket("bkt").has_value(); }));
    ASSERT_TRUE(c.put("bkt", "k", "v"));
    EXPECT_EQ(str(*c.get("bkt", "k")->text()), "v");
    stop.request_stop();
    auto r = serving.wait();
    EXPECT_TRUE(r) << str(r.error().message());
    std::filesystem::remove_all(dir);
}

// Keys of empty segments as the AWS SDKs and CLI send them (no "/" encoded):
// "a//b", a leading "/", a trailing "/", and "%2F", each its own object; the
// router's redirect of "//" kept for any other route
TEST(S3Server, KeysOfEmptySegments) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    struct Case {
        const char* path;
        const char* key;
    } cases[] = {{"/bkt/a//b", "a//b"}, {"/bkt//lead", "/lead"}, {"/bkt/trail/", "trail/"}, {"/bkt/x%2Fy", "x/y"}, {"/bkt///", "//"}};
    for (auto& c : cases) {
        http::request put("PUT", f.url() + sgcl::string(c.path));
        put.set_body(sgcl::string(std::string("body of ") + c.key));
        auto r = send_signed(f, put);
        ASSERT_EQ(r.status(), 200) << c.path << ": " << str(*r.text());
        auto got = send_signed(f, http::request("GET", f.url() + sgcl::string(c.path)));
        EXPECT_EQ(got.status(), 200) << c.path;
        EXPECT_EQ(str(*got.text()), std::string("body of ") + c.key);
        // the module's client reaches the same object by its key
        EXPECT_EQ(str(*s3.get("bkt", sgcl::string(c.key))->text()), std::string("body of ") + c.key) << c.key;
    }
    auto l = s3.list("bkt").value();
    std::vector<std::string> keys;
    for (auto& o : l.objects) {
        keys.push_back(str(o.key));
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"//", "/lead", "a//b", "trail/", "x/y"}));
    // another route of the same http::server still has the router's redirect
    http::server front;
    front.route("/bkt/", f.server->handler());
    front.route("/other/", [](http::request, http::response_writer w) { w.write(sgcl::string("other")); });
    http::test_server ts(front);
    auto other = ts.client();
    other.follow_redirects = false;
    EXPECT_EQ(other.get(ts.url() + sgcl::string("/other//x")).value().status(), 307);
    http::request raw("GET", ts.url() + sgcl::string("/bkt/a//b"));
    net::sigv4::sign(raw, demo());
    auto r = ts.client().send(raw).value();
    EXPECT_EQ(r.status(), 200);
    EXPECT_EQ(str(*r.text()), "body of a//b");
    // wrapped by a middleware, the route keeps the raw path too
    http::server wrapped;
    wrapped.route("/", http::cors().wrap(f.server->handler()));
    http::test_server tw(wrapped);
    http::request raw2("GET", tw.url() + sgcl::string("/bkt/a//b"));
    net::sigv4::sign(raw2, demo());
    EXPECT_EQ(tw.client().send(raw2).value().status(), 200);
}

// The audit's findings (DESIGN 540, net-mail-cloud 8, 14, 18 and the
// single object's key error): each case below was answered otherwise
// before the repair

// net-mail-cloud 8: a CompleteMultipartUpload claims its upload. While one is
// in flight (held here in its commit by a full event queue), a second
// complete, a part's upload and an abort of it are answered 409
// OperationAborted (they made a second version of the same blobs, replaced a
// part under it, removed its parts); the one version made reads whole
TEST(S3Audit, CompleteClaimsTheUpload) {
    Fixture f;
    f.so.event_queue = 1;
    f.start();
    auto events = f.server->events();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("ver"));
    ASSERT_TRUE(s3.set_versioning("ver", true));
    auto id = s3.create_multipart("ver", "m.bin").value();
    std::string p1 = bytes_of(5 * 1024 * 1024, 7), p2 = "the end";
    auto e1 = s3.upload_part("ver", "m.bin", id, 1, as_bytes(p1)).value();
    auto e2 = s3.upload_part("ver", "m.bin", id, 2, sgcl::string(p2)).value();
    vector<pair<int, sgcl::string>> parts = {{1, e1}, {2, e2}};
    ASSERT_TRUE(s3.put("ver", "fill", "x"));   // the queue full: the next commit waits in it
    auto first = async::spawn(s3.async_complete_multipart("ver", "m.bin", id, parts));
    // its version indexed (before its event, which waits for room): it holds
    // the claim. The waits below are nets (RULES, tests under load:
    // 2 to 5 s were short of it), not measures
    ASSERT_TRUE(test_wait::eventually([&] { return !s3.list_versions("ver", {.prefix = "m.bin"}).value().objects.empty(); }));
    ASSERT_FALSE(first.done());
    // spawned, never waited for here: before the repair it waited for the key's lock
    auto second = async::spawn(s3.async_complete_multipart("ver", "m.bin", id, parts));
    EXPECT_TRUE(test_wait::eventually([&] { return second.done(); }));
    // EXPECT, not ASSERT: the events below are taken whatever these give
    auto replaced = s3.upload_part("ver", "m.bin", id, 2, sgcl::string("another end"));
    EXPECT_EQ(replaced ? std::string("taken") : str(replaced.error().code()), "OperationAborted");
    auto aborted = s3.abort_multipart("ver", "m.bin", id);
    EXPECT_EQ(aborted ? std::string("aborted") : str(aborted.error().code()), "OperationAborted");
    EXPECT_EQ(aborted ? 204 : aborted.error().status(), 409);
    // the events taken: the first complete ends
    ASSERT_TRUE(test_wait::eventually([&] {
        while (events.try_receive()) {
        }
        return first.done() && second.done();
    }));
    auto done = first.wait();
    ASSERT_TRUE(done) << str(done.error().message());
    auto refused = second.wait();
    ASSERT_FALSE(refused);
    EXPECT_EQ(str(refused.error().code()), "OperationAborted");
    EXPECT_EQ(refused.error().status(), 409);
    // one version of the key, whole; the upload ended with it
    auto versions = s3.list_versions("ver", {.prefix = "m.bin"}).value();
    EXPECT_EQ(versions.objects.size(), 1u);
    auto whole = s3.get("ver", "m.bin");
    ASSERT_TRUE(whole) << str(whole.error().message());
    EXPECT_TRUE(str(*whole->bytes()) == p1 + p2);
    EXPECT_EQ(str(s3.abort_multipart("ver", "m.bin", id).error().code()), "NoSuchUpload");
    // a complete refused (a part's ETag wrong) gives the claim back: the next one completes
    auto again = s3.create_multipart("ver", "n.bin").value();
    auto n1 = s3.upload_part("ver", "n.bin", again, 1, sgcl::string("only")).value();
    EXPECT_EQ(str(s3.complete_multipart("ver", "n.bin", again, {{1, "bogus"}}).error().code()), "InvalidPart");
    while (events.try_receive()) {
    }
    auto completed = async::spawn(s3.async_complete_multipart("ver", "n.bin", again, {{1, n1}}));
    ASSERT_TRUE(test_wait::eventually([&] {
        while (events.try_receive()) {
        }
        return completed.done();
    }));
    EXPECT_TRUE(completed.wait());
}

// net-mail-cloud 8 (its review): a complete the storage refuses (500
// InternalError, which a client sends again) gives the upload back whole:
// its parts kept, and the retry completes it
TEST(S3Audit, CompleteRefusedByTheStorageKeepsTheParts) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root writes whatever the mode";
    }
    auto dir = temp_dir("refused");
    {
        Fixture f;
        f.start(s3::storage::directory(sgcl::string(dir.string())).value());
        auto s3 = f.client();
        ASSERT_TRUE(s3.create_bucket("bkt"));
        auto id = s3.create_multipart("bkt", "m.bin").value();
        auto e1 = s3.upload_part("bkt", "m.bin", id, 1, sgcl::string("only part")).value();
        // the bucket's directory read-only: the version's directory cannot be made
        std::filesystem::permissions(dir / "bkt", std::filesystem::perms::owner_read | std::filesystem::perms::owner_exec);
        auto refused = s3.complete_multipart("bkt", "m.bin", id, {{1, e1}});
        std::filesystem::permissions(dir / "bkt", std::filesystem::perms::owner_all);
        ASSERT_FALSE(refused);
        EXPECT_EQ(str(refused.error().code()), "InternalError");
        auto done = s3.complete_multipart("bkt", "m.bin", id, {{1, e1}});
        ASSERT_TRUE(done) << str(done.error().message());
        auto got = s3.get("bkt", "m.bin");
        ASSERT_TRUE(got) << str(got.error().message());
        auto text = got->text();
        ASSERT_TRUE(text) << str(text.error().message());
        EXPECT_EQ(str(*text), "only part");
    }
    std::filesystem::remove_all(dir);
}

// net-mail-cloud 14: a copy of a multipart object is written as one part, so
// it is an object of one part: the MD5 of its bytes as its ETag, no part's
// checksum of the source's; ?partNumber=1 gives the whole copy with the
// whole copy's checksum (it gave part 1's, and a client checking it reported
// the body corrupt)
TEST(S3Audit, CopyOfAMultipartObjectIsOnePart) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    auto id = s3.create_multipart("bkt", "m.bin").value();
    std::string p1 = bytes_of(5 * 1024 * 1024, 8), p2 = bytes_of(1000, 9);
    auto e1 = s3.upload_part("bkt", "m.bin", id, 1, as_bytes(p1)).value();
    auto e2 = s3.upload_part("bkt", "m.bin", id, 2, as_bytes(p2)).value();
    auto source = s3.complete_multipart("bkt", "m.bin", id, {{1, e1}, {2, e2}});
    ASSERT_TRUE(source) << str(source.error().message());
    EXPECT_NE(str(source->etag).find("-2"), std::string::npos);
    auto c = s3.copy("bkt", "m.bin", "bkt", "c.bin");
    ASSERT_TRUE(c) << str(c.error().message());
    auto md5 = crypto::md5::of(as_bytes(p1 + p2));
    EXPECT_EQ(str(c->etag), str(encoding::hex::encode(md5)));
    auto part = s3.get("bkt", "c.bin", {.verify_checksum = true, .part_number = 1});
    ASSERT_TRUE(part) << str(part.error().message());
    EXPECT_EQ(str(part->info().etag), str(c->etag));
    auto bytes = part->bytes();
    ASSERT_TRUE(bytes) << str(bytes.error().message());
    EXPECT_TRUE(str(*bytes) == p1 + p2);
    auto described = s3.head("bkt", "c.bin", {.verify_checksum = true});
    ASSERT_TRUE(described);
    EXPECT_EQ(str(part->info().checksum), str(described->checksum));
    // part 2 of a one-part object: none
    auto none = s3.get("bkt", "c.bin", {.part_number = 2});
    ASSERT_FALSE(none);
    EXPECT_EQ(str(none.error().code()), "InvalidPartNumber");
}

// The single object's route: a key of a segment "." or ".." is
// InvalidArgument, as DeleteObjects answers it (it was KeyTooLongError, "Your
// key is too long"); KeyTooLongError past 1024 bytes alone
TEST(S3Audit, ObjectRouteNamesTheKeyError) {
    Fixture f;
    f.start();
    auto s3 = f.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    for (const char* path : {"/bkt/a%2F..%2Fb", "/bkt/x%2F.", "/bkt/..%2Fk", "/bkt/.%2F.."}) {
        for (const char* method : {"GET", "PUT", "DELETE"}) {
            auto r = send_signed(f, http::request(method, f.url() + sgcl::string(path)));
            EXPECT_EQ(r.status(), 400) << method << " " << path;
            std::string body = str(*r.text());
            EXPECT_NE(body.find("<Code>InvalidArgument</Code>"), std::string::npos) << method << " " << path << ": " << body;
        }
    }
    auto r = send_signed(f, http::request("GET", f.url() + sgcl::string("/bkt/" + std::string(1025, 'k'))));
    EXPECT_EQ(r.status(), 400);
    EXPECT_NE(str(*r.text()).find("<Code>KeyTooLongError</Code>"), std::string::npos);
    auto longest = send_signed(f, http::request("GET", f.url() + sgcl::string("/bkt/" + std::string(1024, 'k'))));
    EXPECT_EQ(longest.status(), 404);
}

// net-mail-cloud 18: a listing grouped at a delimiter steps past each common
// prefix at once (it walked every key under it, holding the store's lock): a
// page of two entries costs about the same over 16 K and 64 K keys under one
// prefix; the pages and the markers as before
TEST(S3Audit, ListingStepsPastACommonPrefix) {
    namespace d = sgcl::net::s3::detail;
    std::map<size_t, d::BucketPlain> made;
    auto gen = [&](size_t n) -> const d::BucketPlain* {
        d::BucketPlain& b = made[n];
        if (b.keys.empty()) {
            b.name = "bkt";
            d::Version v;
            v.etag = "e";
            v.size = 1;
            char key[32];
            for (size_t i = 0; i < n; ++i) {
                std::snprintf(key, sizeof key, "logs/%09zu", i);
                v.key = key;
                b.keys[v.key].push_back(v);
            }
            v.key = "z";
            b.keys[v.key].push_back(v);
        }
        return &b;
    };
    d::StoreState st;
    d::Ctx c;
    c.query["delimiter"] = "/";
    auto f = [&](const d::BucketPlain* b) {
        return d::list_xml(st, *b, c, true, false);
    };
    std::string page = f(gen(1000));
    EXPECT_NE(page.find("<Prefix>logs/</Prefix>"), std::string::npos) << page;
    EXPECT_NE(page.find("<Key>z</Key>"), std::string::npos) << page;
    EXPECT_EQ(page.find("logs/0"), std::string::npos) << page;
    EXPECT_NE(page.find("<KeyCount>2</KeyCount>"), std::string::npos) << page;
    EXPECT_LINEAR(gen, f, linearity::Options{.n = 4096, .max_ratio = 2.5, .min_seconds = 1, .max_n = size_t(1) << 16, .resolution = 1e-5});
    // through the server: pages of one entry, a marker inside a prefix, a marker before the prefix
    Fixture fx;
    fx.start();
    auto s3 = fx.client();
    ASSERT_TRUE(s3.create_bucket("bkt"));
    for (const char* k : {"a/1", "a/2", "b", "c/x", "c/y", "c/z/1", "d"}) {
        ASSERT_TRUE(s3.put("bkt", k, "x"));
    }
    auto names = [](const s3::listing& l) {
        std::string out;
        for (auto& p : l.prefixes) {
            out += "P:" + str(p) + " ";
        }
        for (auto& o : l.objects) {
            out += "K:" + str(o.key) + " ";
        }
        return out;
    };
    EXPECT_EQ(names(s3.list("bkt", {.delimiter = "/", .max_keys = 1}).value()), "P:a/ P:c/ K:b K:d ");
    EXPECT_EQ(names(s3.list("bkt", {.delimiter = "/", .start_after = "a/1"}).value()), "P:c/ K:b K:d ");
    EXPECT_EQ(names(s3.list("bkt", {.prefix = "c/", .delimiter = "/", .start_after = "a"}).value()), "P:c/z/ K:c/x K:c/y ");
    EXPECT_EQ(names(s3.list("bkt", {.prefix = "c/", .delimiter = "/", .max_keys = 1}).value()), "P:c/z/ K:c/x K:c/y ");
}

// The claim of a CompleteMultipartUpload in the frame of a complete that is
// abandoned (DESIGN 597: the sweep that frees the frame runs its locals'
// destructors), together with the server's state (DESIGN 675, M1). The
// claim's destructor locked the store's mutex through `s.store->` and
// searched its buckets: a state destroyed first in that sweep left the
// word null or the mutex destroyed (a lock of it EINVAL, a throw from a
// destructor), and the process ended. Now the claim leaves a dying state
// alone (dies_in_sweep) and reaches the store through if_alive(). The
// claim's own frame here (a task of the test's: the claim as complete_upload
// holds it, its state by the frame's tracked_ptr), waiting on a channel
// dropped with it. Two cases: the state garbage with the frame, in a process
// of its own (the old code ended it), the states' pages made before the
// frames' (a Release build sweeps page after page; a Debug build names the
// state to the sweep first, collector_debug.h); and the state alive, where
// the abandoned claim gives the upload back as before
namespace {
    namespace sd = sgcl::net::s3::detail;

    struct ClaimProbe {
        ~ClaimProbe() {
            ++destroyed;
        }
        inline static std::atomic<int> destroyed = 0;
    };

    async::task<> holds_a_claim(tracked_ptr<sd::ServerState> s, std::string bucket, std::string id, async::channel<int> never, std::atomic<int>* reached) {
        sd::Ctx c;   // the request's, as complete_upload's frame holds it before the claim
        c.bucket = std::string_view(bucket);
        c.query.emplace(sgcl::detail::CountedString("uploadId"), sgcl::detail::CountedString(std::string_view(id)));
        sd::CompletingClaim claim{*s, c};
        ClaimProbe probe;
        ++*reached;
        (void)co_await never.receive();   // never: the channel is dropped, the frame abandoned with the claim held
    }

    tracked_ptr<sd::ServerState> state_with_a_claimed_upload() {
        tracked_ptr<sd::ServerState> s = make_tracked<sd::ServerState>();
        s->store = make_tracked<sd::StoreState>();
        auto& b = s->store->buckets["bkt"];
        b.name = "bkt";
        auto& u = b.uploads["u1"];
        u.id = "u1";
        u.key = "k";
        u.completing = true;
        return s;
    }

    struct StopsTheScheduler {
        ~StopsTheScheduler() {
            async::scheduler::stop();
        }
    };

    SGCL_NOINLINE void abandon_a_claim(tracked_ptr<sd::ServerState> s, std::atomic<int>* reached, bool state_first) {
        async::channel<int> never;
        async::go(holds_a_claim(s, "bkt", "u1", never, reached));
        for (int i = 0; i < 30000 && reached->load() < 1; ++i) {
            std::this_thread::sleep_for(1ms);
        }
#if !defined(NDEBUG)
        if (state_first) {
            sgcl::detail::sweep_first(s.get());
        }
#else
        (void)state_first;
#endif
    }

    template<class P>
    SGCL_NOINLINE bool collect_until(P pred) {
        for (int i = 0; i < 30 && !pred(); ++i) {
            collector::clear_stack(SIZE_MAX);
            collector::force_collect(true);
        }
        return pred();
    }

    // 0: every round's frame destroyed; 1: not reached; 2: not destroyed
    int claims_dying_with_their_state(int rounds) {
        StopsTheScheduler stops;
        (void)state_with_a_claimed_upload();   // the states' pages first
        for (int round = 0; round < rounds; ++round) {
            const int before = ClaimProbe::destroyed;
            std::atomic<int> reached = 0;
            abandon_a_claim(state_with_a_claimed_upload(), &reached, true);
            if (reached.load() < 1) {
                return 1;
            }
            if (!collect_until([&] { return ClaimProbe::destroyed - before == 1; })) {
                return 2;
            }
        }
        return 0;
    }
}

TEST(S3Audit, AnAbandonedCompletesClaimDyingWithItsStateTouchesNothingOfIt) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");   // the process has the collector's threads
    EXPECT_EXIT(std::_Exit(claims_dying_with_their_state(32)), ::testing::ExitedWithCode(0), "");
}

TEST(S3Audit, AnAbandonedCompletesClaimGivesTheUploadBack) {
    StopsTheScheduler stops;
    tracked_ptr<sd::ServerState> s = state_with_a_claimed_upload();
    const int before = ClaimProbe::destroyed;
    std::atomic<int> reached = 0;
    abandon_a_claim(s, &reached, false);
    ASSERT_EQ(reached.load(), 1) << "the task never got there";
    ASSERT_TRUE(collect_until([&] { return ClaimProbe::destroyed - before == 1; })) << "the abandoned frame was not destroyed";
    std::lock_guard<std::mutex> g(s->store->lock);
    EXPECT_FALSE(s->store->buckets["bkt"].uploads["u1"].completing) << "the claim was not given back";
}
