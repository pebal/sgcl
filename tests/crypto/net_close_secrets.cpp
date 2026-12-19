//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// close() of the net objects that hold a secret they were given or made
// (RULES 3.17, package 1340): the secret's bytes are gone from the process's
// heap and from managed memory once close() returns.
//
// - The holders of an http::client (a gRPC channel, an event source, an S3
//   client, a reverse proxy) take its settings once and close them, and
//   drop the pool's protection spaces answered with their credentials: the
//   client's password, after one Digest 401 answered, at no place but the
//   test's own. The test keeps a copy of the client without credentials,
//   which shares the holder's pool, to see the space kept and dropped.
// - The SNMP client's localized keys and its passwords' Ku (zeroed by the
//   discovery), the trap receiver's keys, the agent's serve keys.
// - The ACME manager's options (the HTTP credentials, the external
//   account's MAC key) and the ACME client it made; the ACME test server's
//   MAC keys.
// - The S3 server's keys' secrets; the http test server's own client holds
//   no credentials.
//
// Each case counts the places that hold the secret's bytes (plain blocks in
// use, live_heap.h, and managed memory, managed_scan.h) before the holder
// is made, with it, and after its close(); from the making to the close it
// runs under the quarantine of entry 1271 (freed_watch.h): every block of
// operator new freed on any thread meanwhile is kept and searched at the end
// for every secret of the case (the password, a key, Ku, the MAC key's text
// and its bytes) and for its encoded forms (hex, base64 and base64url at
// every alignment, which covers a Basic header and the MAC key's text,
// base32, UTF-16). The quarantine does not see managed memory, which the
// count of places reads. The cases of many threads close the holder while
// its requests run (RULES 7, "Concurrent algorithms"), under the same
// quarantine. On the tip the package started from (0100488ec) every case
// fails on its "after close()" line: the holders kept the secrets until a
// sweep. NetCloseSecrets_Tests.TheWatchSeesTheEncodedForms holds the watch
// to a block freed with each kind of form.
#include <sgcl/async/async.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/thread.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/encoding/base64.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/net/acme/manager.h>
#include <sgcl/net/acme/test_server.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http/auth.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/events.h>
#include <sgcl/net/http/reverse_proxy.h>
#include <sgcl/net/http/server.h>
#include <sgcl/net/http/test.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/oidc.h>
#include <sgcl/net/webdav.h>
#include <sgcl/net/s3/client.h>
#include <sgcl/net/s3/server.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net/socket.h>
#include <src/net/http/client_state.h>
#include <src/net/snmp/detail/agent.h>
#include <src/net/snmp/detail/client.h>
#include <src/net/snmp/detail/message.h>
#include <tests/common/eventually.h>
#include <tests/crypto/freed_watch.h>
#include <tests/crypto/live_heap.h>
#include <tests/expected_access.h>
#include <tests/managed_scan.h>
#include <tests/types.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#if defined(__APPLE__)

using namespace sgcl;

namespace {
    namespace http = sgcl::net::http;
    namespace snmp = sgcl::net::snmp;
    namespace sd = sgcl::net::snmp::detail;

    std::string text(const string& s) {
        return std::string(s.as_string_view());
    }

    struct Form {
        const unsigned char* p;
        size_t n;
    };

    // How many places hold one of the forms: plain blocks in use and places in managed memory
    size_t places_of(std::initializer_list<Form> forms) {
        size_t all = 0;
        for (const Form& f : forms) {
            {
                managed_scan::bytes_t pattern(f.p, f.p + f.n);   // a plain block of its own, zeroed before it goes
                all += managed_scan::occurrences(pattern);
                crypto::detail::secure_zero(pattern.data(), pattern.size());
            }
            all += crypto_test::live_blocks_holding(f.p, f.n);
        }
        return all;
    }

    // The quarantine over a case (freed_watch.h): begun when made, ended by
    // end() with the case's secrets, or with none when the case returns
    // early (an ASSERT), so that no later test runs under it
    class Quarantine {
    public:
        Quarantine() noexcept {
            crypto_test::begin_quarantine();
        }

        Quarantine(const Quarantine&) = delete;
        Quarantine& operator=(const Quarantine&) = delete;

        ~Quarantine() {
            if (_on) {
                crypto_test::end_quarantine(nullptr, 0);
            }
        }

        // The blocks freed meanwhile searched for every form of the secrets
        crypto_test::quarantine_result end(std::initializer_list<Form> secrets) noexcept {
            crypto_test::quarantine_secret list[16];
            size_t n = 0;
            for (const Form& f : secrets) {
                if (n < std::size(list)) {
                    list[n++] = {f.p, f.n};
                }
            }
            _on = false;
            return crypto_test::end_quarantine(list, n);
        }

    private:
        bool _on = true;
    };

    void expect_none_freed(const char* what, const crypto_test::quarantine_result& q) {
        EXPECT_EQ(q.with_secret, 0u) << what << ": " << q.with_secret << " block(s) freed holding secret " << q.secret
                                     << " as " << q.form;
        EXPECT_EQ(q.missed, 0u) << what << ": blocks freed past the quarantine's room, not searched";
    }

    struct Proof {
        size_t before = 0;   // what the test holds itself before the holder is made
        size_t made = 0;     // with the holder
        size_t after = 0;    // after its close()
        crypto_test::quarantine_result freed;   // the blocks freed from the making to the close, searched for every form
    };

    // make() makes the holder and does its work; close() closes it; every
    // form counted in place and searched for in the blocks freed
    template<class Make, class Close>
    Proof prove(std::initializer_list<Form> forms, Make&& make, Close&& close) {
        Proof r;
        collector::force_collect(true);   // what earlier work let go is swept before the count
        crypto_test::LiveHeapWindow window;
        r.before = places_of(forms);
        Quarantine q;
        make();
        r.made = places_of(forms);
        close();
        r.after = places_of(forms);
        r.freed = q.end(forms);
        return r;
    }

