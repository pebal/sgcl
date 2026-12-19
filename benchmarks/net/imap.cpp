//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::imap: the module's server and its client. One case per run; prints
// one line, ns per operation, for compare.sh (CASES=imap). Go's standard
// library has no IMAP (and go-imap is not taken): the Go side
// (benchmarks/go/net/imap.go) is a minimal client written by hand from RFC
// 9051 with the standard library alone, against the same server, so that
// the pairs compare the clients over one server; the server's own rate is
// imap_pipeline's (and benchmarks/net/imap_load.py's, Python's imaplib as
// a load generator).
//
//   imap server               the module's server on 127.0.0.1 over a memory_backend: user
//                             "bench"/"bench", INBOX of 1000 messages of about 1 KB (subjects,
//                             senders and flags of a few kinds), "Big" of 100 messages of 10 KB;
//                             prints "port N" and serves until killed
//   imap <case> sgcl [n]      the module's client against the server at $SGCL_IMAP_SERVER (one of
//                             its own in this process when unset), one connection:
//     imap_login              a connection per operation: the login, LIST "*", LOGOUT (sessions of
//                             its own, not the one above)
//     imap_noop               NOOP and its answer: per command
//     imap_fetch_flags        UID FETCH 1:* (UID FLAGS) of INBOX, typed: per message
//     imap_fetch_body         UID FETCH 1:* (UID BODY.PEEK[]) of Big: per message, and MB/s
//     imap_fetch_envelope     UID FETCH 1:* (UID FLAGS ENVELOPE) of INBOX: per message
//     imap_search             UID SEARCH FROM "carol" of INBOX (the headers read): per message searched
//     imap_append             APPEND of a 2 KB message to "Drop": per message
//     imap_pipeline           1000 NOOPs written at once, their answers read: per command (the server's rate)
//     imap_dropped_select     a connection per operation: the login, SELECT INBOX (1000 messages), the
//                             connection closed without LOGOUT, the session let go of; prints the
//                             collector's cycles during the loop and the peak resident memory
//                             (DESIGN 1402)
//     imap_rawnoop            diagnostic: imap_noop over a raw connection read by hand, no client of
//                             the module's (what a round trip costs the scheduler and the socket alone)
//   imap <case> sgcl [n]      the walks over a peer's text in this process, no connection (DESIGN 1213):
//     imap_structure          a multipart message of four parts (one an attached message) read into its
//                             parts and written as BODYSTRUCTURE: per message
//     imap_bodystructure      that BODYSTRUCTURE read by the client: per answer
//     imap_search_keys        a search of nine keys in two levels read and judged on a message: per search
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/net.h>
#include <sgcl/net/imap.h>
#include <sgcl/io.h>
// the walks the parser cases measure (DESIGN 571 point 2: src/, never installed)
#include <src/net/imap/detail/mime.h>
#include <src/net/imap/detail/response.h>
#include <src/net/imap/detail/search.h>

#include <cstdio>
#include <cstdlib>
#include <string>

namespace {
    using namespace sgcl;
    namespace imap = sgcl::net::imap;

    void report(const char* what, double wall, double ops, const char* extra = "") {
        // cycles: the collector's in the whole process, its server's among them when it serves itself (DESIGN 1429)
        std::printf("imap %s ns/op=%.1f ops/s=%.0f wall=%.2fs cpu=%.2fs%s cycles=%zu\n", what, wall * 1e9 / ops, ops / wall, wall, bench::cpu_seconds(), extra,
                    collector::get_statistics().cycles);
    }

