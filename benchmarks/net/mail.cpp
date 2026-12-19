//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Mail: encoding::email and net::smtp. One case per run; prints one line,
// ns per operation, for compare.sh (CASES=mail; benchmarks/go/mail/main.go
// has the Go side, the same cases).
//
//   mail mime_build sgcl [n]     a message of a text of 2 KB and an HTML of 4 KB (both with
//                                non-ASCII, quoted-printable), an attachment of 1 MB (base64),
//                                a subject and a name in encoded words, written to bytes: per message
//   mail mime_parse sgcl [n]     the same message parsed, its text and HTML decoded to UTF-8, the
//                                attachment's bytes decoded: per message
//   mail mime_restructure sgcl [n]  the message (as mime_build has it, the attachment of 4 KB) given
//                                a new HTML (set_html takes the body apart into its pieces and
//                                builds it again), then its text, HTML and attachments found: per round
//   mail smtp_client sgcl ADDR [n]  net::smtp::client sends messages of 4 KB over one session to the
//                                server at ADDR (the Go side's minimal server, `mail smtp_serve`):
//                                per message
//   mail smtp_accept sgcl [n]    net::smtp::server on the loopback in this process, and connections
//                                to it in turn: each the greeting read, QUIT and its 221, the end
//                                read: per connection (the server's accept, a session's start and
//                                end; Go: the same client against the Go side's minimal server)
//   mail smtp_serve sgcl         net::smtp::server on the loopback, a handler that takes each
//                                message: prints "port N", serves until killed; the Go client
//                                (`mail smtp_send ADDR n`) feeds it, as it feeds the Go server
//   mail dkim_sign_rsa sgcl [n]  a message of 4 KB signed by net::dkim, relaxed/relaxed, RSA 2048:
//                                per message (benchmarks/go/mailauth, a minimal DKIM by hand: Go
//                                has none)
//   mail dkim_sign_ed25519 sgcl [n]  the same with Ed25519
//   mail dkim_verify_rsa sgcl [n]    its signature checked without the key's DNS lookup: the field
//                                parsed, the body and the head hashed again, the signature verified
//   mail dkim_verify_ed25519 sgcl [n]  the same with Ed25519
//   mail dkim_body sgcl [n]      a body of 1 MB canonicalized (relaxed) into SHA-256: per body
//   mail parse_short sgcl [n]    encoding::email::parse of a short message (seven fields, a line of
//                                text, 280 bytes) kept in a string: per message (Go: mail.ReadMessage
//                                and the body read whole)
//   mail parse_short_ctext sgcl [n]  the same message given as a const char* (Go: the same as
//                                parse_short, Go's text being a string either way)
//   mail header_literal sgcl [n] header("Subject") of that message parsed, the name a literal: per
//                                lookup (Go: Header.Get("Subject"))
//   mail header_kept sgcl [n]    the same, the name a string the program keeps (Go: the same)
//   mail smtp_ext_literal sgcl ADDR [n]  has("8BITMIME") of a session with the server at ADDR
//                                (the Go side's minimal server, `mail smtp_serve`), the name a literal:
//                                per lookup (Go: smtp.Client.Extension)
//   mail smtp_ext_kept sgcl ADDR [n]  the same, the name a string the program keeps (Go: the same)
#include <benchmarks/common.h>
#include <src/net/detail/mail_auth.h>
#include <src/net/dkim_state.h>
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/net.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net/dkim.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>

namespace {
    using namespace sgcl;