    void expect_closed(const char* what, const Proof& r) {
        EXPECT_GT(r.made, r.before) << what << ": the secret not found: the search does not see it where it lies";
        EXPECT_EQ(r.after, r.before) << what << ": the secret's bytes still held after close()";
        expect_none_freed(what, r.freed);
    }

    // Distinctive text of n characters (n < 64: inline in a secret_text,
    // so a copy lies inside the object holding it), on this stack
    template<size_t N>
    struct Text {
        char text[N + 1] = {};

        Text() {
            unsigned char r[N];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(r), N));
            static constexpr char digits[] = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ";
            for (size_t i = 0; i < N; ++i) {
                text[i] = digits[r[i] % 62];
            }
            crypto::detail::secure_zero(r, sizeof r);
        }

        ~Text() {
            crypto::detail::secure_zero(text, sizeof text);
        }

        std::string_view view() const {
            return std::string_view(text, N);
        }

        Form form() const {
            return Form{reinterpret_cast<const unsigned char*>(text), N};
        }
    };

    using Password = Text<40>;

    http::credentials ann(const Password& pw) {
        return http::credentials{string("ann"), crypto::secret_text(pw.view())};
    }

    // Every path behind Digest for "ann" and the password, answering an
    // event of an event stream; the requests let in counted
    // asked: every request counted before Digest checks it (let in or
    // answered 401)
    http::server digest_server(const char* password, std::atomic<size_t>* let_in = nullptr, std::atomic<size_t>* asked = nullptr) {
        http::server s;
        if (asked) {
            s.use([asked](http::request&, http::response_writer&) {
                asked->fetch_add(1);
                return true;
            });
        }
        s.use(http::digest_auth("r", [password](const string& user) -> optional<crypto::secret_text> {
            if (user.as_string_view() == "ann") {
                return crypto::secret_text(std::string_view(password, 40));
            }
            return nullopt;
        }));
        s.route("/", [let_in](http::request, http::response_writer w) {
            if (let_in) {
                let_in->fetch_add(1);
            }
            w.set_header("Content-Type", "text/event-stream");
            (void)w.write("data: x\n\n");
        });
        return s;
    }

    // The protection spaces the client's pool keeps
    size_t spaces_of(const http::client& c) {
        http::detail::Pool& pool = *http::detail::ClientAccess::pool(c);
        std::lock_guard<std::mutex> g(pool.lock);
        return pool.auth_spaces.size();
    }

    struct hello {
        string name;

        void describe(field_list& f) {
            f.add("name", name).number(1);
        }
    };

    // A front server of a reverse proxy
    http::server front_of(const http::reverse_proxy& p) {
        http::server s;
        s.route("/", p);
        s.max_body_bytes = 0;
        return s;
    }

    unsigned many_threads() {
        const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
        return cores + 4;
    }
}

// --- The holders of an http::client ----------------------------------------------------------

TEST(NetCloseSecrets_Tests, GrpcChannelCloseForgetsItsDigestSpace) {
    Password pw;
    http::test_server server(digest_server(pw.text));
    http::client shared;   // the test's: no credentials, the channel's pool
    optional<net::grpc::channel> ch;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::grpc::channel::options o;
            o.web = true;   // HTTP/1.1, as the test server speaks it
            http::client c = shared;
            c.credentials = ann(pw);
            o.client = c;
            ch.emplace(server.url(), o);
            (void)ch->call<hello, hello>("/demo.Greeter/Hello", hello{string("a")});   // its answer no gRPC: what counts is the 401 answered
            EXPECT_EQ(spaces_of(shared), 1u) << "the 401 not answered: no space kept";
        },
        [&] {
            net::grpc::channel copy = *ch;
            copy.close();
        });
    expect_closed("grpc::channel", r);
    EXPECT_EQ(spaces_of(shared), 0u);
}

TEST(NetCloseSecrets_Tests, EventSourceCloseForgetsItsDigestSpace) {
    Password pw;
    http::test_server server(digest_server(pw.text));
    http::client shared;
    optional<http::event_source> src;
    const Proof r = prove(
        {pw.form()},
        [&] {
            http::client c = shared;
            c.credentials = ann(pw);
            src.emplace(c, string::concat(server.url(), "/events"), http::event_source::options());
            auto e = src->next();
            ASSERT_TRUE(e.has_value()) << text(e.error().message());
            EXPECT_EQ(spaces_of(shared), 1u) << "the 401 not answered: no space kept";
        },
        [&] {
            http::event_source copy = *src;
            copy.close();
        });
    expect_closed("http::event_source", r);
    EXPECT_EQ(spaces_of(shared), 0u);
}

TEST(NetCloseSecrets_Tests, ReverseProxyCloseForgetsItsDigestSpace) {
    Password pw;
    http::test_server backend(digest_server(pw.text));
    http::client shared;
    optional<http::reverse_proxy> proxy;
    optional<http::test_server> front;
    const Proof r = prove(
        {pw.form()},
        [&] {
            http::reverse_proxy::options o;
            o.client = shared;
            o.client.credentials = ann(pw);
            proxy.emplace(vector<string>{backend.url()}, o);
            front.emplace(front_of(*proxy));
            auto got = http::client().get(string::concat(front->url(), "/x"));
            ASSERT_TRUE(got.has_value()) << text(got.error().message());
            EXPECT_EQ(got->status(), 200);
            (void)got->text();
            EXPECT_EQ(spaces_of(shared), 1u) << "the 401 not answered: no space kept";
        },
        [&] {
            http::reverse_proxy copy = *proxy;
            copy.close();
        });
    expect_closed("http::reverse_proxy", r);
    EXPECT_EQ(spaces_of(shared), 0u);
    front->close();
}

