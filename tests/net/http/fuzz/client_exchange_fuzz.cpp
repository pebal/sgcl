//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The HTTP/1.1 client's exchange of a request with a body against a peer of
// scripted bytes, dialed in memory (net::connection::in_memory through
// client.dial), the peer's answer coming at any point of the body (DESIGN
// 1057; RFC 9112 §9.5, rfc9112.txt:1491: a client sending a body monitors
// the connection for a response and ceases transmitting). The input: its
// first byte the body's kind (a vector in memory, a stream of a length, a
// chunked stream) and its size (4 KB to 128 KB), its second the point of
// the body where the peer answers (0: before a byte of it, 255: after it
// all), the rest the peer's answer, written as it is. Up to four
// exchanges, each a client of its own:
//   - late: the peer reads the whole body, answers, closes;
//   - early, closed, where the late response is a refusal (any status but
//     a 2xx or a 101): the peer reads the head and the body to the point,
//     answers and closes (the body's rest unread);
//   - early, half-closed: the same, then it ends its writing half and reads
//     what the client still sends to its end, as a server that lingers
//     (a 2xx does not stop the body, so a peer that answers 2xx and reads
//     no more waits with the client, both writing: not driven);
//   - full duplex, where the late response is a 2xx or a 101 (RFC 9110
//     §10.1.1: a server may answer before the content and read on): the peer
//     reads the head and the body to the point, writes its answer to the
//     end of the final head (the 1xx heads before it, but a 101, are not
//     final), reads the body to its end, then writes the rest and closes.
// What must hold:
//   - never a crash, never a hang (the client's timeout, 2 s, is a net);
//   - the peer's task of each exchange has ended before the exchange
//     returns (its peer, the caller's, goes then): within a net of 30 s, or
//     the input fails with its figures;
//   - an answer the late exchange gives as a response, read whole, is the
//     response of the early ones too: the same status and the same body (a
//     response that came while the body went out is the response, never
//     the write's error; a 2xx lets the body go on to its end).
// How many inputs reached the early answer (a response in the late
// exchange, so that the early ones were checked) and the full-duplex one is
// reported at the exit, and a run of 1 000 inputs or more where none did,
// or where no full-duplex exchange began a watch, fails there: the seeds
// hold such answers, and the mutations keep them.
// fuzz timeout: 40 (the net of a wait, 30 s, and 10 s to spare; an input's exchanges take milliseconds, the client's timeout 2 s)
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/client_exchange_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/io/stream.h>
#include <sgcl/net/connection.h>
#include <sgcl/net/http/http.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/http/client_state.h>
#include <src/net/http/request_state.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <thread>

namespace {
    using namespace sgcl;
    namespace http = sgcl::net::http;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    enum class Mode { late, early_closed, early_half_closed, full_duplex };

    struct Peer {
        std::string answer;
        size_t at = 0;            // the body's bytes read before the answer (early)
        size_t head_end = 0;      // full duplex: the answer's bytes written before the body's end
        Mode mode = Mode::late;
        std::atomic<int> dials{0};
        std::atomic<int> ended{0};
    };

