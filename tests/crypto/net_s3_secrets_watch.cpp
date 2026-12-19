//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret surface of net's S3 and SigV4 under the watch (package 1607;
// RULES 3.17, section 13 point 3; net_secret_watch.h): SigV4's signing,
// presigning, verification and aws-chunked bodies in memory; the S3
// client's every operation, the S3 server's, and serve().
//
// The watch searches before any collection can reach what the road made
// (tests/managed_scan.h collects before the road, and again only after the
// search), so a case asserts a road whose work ended: close(), done, an
// error. That a holder dropped without close() leaves nothing once
// collected is another assertion, made by a search after the collection,
// as package 1608's tests make it; every client and server a road here
// makes is closed.
//
// The secrets searched for, in a freed block of any thread during the road
// and its collection and in the managed pages with the collector parked:
// an access key's secret (the client's and the server's copy of it), a
// wrong one, the keys SigV4 derives from it for the day of the signatures
// (AWS's chain: the date key, the region key, the service key and the
// signing key, worked out here by HMAC-SHA256 from the documented chain),
// a session token, an SSE-C key (its bytes and the base64 a request's field
// carries) and the server's SSE-S3 master key.
//
// The hops: the client's road with a session token and an SSE-C key runs
// against a peer of the test's own on a Unix socket in the test's temporary
// directory (net_auth_watch.h: plain system calls, buffers on its threads'
// stacks, zeroed), since the token and the key cross the hop in the clear
// and a server of the library would hold them in a received head, which
// RULES 3.6 b leaves outside the count (DESIGN 1406). The client against
// the library's server runs on such a socket too, with no secret in a head
// (the signature is no secret); serve() and async_serve() listen on the
// loopback (TCP of the machine's kernel, no buffer of a library between).
// No simulated network: it keeps a stream's bytes in managed segments of
// its own.
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/thread.h>
#include <sgcl/crypto/hmac.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/sha256.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/io/file.h>
#include <sgcl/io/stream.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/s3.h>
#include <sgcl/net/sigv4.h>
#include <tests/common/temp_dir.h>
#include <tests/crypto/net_auth_watch.h>
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <mutex>
#include <string>
#include <string_view>

using namespace sgcl;
using namespace secret_watch;
using namespace auth_watch;
namespace s3 = sgcl::net::s3;
namespace sigv4 = sgcl::net::sigv4;
namespace http = sgcl::net::http;

namespace {
    constexpr std::string_view AccessKey = "AKIDWATCH";
    constexpr std::string_view Endpoint = "http://127.0.0.1:9000";

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    template<class T>
    auto done(async::task<T> t) {
        return async::spawn(std::move(t)).wait();
    }

    // The day of a signature made now, "YYYYMMDD" in UTC
    std::string today() {
        const time_t t = ::time(nullptr);
        tm g{};
        (void)gmtime_r(&t, &g);
        char b[16];
        (void)std::strftime(b, sizeof b, "%Y%m%d", &g);
        return b;
    }

    // SigV4's chain of keys (AWS's Signature Version 4 documentation):
    // kDate = HMAC("AWS4" + secret, day), kRegion = HMAC(kDate, region),
    // kService = HMAC(kRegion, service), kSigning = HMAC(kService,
    // "aws4_request"); on the stack, zeroed when it goes
    struct Chain {
        unsigned char date[32] = {}, region[32] = {}, service[32] = {}, signing[32] = {};

        Chain(std::string_view secret, std::string_view day, std::string_view region_name = "us-east-1", std::string_view service_name = "s3") {
            Text<128> k;
            k.put("AWS4");
            k.put(secret);
            put(date, crypto::hmac<crypto::sha256>::of(bytes_of(day), bytes_of(k.view())));
            put(region, crypto::hmac<crypto::sha256>::of(bytes_of(region_name), span<const byte>(reinterpret_cast<const byte*>(date), 32)));
            put(service, crypto::hmac<crypto::sha256>::of(bytes_of(service_name), span<const byte>(reinterpret_cast<const byte*>(region), 32)));
            put(signing, crypto::hmac<crypto::sha256>::of(bytes_of("aws4_request"), span<const byte>(reinterpret_cast<const byte*>(service), 32)));
        }

        Chain(const Chain&) = delete;
        Chain& operator=(const Chain&) = delete;

        ~Chain() {
            crypto::detail::secure_zero(date, sizeof date);
            crypto::detail::secure_zero(region, sizeof region);
            crypto::detail::secure_zero(service, sizeof service);
            crypto::detail::secure_zero(signing, sizeof signing);
        }

        void name(Known& k, const char* group) const {
            k.add(group, date, 32);
            k.add(group, region, 32);
            k.add(group, service, 32);
            k.add(group, signing, 32);
        }

        bool same_as(const crypto::secret<32>& key) const noexcept {
            return std::memcmp(key.bytes().data(), signing, 32) == 0;
        }

    private:
        template<class A>
        static void put(unsigned char* to, const A& a) noexcept {
            std::memcpy(to, a.data(), 32);
        }
    };

    // An SSE-C key: its 32 bytes and the base64 a request's field carries
    struct CustomerKey {
        unsigned char raw[32] = {};
        Text<48> b64;

        CustomerKey() {
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
            put_base64(b64, std::string_view(reinterpret_cast<const char*>(raw), sizeof raw));
        }

        CustomerKey(const CustomerKey&) = delete;
        CustomerKey& operator=(const CustomerKey&) = delete;

        ~CustomerKey() {
            crypto::detail::secure_zero(raw, sizeof raw);
        }

        s3::sse_customer_key key() const {
            crypto::secret_bytes b(32);
            std::memcpy(b.as_span().data(), raw, sizeof raw);
            return s3::sse_customer_key(b);
        }
    };

    io::reader reader_of(std::string_view data) {
        return io::reader(make_tracked<io::buffer>(string(data)));
    }

