//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::http's server: what a request's frames hold of the peer's input
// while the peer holds the body's read (DESIGN 1429). Digest's auth-int,
// before the client is authenticated: the parsed Authorization no longer
// waits across the body's read (a scope ends before it), read from the
// malloc heap against the code before (tests/net/held_plain.h). A form's
// field value read from a multipart body: counted plain memory, read from
// the count. Requests let go of mid-body leave the sweep nothing
// (tests/net/dropped_plain.h)
#include <tests/types.h>
#include <tests/net/dropped_plain.h>
#include <tests/net/held_plain.h>
#include <sgcl/net/http/http.h>
// the library's own: the challenge's parser (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/detail/auth.h>

#include <chrono>
#include <cstddef>
#include <string>

using namespace sgcl;
using namespace std::chrono_literals;

namespace {
    namespace http = sgcl::net::http;

    struct HttpServer {
        http::server server;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        explicit HttpServer(http::server s)
        : server(s) {
            listener = *net::tcp::listen("127.0.0.1:0");
            serving = async::spawn(server.async_serve(listener));
        }

        ~HttpServer() {
            server.close();
            (void)serving.wait();
        }

        std::string address() const {
            return "127.0.0.1:" + std::to_string(listener.local_endpoint().port());
        }
    };

    // The request's bytes sent, its body unfinished: the server waits for
    // the rest and answers nothing. An answer within 20 ms (a refusal made
    // of the head) is a failure at once; a later one the held reading's
    // sign catches (the heap does not rise)
    net::connection send_to(const std::string& address, const std::string& bytes) {
        auto c = net::tcp::connect(string(address));
        EXPECT_TRUE(c);
        if (!c) {
            return net::connection();
        }
        EXPECT_TRUE(c->write(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), bytes.size())));
        c->set_read_deadline(sgcl::clock::now() + 20ms);
        std::byte b[256];
        if (auto r = c->read(b); r && *r > 0) {
            ADD_FAILURE() << "answered before the body: " << std::string(reinterpret_cast<const char*>(b), *r).substr(0, 64);
        }
        c->set_read_deadline(sgcl::clock::time_point());
        return *c;
    }

    void drain_and_close(net::connection c) {
        (void)c.close_write();
        c.set_read_deadline(sgcl::clock::now() + sgcl_test::held_net());   // a net, not a measure
        std::byte b[4096];
        while (true) {
            auto r = c.read(b);
            if (!r || *r == 0) {
                break;
            }
        }
        (void)c.close();
    }

    optional<crypto::secret_text> ann_password(const string& user) {
        if (user.as_string_view() == "ann") {
            return crypto::secret_text("secret");
        }
        return nullopt;
    }

    // A server of Digest with auth-int whose head limit takes a long target
    // and Authorization; its nonce and opaque, from a 401
    struct DigestServer {
        http::server s;
        std::string nonce;
        std::string opaque;

        DigestServer() {
            s.max_header_bytes = 1 << 20;
            s.max_connections = 0;
            s.use(http::digest_auth("r", ann_password, {.algorithms = {http::digest_auth::algorithm::sha256}, .auth_int = true}));
            s.route("/me", [](http::request r, http::response_writer w) -> async::task<> {
                auto body = co_await r.async_text();
                w.write(r.authenticated_user());
            });
            http::response_recorder rec;
            rec.serve(s, http::test_request("GET", "/me", string()));
            auto ch = http::detail::parse_challenges(rec.header("WWW-Authenticate").as_string_view());
            EXPECT_EQ(ch.size(), 1u);
            if (ch.size() == 1) {
                nonce = *ch[0].param("nonce");
                opaque = *ch[0].param("opaque");
            }
        }
    };

    // A POST of auth-int whose credentials pass every check made before the
    // body (the nonce the server's, the realm, the uri the target, the
    // count and cnonce well formed), its target `target` bytes long and
    // its Authorization carrying `extra` bytes more in a parameter of its
    // own; 16 bytes of a body that declares 1 000 000
    std::string digest_post(const DigestServer& d, size_t target, size_t extra) {
        const std::string uri = "/me?q=" + std::string(target, 'q');
        const std::string authorization = "Digest username=\"ann\", realm=\"r\", nonce=\"" + d.nonce + "\", uri=\"" + uri +
                                          "\", algorithm=SHA-256, qop=auth-int, nc=00000001, cnonce=\"c0\", opaque=\"" + d.opaque + "\", response=\"" +
                                          std::string(64, '0') + "\", x=\"" + std::string(extra, 'x') + "\"";
        return "POST " + uri + " HTTP/1.1\r\nHost: t\r\nContent-Length: 1000000\r\nAuthorization: " + authorization + "\r\n\r\n" + std::string(16, 'b');
    }

    // A multipart form whose one field's value has `value` bytes so far,
    // the part and the body never ended
    std::string form_post(size_t value) {
        const std::string body = "--BOUNDARY\r\nContent-Disposition: form-data; name=\"a\"\r\n\r\n" + std::string(value, 'v');
        return "POST /form HTTP/1.1\r\nHost: t\r\nContent-Type: multipart/form-data; boundary=BOUNDARY\r\nContent-Length: 2000000\r\n\r\n" + body;
    }

    http::server form_server() {
        http::server s;
        s.max_connections = 0;
        s.route("/form", [](http::request r, http::response_writer w) -> async::task<> {
            auto f = co_await r.async_form();
            w.write(f ? "ok" : "refused");
        });
        return s;
    }
}

