//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The properties of kqueue a plain thread's wait in a queue of its own leans
// on (src/async/thread_wait.h; DESIGN 1443, 1452), each checked by plain
// system calls on this system, no library code: what the manual page
// kqueue(2) states, and what the SDK's sys/event.h alone states of the user
// event (EVFILT_USER, NOTE_TRIGGER). A failure here means the system no
// longer behaves as the design assumes, and DESIGN 1443 and 1452 say what
// rests on each.
// Every wait has a net of 30 s (RULES 7 "Under load"): a property that
// holds answers at once
#if defined(__APPLE__)

#include <tests/types.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <fcntl.h>
#include <iterator>
#include <sys/event.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {
    const struct timespec Zero = {0, 0};
    const struct timespec Net = {30, 0};
    constexpr uintptr_t UserIdent = 3;   // the library's thread queues' ident

    // A queue with its user event, as a thread's queue is made
    struct Queue {
        int q = -1;

        Queue() {
            q = ::kqueue();
            struct kevent ev;
            EV_SET(&ev, UserIdent, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
            (void)::kevent(q, &ev, 1, nullptr, 0, nullptr);
        }

        Queue(const Queue&) = delete;
        Queue& operator=(const Queue&) = delete;

        ~Queue() {
            ::close(q);
        }

        void trigger() const {
            struct kevent ev;
            EV_SET(&ev, UserIdent, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
            (void)::kevent(q, &ev, 1, nullptr, 0, nullptr);
        }

        int add(int fd, unsigned short flags) const {
            struct kevent ev;
            EV_SET(&ev, fd, EVFILT_READ, flags, 0, 0, nullptr);
            return ::kevent(q, &ev, 1, nullptr, 0, nullptr);
        }

        // The events pending now, without waiting
        int pending(struct kevent* out, int capacity) const {
            return ::kevent(q, nullptr, 0, out, capacity, &Zero);
        }
    };

    struct Pair {
        int p[2] = {-1, -1};

        Pair() {
            [[maybe_unused]] int r = ::socketpair(AF_UNIX, SOCK_STREAM, 0, p);
            for (int fd : p) {
                ::fcntl(fd, F_SETFL, ::fcntl(fd, F_GETFL) | O_NONBLOCK);
            }
        }

        Pair(const Pair&) = delete;
        Pair& operator=(const Pair&) = delete;

        ~Pair() {
            for (int fd : p) {
                if (fd >= 0) {
                    ::close(fd);
                }
            }
        }
    };

    const char Byte = 'x';
}

// The manual page's EV_ERROR: a change the kernel
// refuses, with room in the event list, is placed there with EV_ERROR and
// its errno, and the call returns with it at once, without waiting. A
// thread's registration refused ends its wait with that error
TEST(IoKqueueProps_Tests, ARefusedChangeIsReturnedAtOnceAsAnError) {
    Queue q;
    struct kevent ch, out[2];
    EV_SET(&ch, 987654, EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, nullptr);   // no such descriptor
    const auto t0 = std::chrono::steady_clock::now();
    const int n = ::kevent(q.q, &ch, 1, out, 2, &Net);
    const auto waited = std::chrono::steady_clock::now() - t0;
    ASSERT_EQ(n, 1);
    EXPECT_TRUE(out[0].flags & EV_ERROR);
    EXPECT_EQ(out[0].data, EBADF);
    EXPECT_LT(waited, std::chrono::seconds(15));   // returned, not timed out: half the net
}

// The filter is run at the registration: a condition that holds already is
// reported by the call that registers, by edges as the thread's queue
// registers, and the retrieval resets it (the byte still there is not
// reported again). The edge between a thread's try and its wait is reported
// so (a fresh registration), and a registration handed into a queue reports
// a byte already there
TEST(IoKqueueProps_Tests, TheFilterRunsAtTheRegistration) {
    Queue q;
    Pair s;
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    struct kevent ch, out[2];
    EV_SET(&ch, s.p[1], EVFILT_READ, EV_ADD | EV_CLEAR, 0, 0, nullptr);
    const int n = ::kevent(q.q, &ch, 1, out, 2, &Net);
    ASSERT_EQ(n, 1);
    EXPECT_EQ(out[0].filter, EVFILT_READ);
    EXPECT_EQ(int(out[0].ident), s.p[1]);
    EXPECT_EQ(out[0].data, 1);
    EXPECT_EQ(q.pending(out, 2), 0);   // reset by the retrieval, the byte still there
}

// The filter is run again at the retrieval: an event whose data another
// reader took is not returned, and its registration stays. A thread whose
// kept registration was set by a byte another reader took sleeps on until
// the next one
TEST(IoKqueueProps_Tests, AnEventWhoseDataAnotherReaderTookIsNotReturned) {
    Queue q;
    Pair s;
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);   // the event placed on the queue
    char c;
    ASSERT_EQ(::read(s.p[1], &c, 1), 1);       // its data taken before the retrieval
    struct kevent out[2];
    EXPECT_EQ(q.pending(out, 2), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);   // the registration still there: the next data reported
    EXPECT_EQ(::kevent(q.q, nullptr, 0, out, 2, &Net), 1);
    EXPECT_EQ(out[0].filter, EVFILT_READ);
}

