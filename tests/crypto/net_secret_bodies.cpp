//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The secret bodies of net (RULES 3.17, DESIGN 1608) under the watch of
// net_secret_watch.h: the managed pages searched with the collector parked
// once the road is done (so that what an object let go of still lies where
// it was written), and every block of operator new freed meanwhile kept and
// searched, the road's drops collected inside it. Each road names its
// secrets and expects no form of them in either place:
//   - a request's secret body (set_secret_body) over HTTP/1.1 and HTTP/2 by
//     prior knowledge, short and past the in-place size (F1, F2);
//   - a response's secret body (set_secret_response, secret_text) over
//     HTTP/1.1 with a length, chunked, small enough to come with its head
//     and larger than the connection's buffer, and over HTTP/2; one dropped
//     unread over HTTP/2 (F3);
//   - oauth2's roads, which now send every form as a secret body and read
//     every token answer as a secret: client_credentials (both client
//     authentications), refresh, the device flow, the code's exchange with
//     its verifier (F1, F3);
//   - SCRAM's client after a refused final(), after a whole exchange, and
//     closed (F4);
// and two roads that end no work, a SCRAM client dropped after first()
// and a client dropped without close() after a 401 answered with Basic
// credentials (F5), whose secrets go when the collector takes their
// holders, as the pages promise: those searched after that collection.
// The peer is the test's own, on a thread of its own, its reads in a buffer
// made before the road and zeroed before the thread ends, its answers made
// before the road (no block of it freed inside the watch).
//
// The old code (the seat's --old-code with this file, RULES 14 pitfall 15):
// it has no set_secret_body, set_secret_response, secret_text() nor SCRAM's
// close(); the forms below fall back to what a program wrote before
// (set_body of a string, text()), so that each road compiles there and
// shows what it left.
#include <sgcl/async/async.h>
#include <sgcl/core/collector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/random.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/crypto/secure_zero.h>
#include <sgcl/net/http/client.h>
#include <sgcl/net/http/request.h>
#include <sgcl/net/http/response.h>
#include <sgcl/net/oauth2.h>
#include <sgcl/net/sasl.h>
#include <sgcl/net/socket.h>
#include <src/net/http/client_state.h>   // Pool: a dropped client's pool, held weakly to see it go
#include <tests/crypto/net_secret_watch.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace sgcl;
using namespace secret_watch;

namespace {
    namespace http = sgcl::net::http;
    namespace oauth2 = sgcl::net::oauth2;
    namespace sasl = sgcl::net::sasl;

    // --- the forms of the change, and the old code's in their place --------

    // the secret_text form, which reads its text through the view form, and
    // the getter: both run under the watch with the body
    template<class R>
    void secret_body(R& req, std::string_view text) {
        if constexpr (requires { req.set_secret_body(text); }) {
            req.set_secret_body(crypto::secret_text(text));
            if (req.secret_body().as_string_view() != text) {
                ADD_FAILURE() << "secret_body() is not the text set";
            }
        } else {
            req.set_body(string(text));   // the old code: what oauth2 did
        }
    }

    template<class R>
    void forget_body(R& req) {
        if constexpr (requires { req.set_secret_body(std::string_view()); }) {
            req.set_secret_body(std::string_view());   // zeroed now, the request goes no more
        } else {
            req.set_body(string());
        }
    }

    template<class R>
    void secret_answer(R& req) {
        if constexpr (requires { req.set_secret_response(); }) {
            req.set_secret_response();
            if (!req.secret_response()) {
                ADD_FAILURE() << "secret_response() is not the mark set";
            }
        }
    }

    // The body read whole and compared with `want`, where it lies
    template<class S>
    bool body_is(const S& res, std::string_view want) {
        if constexpr (requires { res.secret_text(); }) {
            auto t = res.secret_text();
            return t && t->as_string_view() == want;
        } else {
            auto t = res.text();   // the old code: a managed string
            return t && t->as_string_view() == want;
        }
    }

    template<class C>
    void close_scram(C& c) {
        if constexpr (requires { c.close(); }) {
            c.close();
        }
    }

