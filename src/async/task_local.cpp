//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/task_local.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/task_local.h>

namespace sgcl::inline v1::async {
    namespace detail {
        const TaskLocals* find_task_local(const void* key) noexcept {
            auto frame = current_frame;
            for (auto n = frame ? frame_header(frame).locals.get() : nullptr; n; n = n->next.get()) {
                if (n->key == key) {
                    return n;
                }
            }
            return nullptr;
        }
    }
}