    span<const byte> span_of(const std::string& s) noexcept {
        return span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size());
    }

    // A request as a server would have read it: the sent one's method,
    // target, fields and body (SigV4's verification and aws-chunked's reader
    // in memory). Only requests without a secret field are made so
    http::request received(const http::request& sent, std::string_view body = {}) {
        auto u = sent.url();
        auto r = http::test_request(sent.method(), u.request_target(), string_view(body));
        r.set_header(string("Host"), u.host());
        for (auto f : sent.headers()) {
            if (f.first.as_string_view() != "Host") {
                r.set_header(f.first, f.second);
            }
        }
        return r;
    }
}

// --- SigV4 in memory --------------------------------------------------------------

namespace {
    struct SigV4Road {
        size_t steps = 0;
        size_t refused = 0;
    };

    SGCL_NOINLINE void sigv4_road(std::string_view secret, std::string_view wrong, std::string_view token, SigV4Road& r, const Chain& chain) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        const time::datetime at = time::datetime::from_unix(1369353600, time::zone::utc());   // 2013-05-24, the documentation's day
        sigv4::options so;
        so.time = at;
        sigv4::credentials cr;
        cr.access_key = string(AccessKey);
        cr.secret_key = crypto::secret_text(secret);
        cr.session_token = crypto::secret_text(token);
        sigv4::credentials plain;
        plain.access_key = string(AccessKey);
        plain.secret_key = crypto::secret_text(secret);
        // the environment's credentials, the same as the program's
        auto env = sigv4::credentials::from_environment();
        step(__LINE__, env.has_value() && *env == cr && !(*env == plain));
        // the day's key
        const crypto::secret<32> day_key = sigv4::signing_key(cr.secret_key, at, "us-east-1", "s3");
        step(__LINE__, chain.same_as(day_key));
        // a request signed with the session token: a secret field of its
        // own, let go of once used (the page's way)
        {
            http::request g(string("GET"), string("http://bkt.s3.test/k?x=1"));
            sigv4::sign(g, cr, so);
            step(__LINE__, g.secret_header("X-Amz-Security-Token").as_string_view() == token);
            g.set_secret_header(string("X-Amz-Security-Token"), string_view());
        }
        // a request without a token signed, and verified as a server would:
        // by the key's secret, a wrong secret and an unknown key refused
        auto lookup = [secret](const string& ak) -> optional<crypto::secret_text> {
            return ak.as_string_view() == AccessKey ? optional<crypto::secret_text>(crypto::secret_text(secret)) : nullopt;
        };
        auto wrong_lookup = [wrong](const string&) -> optional<crypto::secret_text> {
            return crypto::secret_text(wrong);
        };
        {
            http::request p(string("PUT"), string("http://bkt.s3.test/k"));
            p.set_body(string("the object's bytes"));
            sigv4::sign(p, plain, so);
            const http::request in = received(p, "the object's bytes");
            auto v = sigv4::verify(in, lookup, so, hour);
            step(__LINE__, v.has_value() && v->access_key == AccessKey);
            r.refused += sigv4::verify(in, wrong_lookup, so, hour) ? 0 : 1;
            r.refused += sigv4::verify(in, [](const string&) -> optional<crypto::secret_text> { return nullopt; }, so, hour) ? 0 : 1;
        }
        // an aws-chunked body: made by the client's side, read back by the
        // server's, every chunk verified; read with a wrong secret refused
        {
            const std::string data(3000, 'c');
            http::request c(string("PUT"), string("http://bkt.s3.test/chunked"));
            c.set_header(string("Content-Encoding"), string("aws-chunked"));
            c.set_header(string("X-Amz-Decoded-Content-Length"), string(std::to_string(data.size())));
            c.set_header(string("Content-Length"), string(std::to_string(sigv4::chunked_length(data.size(), 1024))));
            c.set_header(string("X-Amz-Content-Sha256"), string(sigv4::streaming_payload_hash));
            sigv4::sign(c, plain, so);
            const string seed = sigv4::signature_of(c);
            step(__LINE__, seed.size() == 64);
            auto encoded = sigv4::chunked_writer(reader_of(data), seed.as_string_view(), plain, so, 1024).read_all();
            step(__LINE__, encoded.has_value() && encoded->size() == sigv4::chunked_length(data.size(), 1024));
            if (encoded) {
                const std::string wire(reinterpret_cast<const char*>(encoded->data()), encoded->size());
                const http::request in = received(c, wire);
                auto v = sigv4::verify(in, lookup, so, hour);
                step(__LINE__, v.has_value());
                if (v) {
                    auto back = sigv4::chunked_reader(in.body(), *v, crypto::secret_text(secret)).read_all();
                    step(__LINE__, back.has_value() && back->size() == data.size());
                    const http::request again = received(c, wire);
                    r.refused += sigv4::chunked_reader(again.body(), *v, crypto::secret_text(wrong)).read_all() ? 0 : 1;
                }
            }
        }
        // presigned URLs, with the token and without; an expiry outside its
        // range refused before anything is made
        const string with_token = sigv4::presign("GET", string("http://bkt.s3.test/k"), cr, hour, so);
        const string without = sigv4::presign("PUT", string("http://bkt.s3.test/k"), plain, minute, so);
        step(__LINE__, with_token.as_string_view().find("X-Amz-Security-Token=") != std::string_view::npos &&
                           without.as_string_view().find("X-Amz-Signature=") != std::string_view::npos);
        try {
            (void)sigv4::presign("GET", string("http://bkt.s3.test/k"), cr, duration::zero(), so);
        } catch (const std::invalid_argument&) {
            ++r.refused;
        }
        // credentials copied along (each copy its own storage), compared
        sigv4::credentials copy = cr;
        step(__LINE__, copy == cr);
        copy.session_token.clear();
        step(__LINE__, !(copy == cr) && copy == plain);
        // no environment, no credentials
        ::unsetenv("AWS_SECRET_ACCESS_KEY");
        step(__LINE__, !sigv4::credentials::from_environment().has_value());
    }
}