    void report(const char* what, double wall, double ops) {
        std::printf("mail %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds());
    }

    // The texts both sides build: the same bytes
    std::string body_text() {
        std::string t;
        while (t.size() < 2048) {
            t += "Zażółć gęślą jaźń: the quick brown fox jumps over the lazy dog, line after line.\n";
        }
        return t;
    }

    std::string body_html() {
        std::string t = "<html><body>\n";
        while (t.size() < 4096) {
            t += "<p>Zażółć <b>gęślą</b> jaźń — the quick brown fox jumps over the lazy dog.</p>\n";
        }
        return t + "</body></html>\n";
    }

    vector<byte> attachment() {
        vector<byte> v(1 << 20);
        uint64_t s = 0x9E3779B97F4A7C15ull;
        for (auto& b : v) {
            s ^= s << 13;
            s ^= s >> 7;
            s ^= s << 17;
            b = byte(uint8_t(s));
        }
        return v;
    }

    async::task<bool> send_all(net::smtp::client c, net::smtp::envelope e, string msg, long n) {
        for (long i = 0; i < n; ++i) {
            if (!co_await c.async_send(e, msg)) {
                co_return false;
            }
        }
        co_return true;
    }

    // smtp_accept: n connections in turn, each the greeting read, QUIT and
    // its 221, then the server's end read (the same work as
    // benchmarks/go/mail's)
    async::task<bool> accept_all(string address, long n) {
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::tcp::async_connect(address);
            if (!c) {
                co_return false;
            }
            auto greeting = co_await c->async_read_line();
            if (!greeting || !*greeting || !(*greeting)->as_string_view().starts_with("220 ")) {
                co_return false;
            }
            if (!co_await c->async_write(string("QUIT\r\n"))) {
                co_return false;
            }
            auto bye = co_await c->async_read_line();
            if (!bye || !*bye || !(*bye)->as_string_view().starts_with("221 ")) {
                co_return false;
            }
            auto end = co_await c->async_read_line();
            if (!end || *end) {
                co_return false;   // the server's end, nothing more
            }
            (void)c->close();
        }
        co_return true;
    }

    // smtp_login: n sessions in turn, each a connection, AUTH PLAIN, one
    // message and QUIT (the login's line written from wiping storage,
    // DESIGN 1006)
    async::task<bool> login_all(string url, net::smtp::options o, net::smtp::envelope e, string msg, long n) {
        for (long i = 0; i < n; ++i) {
            auto c = co_await net::smtp::client::async_connect(url, o);
            if (!c || !co_await c->async_send(e, msg) || !co_await c->async_quit()) {
                co_return false;
            }
        }
        co_return true;
    }

    // tls_rpt_add: sessions of n distinct policy domains
    sgcl::vector<net::tls_rpt::session> rpt_sessions(long n) {
        sgcl::vector<net::tls_rpt::session> v;
        v.reserve(size_t(n));
        for (long i = 0; i < n; ++i) {
            net::tls_rpt::session s;
            s.domain = string("d" + std::to_string(i) + ".example");
            v.push_back(std::move(s));
        }
        return v;
    }

    // The short message of parse_short and the header cases: the same bytes
    // as benchmarks/go/mail's
    std::string short_message() {
        return "From: Alice <alice@example.com>\r\nTo: Bob <bob@example.org>\r\nSubject: Quarterly report\r\n"
               "Date: Tue, 06 Oct 2026 12:00:00 +0000\r\nMessage-ID: <bench@example.com>\r\n"
               "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n"
               "The quick brown fox jumps over the lazy dog.\r\n";
    }

    string build(const string& text, const string& html, const vector<byte>& file) {
        encoding::email m("Łucja Żółć <lucja@example.pl>", {"Bob Example <bob@example.com>"}, "Raport kwartalny — zażółć gęślą jaźń", text);
        m.set_html(html);
        m.attach("raport.bin", file);
        m.set_date(time::datetime::from_unix(1791203400, time::zone::utc()));
        m.set_message_id("bench@example.pl");
        return m.to_string();
    }
}

namespace {
    // The message both sides sign: the same bytes (benchmarks/go/mailauth)
    std::string dkim_message() {
        std::string b = "From: Alice <alice@example.com>\r\nTo: Bob <bob@example.org>\r\nSubject: Quarterly  report\r\n"
                        "Date: Tue, 06 Oct 2026 12:00:00 +0000\r\nMessage-ID: <bench@example.com>\r\n"
                        "MIME-Version: 1.0\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n";
        while (b.size() < 4096) {
            b += "The quick brown fox  jumps over\tthe lazy dog, line after line.  \r\n";
        }
        return b + "\r\n\r\n";
    }

