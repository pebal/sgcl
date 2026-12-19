//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The SCRAM exchanges ended through scram_end, seen through its test hook
// (RULES 3.17, the review of DESIGN 770, F2): each one counted when its
// prepared password is zeroed, and apart those still at the client-first
// (final() never ran: the exchange cut short). Plain counters: the hook runs
// on the client's thread, the test reads them once the client's call has
// returned
#include <src/net/sasl_state.h>

#include <atomic>

namespace scram_end_probe {
    inline std::atomic<int> zeroed{0};
    inline std::atomic<int> cut_and_zeroed{0};

    inline void seen(const sgcl::net::sasl::detail::ScramClientState* s) {
        if (s->password.empty()) {
            zeroed.fetch_add(1);
            if (s->stage == 0) {
                cut_and_zeroed.fetch_add(1);
            }
        }
    }

    // The hook set for as long as the object lives (on the test's stack)
    struct Watch {
        int before = cut_and_zeroed.load();
        int before_zeroed = zeroed.load();

        Watch() {
            sgcl::net::sasl::detail::scram_end_test_hook.store(&seen);
        }

        ~Watch() {
            sgcl::net::sasl::detail::scram_end_test_hook.store(nullptr);
        }

        int cut() const {
            return cut_and_zeroed.load() - before;
        }

        int ended() const {
            return zeroed.load() - before_zeroed;
        }
    };
}