    // --- secrets -----------------------------------------------------------

    // n characters of [A-Za-z0-9] (a form escapes none, so the body holds
    // them as they are), random, on the stack; zeroed when it goes
    template<size_t N>
    struct Token {
        char text[N];

        Token() {
            static constexpr char Alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
            unsigned char raw[N];
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(raw), N));
            for (size_t i = 0; i < N; ++i) {
                text[i] = Alphabet[raw[i] % 62];
            }
            crypto::detail::secure_zero(raw, N);
        }

        Token(const Token&) = delete;
        Token& operator=(const Token&) = delete;

        ~Token() {
            crypto::detail::secure_zero(text, N);
        }

        std::string_view view() const noexcept {
            return std::string_view(text, N);
        }
    };

    // Text on the stack, joined from pieces, zeroed when it goes
    template<size_t N>
    struct Text {
        char text[N];
        size_t n = 0;

        Text() = default;
        Text(const Text&) = delete;
        Text& operator=(const Text&) = delete;

        ~Text() {
            crypto::detail::secure_zero(text, N);
        }

        Text& put(std::string_view s) {
            EXPECT_LE(n + s.size(), N) << "a Text too small";
            const size_t k = std::min(s.size(), N - n);
            std::memcpy(text + n, s.data(), k);
            n += k;
            return *this;
        }

        Text& fill(char c, size_t k) {
            EXPECT_LE(n + k, N) << "a Text too small";
            k = std::min(k, N - n);
            std::memset(text + n, c, k);
            n += k;
            return *this;
        }

        std::string_view view() const noexcept {
            return std::string_view(text, n);
        }
    };

    // --- the peer ----------------------------------------------------------

    // One answer in both protocols: HTTP/1.1's text, and HTTP/2's HEADERS
    // block (:status 200 from the static table, RFC 7541 Appendix A, each
    // field a literal without indexing of a new name, §6.2.2) with the body
    struct Answer {
        std::string h1;
        std::string block;
        std::string body;

        // the copies zeroed before they go (an answer may carry a token)
        void wipe() {
            crypto::detail::secure_zero(h1.data(), h1.size());
            crypto::detail::secure_zero(block.data(), block.size());
            crypto::detail::secure_zero(body.data(), body.size());
        }
    };

    Answer answer(int status, std::initializer_list<std::pair<std::string_view, std::string_view>> fields, std::string_view body, bool chunked = false) {
        Answer a;
        a.h1 = "HTTP/1.1 " + std::to_string(status) + (status == 200 ? " OK" : status == 401 ? " Unauthorized" : " Other") + "\r\n";
        if (status == 200) {
            a.block.push_back(char(0x88));
        } else {
            const std::string s = std::to_string(status);
            a.block.push_back(char(0x08));   // :status (static index 8) as a literal without indexing
            a.block.push_back(char(s.size()));
            a.block += s;
        }
        for (const auto& [name, value] : fields) {
            a.h1 += std::string(name) + ": " + std::string(value) + "\r\n";
            std::string lower(name);
            for (char& c : lower) {
                c = char(std::tolower(static_cast<unsigned char>(c)));
            }
            a.block.push_back(char(0x00));
            a.block.push_back(char(lower.size()));
            a.block += lower;
            a.block.push_back(char(value.size()));
            a.block += value;
        }
        if (chunked) {
            // two chunks and the last, RFC 9112 §7.1
            const size_t half = body.size() / 2;
            char size[32];
            a.h1 += "Transfer-Encoding: chunked\r\n\r\n";
            std::snprintf(size, sizeof size, "%zx\r\n", half);
            a.h1 += size;
            a.h1 += body.substr(0, half);
            std::snprintf(size, sizeof size, "\r\n%zx\r\n", body.size() - half);
            a.h1 += size;
            a.h1 += body.substr(half);
            a.h1 += "\r\n0\r\n\r\n";
        } else {
            a.h1 += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n";
            a.h1 += body;
        }
        a.body = std::string(body);
        return a;
    }

    // A peer answering one connection's requests in turn, over HTTP/1.1
    // (each head read to its blank line and its body to its Content-Length)
    // or HTTP/2 by prior knowledge (RFC 9113 §3.4: the answer written when a
    // client stream ends), the last answer for every request past the list;
    // then reading to the client's end, or closing after the last answer
    // when `close_after` says so. Its reads go into a buffer made before the
    // road, searched for what the test asks (how many requests carried a
    // text) and zeroed before the thread ends
    class Peer {
    public:
        Peer(bool h2, std::vector<Answer> answers, bool close_after = false)
        : _h2(h2), _close_after(close_after), _answers(std::move(answers)), _l(net::tcp::listen("127.0.0.1:0").value()) {
        }

        ~Peer() {
            join();
            for (Answer& a : _answers) {
                a.wipe();
            }
            crypto::detail::secure_zero(_needle, sizeof _needle);
            (void)_l.close();
        }

        Peer(const Peer&) = delete;
        Peer& operator=(const Peer&) = delete;

        string url(std::string_view path) const {
            return string("http://127.0.0.1:" + std::to_string(_l.local_endpoint().port()) + std::string(path));
        }

        // A text to count in what the client sent (a secret body), before start()
        void count(std::string_view needle) {
            ASSERT_LE(needle.size(), sizeof _needle);
            std::memcpy(_needle, needle.data(), needle.size());
            _needle_size = needle.size();
        }

        void start() {
            _t = std::thread([this] { _run(); });
        }

        void join() {
            if (_t.joinable()) {
                _t.join();
            }
        }

        size_t served() const {
            return _served.load();
        }

        size_t seen() const {
            return _seen.load();
        }

    private:
        bool _h2;
        bool _close_after;
        std::vector<Answer> _answers;
        net::listener _l;
        std::vector<uint8_t> _in = std::vector<uint8_t>(1 << 20);
        char _needle[4096] = {};
        size_t _needle_size = 0;
        std::thread _t;
        std::atomic<size_t> _served{0};
        std::atomic<size_t> _seen{0};

        const Answer& _next(size_t i) const {
            return _answers[i < _answers.size() ? i : _answers.size() - 1];
        }

        bool _last(size_t i) const {
            return _close_after && i + 1 >= _answers.size();
        }

        bool _more(const net::connection& c, size_t& n) {
            if (n == _in.size()) {
                return false;
            }
            auto r = c.read(span<byte>(reinterpret_cast<byte*>(_in.data() + n), _in.size() - n));
            if (!r || *r == 0) {
                return false;
            }
            n += *r;
            return true;
        }

        bool _write(const net::connection& c, std::string_view s) {
            return bool(c.write(span<const byte>(reinterpret_cast<const byte*>(s.data()), s.size())));
        }

        void _run() {
            size_t n = 0;
            auto c = _l.accept();
            if (c) {
                c->set_read_deadline(sgcl::clock::now() + std::chrono::seconds(30));
                n = _h2 ? _serve_h2(*c) : _serve_h1(*c);
                (void)c->close();
            }
            if (_needle_size) {
                const std::string_view all(reinterpret_cast<const char*>(_in.data()), n);
                const std::string_view needle(_needle, _needle_size);
                size_t k = 0;
                for (size_t at = all.find(needle); at != std::string_view::npos; at = all.find(needle, at + 1)) {
                    ++k;
                }
                _seen.store(k);
            }
            crypto::detail::secure_zero(_in.data(), _in.size());
        }

        size_t _serve_h1(const net::connection& c) {
            size_t n = 0;
            size_t at = 0;
            for (size_t i = 0;; ++i) {
                size_t end;
                while ((end = std::string_view(reinterpret_cast<const char*>(_in.data()) + at, n - at).find("\r\n\r\n")) == std::string_view::npos) {
                    if (!_more(c, n)) {
                        return n;
                    }
                }
                const std::string_view head(reinterpret_cast<const char*>(_in.data()) + at, end + 4);
                size_t length = 0;
                if (size_t p = head.find("Content-Length: "); p != std::string_view::npos) {
                    for (size_t k = p + 16; k < head.size() && head[k] >= '0' && head[k] <= '9'; ++k) {
                        length = length * 10 + size_t(head[k] - '0');
                    }
                }
                const size_t body_end = at + end + 4 + length;
                while (n < body_end) {
                    if (!_more(c, n)) {
                        return n;
                    }
                }
                at = body_end;
                if (!_write(c, _next(i).h1)) {
                    return n;
                }
                _served.fetch_add(1);
                if (_last(i)) {
                    return n;
                }
            }
        }

        size_t _serve_h2(const net::connection& c) {
            const uint8_t settings[] = {0, 0, 0, 4, 0, 0, 0, 0, 0};
            size_t n = 0;
            if (!_write(c, std::string_view(reinterpret_cast<const char*>(settings), sizeof settings))) {
                return n;
            }
            size_t at = 24;   // past the preface
            size_t next = 0;
            for (;;) {
                while (n < at + 9 || n < at + 9 + (size_t(_in[at]) << 16 | size_t(_in[at + 1]) << 8 | _in[at + 2])) {
                    if (!_more(c, n)) {
                        return n;
                    }
                }
                const size_t len = size_t(_in[at]) << 16 | size_t(_in[at + 1]) << 8 | _in[at + 2];
                const uint8_t type = _in[at + 3];
                const uint8_t flags = _in[at + 4];
                const uint32_t stream = (uint32_t(_in[at + 5]) << 24 | uint32_t(_in[at + 6]) << 16 | uint32_t(_in[at + 7]) << 8 | _in[at + 8]) & 0x7FFFFFFF;
                at += 9 + len;
                if (type == 4 && !(flags & 1)) {
                    const uint8_t ack[] = {0, 0, 0, 4, 1, 0, 0, 0, 0};
                    if (!_write(c, std::string_view(reinterpret_cast<const char*>(ack), sizeof ack))) {
                        return n;
                    }
                }
                if ((type == 0 || type == 1 || type == 9) && (flags & 1)) {   // the client's stream ended: DATA or HEADERS with END_STREAM
                    const Answer& a = _next(next);
                    std::string frames;
                    frames.reserve(a.block.size() + a.body.size() + 9 * (2 + a.body.size() / 16384));   // made once: no growth leaves a copy of a token
                    auto header = [&](size_t length, uint8_t t, uint8_t f) {
                        frames.push_back(char(length >> 16));
                        frames.push_back(char(length >> 8));
                        frames.push_back(char(length));
                        frames.push_back(char(t));
                        frames.push_back(char(f));
                        frames.push_back(char(stream >> 24));
                        frames.push_back(char(stream >> 16));
                        frames.push_back(char(stream >> 8));
                        frames.push_back(char(stream));
                    };
                    header(a.block.size(), 1, uint8_t(4 | (a.body.empty() ? 1 : 0)));   // HEADERS, END_HEADERS (END_STREAM without a body)
                    frames += a.block;
                    for (size_t from = 0; from < a.body.size(); from += 16384) {   // DATA frames of the default SETTINGS_MAX_FRAME_SIZE
                        const size_t k = std::min<size_t>(16384, a.body.size() - from);
                        header(k, 0, uint8_t(from + k == a.body.size() ? 1 : 0));
                        frames.append(a.body, from, k);
                    }
                    const bool sent = _write(c, frames);
                    crypto::detail::secure_zero(frames.data(), frames.size());   // a copy of an answer that may carry a token
                    if (!sent) {
                        return n;
                    }
                    _served.fetch_add(1);
                    if (_last(next++)) {
                        return n;
                    }
                }
            }
        }
    };

    const char* proto(bool h2) {
        return h2 ? "HTTP/2" : "HTTP/1.1";
    }

    // The watch for a road that drops what holds a secret without ending
    // its work (no close(), no final()): the page's promise is that the
    // secret goes when the collector takes its holder, so the managed pages
    // are searched after the collection that sweeps it, not before as run()
    // searches them (run's search, with the collector parked, is for a road
    // whose work ended: done, an error, close()). The quarantine spans the
    // road and the collection, as in run()
    template<class F>
    Outcome run_collected(Known& known, F&& road) {
        Outcome o;
        ManagedPieces pieces;
        collector::clear_stack();
        collector::force_collect(true);
        crypto_test::begin_quarantine();
        off_frame([&] { road(); });
        collector::clear_stack();
        collector::force_collect(true);
        collector::force_collect(true);
        known.finish();
        pieces.make(known);
        o.managed = pieces.search();
        o.freed = crypto_test::end_quarantine(known.list(), known.count());
        o.managed_found = pieces.found_names(4);
        pieces.wipe();
        return o;
    }
}