// SigV4 in memory: from_environment(), ==, signing_key(), sign() with a
// session token, verify() by the right secret and refused by a wrong one
// and an unknown key, chunked_writer() and chunked_reader() (a wrong
// secret refused), signature_of(), presign() with a token and without.
// Nothing of the secret, of the keys derived from it or of the token lies
// in a freed block or in managed memory, nor the token as presign()'s query
// writes it in a freed block (the URL is the program's). The environment's copies of the
// secret and the token are the C library's (setenv), neither operator new
// nor managed memory: not searched, and not the library's
TEST(NetS3SecretsWatch_Tests, SigV4LeavesNoSecretBehind) {
    Text<48> secret, wrong, token;
    make_token(secret, 40);
    make_token(wrong, 40);
    make_token(token, 40);
    const Chain chain(secret.view(), "20130524");
    const Chain wrong_chain(wrong.view(), "20130524");
    ::setenv("AWS_ACCESS_KEY_ID", std::string(AccessKey).c_str(), 1);
    ::setenv("AWS_SECRET_ACCESS_KEY", std::string(secret.view()).c_str(), 1);
    ::setenv("AWS_SESSION_TOKEN", std::string(token.view()).c_str(), 1);
    Known k;
    k.add("secret key", secret.view());
    k.add("wrong secret", wrong.view());
    k.add("session token", token.view());
    // the token as a presigned URL's query writes it (RFC 3986 2.1, SigV4's
    // URI-encoding): the URL is the program's, so out of the managed search;
    // a freed block holding it is searched
    Text<160> escaped;
    put_percent(escaped, token.view());
    k.add_outside("token in a query", escaped.view(), AllForms, "the presigned URL is the program's (DESIGN 1347)");
    chain.name(k, "signing keys");
    wrong_chain.name(k, "signing keys");
    SigV4Road r;
    const Outcome o = run(k, false, [&] { sigv4_road(secret.view(), wrong.view(), token.view(), r, chain); });
    ::unsetenv("AWS_ACCESS_KEY_ID");
    ::unsetenv("AWS_SECRET_ACCESS_KEY");
    ::unsetenv("AWS_SESSION_TOKEN");
    EXPECT_EQ(r.steps, 12u);
    EXPECT_EQ(r.refused, 4u);
    expect_clean("sigv4", k, o);
}


// --- the S3 client with a session token and an SSE-C key ------------------------------

namespace {
    // A service of the test's own on a Unix socket: S3's REST API as far as
    // the road asks (AWS's API reference: PutObject, GetObject, HeadObject,
    // CopyObject, the multipart upload, ListBuckets), objects in a map,
    // no signature checked. What it heard counted: every request carrying
    // the session token, every one carrying the SSE-C key (and the copy's
    // source key) as the case's base64; one with another key refused 403
    struct Service {
        std::string_view token;
        std::string_view key_b64;
        std::mutex lock;
        std::map<std::string, std::string> objects;
        size_t with_token = 0;
        size_t with_key = 0;
        size_t refused = 0;
        int uploads = 0;

        void serve(const PeerRequest& r, PeerAnswer& a) {
            std::lock_guard<std::mutex> g(lock);
            with_token += r.header("X-Amz-Security-Token") == token ? 1 : 0;
            const std::string_view key = r.header("x-amz-server-side-encryption-customer-key");
            const std::string_view source_key = r.header("x-amz-copy-source-server-side-encryption-customer-key");
            if ((!key.empty() && key != key_b64) || (!source_key.empty() && source_key != key_b64)) {
                ++refused;
                a.status(403);
                a.header("Content-Type", "application/xml");
                a.body("<?xml version=\"1.0\" encoding=\"UTF-8\"?><Error><Code>AccessDenied</Code><Message>another key</Message></Error>");
                return;
            }
            with_key += key.empty() ? 0 : 1;
            with_key += source_key.empty() ? 0 : 1;
            if (!key.empty()) {
                a.header("x-amz-server-side-encryption-customer-algorithm", "AES256");
                a.header("x-amz-server-side-encryption-customer-key-MD5", r.header("x-amz-server-side-encryption-customer-key-MD5"));
            }
            const std::string path(r.path());
            const std::string_view q = r.query();
            if (path == "/" && r.method == "GET") {
                a.header("Content-Type", "application/xml");
                a.body("<?xml version=\"1.0\" encoding=\"UTF-8\"?><ListAllMyBucketsResult xmlns=\"http://s3.amazonaws.com/doc/2006-03-01/\"><Owner><ID>o</ID>"
                       "<DisplayName>o</DisplayName></Owner><Buckets><Bucket><Name>bkt</Name><CreationDate>2026-01-01T00:00:00.000Z</CreationDate></Bucket>"
                       "</Buckets></ListAllMyBucketsResult>");
                return;
            }
            if (r.method == "POST" && q.find("uploads") == 0) {
                a.header("Content-Type", "application/xml");
                char id[32];
                std::snprintf(id, sizeof id, "up%d", ++uploads);
                a.body("<?xml version=\"1.0\" encoding=\"UTF-8\"?><InitiateMultipartUploadResult><Bucket>bkt</Bucket><Key>k</Key><UploadId>");
                a.body(id);
                a.body("</UploadId></InitiateMultipartUploadResult>");
                return;
            }
            if (r.method == "PUT" && q.find("partNumber=") != std::string_view::npos) {
                a.header("ETag", "\"part\"");
                return;
            }
            if (r.method == "POST" && q.find("uploadId=") != std::string_view::npos) {
                objects[path] = "assembled";
                a.header("Content-Type", "application/xml");
                a.body("<?xml version=\"1.0\" encoding=\"UTF-8\"?><CompleteMultipartUploadResult><Location>http://s3.test/bkt/k</Location><Bucket>bkt</Bucket>"
                       "<Key>k</Key><ETag>\"whole-1\"</ETag></CompleteMultipartUploadResult>");
                return;
            }
            if (r.method == "DELETE" && q.find("uploadId=") != std::string_view::npos) {
                a.status(204);
                return;
            }
            if (r.method == "PUT" && !r.header("x-amz-copy-source").empty()) {
                a.header("Content-Type", "application/xml");
                a.body("<CopyObjectResult><ETag>&quot;c&quot;</ETag><LastModified>2026-01-01T00:00:00.000Z</LastModified></CopyObjectResult>");
                return;
            }
            if (r.method == "PUT") {
                objects[path] = std::string(r.body.size() > 64 ? r.body.substr(0, 64) : r.body);
                a.header("ETag", "\"p\"");
                return;
            }
            const auto it = objects.find(path);
            if (it == objects.end()) {
                a.status(404);
                a.header("Content-Type", "application/xml");
                a.body("<?xml version=\"1.0\" encoding=\"UTF-8\"?><Error><Code>NoSuchKey</Code><Message>none</Message></Error>");
                return;
            }
            a.header("ETag", "\"p\"");
            a.header("Last-Modified", "Thu, 01 Jan 2026 00:00:00 GMT");
            a.header("Content-Type", "application/octet-stream");
            if (r.method == "HEAD") {
                a.head_of(it->second.size());
            } else {
                a.body(it->second);
            }
        }
    };

