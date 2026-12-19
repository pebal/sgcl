//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/slog/memory.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/vector.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/memory.h>
#include <sgcl/slog/record.h>
#include <src/slog/memory_state.h>

#include <cstddef>
#include <mutex>

namespace sgcl::inline v1::slog {
    memory::memory() noexcept
    : _s(make_tracked<detail::MemoryState>()) {
    }

    auto memory::records() const noexcept -> vector<record> {
        std::lock_guard<std::mutex> g(_s->lock);
        vector<record> out;
        out.reserve(_s->records.size());
        for (const record& r : _s->records) {
            out.push_back(r);
        }
        return out;
    }

    size_t memory::size() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        return _s->records.size();
    }

    void memory::clear() const noexcept {
        std::lock_guard<std::mutex> g(_s->lock);
        _s->records.clear();
    }

    namespace detail {
        namespace {
            void memory_handle(MemoryState& s, const record& r) {
                record copy = r.clone();
                std::lock_guard<std::mutex> g(s.lock);
                s.records.push_back(copy);
            }
        }

        template<>
        const HandlerTable& handler_table<MemoryState>() noexcept {
            static constexpr HandlerTable table{
                [](void* object, const record& r) {
                    memory_handle(*static_cast<MemoryState*>(object), r);
                },
                [](void*, slog::level) -> bool {
                    return true;   // memory::enabled
                }};
            return table;
        }
    }

    void memory::handle(const record& r) const {
        detail::memory_handle(*_s, r);
    }
}