    std::string dkim_big_body() {
        std::string b;
        while (b.size() < (1u << 20)) {
            b += "The quick brown fox  jumps over\tthe lazy dog, line after line.  \r\n";
        }
        return b;
    }

    net::dkim::signer dkim_signer(bool ed) {
        if (ed) {
            std::string seed(32, '\x2a');
            auto k = crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), seed.size()));
            return net::dkim::signer("example.com", "s1", k->to_pem().as_span());
        }
        return net::dkim::signer::generate("example.com", "s1");
    }

    // net::dkim's verification without its lookup: the key given
    bool dkim_check(const string& m, const net::dkim::signer& s) {
        namespace dk = sgcl::net::dkim::detail;
        dk::DkimText text(m.as_string_view());
        auto split = net::detail::mail_split(text.view);
        dk::DkimSignature sig;
        net::dkim::result r;
        if (!dk::dkim_parse_signature(split.fields[0].raw, 0, sig, r)) {
            return false;
        }
        dk::DkimPublic key;
        const char* why = nullptr;
        if (dk::dkim_parse_key(s.record().as_string_view(), sig, key, why) != net::dkim::status::pass) {
            return false;
        }
        uint64_t total = 0;
        auto bh = dk::dkim_body_hash(split.body, sig.body, sig.length, total);
        if (!std::equal(bh.begin(), bh.end(), sig.bh.begin(), sig.bh.end())) {
            return false;
        }
        auto hh = dk::dkim_head_hash(split.fields, sig.names, split.fields[0].raw, sig.head);
        span<const byte> digest(hh.data(), hh.size());
        return key.rsa ? key.rsa->verify_digest(crypto::hash_id::sha256, digest, sig.b) : key.ed->verify(digest, sig.b);
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "sgcl") {
        std::fprintf(stderr, "usage: mail <mime_build|mime_parse|mime_restructure|smtp_client ADDR|smtp_login ADDR|smtp_accept|smtp_serve|tls_rpt_add|dkim_sign_rsa|dkim_sign_ed25519|dkim_verify_rsa|dkim_verify_ed25519|dkim_body|parse_short|parse_short_ctext|header_literal|header_kept> sgcl [n]\n");
        return 2;
    }
    std::string what = argv[1];
    std::optional<bench::Deadline> deadline;   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808); the server waits for its clients
    if (what != "smtp_serve") {
        deadline.emplace(what);
    }
    bool ok = true;
    if (what == "dkim_sign_rsa" || what == "dkim_sign_ed25519") {
        bool ed = what == "dkim_sign_ed25519";
        long n = argc > 3 ? std::atol(argv[3]) : (ed ? 50000 : 2000);
        auto s = dkim_signer(ed);
        string m(dkim_message());
        net::dkim::sign_options o;
        o.time = time::datetime::from_unix(1791246000, time::zone::utc());
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto r = s.sign(m, o);
            if (!r) {
                return 1;
            }
            total += r->size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = total > size_t(n) * m.size();
    } else if (what == "dkim_verify_rsa" || what == "dkim_verify_ed25519") {
        bool ed = what == "dkim_verify_ed25519";
        long n = argc > 3 ? std::atol(argv[3]) : 50000;
        auto s = dkim_signer(ed);
        auto m = s.sign(string(dkim_message()));
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            if (!dkim_check(*m, s)) {
                std::fprintf(stderr, "does not verify\n");
                return 1;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
    } else if (what == "dkim_body") {
        long n = argc > 3 ? std::atol(argv[3]) : 500;
        std::string body = dkim_big_body();
        unsigned sum = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            uint64_t total = 0;
            auto h = sgcl::net::dkim::detail::dkim_body_hash(body, net::dkim::canonicalization::relaxed, UINT64_MAX, total);
            sum ^= unsigned(h[0]);
        }
        report("dkim_body", bench::seconds_since(t0), double(n));
        ok = sum != 1000;
    } else if (what == "mime_build") {
        long n = argc > 3 ? std::atol(argv[3]) : 2000;
        string text(body_text()), html(body_html());
        auto file = attachment();
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            total += build(text, html, file).size();
        }
        report("mime_build", bench::seconds_since(t0), double(n));
        ok = total > size_t(n) * (1 << 20);
    } else if (what == "mime_parse") {
        long n = argc > 3 ? std::atol(argv[3]) : 2000;
        string wire = build(string(body_text()), string(body_html()), attachment());
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            auto m = encoding::email::parse(wire);
            if (!m) {
                return 1;
            }
            total += m->text().size() + m->html().size();
            for (auto& a : m->attachments()) {
                total += a.content().size();
            }
        }
        report("mime_parse", bench::seconds_since(t0), double(n));
        ok = total > size_t(n) * (1 << 20);
    } else if (what == "mime_restructure") {
        long n = argc > 3 ? std::atol(argv[3]) : 200000;
        string text(body_text()), html(body_html());
        vector<byte> file(4096, byte(7));
        encoding::email m("Łucja Żółć <lucja@example.pl>", {"Bob Example <bob@example.com>"}, "Raport", text);
        m.set_html(html);
        m.attach("raport.bin", file);
        size_t total = 0;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            m.set_html(html);
            total += m.text().size() + m.html().size() + m.attachments().size();
        }
        report("mime_restructure", bench::seconds_since(t0), double(n));
        ok = total > size_t(n);
    } else if (what == "parse_short" || what == "parse_short_ctext") {
        long n = argc > 3 ? std::atol(argv[3]) : 1000000;
        const std::string ctext = short_message();
        const string wire(ctext);
        const char* c = ctext.c_str();
        bool kept = what == "parse_short";
        size_t total = 0;
        auto once = [&] {
            auto m = kept ? encoding::email::parse(wire) : encoding::email::parse(c);
            if (!m) {
                return false;
            }
            total += m->body().content().size();
            return true;
        };
        for (long i = 0; i < std::min(n, 1000L); ++i) {
            ok = ok && once();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            ok = ok && once();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = ok && total > size_t(n);
    } else if (what == "header_literal" || what == "header_kept") {
        long n = argc > 3 ? std::atol(argv[3]) : 10000000;
        const auto m = encoding::email::parse(string(short_message()));
        if (!m) {
            return 1;
        }
        const string name = "Subject";
        bool kept = what == "header_kept";
        size_t total = 0;
        for (long i = 0; i < std::min(n, 1000L); ++i) {
            total += (kept ? m->header(name) : m->header("Subject")).size();
        }
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            total += (kept ? m->header(name) : m->header("Subject")).size();
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        ok = total == size_t(n + std::min(n, 1000L)) * 16;
    } else if (what == "smtp_client") {
        if (argc < 4) {
            return 2;
        }
        string addr(argv[3]);
        long n = argc > 4 ? std::atol(argv[4]) : 20000;
        auto c = net::smtp::client::connect(string::concat("smtp://", addr));
        if (!c) {
            std::fprintf(stderr, "%s\n", c.error().message().c_str());
            return 1;
        }
        net::smtp::envelope e;
        e.from = "a@example.com";
        e.to.push_back(string("b@example.com"));
        string msg = string::concat("From: a@example.com\r\nTo: b@example.com\r\nSubject: bench\r\n\r\n", std::string(4096, 'x'), "\r\n");
        auto t0 = bench::Clock::now();
        // one task sends them all, as the net cases run their loops
        ok = async::spawn(send_all(*c, e, msg, n)).wait();
        report("smtp_client", bench::seconds_since(t0), double(n));
        (void)c->quit();
    } else if (what == "smtp_login") {
        if (argc < 4) {
            return 2;
        }
        string addr(argv[3]);
        long n = argc > 4 ? std::atol(argv[4]) : 2000;
        net::smtp::options o;
        o.username = "alice";
        o.password = "bench-password";
        o.auth = "PLAIN";
        o.starttls = false;
        o.allow_insecure_auth = true;
        net::smtp::envelope e;
        e.from = "a@example.com";
        e.to.push_back(string("b@example.com"));
        string msg = string::concat("From: a@example.com\r\nTo: b@example.com\r\nSubject: bench\r\n\r\n", std::string(4096, 'x'), "\r\n");
        const string url = string::concat("smtp://", addr);
        ok = async::spawn(login_all(url, o, e, msg, std::min(n, 50L))).wait();   // warmed up
        auto t0 = bench::Clock::now();
        ok = ok && async::spawn(login_all(url, o, e, msg, n)).wait();
        report("smtp_login", bench::seconds_since(t0), double(n));
    } else if (what == "tls_rpt_add") {
        long n = argc > 3 ? std::atol(argv[3]) : 100000;
        const auto sessions = rpt_sessions(n);
        {
            net::tls_rpt::recorder warm;   // warmed up: the same adds once
            for (const auto& s : sessions) {
                warm.add(s);
            }
        }
        // fresh recorders filled in turn, so that a run lasts long enough
        // at 1 000 sessions too; the default bound (32768 entries): past
        // it, adds dropped and counted; a 5th argument sets the rounds (1:
        // one recorder's peak memory, the old linear index's cost at 100 000)
        const long rounds = argc > 4 ? std::atol(argv[4]) : std::max(1L, 2000000 / std::max(n, 1L));
        size_t counted = 0;
        auto t0 = bench::Clock::now();
        for (long r = 0; r < rounds; ++r) {
            net::tls_rpt::recorder rec;
            for (const auto& s : sessions) {
                rec.add(s);
            }
            counted += rec.size();
        }
        report("tls_rpt_add", bench::seconds_since(t0), double(n) * double(rounds));
        ok = counted == size_t(n) * size_t(rounds);
    } else if (what == "smtp_ext_literal" || what == "smtp_ext_kept") {
        if (argc < 4) {
            return 2;
        }
        string addr(argv[3]);
        long n = argc > 4 ? std::atol(argv[4]) : 10000000;
        auto c = net::smtp::client::connect(string::concat("smtp://", addr));
        if (!c) {
            std::fprintf(stderr, "%s\n", c.error().message().c_str());
            return 1;
        }
        const bool kept = what == "smtp_ext_kept";
        const string name("8BITMIME");
        size_t total = 0;
        for (long i = 0; i < std::min(n, 1000L); ++i) {
            total += (kept ? c->has(name) : c->has("8BITMIME")) ? 1 : 0;
        }
        auto t0 = bench::Clock::now();
        if (kept) {
            for (long i = 0; i < n; ++i) {
                total += c->has(name) ? 1 : 0;
            }
        } else {
            for (long i = 0; i < n; ++i) {
                total += c->has("8BITMIME") ? 1 : 0;
            }
        }
        report(what.c_str(), bench::seconds_since(t0), double(n));
        (void)c->quit();
        ok = total == size_t(n + std::min(n, 1000L));
    } else if (what == "smtp_accept") {
        long n = argc > 3 ? std::atol(argv[3]) : 5000;
        net::smtp::server srv;
        srv.hostname = "bench.test";
        srv.handle([](net::smtp::message) {});
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            std::fprintf(stderr, "%s\n", l.error().message().c_str());
            return 1;
        }
        const string addr = l->local_endpoint().to_string();
        auto serving = async::spawn(srv.async_serve(*l));
        ok = async::spawn(accept_all(addr, std::min(n, 50L))).wait();   // warmed up
        auto t0 = bench::Clock::now();
        ok = ok && async::spawn(accept_all(addr, n)).wait();
        report("smtp_accept", bench::seconds_since(t0), double(n));
        srv.close();
        (void)serving.wait();
    } else if (what == "smtp_serve") {
        net::smtp::server srv;
        srv.hostname = "bench.test";
        srv.handle([](net::smtp::message) {});
        auto l = net::tcp::listen("127.0.0.1:0");
        std::printf("port %d\n", int(l->local_endpoint().port()));
        std::fflush(stdout);
        (void)srv.serve(*l);
    } else {
        return 2;
    }
    return ok ? 0 : 1;
}