    struct ClientRoad {
        size_t steps = 0;
        size_t refused = 0;
    };

    SGCL_NOINLINE void sse_road(const UnixHttpPeer& peer, std::string_view secret, std::string_view token, const CustomerKey& ck, const CustomerKey& other,
                                const std::string& dir, ClientRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        s3::options o;
        o.credentials.access_key = string(AccessKey);
        o.credentials.secret_key = crypto::secret_text(secret);
        o.credentials.session_token = crypto::secret_text(token);
        o.retries = 0;
        o.http = client_of(peer);
        s3::client c(string_view(Endpoint), o);
        o.credentials = sigv4::credentials();   // the program's copy let go: the client holds its own
        step(__LINE__, c.buckets().has_value());
        s3::put_options po;
        po.sse_customer = ck.key();
        s3::get_options go;
        go.sse_customer = ck.key();
        const std::string data(1000, 'd');
        step(__LINE__, c.put(string("bkt"), string("a"), span_of(data), po).has_value());
        step(__LINE__, c.put(string("bkt"), string("b"), std::string_view("text of b"), po).has_value());
        step(__LINE__, c.put(string("bkt"), string("c"), reader_of(data), uint64_t(data.size()), po).has_value());
        step(__LINE__, done(c.async_put(string("bkt"), string("d"), slice<const byte>(string(data)), po)).has_value());
        auto got = c.get(string("bkt"), string("a"), go);
        step(__LINE__, got.has_value() && got->bytes().has_value());
        step(__LINE__, c.head(string("bkt"), string("b"), go).has_value());
        step(__LINE__, c.download(string("bkt"), string("a"), string(dir + "/a.bin"), go).has_value());
        ASSERT_TRUE(io::write_file(string(dir + "/up.bin"), string(data)).has_value());
        step(__LINE__, c.upload(string("bkt"), string("e"), string(dir + "/up.bin"), po).has_value());
        step(__LINE__, c.copy(string("bkt"), string("a"), string("bkt"), string("f"), po).has_value());
        // a multipart upload under the key: its parts, completed
        auto id = c.create_multipart(string("bkt"), string("m"), po);
        step(__LINE__, id.has_value());
        if (id) {
            step(__LINE__, c.upload_part(string("bkt"), string("m"), *id, 1, std::string_view("the only part")).has_value());
            step(__LINE__, c.complete_multipart(string("bkt"), string("m"), *id, {{1, string("part")}}).has_value());
        }
        // read with another key: the service refuses it
        s3::get_options bad;
        bad.sse_customer = other.key();
        r.refused += c.get(string("bkt"), string("a"), bad) ? 0 : 1;
        // presigned URLs carry the token in their query (the program's URL)
        auto pg = c.presign_get("bkt", "a");
        auto pp = c.presign_put("bkt", "a", minute);
        step(__LINE__, pg.has_value() && pp.has_value() && pg->as_string_view().find("X-Amz-Security-Token=") != std::string_view::npos);
        // closed: no request sent, no URL made
        c.close();
        r.refused += c.buckets() ? 0 : 1;
        r.refused += c.presign_get("bkt", "a") ? 0 : 1;
        o.http.close();
    }
}

// The S3 client with a session token and an SSE-C key: buckets(), put
// (bytes, text, a stream, a slice in a task), get(), head(), download(),
// upload(), copy() under the key (the destination's and the source's),
// create_multipart(), upload_part(), complete_multipart(), a read under
// another key refused, presign_get() and presign_put() with the token,
// close() and the refusals after it. Nothing of the secret, of the keys
// derived from it, of the token or of the SSE-C key (its bytes, its base64)
// lies in a freed block or in managed memory, nor the token as a presigned
// URL's query writes it in a freed block (the URL itself is the program's).
// The service is the test's
// own peer on a Unix socket, on zeroed stack buffers
TEST(NetS3SecretsWatch_Tests, ClientWithTokenAndCustomerKeyLeavesNoSecretBehind) {
    // the constructor from a null pointer is deleted (its row names this case)
    static_assert(!std::is_constructible_v<s3::client, std::nullptr_t>);
    static_assert(!std::is_constructible_v<s3::client, std::nullptr_t, const s3::options&>);
    Text<48> secret, token;
    make_token(secret, 40);
    make_token(token, 40);
    const CustomerKey ck, other;
    const Chain chain(secret.view(), today());
    sgcl_test::TempDir dir("w", std::filesystem::temp_directory_path());
    Service svc;
    svc.token = token.view();
    svc.key_b64 = ck.b64.view();
    UnixHttpPeer peer((dir.path() / "s3").string(), [&svc](const PeerRequest& r, PeerAnswer& a) { svc.serve(r, a); });
    Known k;
    k.add("secret key", secret.view());
    k.add("session token", token.view());
    Text<160> escaped;   // the token as presign_get's and presign_put's query writes it, as above
    put_percent(escaped, token.view());
    k.add_outside("token in a query", escaped.view(), AllForms, "the presigned URL is the program's (DESIGN 1347)");
    k.add("sse-c key", ck.raw, sizeof ck.raw);
    k.add("sse-c key", other.raw, sizeof other.raw);
    chain.name(k, "signing keys");
    ClientRoad r;
    const Outcome o = run(k, false, [&] { sse_road(peer, secret.view(), token.view(), ck, other, dir.path().string(), r); });
    peer.stop();
    EXPECT_EQ(r.steps, 14u);
    EXPECT_EQ(r.refused, 3u);
    EXPECT_EQ(svc.refused, 1u);
    EXPECT_GE(svc.with_token, 14u) << "the token not heard as given";
    EXPECT_GE(svc.with_key, 11u) << "the SSE-C key not heard as its base64";
    expect_clean("s3::client with a token and an SSE-C key", k, o);
}