    std::string small_message(int i) {
        static const char* const from[] = {"Alice <alice@example.com>", "Bob <bob@example.org>", "Carol <carol@example.net>", "=?UTF-8?Q?Pawe=C5=82?= <pawel@example.pl>"};
        std::string m = "From: " + std::string(from[i % 4]) + "\r\nTo: bench@example.com\r\nSubject: message number " + std::to_string(i) +
                        "\r\nDate: Mon, 5 Oct 2026 10:00:00 +0200\r\nMessage-ID: <" + std::to_string(i) + "@bench>\r\nContent-Type: text/plain; charset=utf-8\r\n\r\n";
        while (m.size() < 1000) {
            m += "The quick brown fox jumps over the lazy dog, again and again.\r\n";
        }
        return m;
    }

    std::string big_message(int i) {
        std::string m = "From: bulk@example.com\r\nSubject: big " + std::to_string(i) + "\r\n\r\n";
        while (m.size() < 10240) {
            m += "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-0123456789abcdefghijklmnop\r\n";
        }
        return m;
    }

    imap::memory_backend populated() {
        imap::memory_backend mail;
        mail.add_user("bench", "bench");
        for (int i = 0; i < 1000; ++i) {
            vector<string> flags;
            if (i % 3 == 0) {
                flags.push_back(string("\\Seen"));
            }
            if (i % 7 == 0) {
                flags.push_back(string("\\Flagged"));
            }
            mail.append("bench", "INBOX", string(small_message(i)), flags);
        }
        mail.create("bench", "Big", "");
        for (int i = 0; i < 100; ++i) {
            mail.append("bench", "Big", string(big_message(i)));
        }
        mail.create("bench", "Drop", "");
        return mail;
    }

    // The parser cases' message: text, an HTML alternative, an attached
    // message and a PDF (DESIGN 1213)
    std::string structured_message() {
        std::string m = "From: Alice <alice@example.com>\r\nTo: bench@example.com\r\nSubject: the report\r\n"
                        "Date: Mon, 5 Oct 2026 10:00:00 +0200\r\nMIME-Version: 1.0\r\n"
                        "Content-Type: multipart/mixed; boundary=\"outer\"\r\n\r\n"
                        "--outer\r\nContent-Type: multipart/alternative; boundary=\"inner\"\r\n\r\n"
                        "--inner\r\nContent-Type: text/plain; charset=utf-8\r\n\r\nThe report is attached, from carol.\r\n"
                        "--inner\r\nContent-Type: text/html; charset=utf-8\r\n\r\n<p>The report is attached.</p>\r\n"
                        "--inner--\r\n"
                        "--outer\r\nContent-Type: message/rfc822\r\n\r\n"
                        "From: Carol <carol@example.net>\r\nSubject: the numbers\r\n\r\nThe numbers of the month.\r\n"
                        "--outer\r\nContent-Type: application/pdf; name=\"report.pdf\"\r\nContent-Transfer-Encoding: base64\r\n"
                        "Content-Disposition: attachment; filename=\"report.pdf\"\r\n\r\n";
        for (int i = 0; i < 20; ++i) {
            m += "JVBERi0xLjQKJcfsj6IKNSAwIG9iago8PC9MZW5ndGggNiAwIFIvRmlsdGVyIC9GbGF0ZURlY29kZT4+\r\n";
        }
        return m + "--outer--\r\n";
    }