// An S3 request always carries its SigV4 Authorization, so the http
// client's credentials never answer a 401 (send_request answers one only
// for a request not yet authorized): no space is kept, and the case checks
// the settings' copy alone
TEST(NetCloseSecrets_Tests, S3ClientCloseLetsTheHttpCredentialsGo) {
    Password pw;
    optional<net::s3::client> c;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::s3::options o;
            o.credentials.access_key = "AKIDEXAMPLE";
            o.credentials.secret_key = "an example secret, not the password";
            o.retries = 0;
            o.http.credentials = ann(pw);
            c.emplace("http://127.0.0.1:9", o);
        },
        [&] {
            net::s3::client copy = *c;
            copy.close();
        });
    expect_closed("s3::client's http credentials", r);
}

// Many threads call through one channel, each request after the first
// answered from the pool's space at once (space_authorization under its
// gate), while close() runs: the calls end, none with the password left
// anywhere, and the space is gone.
//   The calls are bounded so that every block they free fits the
// quarantine's room (65536 blocks, freed_watch.h). The close came once the
// server had let 4 calls a thread in, a number of calls the scheduling
// chose: the threads share the space's nonce, the server takes each nonce
// count once and in rising order (src/net/http/auth_state.h, take_count),
// so a request overtaken by a later one is answered 401 (its call fails,
// or asks once more), and the more the threads' requests interleave the
// more calls a let-in costs. In the full tests without optimisation the
// case ran 5.2 s and 86 718 blocks were freed, 21 182 past the room,
// unsearched: about 1 800 calls at the figures below (DESIGN 1664).
// So the close comes at those let-ins or at CallBudget calls begun,
// whichever is first, and a thread that finds the budget spent calls no
// more until the close. The bound, from the counts this case prints
// (blocks freed over calls made, every block freed meanwhile on any thread
// counted, 401s included): 43 to 50 a call without optimisation (agent-
// debug, 6 runs, about half the requests answered 401), 51.8 to 54.6 with
// it (agent-release, 6 runs): the unoptimized build frees no more a call,
// and the red was the calls' count. Taken as 64 a call, the room
// holds CallBudget, the calls in flight at the close (one a thread) and
// the 4 late calls a thread twice over: (CallBudget + 5 n) x 64 x 2 <=
// 65536, so n (the cores + 4) is taken up to 51, the most the room holds
// beside the budget: a machine of more cores runs 51 threads
TEST(NetCloseSecrets_Tests, GrpcChannelClosesWhileManyThreadsCall) {
    Password pw;
    std::atomic<size_t> let_in = {0};
    std::atomic<size_t> asked = {0};
    http::test_server server(digest_server(pw.text, &let_in, &asked));
    http::client shared;
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_of({pw.form()});
    const auto t0 = std::chrono::steady_clock::now();
    size_t calls_made = 0;
    Quarantine q;
    {
        net::grpc::channel::options o;
        o.web = true;
        http::client c = shared;
        c.credentials = ann(pw);
        o.client = c;
        net::grpc::channel ch(server.url(), o);
        constexpr size_t CallBudget = 256;
        constexpr unsigned MaxThreads = unsigned((65536 / (64 * 2) - CallBudget) / 5);   // 51
        static_assert((CallBudget + 5 * size_t(MaxThreads)) * 64 * 2 <= size_t(65536));
        const unsigned n = std::min(many_threads(), MaxThreads);
        std::atomic<bool> closed = {false};
        std::atomic<size_t> begun = {0};
        std::atomic<size_t> calls = {0};
        std::atomic<size_t> after_close = {0};
        std::vector<sgcl::thread> threads;
        for (unsigned i = 0; i < n; ++i) {
            threads.emplace_back([&] {
                while (!closed.load()) {
                    if (begun.fetch_add(1) >= CallBudget) {
                        while (!closed.load()) {   // the budget spent: the close comes at once
                            std::this_thread::yield();
                        }
                        break;
                    }
                    (void)ch.call<hello, hello>("/demo.Greeter/Hello", hello{string("a")});
                    calls.fetch_add(1);
                }
                for (int k = 0; k < 4; ++k) {   // calls after the close: cancelled at once
                    auto late = ch.call<hello, hello>("/demo.Greeter/Hello", hello{string("b")});
                    EXPECT_FALSE(late.has_value());
                    after_close.fetch_add(1);
                }
            });
        }
        ASSERT_TRUE(test_wait::eventually([&] { return let_in.load() >= 4 * size_t(n) || begun.load() >= CallBudget; }));
        EXPECT_GE(let_in.load(), 1u) << "the calls did not reach the server";
        ch.close();
        closed.store(true);
        for (auto& t : threads) {
            t.join();
        }
        EXPECT_EQ(after_close.load(), 4 * size_t(n));
        EXPECT_GE(calls.load(), size_t(n));
        calls_made = calls.load();
    }
    EXPECT_EQ(spaces_of(shared), 0u);
    EXPECT_EQ(places_of({pw.form()}), before) << "the password held after close() and the calls' end";
    const crypto_test::quarantine_result freed = q.end({pw.form()});
    std::printf("[ quarantine ] grpc many threads: %zu blocks freed (%zu past the room), %zu calls, %zu requests, %zu let in, %lld ms\n", freed.blocks, freed.missed, calls_made, asked.load(), let_in.load(),
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
    expect_none_freed("grpc::channel, many threads", freed);
}

// --- ACME ------------------------------------------------------------------------------------

namespace {
    // A MAC key of 32 random bytes and its base64url text (RFC 4648 section
    // 5, no padding: 256 bits, 43 characters), both on this stack: encoded
    // here, so that no copy lies in a block of the test's own
    struct MacKey {
        unsigned char raw[32] = {};
        char text[44] = {};

        MacKey() {
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), sizeof raw));
            static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
            size_t o = 0;
            unsigned bits = 0;
            int have = 0;
            for (unsigned char b : raw) {
                bits = ((bits << 8) | b) & 0xffffu;
                have += 8;
                while (have >= 6) {
                    have -= 6;
                    text[o++] = alphabet[(bits >> have) & 63];
                }
            }
            if (have > 0) {
                text[o++] = alphabet[(bits << (6 - have)) & 63];
            }
            EXPECT_EQ(o, 43u);
        }

        ~MacKey() {
            crypto::detail::secure_zero(raw, sizeof raw);
            crypto::detail::secure_zero(text, sizeof text);
        }

        std::string_view view() const {
            return std::string_view(text, 43);
        }

        Form form() const {
            return Form{reinterpret_cast<const unsigned char*>(text), 43};
        }

        // the key's bytes, which the server's and the client's HMAC take
        Form bytes() const {
            return Form{raw, sizeof raw};
        }
    };
}

