//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The whole path of the HTTP/1.1 server on any bytes: a server on a
// local socket, one handler that reads the body and answers
// "<method> <body size>", and the input sent as what a client wrote,
// pipelined requests and all, then the writing side closed. What must
// hold:
//   - the server answers and closes, moving on all the while: no stretch of
//     StillLimit without a byte or a request, and within a wall-clock net
//     (send_and_read; no hang: a server waiting on bytes that never come is
//     what the closed side rules out), and never crashes;
//   - what it sends is a sequence of well-formed responses and nothing
//     after them;
//   - the requests it served are the ones the parser alone (find_head_end,
//     check_request_head, the framing, the chunked decoder) cuts the same
//     bytes into, in the same order, with the same bodies: a server whose
//     reads cut the stream elsewhere than its parser does is the ground
//     request smuggling grows on.
// The server listens on a unix-domain socket in the program's own temporary
// directory, not on the loopback: a TCP connection per input, its client
// side closed first, held each client port in TIME_WAIT for 30 s, and at
// ~1.8k inputs a second the harness took all 16 384 ephemeral ports of
// macOS within ~9 s, so every connect() on the machine failed (the test
// programs beside it on 2026-10-15: fix-load-net). The server's handling of
// a real connection is the same: its reads, the half-close, its answers.
// fuzz timeout: 195 (three nets of a 1 MiB input, 180 s, and 15 s to spare: send_and_read)
// Built with libFuzzer (tests/fuzz/run.sh tests/net/http/fuzz/http_server_fuzz.cpp)
// or replayed by the library's own driver.
#include <sgcl/net/http/http.h>
#include <src/net/http/detail/parser.h>
#include <sgcl/net/net.h>
#include <sgcl/txt/format.h>
#include <tests/common/temp_dir.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include <unistd.h>

namespace {
    using namespace sgcl;
    using namespace sgcl::net::http::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // What one exchange has done so far, in plain atomics (no tracked word):
    // the client's bytes written and read, the requests the handler took
    // and answered
    struct Progress {
        std::atomic<uint64_t> written{0};
        std::atomic<uint64_t> read{0};
        std::atomic<uint64_t> taken{0};
        std::atomic<uint64_t> answered{0};
    };
    Progress progress;

    async::event& running_never();

    struct Running {
        async::event never;   // never set: SGCL_FUZZ_SERVER_STALL's request waits for it
        net::http::server server;
        string path;
        net::listener listener;
        async::task<expected<void, io::error>> serving;

        Running() {
            // a directory of its own per process: libFuzzer's -fork workers
            // borrow the parent's temporary directory, and a fixed name
            // there would be listened on twice
            path = string((sgcl_test::scratch_dir("sock") / "http_server.sock").string());
            server.route("/", [](net::http::request r, net::http::response_writer w) -> async::task<> {
                static const uint64_t stall_at = std::strtoull(std::getenv("SGCL_FUZZ_SERVER_STALL") ? std::getenv("SGCL_FUZZ_SERVER_STALL") : "0", nullptr, 10);
                if (progress.taken.fetch_add(1, std::memory_order_relaxed) + 1 == stall_at) {
                    co_await running_never();   // the control of the wait on progress: this request is never answered
                }
                auto body = co_await r.async_bytes();
                w.write(body ? txt::format("{} {}", r.method(), body->size()) : string("E"));
                progress.answered.fetch_add(1, std::memory_order_relaxed);
            });
            server.on_error = [](const string&) {};
            listener = *net::unix_domain::listen(path);
            serving = async::spawn(server.async_serve(listener));
        }
    };