    // imap_structure, imap_bodystructure, imap_search_keys: the walks a
    // peer's text drives, in this process; 0 on success
    int parser_case(const std::string& what, long n) {
        namespace d = sgcl::net::imap::detail;
        const std::string msg = structured_message();
        std::string written;
        {
            d::Structure st(msg);
            d::put_body(written, msg, st.root, true, false);
        }
        size_t total = 0;
        if (what == "imap_structure") {
            n = n ? n : 500000;
            std::string out;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                d::Structure st(msg);
                out.clear();
                d::put_body(out, msg, st.root, true, false);
                total += out.size();
            }
            report("imap_structure", bench::seconds_since(t0), double(n));
            return total == written.size() * size_t(n) ? 0 : 1;
        }
        if (what == "imap_bodystructure") {
            n = n ? n : 500000;
            std::string scratch;
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                d::Lexer x(written);
                imap::body_structure b;
                total += d::parse_body(x, b, string(), true, scratch, 0) ? b.parts.size() : 0;
            }
            report("imap_bodystructure", bench::seconds_since(t0), double(n));
            return total == 3 * size_t(n) ? 0 : 1;
        }
        n = n ? n : 1000000;
        const std::string keys = "OR (FROM \"carol\" SINCE 1-Jan-2020 UNSEEN) (NOT DELETED LARGER 100 SUBJECT \"report\") BEFORE 1-Jan-2030";
        std::string scratch;
        d::SearchMessage m;
        m.seq = 7;
        m.uid = 70;
        m.size = msg.size();
        m.internal_date = d::DateTime{1791203400, 120};
        m.largest_seq = 1000;
        m.largest_uid = 10000;
        m.now = 1800000000;
        m.content = [&msg]() -> const std::string* { return &msg; };
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            d::Lexer x(keys);
            d::SearchKey root;
            d::SearchParse sp;
            if (!d::parse_search_keys(x, root, sp, scratch, 0)) {
                return 1;
            }
            std::unique_ptr<d::SearchText> text;
            total += d::judge(root, m, text);
        }
        report("imap_search_keys", bench::seconds_since(t0), double(n));
        return total == size_t(n) ? 0 : 1;
    }

    struct Local {
        imap::server srv;
        net::listener listener;
        async::task<expected<void, io::error>> serving;
    };

    // imap_login: n sessions in turn, each a connection, the login (the
    // password's line zeroed once written, DESIGN 1006), LIST "*" and
    // LOGOUT; the mailboxes listed, or -1 on a failure
    async::task<long> login_list_all(string address, imap::client::options o, long n) {
        long listed = 0;
        for (long i = 0; i < n; ++i) {
            auto c = co_await imap::client::async_connect(address, o);
            if (!c) {
                co_return -1;
            }
            auto l = co_await c->async_list();
            if (!l || !co_await c->async_logout()) {
                co_return -1;
            }
            listed += long(l->size());
        }
        co_return listed;
    }

    // imap_dropped_select: one session, in a frame of its own (nothing of it
    // left on the stack): logged in, INBOX selected, the connection closed
    SGCL_NOINLINE bool dropped_session(const std::string& address, const imap::client::options& o) {
        auto c = imap::client::connect(string(address), o);
        if (!c) {
            return false;
        }
        const bool ok = bool(c->select("INBOX"));
        (void)c->close();
        return ok;
    }

    imap::client connect(const std::string& address) {
        imap::client::options o;
        o.security = imap::security::none;
        o.user = "bench";
        o.password = "bench";
        if (std::getenv("IMAP_NO_TIMEOUT")) {
            o.timeout = duration::zero();
        }
        auto c = imap::client::connect(string(address), o);
        if (!c) {
            std::fprintf(stderr, "connect: %s\n", std::string(c.error().message().as_string_view()).c_str());
            std::exit(1);
        }
        return *c;
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: imap server | imap <imap_login|imap_noop|imap_fetch_flags|imap_fetch_body|imap_fetch_envelope|imap_search|imap_append|imap_pipeline> sgcl [n]\n");
        return 2;
    }
    const std::string what = argv[1];
    if (what == "server") {
        imap::server srv;
        srv.backend = populated();
        srv.max_literal_bytes = size_t(64) << 20;
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            return 1;
        }
        std::printf("port %u\n", unsigned(l->local_endpoint().port()));
        std::fflush(stdout);
        (void)srv.serve(*l);
        return 0;
    }
    bench::Deadline deadline(what);   // a case that waits for an event ends with a FAILED line past its deadline (DESIGN 808)
    long n = argc > 3 ? std::atol(argv[3]) : 0;
    if (what == "imap_structure" || what == "imap_bodystructure" || what == "imap_search_keys") {
        return parser_case(what, n);
    }
    std::string address;
    Local local;
    if (const char* env = std::getenv("SGCL_IMAP_SERVER")) {
        address = env;
    } else {
        local.srv.backend = populated();
        local.listener = *net::tcp::listen("127.0.0.1:0");
        local.serving = async::spawn(local.srv.async_serve(local.listener));
        address = "127.0.0.1:" + std::to_string(local.listener.local_endpoint().port());
    }
    if (what == "imap_login") {
        n = n ? n : 2000;
        imap::client::options lo;
        lo.user = "bench";
        lo.password = "bench";
        lo.security = imap::security::none;
        const long warm = async::spawn(login_list_all(string(address), lo, std::min(n, 50L))).wait();
        auto t0 = bench::Clock::now();
        const long listed = async::spawn(login_list_all(string(address), lo, n)).wait();
        report("imap_login", bench::seconds_since(t0), double(n));
        if (local.listener) {
            local.srv.close();
        }
        return warm > 0 && listed >= n ? 0 : 1;
    }
    if (what == "imap_dropped_select") {
        n = n ? n : 100;
        imap::client::options lo;
        lo.user = "bench";
        lo.password = "bench";
        lo.security = imap::security::none;
        bool fine = true;
        const size_t c0 = collector::get_statistics().cycles;
        auto t0 = bench::Clock::now();
        for (long i = 0; i < n; ++i) {
            fine &= dropped_session(address, lo);
        }
        const double wall = bench::seconds_since(t0);
        double peak_mb = 0;
#if !defined(_WIN32)
        rusage r;
        ::getrusage(RUSAGE_SELF, &r);
#if defined(__APPLE__)
        peak_mb = double(r.ru_maxrss) / (1 << 20);
#else
        peak_mb = double(r.ru_maxrss) / 1024;
#endif
#endif
        std::printf("imap imap_dropped_select n=%ld ns/op=%.1f cycles=%zu peak_mb=%.1f wall=%.2fs cpu=%.2fs\n", n, wall * 1e9 / double(n),
                    collector::get_statistics().cycles - c0, peak_mb, wall, bench::cpu_seconds());
        if (local.listener) {
            local.srv.close();
        }
        return fine ? 0 : 1;
    }
    imap::client c = connect(address);
    bool ok = true;
    // every loop in a task, the client's async forms (as the other net cases)
    auto run = [&]() -> async::task<> {
        if (what == "imap_noop") {
            n = n ? n : 50000;
            for (int i = 0; i < 1000; ++i) {
                ok &= bool(co_await c.async_noop());
            }
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_noop());
            }
            report("imap_noop", bench::seconds_since(t0), double(n));
        } else if (what == "imap_fetch_flags" || what == "imap_fetch_envelope") {
            n = n ? n : 100;
            ok &= bool(co_await c.async_select("INBOX"));
            imap::fetch_options o;
            o.envelope = what == "imap_fetch_envelope";
            size_t messages = 0;
            (void)co_await c.async_fetch(imap::sequence_set::all(), o);
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await c.async_fetch(imap::sequence_set::all(), o);
                ok &= r && r->size() == 1000;
                messages += r ? r->size() : 0;
            }
            report(what.c_str(), bench::seconds_since(t0), double(messages));
        } else if (what == "imap_fetch_body") {
            n = n ? n : 50;
            ok &= bool(co_await c.async_select("Big"));
            imap::fetch_options o;
            o.flags = false;
            o.sections = {string()};
            size_t messages = 0, bytes = 0;
            (void)co_await c.async_fetch(imap::sequence_set::all(), o);
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await c.async_fetch(imap::sequence_set::all(), o);
                ok &= r && r->size() == 100;
                if (r) {
                    messages += r->size();
                    for (const auto& m : *r) {
                        bytes += m.text().size();
                    }
                }
            }
            const double wall = bench::seconds_since(t0);
            char extra[64];
            std::snprintf(extra, sizeof(extra), " MB/s=%.1f", double(bytes) / wall / 1e6);
            report("imap_fetch_body", wall, double(messages), extra);
        } else if (what == "imap_search") {
            n = n ? n : 50;
            ok &= bool(co_await c.async_select("INBOX"));
            size_t searched = 0;
            (void)co_await c.async_search(imap::criteria::from("carol"));
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                auto r = co_await c.async_search(imap::criteria::from("carol"));
                ok &= r && r->size() == 250;
                searched += 1000;
            }
            report("imap_search", bench::seconds_since(t0), double(searched));
        } else if (what == "imap_append") {
            n = n ? n : 5000;
            std::string body = "From: a@b\r\nSubject: dropped\r\n\r\n";
            while (body.size() < 2048) {
                body += "padding padding padding padding padding padding padding padding\r\n";
            }
            const string msg(body);
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                ok &= bool(co_await c.async_append("Drop", msg));
            }
            report("imap_append", bench::seconds_since(t0), double(n));
        } else if (what == "imap_rawnoop") {
            // diagnostic: NOOP over a raw connection, the reading by hand
            n = n ? n : 20000;
            auto raw = co_await net::tcp::async_connect(string(address));
            sgcl::vector<byte> buf(1 << 16);   // managed: an async read keeps its buffer (DESIGN 825)
            auto until = [&](const char* tag) -> async::task<bool> {
                std::string acc;
                for (;;) {
                    auto r = co_await raw->async_read(buf.as_slice());
                    if (!r || *r == 0) {
                        co_return false;
                    }
                    acc.append(reinterpret_cast<const char*>(buf.data()), *r);
                    if (acc.find(tag) != std::string::npos) {
                        co_return true;
                    }
                }
            };
            (void)co_await raw->async_write(string("a LOGIN bench bench\r\n"));
            ok &= co_await until("a OK");
            const string cmd("x NOOP\r\n");
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                (void)co_await raw->async_write(cmd);
                ok &= co_await until("x OK");
            }
            report("imap_rawnoop", bench::seconds_since(t0), double(n));
        } else if (what == "imap_pipeline") {
            n = n ? n : 200;
            // the server's rate: a raw connection, 1000 NOOPs written at once
            auto raw = co_await net::tcp::async_connect(string(address));
            if (!raw) {
                ok = false;
                co_return;
            }
            (void)co_await raw->async_write(string("a LOGIN bench bench\r\n"));
            std::string batch;
            for (int i = 0; i < 1000; ++i) {
                batch += "n" + std::to_string(i) + " NOOP\r\n";
            }
            const string batch_text(batch);
            sgcl::vector<byte> buf(1 << 16);   // managed: an async read keeps its buffer (DESIGN 825)
            std::string tail;
            auto drain = [&](const char* last) -> async::task<bool> {
                tail.clear();
                for (;;) {
                    auto r = co_await raw->async_read(buf.as_slice());
                    if (!r || *r == 0) {
                        co_return false;
                    }
                    tail.append(reinterpret_cast<const char*>(buf.data()), *r);
                    if (tail.find(last) != std::string::npos) {
                        co_return true;
                    }
                    if (tail.size() > 4096) {
                        tail.erase(0, tail.size() - 64);
                    }
                }
            };
            ok &= co_await drain("a OK");
            auto t0 = bench::Clock::now();
            for (long i = 0; i < n; ++i) {
                (void)co_await raw->async_write(batch_text);
                ok &= co_await drain("n999 OK");
            }
            report("imap_pipeline", bench::seconds_since(t0), double(n) * 1000);
        } else {
            std::fprintf(stderr, "unknown case %s\n", what.c_str());
            ok = false;
        }
    };
    async::spawn(run()).wait();
    (void)c.logout();
    if (local.listener) {
        local.srv.close();
    }
    return ok ? 0 : 1;
}
