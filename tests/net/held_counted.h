//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a server's coroutine frames hold of a peer's input, counted (DESIGN
// 1423; RULES 3.6 e: a local across a suspension is the frame's memory, and
// the frame a holder the collector destroys). k connections are opened and
// sent their bytes (`open(input)` returns the client's end, its bytes sent),
// and held open while the server's frames wait for the rest; the counted
// plain bytes (collector::statistics::plain_bytes, tests/common/
// plain_bytes.h) are waited for to rise by the control's rise and k times
// `want` (60 s a net, not a measure), then read; the clients are closed and the server's end of each
// waited for (`live()` reaching zero). Once with the control's bytes (the
// frame's local left small) and once with the input's; the figure is the
// input's rise less the control's, a connection. Plain memory of the
// ordinary allocator a frame holds is not in the count: over the code
// before the counted form the wait ends at its net and the figure is about
// zero. The control's rise is in the goal because the figure takes it
// off: a goal of k times `want` alone could end up to the control's rise
// early (imap's scram challenge and token user, whose bounds equal their
// `want`: controls of up to 17 006 and 12 622 B a session in package
// 1438's runs)
#pragma once

#include <tests/common/plain_bytes.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/vector.h>
#include <sgcl/net/connection.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <thread>

namespace sgcl_test {
    template<class Open, class Live>
    double held_counted(const char* name, size_t k, size_t want, Open open, Live live) {
        // `over`: the control's rise, which the figure takes off the input's
        auto hold = [&](bool input, size_t over) -> size_t {
            sgcl::collector::force_collect(true);
            const size_t p0 = counted_plain_bytes();
            sgcl::vector<sgcl::net::connection> conns;
            conns.reserve(k);
            for (size_t i = 0; i < k; ++i) {
                conns.push_back(open(input));
            }
            const size_t goal = p0 + (input ? over + k * want : 0);
            const auto net = std::chrono::steady_clock::now() + std::chrono::seconds(60);
            while (counted_plain_bytes() < goal && std::chrono::steady_clock::now() < net) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            const size_t p1 = counted_plain_bytes();
            for (auto& c : conns) {
                (void)c.close();
            }
            const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(60);   // a net
            while (live() != 0 && std::chrono::steady_clock::now() < end) {
                std::this_thread::sleep_for(std::chrono::microseconds(200));
            }
            return p1 > p0 ? p1 - p0 : 0;
        };
        const size_t control = hold(false, 0);
        const size_t input = hold(true, control);
        const double per = input > control ? double(input - control) / double(k) : 0.0;
        std::printf("held-counted %s: k=%zu control=%zu input=%zu counted_per_connection=%.0f want=%zu\n", name, k, control, input, per, want);
        return per;
    }
}