TEST(NetCloseSecrets_Tests, AcmeTestServerCloseLetsTheMacKeysGo) {
    MacKey mac;
    optional<net::acme::test_server> ca;
    const Proof r = prove(
        {mac.form(), mac.bytes()},
        [&] {
            net::acme::test_server::options so;
            so.require_external_account = true;
            so.external_accounts.push_back({string("kid-1"), crypto::secret_text(mac.view())});
            ca.emplace(so);
        },
        [&] { ca->close(); });
    expect_closed("acme::test_server", r);
}

// The manager registers its account with the binding (the MAC key zeroed
// once the account is registered) and keeps the ACME client it made; its
// close() zeroes the HTTP credentials of its options and of that client
TEST(NetCloseSecrets_Tests, AcmeManagerCloseLetsTheSecretsGo) {
    Password pw;
    MacKey mac;
    net::acme::test_server::options so;
    so.require_external_account = true;
    so.skip_validation = true;
    so.external_accounts.push_back({string("kid-1"), crypto::secret_text(mac.view())});
    net::acme::test_server ca(so);
    optional<net::acme::manager> m;
    const Proof r = prove(
        {pw.form(), mac.form(), mac.bytes()},
        [&] {
            net::acme::manager::options o;
            o.directory_url = ca.directory_url();
            o.accept_terms = true;
            o.external_account = net::acme::external_account{string("kid-1"), crypto::secret_text(mac.view())};
            o.challenges = {string("http-01")};
            o.client.http.credentials = ann(pw);
            o.client.poll_interval = 10 * millisecond;
            m.emplace(vector<string>{string("example.test")}, o);
            auto id = m->certificate(string("example.test"));
            ASSERT_TRUE(id.has_value()) << text(id.error().message());
        },
        [&] {
            net::acme::manager copy = *m;
            copy.close();
        });
    expect_closed("acme::manager", r);
    ca.close();
}

// The manager's registration fails (the CA answers new-account with
// serverInternal), then the manager is closed: the ACME client made for the
// registration took the HTTP credentials into its settings and is never
// kept where close() finds it; the failure closes them. On 85a69796e the
// dropped client's copy stayed: "after 1" (the review's probe, D1)
TEST(NetCloseSecrets_Tests, AcmeManagerCloseAfterAFailedRegistrationLetsThePasswordGo) {
    Password pw;
    net::acme::test_server::options so;
    so.skip_validation = true;
    net::acme::test_server ca(so);
    ca.fail_next(net::acme::errc::server_internal, 1000, "new-account");
    optional<net::acme::manager> m;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::acme::manager::options o;
            o.directory_url = ca.directory_url();
            o.accept_terms = true;
            o.challenges = {string("http-01")};
            o.client.http.credentials = ann(pw);
            o.client.poll_interval = 10 * millisecond;
            m.emplace(vector<string>{string("example.test")}, o);
            auto id = m->certificate(string("example.test"));
            EXPECT_FALSE(id.has_value());
        },
        [&] {
            net::acme::manager copy = *m;
            copy.close();
        });
    expect_closed("acme::manager after a failed registration", r);
    ca.close();
}

// The same with Digest in front of the CA's directory (a reverse proxy
// behind a front server that asks for it): the failed registration's client
// answered the 401 (the directory let in through Digest) and its pool,
// shared with the test's client, kept the space; the failure closes the
// client and the space with it, and the manager's close() leaves neither the
// space nor its password. On 85a69796e the space stayed after close()
TEST(NetCloseSecrets_Tests, AcmeManagerCloseAfterAFailedRegistrationForgetsItsDigestSpace) {
    Password pw;
    net::acme::test_server::options so;
    so.skip_validation = true;
    net::acme::test_server ca(so);
    ca.fail_next(net::acme::errc::server_internal, 1000, "new-account");
    const std::string directory = text(ca.directory_url());
    const std::string_view tail = "/directory";
    ASSERT_TRUE(directory.ends_with(tail)) << directory;
    http::reverse_proxy to_ca(vector<string>{string(directory.substr(0, directory.size() - tail.size()))}, http::reverse_proxy::options());
    std::atomic<size_t> let_in = {0};
    http::server s = digest_server(pw.text);
    s.route("/directory", [&let_in, to_ca](http::request rq, http::response_writer w) -> async::task<> {
        let_in.fetch_add(1);   // past Digest: the 401 answered
        return to_ca(std::move(rq), std::move(w));
    });
    http::test_server front(std::move(s));
    http::client shared;   // the test's: no credentials, the manager's pool
    optional<net::acme::manager> m;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::acme::manager::options o;
            o.directory_url = string::concat(front.url(), "/directory");
            o.accept_terms = true;
            o.challenges = {string("http-01")};
            o.client.http = shared;
            o.client.http.credentials = ann(pw);
            o.client.poll_interval = 10 * millisecond;
            m.emplace(vector<string>{string("example.test")}, o);
            auto id = m->certificate(string("example.test"));
            EXPECT_FALSE(id.has_value());
            EXPECT_GE(let_in.load(), 1u) << "the directory not let in through Digest";
        },
        [&] {
            net::acme::manager copy = *m;
            copy.close();
        });
    expect_closed("acme::manager behind Digest, after a failed registration", r);
    EXPECT_EQ(spaces_of(shared), 0u);
    front.close();
    to_ca.close();
    ca.close();
}