    // The input written by a thread of its own while this one reads the
    // answers: a client that wrote everything before reading deadlocked with
    // a server that answers pipelined requests as they come (it stops
    // reading while its answers are not read), once the answers filled the
    // socket's buffers, 8 KB each way for a unix stream socket on macOS (740
    // pipelined GETs hung).
    //
    // The wait is on progress (package 1376): the exchange fails when for
    // StillLimit none of its counters moved (a byte the client wrote or
    // read, a request the handler took or answered), or past the wall-clock
    // net, NetBase and NetPerMiB, whichever comes first; a thread of its own
    // watches the counters and moves both deadlines of the connection on
    // while they move (a change of a deadline applies to the operations in
    // progress, net::connection). Before, one wall-clock deadline of 2 s and
    // 2.5 s a MiB (4.5 s at 1 MiB, 4.4 times the worst exchange at a load
    // of 9 to 11 on 2026-10-16) failed three times in probe 1374's whole
    // replays at loads of 125 to 160 on the 1 MiB seed of pipelined GETs;
    // traced (SGCL_FUZZ_EXCHANGE_TRACE, below), such an exchange was still
    // moving when the deadline ended it: in a whole replay as the batch runs
    // it, at a load of about 109, 37 683 of its 38 836 requests answered in
    // the 4.5 s, the counters moving every 25 ms or so up to the end; at
    // background priority (taskpolicy -c background) 3 982 to 13 044; every
    // worker parked once the client stopped reading (package 1376's
    // report). StillLimit, 10 s: the longest stretch without progress in
    // any exchange of eight whole replays at loads of 49 to 118 was 94 ms,
    // at background priority 1.9 s (the watch's own thread starved with the
    // rest), and a server that stops never moves again, so a stop is still
    // caught within 10 s of its last byte. The net, 30 s and 30 s a MiB,
    // 60 s at 1 MiB: the 1 MiB GETs took 1.2 to 4.5 s in those replays and
    // needed about 13.5 s at background priority, the net 4.4 times that. SGCL_FUZZ_SERVER_STALL=<n> makes the handler's n-th
    // request of an exchange wait for good (the control: such a run must
    // fail at StillLimit). libFuzzer's -timeout (the `// fuzz timeout:` line
    // above) stands behind the net: the memory mode runs an input over its
    // bound again while it stays over, three runs in one call at most
    // (tests/fuzz/memory.cpp), three nets of 60 s and 15 s to spare
    constexpr auto StillLimit = std::chrono::milliseconds(10000);
    constexpr auto NetBase = std::chrono::milliseconds(30000);
    constexpr auto NetPerMiB = std::chrono::milliseconds(30000);

    std::chrono::milliseconds net_for(size_t bytes) {
        return NetBase + std::chrono::milliseconds(NetPerMiB.count() * int64_t(bytes) / (int64_t(1) << 20));
    }

    // SGCL_FUZZ_EXCHANGE_TRACE=<directory>: a line per exchange gives the
    // counters at its end, the longest stretch in which none of them moved
    // and the stretch still open at the end. An exchange that ends in a
    // timeout writes into the directory its timeline (the samples where a
    // counter moved, the last 4096) and, before the client lets go of
    // anything, the stacks of every thread of the process (macOS `sample`,
    // 2 s), so that a timeout says whether the server was still reading and
    // answering or had stopped, and where each side waited
    using steady = std::chrono::steady_clock;

    struct Sample {
        int64_t ms;
        uint64_t written;
        uint64_t read;
        uint64_t taken;
        uint64_t answered;
    };

    constexpr size_t TraceSamples = 4096;
    Sample trace_ring[TraceSamples];   // static storage: the watch allocates nothing the meter counts
    std::atomic<size_t> trace_count{0};   // written by the watch, read by the dump while the watch runs

    struct Stretch {
        int64_t longest = 0;    // the longest stretch without progress, ms
        int64_t ended = 0;      // when it ended, ms from the exchange's start
        int64_t open = 0;       // the stretch still open when the exchange ended
    };