// --- F1, F2: a request's secret body ---------------------------------------

// A POST whose form carries a secret, set as a secret body, over HTTP/1.1
// and HTTP/2, with a body of 100 bytes (below the in-place size, F2's road:
// a short body joined to its head) and of 2000 (sent in place): the peer
// gets the body whole, and no form of the secret lies in managed memory or
// in a freed block once the request let go of it and the client closed. On
// the old code the body is a managed string (F1), and HTTP/1.1's short
// body is appended to a plain std::string freed unzeroed (F2)
TEST(NetSecretBodies_Tests, ARequestsSecretBodyLeavesNoCopy) {
    for (const bool h2 : {false, true}) {
        for (const size_t size : {size_t(100), size_t(2000)}) {
            SCOPED_TRACE(std::string(proto(h2)) + ", " + std::to_string(size) + " bytes");
            Token<40> secret;
            Text<2048> body;
            body.put("grant_type=client_credentials&client_secret=").put(secret.view()).put("&pad=");
            body.fill('p', size - body.n);
            Peer peer(h2, {answer(200, {}, "ok")});
            peer.count(body.view());
            Known k;
            k.add("the body's secret", secret.view());
            bool answered = false;
            const Outcome o = run(k, false, [&] {
                peer.start();
                http::client web;
                web.h2c = h2;
                web.timeout = std::chrono::seconds(30);
                http::request req("POST", peer.url("/token"));
                req.set_header("Content-Type", "application/x-www-form-urlencoded");
                secret_body(req, body.view());
                auto res = web.send(req);
                answered = res && res->status() == 200 && res->text().value_or(string()) == "ok";
                forget_body(req);
                web.close();
                peer.join();
            });
            EXPECT_TRUE(answered);
            EXPECT_EQ(peer.seen(), 1u) << "the body did not reach the peer whole";
            expect_clean("a secret body", k, o);
        }
    }
}