// --- S3's server, http's test server ----------------------------------------------------------

TEST(NetCloseSecrets_Tests, S3ServerCloseLetsTheKeysSecretsGo) {
    Text<48> secret;
    optional<net::s3::server> srv;
    const Proof r = prove(
        {secret.form()},
        [&] {
            net::s3::server_options so;
            so.keys.push_back(net::s3::key{.access_key = string("AKIDEXAMPLE"), .secret_key = crypto::secret_text(secret.view())});
            srv.emplace(net::s3::storage::memory(), so);
        },
        [&] {
            net::s3::server copy = *srv;
            copy.close();
        });
    expect_closed("s3::server's keys", r);
}

// The test server's own client (test_server::client()) is made with no
// credentials: the state's field holds no secret to zero at close(). Run
// under the quarantine: the client it gives, given the password and sent
// through Digest, then dropped with the server closed, freed no block with
// the password in any form
TEST(NetCloseSecrets_Tests, HttpTestServersClientLetsNoPasswordGo) {
    Password pw;
    http::test_server ts(digest_server(pw.text));
    Quarantine q;
    {
        http::client c = ts.client();
        EXPECT_FALSE(c.credentials.has_value());
        c.credentials = ann(pw);
        auto got = c.get(string::concat(ts.url(), "/x"));
        ASSERT_TRUE(got.has_value()) << text(got.error().message());
        EXPECT_EQ(got->status(), 200);
        (void)got->text();
    }
    ts.close();
    expect_none_freed("http::test_server::client()", q.end({pw.form()}));
}

// --- http::client::close() and the holders of a client (DESIGN 1351) ---------------------------

namespace {
    // An OpenID provider's discovery at the test server's URL (its issuer)
    // and nothing else: a provider of it holds its client's credentials
    struct Discovery {
        tracked_ptr<string> issuer = make_tracked<string>();
        optional<http::test_server> ts;

        Discovery() {
            http::server srv;
            tracked_ptr<string> iss = issuer;
            srv.route("GET /.well-known/openid-configuration", [iss](http::request, http::response_writer w) {
                w.set_header("Content-Type", "application/json");
                w.write(string::concat("{\"issuer\":\"", *iss, "\",\"jwks_uri\":\"", *iss, "/keys\"}"));
            });
            ts.emplace(srv);
            *issuer = ts->url();
        }
    };

    // The pool's proxy key, copied onto this stack: what close() zeroes
    struct ProxyKey {
        unsigned char b[32] = {};

        explicit ProxyKey(const http::client& c) {
            http::detail::Pool& pool = *http::detail::ClientAccess::pool(c);
            std::lock_guard<std::mutex> g(pool.lock);
            EXPECT_EQ(pool.proxy_key.size(), sizeof b);
            std::memcpy(b, pool.proxy_key.as_span().data(), sizeof b);
        }

        ~ProxyKey() {
            crypto::detail::secure_zero(b, sizeof b);
        }

        Form form() const {
            return Form{b, sizeof b};
        }
    };
}

// The client's Digest space (its copy of the password) and the pool's proxy
// key zeroed by close(); the program zeroes its own field (the page's
// sentence), which close() leaves as it is. The key, made with the pool,
// is counted apart: before the close and after it
TEST(NetCloseSecrets_Tests, HttpClientCloseForgetsItsSpacesAndItsProxyKey) {
    Password pw;
    http::test_server server(digest_server(pw.text));
    http::client web;
    const ProxyKey key(web);
    size_t key_before = 0, key_after = 0;
    const Proof r = prove(
        {pw.form()},
        [&] {
            web.credentials = ann(pw);
            auto got = web.get(string::concat(server.url(), "/x"));
            ASSERT_TRUE(got.has_value()) << text(got.error().message());
            EXPECT_EQ(got->status(), 200);
            (void)got->text();
            EXPECT_EQ(spaces_of(web), 1u) << "the 401 not answered: no space kept";
            web.credentials.reset();   // the program's own field, as close.md says to zero it
        },
        [&] {
            key_before = places_of({key.form()});
            const http::client copy = web;
            copy.close();
            key_after = places_of({key.form()});
        });
    expect_closed("http::client", r);
    EXPECT_EQ(spaces_of(web), 0u);
    EXPECT_GE(key_before, 1u) << "the proxy key not found where it lies";
    EXPECT_EQ(key_after, 0u) << "the proxy key held after close()";
}

// The settings a request makes for itself, its copy of the client's
// credentials among them, closed at its exchange's end (RULES 3.17; DESIGN
// 1351 point 1.7), not left to the sweep. The client lives in a managed
// object, so that its own field is one place the count sees: with the
// request answered, the password is in that field alone, and none is left
// once the program resets it. On the old code the request's copy waited for
// the sweep: one place more after the reset
TEST(NetCloseSecrets_Tests, HttpClientRequestsCopyOfTheCredentialsGoesWithItsExchange) {
    Password pw;
    http::test_server server([](http::request, http::response_writer w) { w.write("ok"); });   // no challenge: the copy never sent
    tracked_ptr<http::client> web = make_tracked<http::client>();
    const Proof r = prove(
        {pw.form()},
        [&] {
            web->credentials = ann(pw);
            auto got = web->get(string::concat(server.url(), "/x"));
            ASSERT_TRUE(got.has_value()) << text(got.error().message());
            (void)got->text();
        },
        [&] {
            web->credentials.reset();   // the program's own field
        });
    EXPECT_EQ(r.made, r.before + 1) << "the password in a place besides the client's own field";
    EXPECT_EQ(r.after, r.before) << "a request's copy of the password held after its exchange";
    expect_none_freed("http::client's request", r.freed);
}

