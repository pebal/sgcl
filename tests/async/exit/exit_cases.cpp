//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The end of a program with the async runtime busy, run as a child by
// exit_teardown.cpp (AsyncExit_Tests), one case per argument. Each returns
// from main at once, with something parked in the runtime or about to be:
// - tcp_accept_loop: a task accepting in a loop that tries again on every
//   error but a closed listener (a server's loop);
// - tcp_accept_once: a task accepting once;
// - tls_listen: a TLS listener, whose own task accepts in a loop;
// - tls_listen_wait: the same, main returning 200 ms later, the accept parked;
// - http_serve, https_serve: a server's serve task;
// - timer_after_teardown: a timer armed from the destructor of a static
//   destroyed after the runtime (made before main), on a thread and in a task;
// - blocking_after_teardown: a blocking job from the same place;
// - delay_queue_after_teardown: a delay queue in static storage (a box made
//   before main) whose element inserted from that destructor arms the
//   queue's timer, then a try_receive;
// - delay_queue_earlier_after_teardown: the same queue with a timer armed
//   during main, moved earlier by an insert from that destructor;
// - delay_receive_later, delay_receive_empty, delay_receive_due_and_later:
//   a thread's blocking receive of that queue from the same destructor,
//   with an element due in an hour only, on an empty queue, and with one
//   element due now beside one due in an hour (the due one out, a second
//   receive gives nothing): no timer fires any more and nothing closes the
//   queue, so the receive answers as a closed queue's, the queue left open
//   (DESIGN 1092; before it, the receive parked for ever);
// - delay_select_queues, delay_select_queue_channel: a thread's select from
//   that destructor over two queues with nothing due (one holding an element
//   due in an hour, one empty), and over a channel nobody sends on and a
//   queue: the first queue's case is served as a closed queue's (nullopt),
//   the queues left open (DESIGN 1092; before it, the select parked for
//   ever);
// - watch_awake <dir>: an io::watch of the directory whose task is woken
//   after the end has begun: during main a thread changes the directory
//   until the watch's channel is full and its task waits to send more, then
//   a task waits for the end to begin and takes the events, which wakes the
//   watch's task. The reactor ends every wait begun from then on at once
//   with nothing, and the task took that for a wake by its pipe and waited
//   again, for ever, holding the exit's join of the workers (DESIGN 1626);
// - follow_awake <dir>: a task reading a follower of a file in the
//   directory, at its end, woken by an append made after the end has
//   begun (on macOS by the file's note, FSEvents held): its next look found
//   its wait (the note, armed again) set at once, for ever (DESIGN 1626);
// - follow_read_after_teardown <dir>: a thread's two reads of a follower
//   from the destructor of a static destroyed after the runtime, the bytes
//   appended during main read first: the second, at the end of the file,
//   waited again at once for ever (the note set in the call, the poll's
//   timer ended at once); now it gives 0, the end, as at the stop (DESIGN
//   1626).
// The program must end by itself with 0, nothing on stderr but its own
// lines (the runtime's singletons are statics destroyed at exit; a wait
// woken by their destructors, or one begun after them, locked a destroyed
// mutex: "mutex lock failed", DESIGN 478).
#include <sgcl/async.h>
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/detail/scheduler_core.h>
#include <sgcl/core/box.h>
#include <sgcl/io/follow.h>
#include <sgcl/io/watch.h>
#include <sgcl/net/http.h>
#include <sgcl/net/tls.h>
#include <src/io/watch_snapshot.h>   // watch_fsevents_held (follow_awake)
#include <tests/source_root.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <thread>

using namespace sgcl;
namespace tls = sgcl::net::tls;
namespace http = sgcl::net::http;

namespace {
    std::string slurp(const char* name) {
        std::ifstream in(std::string(source_root_text()) + "/tests/net/tls_testdata/" + name);
        std::stringstream s;
        s << in.rdbuf();
        return s.str();
    }

    tls::config server_config() {
        tls::config c;
        c.identities = {tls::identity(string(slurp("ecdsa.pem")), string(slurp("ecdsa.key")).as_span())};
        return c;
    }

    async::task<void> accept_loop(net::listener l) {
        for (;;) {
            auto c = co_await l.async_accept();
            if (!c && l.is_closed()) {
                co_return;
            }
        }
    }