// --- F3: a response's secret body ------------------------------------------

namespace {
    // An answer of a token endpoint carrying the token, padded to `size`
    void token_json(Text<65536>& out, std::string_view token, size_t size) {
        out.put("{\"access_token\":\"").put(token).put("\",\"token_type\":\"Bearer\",\"pad\":\"");
        out.fill('p', size > out.n + 2 ? size - out.n - 2 : 0);
        out.put("\"}");
    }

    struct ResponseCase {
        bool h2;
        bool chunked;
        size_t size;
        const char* name;
    };
}

// A response whose body is a secret, asked for with set_secret_response and
// read by secret_text(): over HTTP/1.1 with a length, small (it comes with
// its head in one read) and of 48 KiB (past the connection's buffer, which
// grows), chunked, and over HTTP/2 small and large. The body read equals
// the answer, and no form of the token lies in managed memory or in a freed
// block once the client closed. On the old code the body is read by text()
// into a managed string, and the connection's buffers keep it (F3)
TEST(NetSecretBodies_Tests, AResponsesSecretBodyLeavesNoCopy) {
    const ResponseCase cases[] = {{false, false, 200, "HTTP/1.1, 200 bytes with the head"},
                                  {false, false, 48 << 10, "HTTP/1.1, 48 KiB"},
                                  {false, true, 3000, "HTTP/1.1 chunked"},
                                  {true, false, 200, "HTTP/2, 200 bytes"},
                                  {true, false, 48 << 10, "HTTP/2, 48 KiB"}};
    for (const ResponseCase& c : cases) {
        SCOPED_TRACE(c.name);
        Token<40> token;
        Text<65536> json;
        token_json(json, token.view(), c.size);
        Peer peer(c.h2, {answer(200, {{"Content-Type", "application/json"}}, json.view(), c.chunked)});
        Known k;
        k.add("the answer's token", token.view());
        bool read = false;
        const Outcome o = run(k, false, [&] {
            peer.start();
            http::client web;
            web.h2c = c.h2;
            web.timeout = std::chrono::seconds(30);
            http::request req("POST", peer.url("/token"));
            secret_answer(req);
            auto res = web.send(req);
            read = res && res->status() == 200 && body_is(*res, json.view());
            web.close();
            peer.join();
        });
        EXPECT_TRUE(read);
        expect_clean("a secret response", k, o);
    }
}