// --- the S3 client against the library's server -----------------------------------------

namespace {
    // The library's HTTP server on a Unix socket of the test's, an S3
    // server behind it: one listener on its handler(), another on a
    // handler that calls async_serve()
    struct Front {
        http::server by_handler, by_call;
        net::listener l1, l2;
        async::task<expected<void, io::error>> s1, s2;

        Front(const s3::server& s, const std::string& p1, const std::string& p2)
        : l1(value_of(net::unix_domain::listen(string(p1)))), l2(value_of(net::unix_domain::listen(string(p2)))) {
            by_handler.max_body_bytes = 0;
            by_call.max_body_bytes = 0;
            by_handler.route("/", s.handler());
            by_call.route("/", [s](http::request rq, http::response_writer w) -> async::task<> { return s.async_serve(std::move(rq), std::move(w)); });
            s1 = async::spawn(by_handler.async_serve(l1));
            s2 = async::spawn(by_call.async_serve(l2));
        }

        ~Front() {
            by_handler.close();
            by_call.close();
            (void)s1.wait();
            (void)s2.wait();
        }
    };

    s3::client client_at(const std::string& path, std::string_view secret, http::client& h) {
        s3::options o;
        o.credentials.access_key = string(AccessKey);
        o.credentials.secret_key = crypto::secret_text(secret);
        o.retries = 0;
        h = http::client();
        h.proxy = http::proxy();
        h.timeout = std::chrono::seconds(60);
        const string p(path);
        h.dial = [p](const net::url&, async::stop_token) { return net::unix_domain::async_connect(p); };
        o.http = h;
        return s3::client(string_view(Endpoint), o);
    }

    s3::server_options server_options_of(std::string_view secret, const unsigned char* master) {
        s3::server_options so;
        so.keys.push_back(s3::key{string(AccessKey), crypto::secret_text(secret), {}, true});
        crypto::secret_bytes m(32);
        std::memcpy(m.as_span().data(), master, 32);
        so.master_key = std::move(m);
        return so;
    }

    // Objects: every put form, reads, copies, listings, removals; buckets
    SGCL_NOINLINE void objects_road(const std::string& p1, const std::string& p2, std::string_view secret, std::string_view wrong, const unsigned char* master,
                                    const std::string& dir, ClientRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        const s3::server srv(s3::storage::memory(), server_options_of(secret, master));
        {
            Front front(srv, p1, p2);
            http::client h1, h2, hw;
            s3::client c = client_at(p1, secret, h1);
            s3::client cc = client_at(p2, secret, h2);
            s3::client copy = c;
            step(__LINE__, copy == c && !(c == cc));
            copy = cc;
            step(__LINE__, copy == cc);
            step(__LINE__, c.create_bucket(string("bkt")).has_value() && done(cc.async_create_bucket(string("two"))).has_value());
            step(__LINE__, c.bucket_exists(string("bkt")).value_or(false) && !done(cc.async_bucket_exists(string("none"))).value_or(true));
            auto bs = c.buckets();
            auto bs2 = done(cc.async_buckets());
            step(__LINE__, bs.has_value() && bs->size() == 2 && bs2.has_value() && bs2->size() == 2);
            step(__LINE__, c.set_versioning(string("two"), true).has_value() && done(cc.async_set_versioning(string("two"), true)).has_value());
            // every put form
            const std::string data(2000, 'o');
            step(__LINE__, c.put(string("bkt"), string("p1"), span_of(data)).has_value());
            step(__LINE__, c.put(string("bkt"), string("p2"), std::string_view("text")).has_value());
            step(__LINE__, c.put(string("bkt"), string("p3"), reader_of(data), uint64_t(data.size())).has_value());
            step(__LINE__, c.put(string("bkt"), string("p4"), reader_of(data), nullopt).has_value());
            step(__LINE__, done(cc.async_put(string("bkt"), string("p5"), string("a string's own bytes"))).has_value());
            const expected<string, io::error> e = string("an expected's text");
            step(__LINE__, done(cc.async_put(string("bkt"), string("p6"), e)).has_value());
            step(__LINE__, done(cc.async_put(string("bkt"), string("p7"), reader_of(data), uint64_t(data.size()))).has_value());
            step(__LINE__, done(cc.async_put(string("bkt"), string("p8"), slice<const byte>(string(data)))).has_value());
            step(__LINE__, done(cc.async_put(string("two"), string("p9"), string_view("a view"))).has_value());
            // SSE-S3: the server's master key wraps the object's data key
            s3::put_options enc;
            enc.server_side = s3::sse::s3;
            step(__LINE__, c.put(string("bkt"), string("enc"), span_of(data), enc).has_value());
            // reads
            auto g = c.get(string("bkt"), string("enc"));
            step(__LINE__, g.has_value() && g->bytes().value_or(vector<byte>()).size() == data.size());
            auto g2 = done(cc.async_get(string("bkt"), string("p1")));
            step(__LINE__, g2.has_value() && done(g2->async_text()).has_value());
            // an object's own members: what describes it, a range's place,
            // its body as a stream, its bytes in a task, ==, and one given up
            // unread
            s3::get_options part;
            part.range = s3::byte_range{10, 19};
            auto g3 = c.get(string("bkt"), string("p8"), part);
            step(__LINE__, g3.has_value() && *g3 == *g3 && g3->info().size == data.size() && g3->content_range().has_value() &&
                               g3->body().read_all().value_or(vector<byte>()).size() == 10);
            auto g4 = done(cc.async_get(string("bkt"), string("p7")));
            step(__LINE__, g4.has_value() && done(g4->async_bytes()).value_or(vector<byte>()).size() == data.size());
            auto g5 = c.get(string("bkt"), string("p6"));
            step(__LINE__, g5.has_value());
            if (g5) {
                g5->close();
            }
            step(__LINE__, c.head(string("bkt"), string("p2")).has_value() && done(cc.async_head(string("bkt"), string("p3"))).has_value());
            step(__LINE__, c.download(string("bkt"), string("p1"), string(dir + "/d1")).has_value() &&
                               done(cc.async_download(string("bkt"), string("enc"), string(dir + "/d2"))).has_value());
            ASSERT_TRUE(io::write_file(string(dir + "/u"), string(data)).has_value());
            step(__LINE__, c.upload(string("bkt"), string("u1"), string(dir + "/u")).has_value() &&
                               done(cc.async_upload(string("bkt"), string("u2"), string(dir + "/u"))).has_value());
            step(__LINE__, c.copy(string("bkt"), string("p1"), string("two"), string("c1")).has_value() &&
                               done(cc.async_copy(string("bkt"), string("enc"), string("bkt"), string("c2"))).has_value());
            // listings
            auto ls = c.list(string("bkt"));
            step(__LINE__, ls.has_value() && !ls->objects.empty() && done(cc.async_list(string("bkt"))).has_value());
            auto vs = c.list_versions(string("two"));
            step(__LINE__, vs.has_value() && done(cc.async_list_versions(string("two"))).has_value());
            // removals: one, a version, many
            step(__LINE__, c.remove(string("bkt"), string("p1")).has_value());
            step(__LINE__, vs && !vs->objects.empty() && done(cc.async_remove(string("two"), vs->objects.front().key, vs->objects.front().version_id)).has_value());
            auto many = c.remove(string("bkt"), vector<string>{string("p2"), string("p3")});
            step(__LINE__, many.has_value() && many->empty());
            auto many2 = done(cc.async_remove(string("bkt"), vector<string>{string("p4"), string("p5")}));
            step(__LINE__, many2.has_value() && many2->empty());
            // a wrong secret: every request refused
            s3::client w = client_at(p1, wrong, hw);
            r.refused += w.buckets() ? 0 : 1;
            r.refused += w.get(string("bkt"), string("enc")) ? 0 : 1;
            w.close();
            c.close();
            cc.close();
            h1.close();
            h2.close();
            hw.close();
        }
        srv.close();
    }
}

