//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::smtp's client on any bytes from a server: the reply parser alone,
// and the whole client (the greeting, EHLO and its extensions, STARTTLS
// refused, AUTH, a pipelined or plain transaction with DATA or BDAT, QUIT)
// over an in-memory connection whose server side writes the input in
// pieces and then ends. The first byte picks the mode and the credentials,
// the second the pieces' size (1 to 32 bytes), at least the input's
// 1/MaxPieces: every write of the server side is a rendezvous of the
// in-memory pair, whatever its bytes, and costs the run its frames (2944 B
// a write in the fuzz build, DESIGN 948), so that 1-byte pieces over the
// whole of a long input would cost it per byte (366 bytes in 364 pieces
// held 1.10 MB, past the parser's 64 x the input + 1 MB of
// tests/fuzz/memory_bounds.txt; 1 MB, 3 GB).
// What must hold:
//   - the parser takes a line or refuses it, never more than a reply's
//     lines; a reply it finishes has a code of 200 to 599 and an enhanced
//     code of its class or none;
//   - the client ends (the input's end is the connection's), and a failure
//     is one of the codes the module documents;
//   - split == whole (RULES §7, streaming == one-shot in any chunking): the
//     client fed the server's bytes in the input's pieces gives what it
//     gives fed them in one write: the same result of each step (the
//     session opened, the transaction's receipt or error, QUIT), the same
//     state (the greeting, EHLO's extensions, ESMTP, TLS, broken) and the
//     same bytes written to the server, the initial response of SCRAM aside
//     (its nonce is the client's random: AUTH compared up to its
//     mechanism). The bytes past what the client read are not compared:
//     fewer have come in pieces. The second run, whole, is one write, but
//     holds the client's work again (1-byte pieces of a whole session
//     548 -> 611 KB, 300 extensions of 3000 bytes 6.53 -> 11.13 MB; the
//     row of tests/fuzz/memory_bounds.txt, DESIGN 959).
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/smtp_client_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/smtp.h>
// the library's own states the test reads (DESIGN 571 point 2: src/, never installed)
#include <src/net/smtp/client_state.h>
#include <tests/fuzz/memory.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace {
    using namespace sgcl;
    namespace smtp = sgcl::net::smtp;
    namespace sd = sgcl::net::smtp::detail;

    // The most writes of the server side an input makes: 192 x 2944 B is 565 KB, with the runs' own
    // under the 2 MB of the harness's row (tests/fuzz/memory_bounds.txt, net/smtp_client)
    constexpr size_t MaxPieces = 192;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // sasl_failed: a SCRAM exchange the server's challenge broke, net's code
    // of sasl (errc.md), which the client's SCRAM gives as sasl's own does;
    // limit_exceeded: an EHLO reply past the client's bound (connect.md)
    bool documented(error_code e) {
        return e == net::errc::sasl_failed || e == net::errc::smtp_reply || e == net::errc::smtp_auth_failed || e == net::errc::smtp_tls_required
               || e == net::errc::smtp_unsupported || e == net::errc::malformed_smtp_reply || e == net::errc::limit_exceeded
               || e == io::errc::unexpected_eof
               || e == io::errc::closed || e == std::errc::invalid_argument || e == std::errc::broken_pipe
               || e == std::errc::connection_reset;
    }

    void parse_only(std::string_view in) {
        sd::ReplyParser p;
        size_t at = 0;
        while (at < in.size() && !p.done) {
            size_t nl = in.find('\n', at);
            std::string_view line = in.substr(at, nl == std::string_view::npos ? std::string_view::npos : nl - at);
            at = nl == std::string_view::npos ? in.size() : nl + 1;
            if (!p.feed(line)) {
                check(!p.error.empty());
                return;
            }
            check(p.lines <= sd::ReplyParser::MaxLines);
        }
        if (p.done) {
            check(p.r.code >= 200 && p.r.code <= 599);
            check(p.r.enhanced.empty() || p.r.enhanced.as_string_view()[0] - '0' == p.r.code / 100);
        }
    }

    async::task<> server_side(net::connection c, std::string input, size_t piece) {
        for (size_t i = 0; i < input.size(); i += piece) {
            if (!co_await c.async_write(string(std::string_view(input).substr(i, piece)))) {
                break;
            }
        }
        (void)c.close_write();
    }

    // The client's bytes as the server's side read them: a managed record,
    // the reading task's and the harness's
    struct Written {
        std::string bytes;
    };

    async::task<> drain(net::connection c, tracked_ptr<Written> out) {
        vector<byte> buf(4096);   // managed: an async read keeps its buffer (DESIGN 825)
        for (;;) {
            auto r = co_await c.async_read(buf.as_slice());
            if (!r || *r == 0) {
                break;
            }
            out->bytes.append(reinterpret_cast<const char*>(buf.data()), *r);
        }
        (void)co_await c.async_close();
    }

    // What a run did, as text two runs compare
    void put(std::string& t, std::string_view s) {
        t += std::to_string(s.size());
        t += ':';
        t += s;
        t += ' ';
    }

    void put(std::string& t, const io::error& e) {
        t += "error ";
        put(t, e.code().category().name());
        t += std::to_string(e.code().value());
        t += ' ';
        put(t, e.message().as_string_view());
    }

    void put(std::string& t, const smtp::reply& r) {
        t += std::to_string(r.code);
        t += ' ';
        put(t, r.enhanced.as_string_view());
        put(t, r.text.as_string_view());
    }

    // The session's state: the greeting and EHLO's extensions once, after
    // the session's start, which alone writes them; the flags after each step
    void put_session(std::string& t, const sd::ClientState& s) {
        t += "| greeting ";
        put(t, s.greeting.as_string_view());
        for (const auto& e : s.ext) {
            put(t, e.first.as_string_view());
            put(t, e.second.as_string_view());
        }
    }

    void put_state(std::string& t, const sd::ClientState& s) {
        t += s.esmtp ? "esmtp " : "smtp ";
        t += s.tls ? "tls " : "clear ";
        t += s.broken.load() ? "broken |" : "whole |";
    }

    // The client's bytes with the initial response of SCRAM cut off its
    // AUTH line ("AUTH SCRAM-SHA-256 <client-first>"): the client-first
    // holds the client's nonce, a random of each run. The server's first
    // challenge cannot extend a nonce it never saw, so the exchange ends
    // with the cancel "*" in both runs, nothing else of the nonce written
    std::string without_scram_nonce(std::string_view out) {
        std::string r;
        size_t at = 0;
        while (at < out.size()) {
            size_t nl = out.find('\n', at);
            size_t end = nl == std::string_view::npos ? out.size() : nl + 1;
            std::string_view line = out.substr(at, end - at);
            if (line.starts_with("AUTH SCRAM-")) {
                line = line.substr(0, line.find(' ', 5));
            }
            r += line;
            at = end;
        }
        return r;
    }

    async::task<std::string> client_side(net::connection c, uint8_t mode) {
        std::string t;
        tracked_ptr s = make_tracked<sd::ClientState>();
        s->server = string("memory");
        s->server_name = string("memory");
        s->o.hostname = string("fuzz.test");
        s->o.timeout = std::chrono::seconds(2);
        if (mode & 1) {
            s->o.username = string("alice");
            s->o.password = "secret";
            s->o.allow_insecure_auth = true;
        }
        if (mode & 2) {
            s->o.require_tls = true;
        }
        s->o.starttls = false;
        auto opened = co_await sd::start(s, c);
        if (!opened) {
            check(documented(opened.error().code()));
            put(t, opened.error());
            put_session(t, *s);
            put_state(t, *s);
            (void)c.close();
            co_return t;
        }
        t += "opened ";
        put_session(t, *s);
        put_state(t, *s);
        smtp::envelope e;
        e.from = string("a@example.com");
        e.to.push_back(string("b@example.com"));
        e.to.push_back(string("c@example.com"));
        if (mode & 4) {
            e.ret = string("HDRS");
            e.notify.push_back(string("NEVER"));
        }
        auto r = co_await sd::transact(s, e, string("Subject: x\r\n\r\n.line\r\nbody\r\n"));
        if (!r) {
            check(documented(r.error().code()));
            put(t, r.error());
        } else {
            check(r->reply.positive());
            check(r->rejected.size() < 2);
            put(t, r->reply);
            for (const auto& x : r->rejected) {
                put(t, x.recipient.as_string_view());
                put(t, x.reply);
            }
        }
        put_state(t, *s);
        auto q = co_await sd::quit(s);
        if (!q) {
            put(t, q.error());
        }
        put_state(t, *s);
        co_return t;
    }

    // One run of the client against the input written in pieces of that
    // size: what it did and the bytes it wrote. Every task of the run has
    // ended when it returns: the reader of the client's bytes has taken
    // all of them (the client's end closed after the client's own end)
    std::pair<std::string, std::string> session(const std::string& input, size_t piece, uint8_t mode) {
        std::string copy;   // the harness's own copy of the input, out of the count: no work of the input runs yet
        {
            sgcl_fuzz::unmetered off;
            copy.assign(input);
        }
        tracked_ptr written = make_tracked<Written>();
        auto [client, server] = net::connection::in_memory();
        auto writing = async::spawn(server_side(server, std::move(copy), piece));
        auto reading = async::spawn(drain(server, written));
        std::string did = async::spawn(client_side(client, mode)).wait();
        (void)client.close();
        reading.wait();
        writing.wait();
        (void)server.close();
        return {std::move(did), without_scram_nonce(written->bytes)};
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    const uint8_t mode = data[0];
    const size_t piece = std::max(size_t(data[1] % 32) + 1, (size - 2 + MaxPieces - 1) / MaxPieces);
    std::string_view in(reinterpret_cast<const char*>(data + 2), size - 2);
    if (mode & 8) {
        parse_only(in);
        return 0;
    }
    std::string input;   // the harness's own, out of the count: no work of the input runs yet
    {
        sgcl_fuzz::unmetered off;
        input.assign(in);
    }
    auto split = session(input, piece, mode);
    if (piece < in.size()) {
        auto whole = session(input, in.size(), mode);
        check(split.first == whole.first);
        check(split.second == whole.second);
    }
    return 0;
}