TEST(NetCloseSecrets_Tests, JsonrpcClientCloseLetsTheHttpCredentialsGo) {
    Password pw;
    optional<net::jsonrpc::client> c;
    const Proof r = prove(
        {pw.form()},
        [&] {
            http::client given;
            given.credentials = ann(pw);
            c.emplace(string("http://127.0.0.1:9/rpc"), given);
            given.credentials.reset();   // the program's own copy
        },
        [&] {
            const net::jsonrpc::client copy = *c;
            copy.close();
        });
    expect_closed("jsonrpc::client", r);
}

// The webdav client's Basic credential is counted in its base64 form too
// (alice:<password>, the form its Authorization carries; "alice:" is six
// bytes, so the password's own base64 starts on a group: DESIGN 1347, O2)
TEST(NetCloseSecrets_Tests, WebdavClientCloseLetsTheCredentialsGo) {
    Password pw, basic;
    optional<net::webdav::client> c;
    unsigned char pair[6 + 40];
    std::memcpy(pair, "alice:", 6);
    std::memcpy(pair + 6, basic.text, 40);
    const string b64 = encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(pair), sizeof pair));
    crypto::detail::secure_zero(pair, sizeof pair);
    const Form basic64{reinterpret_cast<const unsigned char*>(b64.data()) + 8, b64.size() - 8};   // past "YWxpY2U6", alice:'s own
    const Proof r = prove(
        {pw.form(), basic.form(), basic64},
        [&] {
            http::client given;
            given.credentials = ann(pw);
            net::webdav::client_options o;
            o.user = "alice";
            o.password = crypto::secret_text(basic.view());
            c.emplace("http://127.0.0.1:9/dav/", given, o);
            given.credentials.reset();
        },
        [&] {
            const net::webdav::client copy = *c;
            copy.close();
        });
    expect_closed("webdav::client", r);
}

TEST(NetCloseSecrets_Tests, OidcProviderCloseLetsTheHttpCredentialsGo) {
    Password pw;
    Discovery d;
    optional<net::oidc::provider> p;
    const Proof r = prove(
        {pw.form()},
        [&] {
            http::client given;
            given.credentials = ann(pw);
            auto found = net::oidc::provider::discover(*d.issuer, given);
            given.credentials.reset();
            ASSERT_TRUE(found.has_value()) << text(found.error().message());
            p.emplace(*found);
        },
        [&] {
            const net::oidc::provider copy = *p;
            copy.close();
        });
    expect_closed("oidc::provider", r);
}

TEST(NetCloseSecrets_Tests, BearerAuthCloseLetsTheIntrospectionSecretGo) {
    Password pw;
    optional<net::oidc::bearer_auth> auth;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::oauth2::config c;
            c.client_id = "rs";
            c.client_secret = crypto::secret_text(pw.view());
            c.endpoints.introspection = "http://127.0.0.1:9/introspect";
            auth.emplace(c, net::oidc::bearer_auth::options());
        },
        [&] {
            const net::oidc::bearer_auth copy = *auth;
            copy.close();
        });
    expect_closed("oidc::bearer_auth", r);
}

TEST(NetCloseSecrets_Tests, TokenSourceCloseLetsTheSecretsGo) {
    Password pw, refresh;
    optional<net::oauth2::token_source> source;
    const Proof r = prove(
        {pw.form(), refresh.form()},
        [&] {
            net::oauth2::config c;
            c.client_id = "web";
            c.client_secret = crypto::secret_text(pw.view());
            c.endpoints.token = "http://127.0.0.1:9/token";
            net::oauth2::token t;
            t.access_token = "at";
            t.refresh_token = crypto::secret_text(refresh.view());
            source.emplace(c.source(t));
        },
        [&] {
            const net::oauth2::token_source copy = *source;
            copy.close();
        });
    expect_closed("oauth2::token_source", r);
}

TEST(NetCloseSecrets_Tests, AcmeClientCloseLetsTheHttpCredentialsGo) {
    Password pw;
    optional<net::acme::client> c;
    const Proof r = prove(
        {pw.form()},
        [&] {
            net::acme::client::options o;
            o.http.credentials = ann(pw);
            c.emplace(string("http://127.0.0.1:9/directory"), net::acme::account_key(), o);
        },
        [&] {
            const net::acme::client copy = *c;
            copy.close();
        });
    expect_closed("acme::client", r);
}

// --- SNMP ------------------------------------------------------------------------------------

namespace {
    snmp::user v3_user(const Password& auth, const Password& priv) {
        return snmp::user{.name = string("u"), .auth = snmp::auth::sha256, .auth_password = crypto::secret_text(auth.view()), .privacy = snmp::privacy::aes128,
                          .privacy_password = crypto::secret_text(priv.view())};
    }

    // A key's bytes, copied onto this stack
    struct Key {
        unsigned char b[64] = {};
        size_t n = 0;

        explicit Key(const crypto::secret_bytes& k) {
            n = k.size();
            EXPECT_LE(n, sizeof b);
            std::memcpy(b, k.as_span().data(), n);
        }

        ~Key() {
            crypto::detail::secure_zero(b, sizeof b);
        }

        Form form() const {
            return Form{b, n};
        }
    };

    // Ku of a password (RFC 3414 §2.6), and the keys localized to an engine
    struct UserKeys {
        crypto::secret_bytes ku;
        crypto::secret_bytes pku;
        crypto::secret_bytes auth_key;
        crypto::secret_bytes priv_key;

        UserKeys(const snmp::user& u, const vector<byte>& engine) {
            EXPECT_TRUE(sd::usm_password_key(u.auth, u.auth_password.as_string_view(), ku));
            EXPECT_TRUE(sd::usm_password_key(u.auth, u.privacy_password.as_string_view(), pku));
            const auto* e = reinterpret_cast<const uint8_t*>(engine.data());
            auth_key = sd::usm_localize(u.auth, ku, e, engine.size());
            priv_key = sd::usm_priv_key(u.auth, u.privacy, pku, e, engine.size());
        }
    };

    // An agent of the user, serving on a socket of its own on loopback
    struct Agent {
        snmp::agent a;
        net::udp::socket u = net::udp::bind("127.0.0.1:0").value();
        optional<async::task<expected<void, io::error>>> serving;