// One arrival sets the edge in every queue that has the number registered,
// by edges: two queues, one write, each reports it while the byte lies
// unread. Both registered threads of a list are woken so for a byte neither
// has read, and either one that reads first takes it (DESIGN 1452)
TEST(IoKqueueProps_Tests, OneWriteSetsTheEdgeInTwoQueues) {
    Queue a;
    Queue b;
    Pair s;
    ASSERT_EQ(a.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(b.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    struct kevent out[2];
    ASSERT_EQ(a.pending(out, 2), 1);
    EXPECT_EQ(int(out[0].ident), s.p[1]);
    ASSERT_EQ(b.pending(out, 2), 1);   // the byte unread: reported in the second queue too
    EXPECT_EQ(int(out[0].ident), s.p[1]);
    EXPECT_EQ(a.pending(out, 2), 0);   // each queue's edge reset by its own retrieval
    EXPECT_EQ(b.pending(out, 2), 0);
}

// Each of two queues returns the edge only while the byte is unread at its
// retrieval: one queue retrieves it, the byte is read, and the other returns
// nothing, its registration kept for the next arrival, which both report
// again. The second registered thread of a list is so returned to only when
// it finds the byte still there; one that comes after the reader read it
// sleeps on (DESIGN 1452)
TEST(IoKqueueProps_Tests, EachQueueReturnsTheEdgeOnlyWhileTheByteIsUnread) {
    Queue a;
    Queue b;
    Pair s;
    ASSERT_EQ(a.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(b.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    struct kevent out[2];
    ASSERT_EQ(a.pending(out, 2), 1);
    char c;
    ASSERT_EQ(::read(s.p[1], &c, 1), 1);   // the reader woken by the first queue reads it
    EXPECT_EQ(b.pending(out, 2), 0);       // the second queue's edge, set by the same write, not returned
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    EXPECT_EQ(b.pending(out, 2), 1);       // its registration still there: the next arrival reported
    EXPECT_EQ(a.pending(out, 2), 1);
}

// A registration by edges (EV_CLEAR) is reset by a retrieval and set again
// by the next arrival only: a descriptor that stays readable is not
// reported again without a new arrival. A thread's kept registration so
// costs no wake for a byte it has seen
TEST(IoKqueueProps_Tests, ARegistrationByEdgesIsReportedOnceAnArrival) {
    Queue q;
    Pair s;
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    struct kevent out[2];
    ASSERT_EQ(q.pending(out, 2), 1);
    EXPECT_EQ(q.pending(out, 2), 0);   // the byte unread: not reported again
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    EXPECT_EQ(q.pending(out, 2), 1);   // a new arrival: reported
}

// A registration by edges added again, with an arrival between the two adds
// and nothing retrieved, still reports that arrival, once (DESIGN 1443 N5:
// the manual page says only that a re-add makes no duplicate, P7). A
// thread's blocking call interrupted by a signal is made again with its
// change (EV_ADD | EV_CLEAR of a registration the first call may have made):
// what came between the two calls must not be lost by the second add
TEST(IoKqueueProps_Tests, ARegistrationAddedAgainKeepsAnArrivalBetweenTheAdds) {
    Queue q;
    Pair s;
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);           // the arrival, not retrieved
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);   // the call made again with its change
    struct kevent out[2];
    ASSERT_EQ(q.pending(out, 2), 1);                   // the arrival reported: once, no duplicate
    EXPECT_EQ(int(out[0].ident), s.p[1]);
    EXPECT_EQ(q.pending(out, 2), 0);
}

// The user event (EVFILT_USER, NOTE_TRIGGER: the SDK's sys/event.h, not the
// manual page; DESIGN 1443 N1-N4): triggered twice before a retrieval it is
// retrieved once, and not again (EV_CLEAR); pending as soon as the
// trigger's call has returned; and a trigger from another thread ends a
// blocked wait. The interrupt's trigger, sent under the slot's lock, is so
// in the queue when the waiter looks at its record, and a wait's settling
// read finds it
TEST(IoKqueueProps_Tests, AUserEventIsRetrievedOnceAndWakesABlockedWait) {
    Queue q;
    struct kevent out[4];
    q.trigger();
    q.trigger();
    ASSERT_EQ(q.pending(out, 4), 1);
    EXPECT_EQ(out[0].filter, EVFILT_USER);
    EXPECT_EQ(q.pending(out, 4), 0);
    q.trigger();
    EXPECT_EQ(q.pending(out, 4), 1);   // pending at once after the trigger's call returned
    std::atomic<bool> waiting = {false};
    std::thread t([&] {
        while (!waiting.load()) {
            std::this_thread::yield();
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));   // most likely blocked by now; the property holds either way
        q.trigger();
    });
    waiting = true;
    EXPECT_EQ(::kevent(q.q, nullptr, 0, out, 4, &Net), 1);
    EXPECT_EQ(out[0].filter, EVFILT_USER);
    t.join();
}

// A registration made by another thread in a queue a thread is blocked in
// is reported to that thread when its condition comes: the handover, a
// registration by edges the last registered thread to leave makes in the
// next thread's queue
TEST(IoKqueueProps_Tests, ARegistrationAnotherThreadMakesIsReportedToTheBlockedThread) {
    Queue q;
    Pair s;
    std::atomic<int> got = {-1};
    std::atomic<bool> started = {false};
    std::thread waiter([&] {
        struct kevent o[2];
        started = true;
        const int n = ::kevent(q.q, nullptr, 0, o, 2, &Net);
        got = n == 1 && o[0].filter == EVFILT_READ && int(o[0].ident) == s.p[1] ? 1 : 0;
    });
    while (!started.load()) {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));   // most likely blocked by now; the property holds either way
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);   // no data yet: the waiter stays blocked
    EXPECT_EQ(got.load(), -1);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    waiter.join();
    EXPECT_EQ(got.load(), 1);
}