// The S3 client against the library's S3 server, objects: the client's
// copy, assignment and ==, create_bucket(), bucket_exists(), buckets(),
// set_versioning(), every put form (bytes, text, a stream of a known and
// of an unknown length; in a task a string, an expected, a stream, a slice,
// a view), SSE-S3 under the server's master key, get() and the object's
// members (info(), content_range(), body(), async_bytes(), async_text(),
// ==, close() unread), head(),
// download(), upload(), copy(), list(), list_versions(), remove() of a key,
// of a version and of many, each with its async_ form; a client of a wrong
// secret refused. The server through its handler() and through
// async_serve(). Nothing of the secret (the client's and the server's
// copy), of the keys derived from it, of the wrong secret's or of the
// master key lies in a freed block or in managed memory. The HTTP server
// listens on a Unix socket; no secret crosses it
TEST(NetS3SecretsWatch_Tests, ClientAndServerObjectsLeaveNoSecretBehind) {
    Text<48> secret, wrong;
    make_token(secret, 40);
    make_token(wrong, 40);
    unsigned char master[32];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(master), sizeof master));
    const std::string day = today();
    const Chain chain(secret.view(), day);
    const Chain wrong_chain(wrong.view(), day);
    sgcl_test::TempDir dir("w", std::filesystem::temp_directory_path());
    Known k;
    k.add("secret key", secret.view());
    k.add("wrong secret", wrong.view());
    k.add("master key", master, sizeof master);
    chain.name(k, "signing keys");
    wrong_chain.name(k, "signing keys");
    ClientRoad r;
    const Outcome o = run(k, false, [&] {
        objects_road((dir.path() / "a").string(), (dir.path() / "b").string(), secret.view(), wrong.view(), master, dir.path().string(), r);
    });
    crypto::detail::secure_zero(master, sizeof master);
    EXPECT_EQ(r.steps, 31u);
    EXPECT_EQ(r.refused, 2u);
    expect_clean("s3::client and s3::server, objects", k, o);
}