        explicit Agent(const snmp::user& user) {
            a.users = {user};
            serving = async::spawn(a.async_serve(u));
            EXPECT_TRUE(test_wait::eventually([&] {
                auto& st = *sd::SnmpAgentAccess::state(a);
                std::lock_guard<std::mutex> g(st.lock);
                return (bool)st.serving;
            }));
        }

        string address() const {
            return u.local_endpoint().to_string();
        }

        ~Agent() {
            a.close();
            (void)serving->wait();
        }
    };

    snmp::options quick(const snmp::user& u) {
        snmp::options o;
        o.user = u;
        o.timeout = 2 * second;
        o.retries = 1;
        return o;
    }
}

// The client's keys localized to the agent's engine (the agent holds the
// same: counted before the client is made) zeroed by close()
TEST(NetCloseSecrets_Tests, SnmpClientCloseLetsTheKeysGo) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    Agent agent(u);
    const UserKeys k(u, agent.a.serving_engine_id());
    const Key auth(k.auth_key), priv(k.priv_key);
    optional<snmp::client> c;
    const Proof r = prove(
        {auth.form(), priv.form()},
        [&] {
            c = value_of(snmp::client::connect(agent.address(), quick(u)));
            auto v = c->get(snmp::oid("1.3.6.1.2.1.1.5.0"));
            EXPECT_TRUE(v.has_value()) << text(v.error().message());
        },
        [&] { ASSERT_TRUE(c->close()); });
    expect_closed("snmp::client", r);
}

// Ku of the passwords served only the discovery, which localized the keys
// to the agent's engine: zeroed at its end, the client still open; connect
// and close run under the quarantine, which searches the blocks freed for
// the passwords and Ku in every form
TEST(NetCloseSecrets_Tests, SnmpClientDiscoveryLetsKuGo) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    Agent agent(u);
    const UserKeys k(u, agent.a.serving_engine_id());
    const Key ku(k.ku), pku(k.pku);
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_of({ku.form(), pku.form()});
    Quarantine q;
    {
        auto c = value_of(snmp::client::connect(agent.address(), quick(u)));
        EXPECT_EQ(places_of({ku.form(), pku.form()}), before) << "Ku of the passwords held after the discovery";
        EXPECT_TRUE(c.close());
    }
    expect_none_freed("snmp::client::connect", q.end({ap.form(), pp.form(), ku.form(), pku.form()}));
}

// The serve's keys, localized to the agent's engine, zeroed by close()
TEST(NetCloseSecrets_Tests, SnmpAgentCloseLetsTheKeysGo) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    optional<Agent> agent;
    vector<byte> engine;
    {
        snmp::agent probe;
        engine = probe.serving_engine_id();
    }
    // the engine id given, so that the keys are known before the agent serves
    const UserKeys k(u, engine);
    const Key auth(k.auth_key), priv(k.priv_key);
    snmp::agent a;
    a.users = {u};
    a.engine_id = engine;
    net::udp::socket sock = net::udp::bind("127.0.0.1:0").value();
    optional<async::task<expected<void, io::error>>> serving;
    const Proof r = prove(
        {auth.form(), priv.form()},
        [&] {
            serving = async::spawn(a.async_serve(sock));
            EXPECT_TRUE(test_wait::eventually([&] {
                auto& st = *sd::SnmpAgentAccess::state(a);
                std::lock_guard<std::mutex> g(st.lock);
                return (bool)st.serving;
            }));
        },
        [&] { a.close(); });
    expect_closed("snmp::agent", r);
    (void)serving->wait();
}

// The receiver's users' Ku and its own keys, and the keys localized to a
// sender's engine, zeroed by close()
TEST(NetCloseSecrets_Tests, TrapReceiverCloseLetsTheKeysGo) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    crypto::secret_bytes ku;
    ASSERT_TRUE(sd::usm_password_key(u.auth, u.auth_password.as_string_view(), ku));
    const Key k(ku);
    optional<snmp::trap_receiver> rcv;
    const Proof r = prove(
        {k.form()},
        [&] {
            snmp::receiver_options o;
            o.users = {u};
            rcv = value_of(snmp::trap_receiver::listen(string("127.0.0.1:0"), o));
            snmp::notify_options n;
            n.user = u;
            ASSERT_TRUE(snmp::notify(rcv->local_endpoint().to_string(), snmp::oid("1.3.6.1.4.1.67295.1"), {}, n));
            auto got = rcv->receive();
            EXPECT_TRUE(got.has_value());
        },
        [&] {
            snmp::trap_receiver copy = *rcv;
            copy.close();
        });
    expect_closed("snmp::trap_receiver", r);
}

// Many threads ask through one client while close() runs: every request
// ends (answered, or cancelled once the keys are gone), and no key is left
TEST(NetCloseSecrets_Tests, SnmpClientClosesWhileManyThreadsAsk) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    Agent agent(u);
    const UserKeys k(u, agent.a.serving_engine_id());
    const Key auth(k.auth_key), priv(k.priv_key);
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_of({auth.form(), priv.form()});
    Quarantine q;
    {
        auto c = value_of(snmp::client::connect(agent.address(), quick(u)));
        const unsigned n = many_threads();
        std::atomic<bool> closed = {false};
        std::atomic<size_t> answered = {0};
        std::atomic<size_t> refused_after = {0};
        std::vector<sgcl::thread> threads;
        for (unsigned i = 0; i < n; ++i) {
            threads.emplace_back([&] {
                while (!closed.load()) {
                    if (c.get(snmp::oid("1.3.6.1.2.1.1.5.0"))) {
                        answered.fetch_add(1);
                    }
                }
                auto late = c.get(snmp::oid("1.3.6.1.2.1.1.5.0"));
                if (!late) {
                    refused_after.fetch_add(1);
                }
            });
        }
        ASSERT_TRUE(test_wait::eventually([&] { return answered.load() >= 4 * size_t(n); })) << "the requests not answered";
        ASSERT_TRUE(c.close());
        closed.store(true);
        for (auto& t : threads) {
            t.join();
        }
        EXPECT_EQ(refused_after.load(), size_t(n)) << "a request after close() answered";
    }
    EXPECT_EQ(places_of({auth.form(), priv.form()}), before) << "the client's keys held after close() and its requests' end";
    expect_none_freed("snmp::client, many threads", q.end({auth.form(), priv.form()}));
}