// A secret response dropped unread over HTTP/2 (its body still in the
// stream), then the client closed and the response collected: no form of
// the token lies in managed memory or in a freed block of operator new. On
// the old code the stream's blocks are managed and nothing zeroes them: the
// sweep leaves the bytes in the freed slots (F3). Not over HTTP/1.1: its
// connection buffer is counted plain memory the watch does not see
// (malloc's), so the road could not fail there; the HTTP/1.1 buffer is
// read whole after a response given up unread, with a control, by
// HttpSecretBody_Tests.ASecretResponseClosedUnreadOverHttp11
// (tests/net/http/secret_body.cpp)
TEST(NetSecretBodies_Tests, ASecretResponseDroppedUnreadLeavesNoCopy) {
    for (const bool h2 : {true}) {
        SCOPED_TRACE(proto(h2));
        Token<40> token;
        Text<65536> json;
        token_json(json, token.view(), 600);
        Peer peer(h2, {answer(200, {{"Content-Type", "application/json"}}, json.view())});
        Known k;
        k.add("the answer's token", token.view());
        bool answered = false;
        const Outcome o = run_collected(k, [&] {
            peer.start();
            http::client web;
            web.h2c = h2;
            web.timeout = std::chrono::seconds(30);
            {
                http::request req("POST", peer.url("/token"));
                secret_answer(req);
                auto res = web.send(req);
                answered = res && res->status() == 200;
                if (res && h2) {
                    // HTTP/2 reads a stream's DATA without the program; a
                    // pause lets it come before the close. Not the assertion:
                    // DATA that comes after the close is never delivered, and
                    // the road then has less to leave, never more
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
            }
            web.close();
            peer.join();
        });
        EXPECT_TRUE(answered);
        expect_clean("a secret response dropped unread", k, o);
    }
}

// --- F1, F3: oauth2's roads --------------------------------------------------

namespace {
    // The secrets of an authorization server's answers and of the client
    struct AsSecrets {
        Token<32> client_secret;
        Token<40> access[5];
        Token<40> refresh[5];
        Token<40> device_code;

        void name(Known& k) const {
            k.add("client secret", client_secret.view());
            for (const auto& t : access) {
                k.add("access token", t.view());
            }
            for (const auto& t : refresh) {
                k.add("refresh token", t.view());
            }
            k.add("device code", device_code.view());
        }
    };

    Answer token_answer(const Token<40>& access, const Token<40>& refresh) {
        Text<512> json;
        json.put("{\"access_token\":\"").put(access.view()).put("\",\"token_type\":\"Bearer\",\"expires_in\":3600,\"refresh_token\":\"").put(refresh.view());
        json.put("\",\"scope\":\"read\"}");
        Answer a = answer(200, {{"Content-Type", "application/json"}}, json.view());
        return a;
    }

    Answer device_answer(const Token<40>& code) {
        Text<512> json;
        json.put("{\"device_code\":\"").put(code.view()).put("\",\"user_code\":\"WDJB-MJHT\",\"verification_uri\":\"http://as.test/device\",\"expires_in\":600,\"interval\":1}");
        return answer(200, {{"Content-Type", "application/json"}}, json.view());
    }
}

// The client's roads to the token endpoint: client_credentials with the
// secret in the form (client_secret_post) and in Basic, a refresh, the
// device flow (its device code read and polled with), the code exchanged
// with its PKCE verifier. Each request's form and each answer's tokens are
// secrets; no form of the client secret, a token, the device code or the
// verifier lies in managed memory or in a freed block once the tokens went
// and the client closed. On the old code the form is a managed string
// (post_form) and the answer a managed string and a JSON tree (F1, F3)
TEST(NetSecretBodies_Tests, OAuth2TokenRoadsLeaveNoSecret) {
    const AsSecrets s;
    Peer peer(false, {token_answer(s.access[0], s.refresh[0]), token_answer(s.access[1], s.refresh[1]), token_answer(s.access[2], s.refresh[2]),
                      device_answer(s.device_code), token_answer(s.access[3], s.refresh[3]), token_answer(s.access[4], s.refresh[4])});
    Known k;
    s.name(k);
    size_t steps = 0;
    const Outcome o = run(k, false, [&] {
        peer.start();
        oauth2::config c;
        c.client_id = "watch-client";
        c.client_secret = crypto::secret_text(s.client_secret.view());
        c.endpoints.token = peer.url("/token");
        c.endpoints.device_authorization = peer.url("/device");
        c.redirect_url = "http://app.test/cb";
        c.auth = oauth2::client_auth::post;
        c.http.timeout = std::chrono::seconds(30);
        {
            auto t = c.client_credentials();
            steps += t && t->access_token.as_string_view() == s.access[0].view() ? 1 : 0;
            oauth2::config basic = c;
            basic.auth = oauth2::client_auth::basic;
            auto b = basic.client_credentials();
            steps += b && b->access_token.as_string_view() == s.access[1].view() ? 1 : 0;
            if (t) {
                auto r = c.refresh(*t);
                steps += r && r->refresh_token.as_string_view() == s.refresh[2].view() ? 1 : 0;
            }
        }
        {
            auto d = c.device_authorize();
            steps += d && d->device_code.as_string_view() == s.device_code.view() ? 1 : 0;
            if (d) {
                d->interval = std::chrono::milliseconds(1);
                auto t = c.device_token(*d);
                steps += t && t->access_token.as_string_view() == s.access[3].view() ? 1 : 0;
            }
        }
        {
            const oauth2::pkce p = oauth2::pkce::generate();
            k.add("pkce verifier", p.verifier.as_string_view());
            auto t = c.exchange(string("the-code"), p);
            steps += t && t->access_token.as_string_view() == s.access[4].view() ? 1 : 0;
        }
        c.http.close();
        peer.join();
    });
    EXPECT_EQ(steps, 6u);
    EXPECT_EQ(peer.served(), 6u);
    expect_clean("oauth2's token roads", k, o);
}

// --- F4: SCRAM ---------------------------------------------------------------

namespace {
    // The server's credentials of the password, made before the road
    sasl::scram_credentials scram_credentials_of(std::string_view password) {
        vector<byte> salt;
        for (int i = 0; i < 16; ++i) {
            salt.push_back(byte(i * 7 + 1));
        }
        return sasl::scram_credentials::derive(password, sasl::scram_hash::sha256, salt, 4096);
    }
}

// A SCRAM client whose exchange ended: after a final() refused (a
// server-first that does not read), after a whole exchange with a server,
// and after close() (alone, and on both sides left between first() and
// final()): no form of the password in managed memory or in a
// freed block, searched before any collection (the work ended, RULES 3.17).
// On the old code a refused final() kept the prepared password in the
// client's state, and there was no close() (F4)
TEST(NetSecretBodies_Tests, ScramLeavesNoPasswordBehind) {
    Token<24> password;
    const sasl::scram_credentials creds = scram_credentials_of(password.view());
    Known k;
    k.add("password", password.view());
    size_t steps = 0;
    sasl::scram_client refused(sasl::scram_hash::sha256, "ann", password.view());
    sasl::scram_client closed(sasl::scram_hash::sha256, "ann", password.view());
    const Outcome o = run(k, false, [&] {
        // the clients live through the search: what they hold is what ended work leaves
        (void)refused.first();
        steps += refused.final("r=nothing-of-ours,s=QSXCR+Q6sek8bf92,i=4096") ? 0 : 1;
        (void)closed.first();
        close_scram(closed);
        steps += 1;
        {
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password.view());
            sasl::scram_server srv(sasl::scram_hash::sha256, [&creds](const string& user) -> optional<sasl::scram_credentials> {
                if (user != "ann") {
                    return nullopt;
                }
                return creds;
            });
            auto server_first = srv.first(c.first());
            if (server_first) {
                auto client_final = c.final(*server_first);
                if (client_final) {
                    auto server_final = srv.final(client_final->as_string_view());
                    steps += server_final && c.verify(*server_final) ? 1 : 0;
                }
            }
        }
        {
            // both sides left between first() and final(): each closed, the
            // server's keys dropped and the client's password zeroed
            sasl::scram_client c(sasl::scram_hash::sha256, "ann", password.view());
            sasl::scram_server srv(sasl::scram_hash::sha256, [&creds](const string& user) -> optional<sasl::scram_credentials> {
                if (user != "ann") {
                    return nullopt;
                }
                return creds;
            });
            steps += srv.first(c.first()) ? 1 : 0;
            close_scram(srv);
            close_scram(c);
        }
    });
    EXPECT_EQ(steps, 4u);
    expect_clean("scram_client", k, o);
}

