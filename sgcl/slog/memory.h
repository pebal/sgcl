//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/slog/family.h>
#include <sgcl/slog/handler.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>

#include <cstddef>


namespace sgcl::inline v1::slog {
    namespace detail {
        struct MemoryState;   // src/slog/memory_state.h (the library's alone)

        // A handler made of a memory binds its state (handler.h): the
        // table made by the library where the state is complete
        template<>
        SGCL_API const HandlerTable& handler_table<MemoryState>() noexcept;
    }

    // A handler that keeps the records, for tests: slog::logger(mem), then
    // mem.records(). Each record kept is a clone() (it owns its texts and
    // its attributes). A handle of one word, made empty by its
    // constructor; the copies share the records; any thread may log
    // through it.
    class memory {
    public:
        using families = sgcl::families<family::handler>;

        SGCL_API memory() noexcept;

        // The records so far, in the order they came
        SGCL_API vector<record> records() const noexcept;

        SGCL_API size_t size() const noexcept;

        SGCL_API void clear() const noexcept;

        SGCL_API void handle(const record& r) const;

        SGCL_INLINE_HOT bool enabled(slog::level) const noexcept {
            return true;
        }

    private:
        friend struct detail::HandlerAccess;

        SGCL_INLINE_HOT const tracked_ptr<detail::MemoryState>& _handler_state() const noexcept {
            return _s;
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT memory(sgcl::detail::FromWord, const tracked_ptr<detail::MemoryState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::MemoryState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::MemoryState>& _handle_word() const noexcept {
            return _s;
        }

        tracked_ptr<detail::MemoryState> _s;
    };
}

namespace sgcl::inline v1::io::detail {
    // A handler made of a memory binds its state (bind.h, slog/handler.h)
    template<>
    struct ValueHandle<slog::memory> : slog::detail::HandlerHandle<slog::memory> {};
}