    async::task<void> accept_once(net::listener l) {
        auto c = co_await l.async_accept();
        (void)c;
    }

    async::task<void> serve(http::server s) {
        (void)co_await s.async_serve("127.0.0.1:0");
    }

    async::task<void> serve_tls(http::server s, tls::config c) {
        (void)co_await s.async_serve_tls("127.0.0.1:0", c);
    }

    async::task<void> nap() {
        co_await async::sleep(std::chrono::milliseconds(1));
    }

    async::task<void> nap_long() {
        co_await async::sleep(std::chrono::milliseconds(50));
    }

    // Made before main, so destroyed after every static main made: the
    // runtime's singletons are gone when its destructor runs
    struct AfterTeardown {
        int which = 0;   // 1: a timer, 2: a blocking job

        ~AfterTeardown() {
            if (which == 1) {
                async::sleep(std::chrono::milliseconds(5)).wait();   // a thread's sleep: a timer
                auto e = async::after(std::chrono::milliseconds(5));
                (void)e;
                async::go(nap_long());   // a task: never runs, the scheduler is gone
                std::fputs("timer after teardown: done\n", stderr);
            } else if (which == 2) {
                int r = async::spawn_blocking([] { return 7; }).wait();
                async::go_blocking([] {});
                std::fprintf(stderr, "blocking after teardown: %d\n", r);
            }
        }
    };

    AfterTeardown after_teardown;

    // The same place for a delay queue: the queue made before main (a box,
    // the form static storage takes), its timer armed from the destructor
    // after the timers' singleton is gone (DESIGN 1090, re-review 2): an
    // insert that adds the queue's timer, or (moved) one earlier than the
    // timer armed during main, which moves it; then an element due now and
    // a try_receive. Nothing locks the destroyed timers' shards
    struct QueueAfterTeardown {
        box<async::delay_queue<int>> q;
        box<async::delay_queue<int>> q2;   // the select's second queue
        box<async::channel<int>> ch;       // the select's channel, nobody sending
        int which = 0;   // 1: the timer added, 2: the timer moved earlier, 3-5: a blocking receive, 6-7: a select (DESIGN 1092)

        ~QueueAfterTeardown() {
            if (which == 0) {
                return;
            }
            if (which == 6 || which == 7) {
                select_after_teardown();
                return;
            }
            if (which >= 3) {
                receive_after_teardown();
                return;
            }
            (void)q->insert(1, std::chrono::hours(1));   // later than nothing (1) or earlier than main's (2): the queue arms
            (void)q->insert(7, std::chrono::seconds(0));   // due now
            auto v = q->try_receive();
            std::fprintf(stderr, "delay queue after teardown: %d\n", v ? *v : -1);
        }

        // 3: an element due in an hour only; 4: empty; 5: one due now and
        // one due in an hour. Each receive's answer printed (-1: nullopt),
        // then whether the queue is closed (0: open, as it must stay) and
        // how many elements it holds
        void receive_after_teardown() {
            if (which == 3 || which == 5) {
                (void)q->insert(1, std::chrono::hours(1));
            }
            if (which == 5) {
                (void)q->insert(7, std::chrono::seconds(0));
            }
            auto first = q->receive().wait();
            std::fprintf(stderr, "delay receive after teardown: %d\n", first ? *first : -1);
            if (which == 5) {
                auto second = q->receive().wait();
                std::fprintf(stderr, "delay receive after teardown: %d\n", second ? *second : -1);
            }
            std::fprintf(stderr, "delay queue closed %d, size %zu\n", int(q->closed()), q->size());
        }

        // 6: q (an element due in an hour) and q2 (empty); 7: the channel
        // first, then q (an element due in an hour). The case served and
        // what its body got printed (-1: nullopt), then both queues' state
        void select_after_teardown() {
            (void)q->insert(1, std::chrono::hours(1));
            int got = -2;
            size_t i = 0;
            if (which == 6) {
                i = async::select(q->on_receive([&](optional<int> v) { got = v ? *v : -1; }),
                                  q2->on_receive([&](optional<int> v) { got = v ? 100 + *v : -1; }))
                        .wait();
            } else {
                i = async::select(ch->on_receive([&](optional<int> v) { got = v ? 100 + *v : -3; }),
                                  q->on_receive([&](optional<int> v) { got = v ? *v : -1; }))
                        .wait();
            }
            std::fprintf(stderr, "delay select after teardown: case %zu got %d\n", i, got);
            std::fprintf(stderr, "delay queues closed %d %d, size %zu %zu\n", int(q->closed()), int(q2->closed()), q->size(), q2->size());
        }
    };