// A SCRAM client let go of after first(), its exchange never ended: the
// password goes when the collector takes its state, as the page says; the
// pages searched after that collection. Green on the old code as well: the
// page's promise, not a fix
TEST(NetSecretBodies_Tests, ADroppedScramClientsPasswordGoesWithItsState) {
    Token<24> password;
    Known k;
    k.add("password", password.view());
    bool first = false;
    const Outcome o = run_collected(k, [&] {
        sasl::scram_client c(sasl::scram_hash::sha256, "ann", password.view());
        first = c.first().as_string_view().starts_with("n,,n=ann,r=");
    });
    EXPECT_TRUE(first);
    expect_clean("a dropped scram_client", k, o);
}

// --- F5: a dropped client's protection space ---------------------------------

// A client with credentials asked for them by a 401 (Basic), its retry
// answered, then dropped without close(): the pool gone at the collection
// and with it the protection space's copy of the password (the page:
// "zeroed ... when the pool is collected"); the pages searched after that
// collection. Green on the old code as well: nothing holds a dropped
// client's pool, and a search before the sweep finds what the sweep will
// zero (F5's finding, DESIGN 1608)
TEST(NetSecretBodies_Tests, ADroppedClientsSpaceGoesWithItsPool) {
    Token<24> password;
    Peer peer(false, {answer(401, {{"WWW-Authenticate", "Basic realm=\"watch\""}}, "no"), answer(200, {{"Connection", "close"}}, "yes")}, true);
    Known k;
    k.add("password", password.view());
    bool answered = false;
    weak_ptr<http::detail::Pool> pool;
    const Outcome o = run_collected(k, [&] {
        peer.start();
        {
            http::client web;
            web.timeout = std::chrono::seconds(30);
            web.credentials = http::credentials{string("ann"), crypto::secret_text(password.view())};
            auto res = web.get(peer.url("/private"));
            answered = res && res->status() == 200 && res->text().value_or(string()) == "yes";
            pool = weak_ptr<http::detail::Pool>(http::detail::ClientAccess::pool(web));
        }
        peer.join();
    });
    EXPECT_TRUE(answered);
    EXPECT_EQ(peer.served(), 2u) << "the client's credentials never asked for";
    EXPECT_TRUE(pool.expired()) << "the dropped client's pool outlived the collection";
    expect_clean("a dropped client's protection space", k, o);
}