// A close of a descriptor removes its registrations from every queue
// ("Calling close() on a file descriptor will remove any kevents that
// reference the descriptor", kqueue(2)): the number given again is not
// reported. A thread's kept registration ends so with the number's life
TEST(IoKqueueProps_Tests, ACloseRemovesTheRegistration) {
    // another thread of the program (the reactor's, the collector's) may take
    // the number between its close and the F_DUPFD: then the round is made
    // again with a fresh registration, the property unchanged
    int rounds = 0;
    for (; rounds < 64; ++rounds) {
        Queue q;
        int number;
        {
            Pair s;
            ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);
            number = s.p[1];
        }
        Pair again;   // the lowest free numbers: most often the closed pair's own
        int moved = -1;   // a copy made at the number, when the pair did not take it
        int peer = -1;    // the end whose write makes the number readable
        if (again.p[0] == number || again.p[1] == number) {
            peer = again.p[0] == number ? again.p[1] : again.p[0];
        } else {
            moved = ::fcntl(again.p[1], F_DUPFD_CLOEXEC, number);   // the lowest free number at or above it
            ASSERT_GE(moved, 0);
            if (moved != number) {   // taken by another thread meanwhile
                ::close(moved);
                continue;
            }
            peer = again.p[0];
        }
        ASSERT_EQ(::write(peer, &Byte, 1), 1);   // the number readable in its next life
        struct kevent out[2];
        EXPECT_EQ(q.pending(out, 2), 0);
        if (moved >= 0) {
            ::close(moved);
        }
        break;
    }
    EXPECT_LT(rounds, 64) << "every round's number was taken by another thread";
}