namespace {
    // Multipart uploads, lifecycles, presigned URLs, events and the
    // server's own operations
    SGCL_NOINLINE void uploads_road(const std::string& p1, const std::string& p2, std::string_view secret, const unsigned char* master, ClientRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        // a key without a secret refused by the constructor
        try {
            s3::server_options empty;
            empty.keys.push_back(s3::key{string("nobody"), crypto::secret_text(), {}, false});
            const s3::server none(s3::storage::memory(), empty);
        } catch (const std::invalid_argument&) {
            ++r.refused;
        }
        const s3::server srv(s3::storage::memory(), server_options_of(secret, master));
        s3::server same = srv;
        step(__LINE__, same == srv);
        same = s3::server(srv);
        step(__LINE__, same == srv);
        const async::receive_channel<s3::event> events = srv.events();
        step(__LINE__, srv.create_bucket("bkt").has_value() && srv.create_bucket("ver", true).has_value());
        {
            Front front(srv, p1, p2);
            http::client h1, h2;
            s3::client c = client_at(p1, secret, h1);
            s3::client cc = client_at(p2, secret, h2);
            // multipart uploads: each part form in an upload of its own
            // (one part, the last, may be small), completed or aborted
            auto upload = [&](const s3::client& on, const char* key) {
                auto id = on.create_multipart(string("bkt"), string(key));
                return id ? *id : string();
            };
            const std::string data(1500, 'm');
            const string u1 = upload(c, "m1");
            step(__LINE__, c.upload_part(string("bkt"), string("m1"), u1, 1, span_of(data)).has_value());
            auto parts = c.list_parts(string("bkt"), string("m1"), u1);
            step(__LINE__, parts.has_value() && parts->size() == 1 && done(cc.async_list_parts(string("bkt"), string("m1"), u1)).has_value());
            step(__LINE__, parts && c.complete_multipart(string("bkt"), string("m1"), u1, {{1, parts->front().etag}}).has_value());
            const string u2 = upload(c, "m2");
            auto e2 = c.upload_part(string("bkt"), string("m2"), u2, 1, std::string_view("a view's part"));
            step(__LINE__, e2.has_value() && done(cc.async_complete_multipart(string("bkt"), string("m2"), u2, {{1, *e2}})).has_value());
            const string u3 = upload(c, "m3");
            step(__LINE__, c.upload_part(string("bkt"), string("m3"), u3, 1, reader_of(data), uint64_t(data.size())).has_value());
            auto open = c.list_multipart_uploads(string("bkt"));
            step(__LINE__, open.has_value() && open->size() == 1 && done(cc.async_list_multipart_uploads(string("bkt"), string("m"))).has_value());
            step(__LINE__, c.abort_multipart(string("bkt"), string("m3"), u3).has_value());
            auto async_id = done(cc.async_create_multipart(string("bkt"), string("m4")));
            step(__LINE__, async_id.has_value());
            if (async_id) {
                const expected<string, io::error> e = string("an expected's part");
                step(__LINE__, done(cc.async_upload_part(string("bkt"), string("m4"), *async_id, 1, string("a string's part"))).has_value() &&
                                   done(cc.async_upload_part(string("bkt"), string("m4"), *async_id, 2, e)).has_value() &&
                                   done(cc.async_upload_part(string("bkt"), string("m4"), *async_id, 3, reader_of(data), uint64_t(data.size()))).has_value() &&
                                   done(cc.async_upload_part(string("bkt"), string("m4"), *async_id, 4, slice<const byte>(string(data)))).has_value() &&
                                   done(cc.async_upload_part(string("bkt"), string("m4"), *async_id, 5, string_view("a view's part"))).has_value());
                step(__LINE__, done(cc.async_abort_multipart(string("bkt"), string("m4"), *async_id)).has_value());
            }
            // lifecycles: the client's and the server's, applied both ways
            const vector<s3::lifecycle_rule> rules{s3::lifecycle_rule{string("old"), string("tmp/"), 30, nullopt, 7}};
            step(__LINE__, c.set_lifecycle(string("bkt"), rules).has_value() && c.lifecycle(string("bkt")).value_or(vector<s3::lifecycle_rule>()) == rules);
            step(__LINE__, done(cc.async_set_lifecycle(string("ver"), rules)).has_value() && done(cc.async_lifecycle(string("ver"))).has_value());
            step(__LINE__, srv.set_lifecycle("bkt", {}).has_value());
            srv.apply_lifecycle();
            done(srv.async_apply_lifecycle());
            // presigned URLs: a GET read by a client of the test's own
            auto url = c.presign_get("bkt", "m1");
            auto put_url = cc.presign_put("bkt", "later", minute);
            step(__LINE__, url.has_value() && put_url.has_value());
            if (url) {
                const std::string_view u = url->as_string_view();
                step(__LINE__, unix_get(p1, u.substr(u.find("/bkt/")), "", "127.0.0.1:9000") == 200);
            }
            // a bucket made and removed by the client
            step(__LINE__, c.create_bucket(string("gone")).has_value() && c.remove_bucket(string("gone")).has_value());
            step(__LINE__, c.create_bucket(string("gone2")).has_value() && done(cc.async_remove_bucket(string("gone2"))).has_value());
            // the events of the writes, none dropped
            auto first = events.receive().wait();
            step(__LINE__, first.has_value() && srv.events_dropped() == 0);
            // the server closed: a signed request refused whatever signs it
            srv.close();
            r.refused += c.buckets() ? 0 : 1;
            c.close();
            cc.close();
            h1.close();
            h2.close();
        }
    }
}

// The S3 client against the library's S3 server, uploads and the rest:
// create_multipart(), upload_part() of each form, list_parts(),
// complete_multipart(), list_multipart_uploads(), abort_multipart(), with
// their async_ forms; set_lifecycle() and lifecycle(); presign_get() and
// presign_put(); create_bucket() and remove_bucket(). The server's copy,
// assignment and ==, events() and events_dropped(), create_bucket(),
// set_lifecycle(), apply_lifecycle() of both forms, close() and a signed
// request refused after it; a key without a secret refused by its
// constructor. Nothing of the secret, of the keys derived from it or of the
// master key lies in a freed block or in managed memory
TEST(NetS3SecretsWatch_Tests, ClientAndServerUploadsLeaveNoSecretBehind) {
    Text<48> secret;
    make_token(secret, 40);
    unsigned char master[32];
    crypto::random::fill(span<byte>(reinterpret_cast<byte*>(master), sizeof master));
    const Chain chain(secret.view(), today());
    sgcl_test::TempDir dir("w", std::filesystem::temp_directory_path());
    Known k;
    k.add("secret key", secret.view());
    k.add("master key", master, sizeof master);
    chain.name(k, "signing keys");
    ClientRoad r;
    const Outcome o = run(k, false, [&] { uploads_road((dir.path() / "a").string(), (dir.path() / "b").string(), secret.view(), master, r); });
    crypto::detail::secure_zero(master, sizeof master);
    EXPECT_EQ(r.steps, 21u);
    EXPECT_EQ(r.refused, 2u);
    expect_clean("s3::client and s3::server, uploads", k, o);
}


// --- serve() and async_serve() -----------------------------------------------------------