    QueueAfterTeardown queue_after_teardown;

    // The files the watch and follow cases change: plain writes, no handle
    // of the library (the changing thread is std's and holds no tracked word)
    void append_bytes(const std::string& path, const char* bytes) {
        std::ofstream out(path, std::ios::app | std::ios::binary);
        out << bytes;
    }

    std::atomic<bool> task_started{false};

    // Busy on its worker until the end has begun: the worker is held while
    // the exit joins the workers, and what this task wakes then is run
    // after it, on the same worker if no other is left
    void hold_until_the_end() {
        task_started.store(true);
        while (!async::detail::runtime_exiting()) {
            std::this_thread::yield();
        }
    }

    // watch_awake: the events taken once the end has begun, which gives the
    // watch's task, waiting to send, its room and wakes it
    async::task<void> take_at_exit(async::channel<io::watch_event> events) {
        hold_until_the_end();
        while (events.try_receive()) {
        }
        co_return;
    }

    // follow_awake: the reader, to the end of its stream
    std::atomic<size_t> follow_got{0};

    async::task<void> read_to_end(io::follower f) {
        vector<byte> buffer(64);
        for (;;) {
            auto n = co_await f.async_read(buffer.as_slice());
            if (!n || *n == 0) {
                co_return;
            }
            follow_got.fetch_add(*n);
        }
    }

    // follow_awake: an append once the end has begun, then this worker held
    // 300 ms more, so the note's wake (milliseconds) comes while a worker is
    // left to run the reader
    async::task<void> append_at_exit(std::string path) {
        hold_until_the_end();
        append_bytes(path, "x");
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
        while (std::chrono::steady_clock::now() < until) {
            std::this_thread::yield();
        }
        co_return;
    }

    // follow_read_after_teardown: made before main, destroyed after the
    // runtime; the follower set in main
    struct FollowAfterTeardown {
        box<optional<io::follower>> f;

        ~FollowAfterTeardown() {
            if (!*f) {
                return;
            }
            byte buffer[16];
            auto first = (**f).read(buffer);
            auto second = (**f).read(buffer);
            std::fprintf(stderr, "follow read after teardown: %d %d\n", first ? int(*first) : -1, second ? int(*second) : -1);
        }
    };

    FollowAfterTeardown follow_after_teardown;

    // watch_awake: the directory changed from a thread until the watch's
    // channel holds its 64 events and the task waits to send more; then the
    // changes stop and the task that takes the events at the end starts
    int watch_awake(const std::string& dir) {
        auto events = io::watch(string(dir), {.coalesce = 10 * millisecond});
        if (!events) {
            return 3;
        }
        std::atomic<bool> changing{true};
        std::thread changer([&] {
            for (int i = 0; changing.load(); ++i) {
                append_bytes(dir + "/f" + std::to_string(i % 16), "x");
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        });
        const auto cap = std::chrono::steady_clock::now() + std::chrono::seconds(20);   // the daemon's delay under load
        while (events->size() < events->capacity() && std::chrono::steady_clock::now() < cap) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(300));   // changes more: the task holds a batch it cannot send
        changing.store(false);
        changer.join();
        if (events->size() < events->capacity()) {
            std::fputs("watch_awake: the channel never filled\n", stderr);
            return 4;   // the case would prove nothing
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));   // the daemon's last records
        async::go(take_at_exit(*events));
        while (!task_started.load()) {
            std::this_thread::yield();
        }
        return 0;
    }

    // follow_awake: the reader at the end of the file, its note armed, when
    // main returns; the append at the end wakes it. On macOS FSEvents' batches
    // are held for the whole case (the test hook), so the follower's own
    // watch is never woken and its channel stays open: what wakes the reader
    // is its file's note alone, and what it does next is its own loop's.
    // Without the hold the case did not hang in 10 runs of 10 on the watch's
    // fix alone: by the code, the watch, woken by the daemon at the end,
    // closes its channel, and the reader's next wait parks on its stop alone
    int follow_awake(const std::string& dir) {
#if defined(__APPLE__)
        io::detail::watch_fsevents_held.store(true);
#endif
        const std::string path = dir + "/app.log";
        append_bytes(path, "");
        auto f = io::follow(string(path), {.from_start = true, .poll = duration::zero()});
        if (!f) {
            return 3;
        }
        async::go(read_to_end(*f));
        append_bytes(path, "abc");
        const auto cap = std::chrono::steady_clock::now() + std::chrono::seconds(20);
        while (follow_got.load() < 3 && std::chrono::steady_clock::now() < cap) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (follow_got.load() < 3) {
            std::fputs("follow_awake: the bytes never came\n", stderr);
            return 4;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));   // the reader back at the end, its note armed
        async::go(append_at_exit(path));
        while (!task_started.load()) {
            std::this_thread::yield();
        }
        return 0;
    }

    // follow_read_after_teardown: three bytes appended past the end the
    // follower starts at, read by the destructor
    int follow_read_after_teardown(const std::string& dir) {
        const std::string path = dir + "/app.log";
        append_bytes(path, "start");
        auto f = io::follow(string(path));
        if (!f) {
            return 3;
        }
        append_bytes(path, "abc");
        *follow_after_teardown.f = *f;
        return 0;
    }
}

