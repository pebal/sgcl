//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// warm_the_runtime(): the runtime's own descriptors opened before a test
// counts the process's descriptors. The reactor's kqueue (at the first wait
// on a descriptor) and the timers' (at the first timer) are opened by the
// runtime's first use and kept for the process; a test that counts
// descriptors around work which is the first in its process to wait on a
// socket or a timer counts them as its own (DESIGN 1082 D: live_reload's
// test, run alone, counted 5 open against 3 before; lsof: two KQUEUE). The
// third: with kqueue, a plain thread's first wait for a descriptor of io or
// net makes the thread's own kernel queue, kept until the thread ends
// (DESIGN 1443); the helper makes the calling thread's, so a count on that
// thread is not charged with it (TlsListenerCaps, run alone, counted 5 open
// against 4 before). A count on another thread warms that thread. Run
// before the first count, it makes the count the same alone and in the
// program's order (DESIGN 1085 D1):
//
//     sgcl_test::warm_the_runtime();
//     const int before = open_descriptors();
#pragma once

#include <sgcl/async/event.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/timer.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/io/detail/descriptor.h>

#include <chrono>
#include <fcntl.h>
#include <unistd.h>

namespace sgcl_test {
    inline void warm_the_runtime() {
        // a timer: the timers' queue and thread
        sgcl::async::sleep(std::chrono::milliseconds(1)).wait();
        // a wait on a descriptor: the reactor's queue and thread (a pipe's
        // writing end, ready at once)
        int fds[2];
        if (::pipe(fds) == 0) {
            sgcl::async::writable(fds[1]).wait();
            ::close(fds[0]);
            ::close(fds[1]);
        }
        // a plain thread's wait for an io descriptor on this thread: its own
        // kernel queue (kqueue; the slot's word elsewhere, nothing made). A
        // pipe's writing end, ready at once: the registration reports it
        struct Held {
            explicit Held(int fd)
            : d(fd) {
            }

            sgcl::io::detail::Descriptor d;
        };
        if (::pipe(fds) == 0) {
            ::fcntl(fds[1], F_SETFL, ::fcntl(fds[1], F_GETFL) | O_NONBLOCK);
            sgcl::tracked_ptr<Held> h = sgcl::make_tracked<Held>(fds[1]);   // owns the writing end: closed by its close
            {
                sgcl::io::detail::Operation op(h->d);
                if (op) {
                    h->d.prepare(sgcl::io::detail::Descriptor::Write);
                    (void)h->d.wait(sgcl::io::detail::Descriptor::Write);
                }
            }
            (void)h->d.close();
            ::close(fds[0]);
        }
    }
}