// auth-int, before the client is authenticated: a target of 64 000 bytes
// and an Authorization of 128 000 bytes more, the body's read waiting for
// the rest, against a target and a field of a byte. The frame keeps the
// target, counted (DESIGN 1423), the sign that the frame reached the
// body's read (its 64 006 bytes, the count read whole, less its slack;
// 317 960 B counted a request with the head's buffer); the challenge
// parsed of the Authorization (the uri's 64 006 bytes and the extra
// parameter's 128 000 among its values) is let go of before it, what the
// check after the body reads of it (the name, cnonce and response, a few
// bytes here) kept counted. The uncounted heap a request holds stays under
// 32 KiB; in the runs that set it the heap read 1 511 B a request over the
// count in Release and 16 861 B in a build with assertions, the test alone.
// Over the code before (6578f7a08) the challenge waited across the read in
// plain memory, its two values 192 006 bytes: the heap read 290 092 B a
// request over the count there.
// The bound has two terms of the build and the engine, neither of the code:
// - the counted blocks' head (tests/common/plain_bytes.h: counted_block),
//   which the count does not read: in a library with assertions the
//   counted allocator puts 16 bytes before each block, which takes the head
//   buffer's 262 144 bytes onto malloc's next class (278 528 B there,
//   262 144 B without assertions), less the control's 8 192-byte block's
//   own (10 240 B there): 14 336 B a request with assertions, 0 without.
// - k is 64: the engine's page metadata, a 64 KiB slab for each managed page
//   a phase takes first (StopEntry, a StopState's WeakCell, Timer, CellBlock,
//   a routing_step ValueNode, an array class), falls into either phase as
//   the run goes, up to 6.6 pages apart in the runs at k 16. It does not
//   grow with the input and divides over k: a page is 1 KiB a request here
TEST(HttpCountedServers, DigestAuthIntHoldsNoChallengeAcrossTheBody) {
    DigestServer d;
    HttpServer run(d.s);
    const std::string control = digest_post(d, 1, 1);
    const std::string input = digest_post(d, 64000, 128000);
    const auto held = sgcl_test::held_plain("http digest auth-int", 64, 0, 64000, [&](bool in) { return send_to(run.address(), in ? input : control); },
                                            [] { return true; }, [] { return size_t(0); });
    // the counted head's term, above: the head buffer's block less the control's
    const double head = (counted_block(262144) - allocator_block(262144)) - (counted_block(8192) - allocator_block(8192));
    const double heap_bound = 32768.0 + head;
    EXPECT_LT(held.heap - held.counted, heap_bound);
    EXPECT_GE(held.counted, 64000.0 - sgcl_test::count_slack);   // the target, counted: the frames reached the body's read
}

// A form's field value, read from a multipart body: 200 000 bytes of it
// held while the read waits for the rest, against 4. Counted, the count
// read whole (tests/net/held_plain.h): the rise is the value's block, at
// least its 200 000 bytes less the count's slack; 326 400 B a request in
// the run that set it, the body's bytes in the connection's buffer with it. Over the code before (6578f7a08) the value was a
// std::string the count does not see, and the rise is about 0
TEST(HttpCountedServers, AFormsFieldValueIsCounted) {
    HttpServer run(form_server());
    const std::string control = form_post(4);
    const std::string input = form_post(200000);
    const auto held = sgcl_test::held_plain("http form value", 16, 0, 200000, [&](bool in) { return send_to(run.address(), in ? input : control); },
                                            [] { return true; }, [] { return size_t(0); });
    EXPECT_GE(held.counted, 200000.0 - sgcl_test::count_slack);
}

// Requests let go of mid-body (auth-int's and a form's), their clients
// gone: what they leave the sweep. The bound: 4 096 B a request of the
// heap's whole figure, at n and 4n. The loop cannot see the conversions:
// a request's end frees the challenge and the value either way; it bounds
// what the sweep is left
TEST(HttpCountedServers, RequestsLetGoOfMidBodyLeaveNoPlainMemory) {
    DigestServer d;
    HttpServer digest(d.s);
    HttpServer form(form_server());
    const std::string digest_control = digest_post(d, 1, 1);
    const std::string digest_input = digest_post(d, 64000, 128000);
    const std::string form_control = form_post(4);
    const std::string form_input = form_post(200000);
    for (size_t n : {size_t(8), size_t(32)}) {
        auto a = sgcl_test::dropped_plain("http digest auth-int", n, [&](bool in) {
            drain_and_close(send_to(digest.address(), in ? digest_input : digest_control));
        }, 2);
        EXPECT_LT(a.heap_per_connection(), 4096.0) << "n " << n << ": control " << a.control_heap << " B, input " << a.input_heap << " B";
        auto b = sgcl_test::dropped_plain("http form value", n, [&](bool in) {
            drain_and_close(send_to(form.address(), in ? form_input : form_control));
        }, 2);
        EXPECT_LT(b.heap_per_connection(), 4096.0) << "n " << n << ": control " << b.control_heap << " B, input " << b.input_heap << " B";
    }
}