    int64_t ms_since(steady::time_point t) {
        return std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - t).count();
    }

    Sample sample_now(steady::time_point started) {
        return {ms_since(started), progress.written.load(std::memory_order_relaxed), progress.read.load(std::memory_order_relaxed),
                progress.taken.load(std::memory_order_relaxed), progress.answered.load(std::memory_order_relaxed)};
    }

    // The end of an exchange told to its watch, which then returns at once
    // rather than at its next sample (a fuzz run makes thousands of
    // exchanges a second)
    struct Done {
        std::mutex lock;
        std::condition_variable told;
        bool done = false;

        void tell() {
            {
                std::lock_guard<std::mutex> g(lock);
                done = true;
            }
            told.notify_one();
        }

        // false once the exchange has ended, else after 20 ms
        bool wait() {
            std::unique_lock<std::mutex> g(lock);
            return !told.wait_for(g, std::chrono::milliseconds(20), [this] { return done; });
        }
    };

    // Every 20 ms: when a counter moved, the deadlines go to StillLimit
    // from now, no later than the net (set again only once they would move
    // by a second or more, so that a moving exchange wakes the client's
    // waits once a second); the samples where a counter moved go to the
    // trace's ring
    void watch_exchange(const net::connection& c, steady::time_point started, time_point net_end, Done& done, Stretch& stretch) {
        Sample last = sample_now(started);
        trace_ring[0] = last;
        trace_count.store(1, std::memory_order_release);
        int64_t moved_at = 0;
        time_point set = std::min(clock::now() + StillLimit, net_end);
        while (done.wait()) {
            const Sample s = sample_now(started);
            if (s.written != last.written || s.read != last.read || s.taken != last.taken || s.answered != last.answered) {
                if (s.ms - moved_at > stretch.longest) {
                    stretch.longest = s.ms - moved_at;
                    stretch.ended = s.ms;
                }
                moved_at = s.ms;
                last = s;
                const size_t i = trace_count.load(std::memory_order_relaxed);
                trace_ring[i % TraceSamples] = s;
                trace_count.store(i + 1, std::memory_order_release);
                const time_point next = std::min(clock::now() + StillLimit, net_end);
                if (next - set >= std::chrono::seconds(1) || next == net_end) {
                    c.set_read_deadline(next);
                    c.set_write_deadline(next);
                    set = next;
                }
            }
        }
        stretch.open = ms_since(started) - moved_at;
    }

    // the timeline and the stacks of an exchange that timed out
    void dump_exchange(const char* dir, steady::time_point started) {
        static unsigned dumps = 0;
        const unsigned n = ++dumps;
        const Sample now = sample_now(started);
        char path[1024];
        std::snprintf(path, sizeof path, "%s/exchange-%d-%u.txt", dir, int(getpid()), n);
        if (FILE* f = std::fopen(path, "w")) {
            std::fprintf(f, "ms written read taken answered (the samples where a counter moved)\n");
            const size_t count = trace_count.load(std::memory_order_acquire);
            const size_t first = count > TraceSamples ? count - TraceSamples : 0;
            for (size_t i = first; i < count; ++i) {
                const Sample& s = trace_ring[i % TraceSamples];
                std::fprintf(f, "%lld %llu %llu %llu %llu\n", (long long)s.ms, (unsigned long long)s.written, (unsigned long long)s.read,
                             (unsigned long long)s.taken, (unsigned long long)s.answered);
            }
            std::fprintf(f, "at the timeout: %lld %llu %llu %llu %llu\n", (long long)now.ms, (unsigned long long)now.written,
                         (unsigned long long)now.read, (unsigned long long)now.taken, (unsigned long long)now.answered);
            std::fclose(f);
        }
        char command[1200];
        std::snprintf(command, sizeof command, "/usr/bin/sample %d 2 -mayDie -file %s/stacks-%d-%u.txt > /dev/null 2>&1", int(getpid()), dir,
                      int(getpid()), n);
        const int code = std::system(command);
        std::fprintf(stderr, "exchange trace: a timeout; the timeline %s, the stacks %s/stacks-%d-%u.txt (sample: %d)\n", path, dir,
                     int(getpid()), n, code);
    }

    expected<string, io::error> send_and_read(const net::connection& c, const string& request) {
        static const bool report = std::getenv("SGCL_FUZZ_EXCHANGE_TIME") != nullptr;
        static const char* const trace = std::getenv("SGCL_FUZZ_EXCHANGE_TRACE");
        const auto net = net_for(request.size());
        const auto started = steady::now();
        const auto net_end = clock::now() + net;
        progress.written.store(0, std::memory_order_relaxed);
        progress.read.store(0, std::memory_order_relaxed);
        progress.taken.store(0, std::memory_order_relaxed);
        progress.answered.store(0, std::memory_order_relaxed);
        const auto first = std::min(clock::now() + StillLimit, net_end);
        c.set_read_deadline(first);
        c.set_write_deadline(first);
        Done done;
        Stretch stretch;
        // the handles stay on the caller's stack, which outlives both threads
        std::thread watch([&c, started, net_end, &done, &stretch] { watch_exchange(c, started, net_end, done, stretch); });
        std::thread writer([&c, &request] {
            // in pieces of 8 KB, the socket's buffer, so that the count of
            // bytes written follows the server's reads
            constexpr size_t Piece = 8192;
            const std::string_view all = request.as_string_view();
            for (size_t at = 0; at < all.size(); at += Piece) {
                const std::string_view piece = all.substr(at, Piece);
                if (!c.write(piece)) {
                    break;
                }
                progress.written.fetch_add(piece.size(), std::memory_order_relaxed);
            }
            (void)c.close_write();
        });
        std::string got;   // the answers as they come, the harness's own
        expected<string, io::error> all = string();
        for (char buffer[16384];;) {
            auto n = c.read(span<byte>(reinterpret_cast<byte*>(buffer), sizeof buffer));
            if (!n) {
                all = unexpected<io::error>(n.error());
                break;
            }
            if (*n == 0) {
                all = string(got);
                break;
            }
            got.append(buffer, *n);
            progress.read.fetch_add(*n, std::memory_order_relaxed);
        }
        if (trace != nullptr && !all && all.error().is_timeout()) {
            dump_exchange(trace, started);   // the server as the deadline found it, before the client lets go
        }
        done.tell();
        watch.join();
        c.set_write_deadline(clock::now());   // a writer still waiting for room ends now, the reading over
        writer.join();
        (void)c.close();
        if (report) {   // the numbers of the derivation above
            const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(steady::now() - started);
            std::fprintf(stderr, "exchange: %zu bytes in %lld ms, net %lld ms (%.1fx), longest still %lld ms\n", size_t(request.size()),
                         (long long)took.count(), (long long)net.count(), double(net.count()) / double(std::max<int64_t>(took.count(), 1)),
                         (long long)stretch.longest);
        }
        if (trace != nullptr) {
            std::fprintf(stderr,
                         "exchange trace: bytes=%zu took=%lld net=%lld written=%llu read=%llu taken=%llu answered=%llu "
                         "longest_still=%lld ended_at=%lld still_at_end=%lld result=%s\n",
                         size_t(request.size()), (long long)ms_since(started), (long long)net.count(),
                         (unsigned long long)progress.written.load(), (unsigned long long)progress.read.load(),
                         (unsigned long long)progress.taken.load(), (unsigned long long)progress.answered.load(), (long long)stretch.longest,
                         (long long)stretch.ended, (long long)stretch.open,
                         all ? "answer" : (all.error().is_timeout() ? "timeout" : "error"));
        }
        return all;
    }

    // A managed object held by a root for the whole process (the fuzzer
    // never ends it): what holds tracked pointers may not live in plain
    // heap memory (The rules, 1)
    Running& running() {
        static root_ptr<Running> r = make_tracked<Running>();
        return *r;
    }

    async::event& running_never() {
        return running().never;
    }

    // What the parser alone cuts the bytes into: "<method> <size>" for each
    // request a server would serve, up to the first it would refuse or one
    // that ends the connection. A request whose head is accepted is served
    // even when its body then breaks or runs out (the handler runs on the
    // head and reads the body as it comes): its answer is "E", and the
    // connection ends there
    struct Expected {
        std::vector<std::string> served;
        std::vector<bool> head;   // for every answer, a refusal's included: whether its request was a HEAD (no body)
    };

    Expected cut(std::string_view in) {
        Expected e;
        size_t at = 0;
        while (at < in.size()) {
            at += leading_empty_lines(in.data() + at, in.size() - at);
            size_t end = find_head_end(in.data() + at, in.size() - at);
            if (!end) {
                break;
            }
            string head(in.substr(at, end));
            RequestLine line;
            net::http::headers h;
            BodyFraming framing;
            if (check_request_head(head, line, h, framing)) {
                // refused: the answer is the head alone when the request
                // line said HEAD (the server knows the method from there)
                e.head.push_back(line.method_size == 4 && head.as_string_view().substr(line.method_at, 4) == "HEAD");
                break;
            }
            at += end;
            std::string method(head.as_string_view().substr(line.method_at, line.method_size));
            // the server's rule past the parser's: 100-continue is served
            // (a 100 first on HTTP/1.1; ignored on HTTP/1.0, whose client
            // sends its body at once: RFC 9110 §10.1.1), any other
            // expectation refused
            if (auto expect = HeadersAccess::find(h, "expect")) {
                if (!iequal(trim_ows(*expect), "100-continue")) {
                    e.head.push_back(method == "HEAD");   // the 417's answer
                    break;
                }
            }
            size_t size = 0;
            auto broken = [&] {
                e.served.push_back("E");
                e.head.push_back(method == "HEAD");
            };
            if (framing.kind == Framing::length) {
                if (framing.length > in.size() - at) {
                    broken();
                    break;
                }
                size = size_t(framing.length);
                at += size;
            } else if (framing.kind == Framing::chunked) {
                ChunkedDecoder d;
                auto st = d.step(in.substr(at), size_t(1) << 30);
                size_t taken = st.consumed;
                size += st.data_size;
                while (!st.done && !st.error && taken < in.size() && st.consumed) {
                    st = d.step(in.substr(at + taken), size_t(1) << 30);
                    taken += st.consumed;
                    size += st.data_size;
                }
                if (!st.done) {
                    broken();
                    break;
                }
                at += taken;
            }
            e.served.push_back(method + " " + std::to_string(size));
            e.head.push_back(method == "HEAD");
            bool close = line.minor == 1 ? HeadersAccess::has_token(h, "connection", "close")
                                         : !HeadersAccess::has_token(h, "connection", "keep-alive");
            if (close) {
                break;
            }
        }
        return e;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Running& r = running();
    std::string_view in(reinterpret_cast<const char*>(data), size);
    Expected want = cut(in);
    auto c = net::unix_domain::connect(r.path);
    if (!c) {
        return 0;
    }
    auto all = send_and_read(*c, string(in));
    check(all.has_value() || !all.error().is_timeout());   // an answer and a close, never a stop (StillLimit) nor past the net
    if (!all) {
        return 0;
    }
    std::string_view out = all->as_string_view();
    // the responses, one after another, each the answer of the next request;
    // the 200s carry what the handler saw
    size_t at = 0, served = 0;
    while (at < out.size()) {
        size_t end = find_head_end(out.data() + at, out.size() - at);
        check(end != 0);
        string head(out.substr(at, end));
        StatusLine line;
        net::http::headers h;
        check(parse_response_head(head, line, h) == 0);
        at += end;
        if (line.status >= 100 && line.status < 200) {
            continue;
        }
        // every final answer is the answer of the next request, whatever its
        // status: a redirect (307 to a cleaned path) keeps the connection
        size_t index = served++;
        bool head_request = index < want.head.size() && want.head[index];
        BodyFraming framing;
        check(response_framing(h, line.status, head_request, framing));
        check(framing.kind != Framing::chunked);   // the server's answers here are short: a length
        std::string_view body;
        if (framing.kind == Framing::length) {
            check(framing.length <= out.size() - at);
            body = out.substr(at, size_t(framing.length));
            at += size_t(framing.length);
        } else if (framing.kind == Framing::until_close) {
            body = out.substr(at);
            at = out.size();
        }
        if (line.status != 200) {
            continue;   // a redirect, a refusal the parser does not model (a limit, Expect)
        }
        check(index < want.served.size());
        if (!head_request) {
            check(body == want.served[index]);
        }
    }
    return 0;
}
