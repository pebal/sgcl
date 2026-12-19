//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/run.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/channel.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/run.h>
#include <sgcl/async/signal.h>
#include <sgcl/async/stop_token.h>

namespace sgcl::inline v1::async {
    namespace detail {
        task<> run_watch(channel<int> sig, stop_source src) {
            if (co_await sig.receive()) {
                signals_instance().forget(ChannelAccess::state(sig).get());
                src.request_stop();
            }
        }
    }
}