    // The bytes up to the head's end and `want` more of the body, or, with
    // `chunked`, to the chunked body's end; false at the stream's end
    async::task<bool> read_request(net::connection c, size_t want, bool to_end, std::string& got) {
        vector<byte> buf(4096);   // managed: an async read keeps its buffer (DESIGN 825)
        size_t head = std::string::npos;
        for (;;) {
            if (head == std::string::npos) {
                head = got.find("\r\n\r\n");
            }
            if (head != std::string::npos) {
                const size_t body = got.size() - (head + 4);
                if (to_end) {
                    const bool chunked = got.substr(0, head).find("Transfer-Encoding: chunked") != std::string::npos;
                    if (chunked ? got.find("0\r\n\r\n", head + 4) != std::string::npos : body >= want) {
                        co_return true;
                    }
                } else if (body >= want) {
                    co_return true;
                }
            }
            auto r = co_await c.async_read(buf.as_slice());
            if (!r || *r == 0) {
                co_return false;
            }
            got.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
    }

    async::task<> serve(net::connection c, Peer* p, size_t length) {
        std::string got;
        if (co_await read_request(c, p->mode == Mode::late ? length : p->at, p->mode == Mode::late, got)) {
            if (p->mode == Mode::full_duplex) {
                (void)co_await c.async_write(string(p->answer.substr(0, p->head_end)));
                if (co_await read_request(c, length, true, got)) {
                    (void)co_await c.async_write(string(p->answer.substr(p->head_end)));
                }
                (void)co_await c.async_close();
                ++p->ended;
                co_return;
            }
            (void)co_await c.async_write(string(p->answer));
            if (p->mode == Mode::early_half_closed) {
                (void)c.close_write();
                (void)co_await c.async_read_all();   // what the client still sends, to its end
            }
        }
        (void)co_await c.async_close();
        ++p->ended;
    }

    async::task<expected<net::connection, io::error>> dial(Peer* p, size_t length) {
        auto [a, b] = net::connection::in_memory();
        ++p->dials;
        async::go(serve(b, p, length));
        co_return a;
    }

    // What an exchange gave: the status and the body read whole, or none
    struct Outcome {
        bool response = false;
        int status = 0;
        std::string body;
    };

    Outcome exchange(Peer& p, int kind, const vector<byte>& body) {
        Outcome out;
        {
            http::client c;
            Peer* pp = &p;
            const size_t length = body.size();
            c.dial = [pp, length](const net::url&, async::stop_token) { return dial(pp, length); };
            c.timeout = std::chrono::seconds(2);   // a net: every exchange here ends by itself
            http::request put("PUT", "http://peer.test/up");
            const std::string_view bytes(reinterpret_cast<const char*>(body.data()), body.size());
            if (kind == 0) {
                http::detail::RequestAccess::set_body(put, slice<const byte>(body));   // held: no copy
            } else if (kind == 1) {
                put.set_body(io::reader(make_tracked<io::buffer>(bytes)), body.size());
            } else {
                put.set_body(io::reader(make_tracked<io::buffer>(bytes)));   // chunked
            }
            auto r = c.send(put);
            if (r) {
                auto t = r->text();
                if (t) {
                    out.response = true;
                    out.status = r->status();
                    out.body.assign(t->as_string_view());
                }
            }
            c.close_idle_connections();
        }
        // the peer's task ended before its state goes: 30 s a net, not a
        // measure (an exchange over memory takes milliseconds; the client's
        // own timeout is 2 s), past it the input fails
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (p.ended.load() < p.dials.load()) {
            if (std::chrono::steady_clock::now() > until) {
                std::fprintf(stderr, "client_exchange_fuzz: after an exchange (mode %d, body kind %d): not settled in 30 s: %d dials, %d peer tasks ended\n",
                             int(p.mode), kind, p.dials.load(), p.ended.load());
                check(false);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return out;
    }

    // The end of the answer's final head: past the 1xx heads but a 101
    // (each "HTTP/1.1 1xx" up to its empty line); the whole answer where
    // no such head is found. Any point is a sound one for a 2xx: the
    // client reads on while it writes
    size_t final_head_end(const std::string& a) {
        size_t at = 0;
        for (;;) {
            const size_t end = a.find("\r\n\r\n", at);
            if (end == std::string::npos) {
                return a.size();
            }
            const bool interim = a.size() >= at + 12 && a.compare(at, 9, "HTTP/1.1 ") == 0 && a[at + 9] == '1' && a.compare(at + 9, 3, "101") != 0;
            if (!interim) {
                return end + 4;
            }
            at = end + 4;
        }
    }

    constexpr size_t ReachInputs = 1000;

    struct Reach {
        size_t inputs = 0;
        size_t checked = 0;   // a response in the late exchange: the early ones held to it
        size_t watched = 0;   // ...of them, an early exchange whose write waited (a watch begun)
        size_t duplex = 0;    // a 2xx or 101 in the late exchange: the full-duplex one held to it
        size_t duplex_watched = 0;   // ...of them, its write waited and a watch began
    };
    Reach reach;

    void report_reach() {
        std::fprintf(stderr,
                     "client_exchange: a response checked early in %zu of %zu inputs, a watch begun in %zu of them; full duplex in %zu, a watch begun "
                     "in %zu of them\n",
                     reach.checked, reach.inputs, reach.watched, reach.duplex, reach.duplex_watched);
        const bool unreached = reach.inputs >= ReachInputs && (reach.checked == 0 || reach.duplex_watched == 0);
        if (unreached) {
            std::fprintf(stderr, "client_exchange: no early answer, or no full-duplex one with a watch, was ever checked: the run fails\n");
        }
        check(!unreached);
    }

    // A refusal (any final status but a 2xx or a 101): the body stops at it,
    // so a peer that answers early and never reads on (closed, half-closed)
    // gets the same response as the late one
    void refused(const Peer& late, size_t at, int kind, const vector<byte>& body, const Outcome& want) {
        ++reach.checked;
        const uint64_t before = http::detail::body_watches_begun.load();
        for (Mode m : {Mode::early_closed, Mode::early_half_closed}) {
            Peer early;
            early.answer = late.answer;
            early.at = at;
            early.mode = m;
            const Outcome got = exchange(early, kind, body);
            check(got.response && got.status == want.status && got.body == want.body);
        }
        reach.watched += http::detail::body_watches_begun.load() != before;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    static const bool reported = [] {
        std::atexit(report_reach);
        return true;
    }();
    (void)reported;
    if (size < 2) {
        return 0;
    }
    ++reach.inputs;
    const int kind = data[0] % 3;
    const size_t length = size_t((data[0] / 3) % 32 + 1) * 4096;
    const size_t at = size_t(data[1]) * length / 255;
    vector<byte> body(length, byte('b'));
    Peer late;
    late.answer.assign(reinterpret_cast<const char*>(data + 2), size - 2);
    late.mode = Mode::late;
    const Outcome want = exchange(late, kind, body);
    if (!want.response) {
        return 0;
    }
    const bool goes_on = (want.status >= 200 && want.status < 300) || want.status == 101;
    if (!goes_on) {
        refused(late, at, kind, body, want);
    } else {
        ++reach.duplex;
        const uint64_t ahead = http::detail::body_watches_begun.load();
        Peer duplex;
        duplex.answer = late.answer;
        duplex.at = at;
        duplex.head_end = final_head_end(late.answer);
        duplex.mode = Mode::full_duplex;
        const Outcome got = exchange(duplex, kind, body);
        check(got.response && got.status == want.status && got.body == want.body);
        const bool watched = http::detail::body_watches_begun.load() != ahead;
        check(watched);   // a pair in memory buffers nothing: the first write waits, the watch read the 2xx while the body went
        reach.duplex_watched += watched;
    }
    return 0;
}

