//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/select.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/select.h>
#if SGCL_SIMULATION
#include <src/sim/hooks.h>
#endif
#include <sgcl/async/channel.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/root_ptr.h>

#include <cstdint>

namespace sgcl::inline v1::async {
    namespace detail {
        ChannelState<void>& closed_signal() noexcept {
            static ChannelState<void>* const closed = [] {
                auto root = new root_ptr<ChannelState<void>>(make_linked_state<void>());   // never freed: a static destructor may still use the library after main (heap.h: Heap::instance)
                (*root)->close();
                return root->get();
            }();   // rules-lint: ok a channel just made: its close wakes nobody, so it starts no worker and nothing is rethrown (E4, W4 through the lambda)
            return *closed;
        }

        uint32_t select_random() noexcept {
#if SGCL_SIMULATION
            if (sim::detail::running()) [[unlikely]] {
                return sim::detail::draw_select();   // the run's draw: the same first case every run
            }
#endif
            static thread_local uint32_t x = 2463534242u ^ (uint32_t)(uintptr_t)&x;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            return x;
        }
    }
}