namespace {
    // A port of the loopback no socket holds now (taken by bind, given
    // back): the server binds it again at once
    int free_port() {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t n = sizeof a;
        int port = 0;
        if (fd >= 0 && ::bind(fd, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 && ::getsockname(fd, reinterpret_cast<sockaddr*>(&a), &n) == 0) {
            port = ntohs(a.sin_port);
        }
        if (fd >= 0) {
            (void)::close(fd);
        }
        return port;
    }

    // A client of the server at the port: until it answers, the bucket
    // there or not (a net of 30 s)
    bool reached(const s3::client& c) {
        for (int i = 0; i < 3000; ++i) {
            if (c.bucket_exists(string("bkt")).has_value()) {
                return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return false;
    }

    s3::client loopback_client(int port, std::string_view secret) {
        s3::options o;
        o.credentials.access_key = string(AccessKey);
        o.credentials.secret_key = crypto::secret_text(secret);
        o.retries = 0;
        o.http.proxy = http::proxy();
        o.http.timeout = std::chrono::seconds(30);
        char ep[48];
        std::snprintf(ep, sizeof ep, "http://127.0.0.1:%d", port);
        return s3::client(string_view(ep), o);
    }

    SGCL_NOINLINE void serve_road(std::string_view secret, const std::string& root, ClientRoad& r) {
        auto step = [&](int line, bool ok) {
            r.steps += ok ? 1 : 0;
            EXPECT_TRUE(ok) << "the road's step at line " << line;
        };
        // a key without a secret refused at the call, both forms
        try {
            (void)s3::serve(string("127.0.0.1:0"), string(root), {s3::key{string("open"), crypto::secret_text(), {}, false}});
        } catch (const std::invalid_argument&) {
            ++r.refused;
        }
        try {
            (void)s3::async_serve(string("127.0.0.1:0"), string(root), {s3::key{string("open"), crypto::secret_text(), {}, false}});
        } catch (const std::invalid_argument&) {
            ++r.refused;
        }
        // serve() on a thread of its own, async_serve() in a task; each
        // stopped by its token
        for (const bool in_task : {false, true}) {
            const int port = free_port();
            char address[32];
            std::snprintf(address, sizeof address, "127.0.0.1:%d", port);
            const vector<s3::key> keys{s3::key{string(AccessKey), crypto::secret_text(secret), {}, true}};
            async::stop_source stop;
            sgcl::thread on_thread;
            async::task<expected<void, io::error>> served;
            if (in_task) {
                served = async::spawn(s3::async_serve(string(address), string(root + (in_task ? "/t" : "/s")), keys, stop.token()));
            } else {
                on_thread = sgcl::thread([a = string(address), d = string(root + "/s"), keys, t = stop.token()] { EXPECT_TRUE(s3::serve(a, d, keys, t).has_value()); });
            }
            s3::client c = loopback_client(port, secret);
            step(__LINE__, reached(c) && c.create_bucket(string("bkt")).has_value());
            step(__LINE__, c.put(string("bkt"), string("k"), std::string_view("served")).has_value());
            c.close();
            stop.request_stop();
            if (in_task) {
                step(__LINE__, served.wait().has_value());
            } else {
                on_thread.join();
            }
        }
    }
}

// serve() and async_serve(): each with a key, its server reached by a
// client over the loopback, written to, stopped by its token; a key without
// a secret refused by both before anything starts. Nothing of the secret or
// of the keys derived from it lies in a freed block or in managed memory
TEST(NetS3SecretsWatch_Tests, ServeLeavesNoSecretBehind) {
    Text<48> secret;
    make_token(secret, 40);
    const Chain chain(secret.view(), today());
    sgcl_test::TempDir dir("w", std::filesystem::temp_directory_path());
    Known k;
    k.add("secret key", secret.view());
    chain.name(k, "signing keys");
    ClientRoad r;
    const Outcome o = run(k, false, [&] { serve_road(secret.view(), dir.path().string(), r); });
    EXPECT_EQ(r.steps, 5u);
    EXPECT_EQ(r.refused, 2u);
    expect_clean("s3::serve and s3::async_serve", k, o);
}


// --- the SSE-C key itself -------------------------------------------------------------------

// sse_customer_key: made from a secret_bytes and from a secret<32> (the
// one a program gets from the library: SigV4's day key, whose bytes the
// chain here works out), copied by name, moved, assigned both ways,
// compared; a key of another length refused. Nothing of the key in a freed
// block or in managed memory once every copy is gone
TEST(NetS3SecretsWatch_Tests, CustomerKeyLeavesNoCopyBehind) {
    Text<48> secret;
    make_token(secret, 40);
    const Chain chain(secret.view(), "20130524");
    const CustomerKey other;
    Known k;
    k.add("secret key", secret.view());
    chain.name(k, "signing keys");
    k.add("sse-c key", other.raw, sizeof other.raw);
    size_t steps = 0, refused = 0;
    const Outcome o = run(k, false, [&] {
        crypto::secret_bytes bytes(32);
        std::memcpy(bytes.as_span().data(), chain.signing, 32);
        const s3::sse_customer_key a(bytes);
        const time::datetime at = time::datetime::from_unix(1369353600, time::zone::utc());
        const s3::sse_customer_key b(sigv4::signing_key(crypto::secret_text(secret.view()), at, "us-east-1", "s3"));
        steps += a == b ? 1 : 0;
        s3::sse_customer_key c(a);   // a copy by name
        steps += c == a ? 1 : 0;
        s3::sse_customer_key d(std::move(c));
        steps += d == a ? 1 : 0;
        s3::sse_customer_key e = other.key();
        steps += !(e == a) ? 1 : 0;
        e = a;
        steps += e == a ? 1 : 0;
        e = other.key();
        steps += !(e == a) ? 1 : 0;
        const crypto::secret_bytes short_key(16);
        try {
            const s3::sse_customer_key bad(short_key);
        } catch (const std::invalid_argument&) {
            ++refused;
        }
    });
    EXPECT_EQ(steps, 6u);
    EXPECT_EQ(refused, 1u);
    expect_clean("s3::sse_customer_key", k, o);
}