int main(int argc, char** argv) {
    if (argc < 2) {
        return 2;
    }
    const std::string m = argv[1];
    if (m == "tcp_accept_loop" || m == "tcp_accept_once") {
        auto l = net::tcp::listen("127.0.0.1:0");
        if (!l) {
            return 3;
        }
        async::go(m == "tcp_accept_loop" ? accept_loop(*l) : accept_once(*l));
        return 0;
    }
    if (m == "tls_listen" || m == "tls_listen_wait") {
        auto l = tls::listen("127.0.0.1:0", server_config());
        if (!l) {
            return 3;
        }
        if (m == "tls_listen_wait") {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        return 0;
    }
    if (m == "http_serve" || m == "https_serve") {
        http::server s;
        s.route("/", [](const http::request&, http::response_writer w) {
            (void)w;
        });
        if (m == "http_serve") {
            async::go(serve(s));
        } else {
            async::go(serve_tls(s, server_config()));
        }
        return 0;
    }
    if (m == "timer_after_teardown") {
        async::run(nap());   // the timers and the scheduler made now, so destroyed before the static
        after_teardown.which = 1;
        return 0;
    }
    if (m == "delay_queue_after_teardown" || m == "delay_queue_earlier_after_teardown") {
        async::run(nap());   // the timers and the scheduler made now, so destroyed before the static
        if (m == "delay_queue_earlier_after_teardown") {
            (void)queue_after_teardown.q->insert(2, std::chrono::hours(2));   // the queue's timer armed now, in the timers' heap at exit
            queue_after_teardown.which = 2;
        } else {
            queue_after_teardown.which = 1;
        }
        return 0;
    }
    if (m == "delay_receive_later" || m == "delay_receive_empty" || m == "delay_receive_due_and_later") {
        async::run(nap());   // the timers and the scheduler made now, so destroyed before the static
        queue_after_teardown.which = m == "delay_receive_later" ? 3 : m == "delay_receive_empty" ? 4 : 5;
        return 0;
    }
    if (m == "delay_select_queues" || m == "delay_select_queue_channel") {
        async::run(nap());   // the timers and the scheduler made now, so destroyed before the static
        queue_after_teardown.which = m == "delay_select_queues" ? 6 : 7;
        return 0;
    }
    if (m == "blocking_after_teardown") {
        if (async::spawn_blocking([] { return 1; }).wait() != 1) {   // the pool made now
            return 3;
        }
        async::go(nap());   // and the scheduler
        after_teardown.which = 2;
        return 0;
    }
    if (argc >= 3) {
        const std::string dir = argv[2];
        if (m == "watch_awake") {
            return watch_awake(dir);
        }
        if (m == "follow_awake") {
            return follow_awake(dir);
        }
        if (m == "follow_read_after_teardown") {
            return follow_read_after_teardown(dir);
        }
    }
    return 2;
}