// Many clients ask one agent while its close() runs: the answers stop, and
// the serve's keys are gone once every client is closed too (each holds the
// same localized keys)
TEST(NetCloseSecrets_Tests, SnmpAgentClosesWhileManyClientsAsk) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    vector<byte> engine;
    {
        snmp::agent probe;
        engine = probe.serving_engine_id();
    }
    const UserKeys k(u, engine);
    const Key auth(k.auth_key), priv(k.priv_key);
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_of({auth.form(), priv.form()});
    Quarantine q;
    {
        snmp::agent a;
        a.users = {u};
        a.engine_id = engine;
        net::udp::socket sock = net::udp::bind("127.0.0.1:0").value();
        auto serving = async::spawn(a.async_serve(sock));
        const string address = sock.local_endpoint().to_string();
        const unsigned n = many_threads();
        std::atomic<bool> closed = {false};
        std::atomic<size_t> answered = {0};
        std::vector<sgcl::thread> threads;
        for (unsigned i = 0; i < n; ++i) {
            threads.emplace_back([&] {
                snmp::options o = quick(u);
                o.timeout = 200 * millisecond;
                o.retries = 0;
                auto c = snmp::client::connect(address, o);
                if (!c) {
                    return;   // the agent closed before the discovery
                }
                while (!closed.load()) {
                    if (c->get(snmp::oid("1.3.6.1.2.1.1.5.0"))) {
                        answered.fetch_add(1);
                    }
                }
                (void)c->close();
            });
        }
        ASSERT_TRUE(test_wait::eventually([&] { return answered.load() >= 4 * size_t(n); })) << "the agent did not answer";
        a.close();
        closed.store(true);
        for (auto& t : threads) {
            t.join();
        }
        (void)serving.wait();
    }
    EXPECT_EQ(places_of({auth.form(), priv.form()}), before) << "the keys held after the agent's and the clients' close()";
    expect_none_freed("snmp::agent, many clients", q.end({auth.form(), priv.form()}));
}

// Many threads send traps to one receiver while its close() runs: the reads
// end, and no key is left
TEST(NetCloseSecrets_Tests, TrapReceiverClosesWhileManyThreadsSend) {
    Password ap, pp;
    const snmp::user u = v3_user(ap, pp);
    crypto::secret_bytes ku;
    ASSERT_TRUE(sd::usm_password_key(u.auth, u.auth_password.as_string_view(), ku));
    const Key k(ku);
    collector::force_collect(true);
    crypto_test::LiveHeapWindow window;
    const size_t before = places_of({k.form()});
    Quarantine q;
    {
        snmp::receiver_options o;
        o.users = {u};
        auto rcv = value_of(snmp::trap_receiver::listen(string("127.0.0.1:0"), o));
        const string to = rcv.local_endpoint().to_string();
        const unsigned n = many_threads();
        std::atomic<bool> closed = {false};
        std::atomic<size_t> received = {0};
        std::vector<sgcl::thread> threads;
        for (unsigned i = 0; i < n; ++i) {
            threads.emplace_back([&] {
                snmp::notify_options no;
                no.user = u;
                while (!closed.load()) {
                    (void)snmp::notify(to, snmp::oid("1.3.6.1.4.1.67295.1"), {}, no);
                }
            });
        }
        sgcl::thread reader([&] {
            while (rcv.receive()) {
                received.fetch_add(1);
            }
        });
        ASSERT_TRUE(test_wait::eventually([&] { return received.load() >= 4 * size_t(n); })) << "no trap received";
        rcv.close();
        closed.store(true);
        for (auto& t : threads) {
            t.join();
        }
        reader.join();
    }
    EXPECT_EQ(places_of({k.form()}), before) << "the receiver's keys held after close()";
    expect_none_freed("snmp::trap_receiver, many threads", q.end({k.form()}));
}

// --- The watch itself --------------------------------------------------------------------------

// The quarantine the cases run under sees a block freed with an encoded form
// of a case's secret, the forms a leak of these holders would take: the
// Basic header of the password (base64, the password at the alignment
// "ann:" puts it), the MAC key's base64url text for its bytes, the key's
// hex. The encoders are the library's, not the watch's
TEST(NetCloseSecrets_Tests, TheWatchSeesTheEncodedForms) {
    Password pw;
    MacKey mac;
    std::string user_password = "ann:" + std::string(pw.view());
    std::string forms[] = {
        "Basic " + std::string(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(user_password.data()), user_password.size())).as_string_view()),
        std::string(mac.text, 43),
        std::string(encoding::hex::encode(span<const byte>(reinterpret_cast<const byte*>(mac.raw), sizeof mac.raw)).as_string_view()),
    };
    const Form secrets[] = {pw.form(), mac.bytes(), mac.bytes()};
    const char* names[] = {"a Basic header", "the MAC key's text", "the key's hex"};
    for (size_t i = 0; i < std::size(forms); ++i) {
        Quarantine q;
        { std::string(forms[i]).swap(forms[i]); }   // the old block freed with the form in it
        const crypto_test::quarantine_result r = q.end({secrets[i]});
        EXPECT_GE(r.with_secret, 1u) << names[i] << ": not seen";
        EXPECT_EQ(r.missed, 0u);
    }
    for (std::string* t : {&user_password, &forms[0], &forms[1], &forms[2]}) {
        crypto::detail::secure_zero(t->data(), t->size());
    }
}

#endif