// EV_DELETE takes out an event placed on the queue and not yet retrieved
// (nothing is returned after it), and answers ENOENT for one that is not
// there. A thread's kept registration taken out of its own queue (as it
// joins behind the two registered threads, or waits for another number or
// direction) takes an arrival not yet retrieved with it, so that no later
// wait is returned the number's event
TEST(IoKqueueProps_Tests, ADeleteTakesOutAnEventNotRetrievedAndAnswersEnoentForNone) {
    Queue q;
    Pair s;
    ASSERT_EQ(q.add(s.p[1], EV_ADD | EV_CLEAR), 0);
    ASSERT_EQ(::write(s.p[0], &Byte, 1), 1);
    struct kevent ch, out[2];
    EV_SET(&ch, s.p[1], EVFILT_READ, EV_DELETE, 0, 0, nullptr);
    EXPECT_EQ(::kevent(q.q, &ch, 1, nullptr, 0, nullptr), 0);
    EXPECT_EQ(q.pending(out, 2), 0);
    EXPECT_EQ(::kevent(q.q, &ch, 1, nullptr, 0, nullptr), -1);
    EXPECT_EQ(errno, ENOENT);
}

// What a thread's queue costs (printed, not asserted: a figure of the
// system): its making with its user event and its close, and the
// descriptors it takes (asserted: one, the queue's own). The sets of open
// numbers are compared, not their counts: a library thread ending meanwhile
// closes a queue of its own (src/async/thread_wait.h), which a count reads
// as a descriptor the new queue did not take. The queue's number is open
// after, and no other number appeared: it may be one open before, closed by
// such a thread and given to the queue; a number another thread opens in
// the window still shows
TEST(IoKqueueProps_Tests, AThreadsQueueCostsOneDescriptor) {
    const int rounds = 2000;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < rounds; ++i) {
        Queue q;
    }
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / rounds;
    auto open_descriptors = [] {
        struct rlimit l;
        ::getrlimit(RLIMIT_NOFILE, &l);
        const int top = int(rlim_t(1 << 16) < l.rlim_cur ? rlim_t(1 << 16) : l.rlim_cur);
        std::vector<int> open;
        for (int fd = 0; fd < top; ++fd) {
            if (::fcntl(fd, F_GETFD) != -1) {
                open.push_back(fd);
            }
        }
        return open;   // ascending
    };
    const std::vector<int> before = open_descriptors();
    std::vector<int> others;   // the numbers that appeared, the queue's aside
    bool open = false;
    {
        Queue q;
        const std::vector<int> after = open_descriptors();
        open = std::binary_search(after.begin(), after.end(), q.q);
        std::vector<int> appeared;
        std::set_difference(after.begin(), after.end(), before.begin(), before.end(), std::back_inserter(appeared));
        std::remove_copy(appeared.begin(), appeared.end(), std::back_inserter(others), q.q);
    }
    EXPECT_TRUE(open);
    EXPECT_TRUE(others.empty()) << others.size() << " other numbers appeared, the first " << others.front();
    std::printf("[ queue  ] a thread's queue made with its user event and closed: %.2f us; descriptors it takes: %zu\n", us,
                (open ? 1 : 0) + others.size());
}

#endif
