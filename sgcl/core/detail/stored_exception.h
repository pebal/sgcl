//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library's own: how a caught exception is kept in managed memory (a
// task's frame, a promise's state), apart from expected.h so that the
// coroutine headers take it without the whole of expected (fix-x X1)
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/detail/api.h>   // SGCL_API

#include <cstddef>
#include <exception>
#include <utility>

namespace sgcl::inline v1 {
    namespace detail {
        // An exception kept in managed memory (a task's frame, a promise's
        // state) by the library: the exception_ptr inside a managed object
        // of its own, or, for a bad_expected_access<E>, its error as a
        // traced object and a new exception made of it when it is thrown
        // again. A bad_expected_access keeps its error by a box_ptr, a
        // root while the exception object is unmanaged memory, and a root
        // kept alive inside a managed object that its target reaches is a cycle the
        // collector cannot break: a failed promise whose error reached back
        // to the promise was never collected (fix-x X1). Traced, the cycle
        // is an ordinary one, collected with the states that keep it (a
        // promise, a once, a singleflight, a task group, parallel, a
        // timeout's slot, an archive's entry reader). A channel's waiter is
        // none of them: it keeps the exception_ptr itself, from the move
        // that threw to its own rethrow (async/channel.h: error). A task or a generator is
        // held by its own frame_ptr: an error that reaches back to it
        // still holds its frame, as any other reference from its frame to
        // it does (docs: frame_ptr).
        struct StoredError {
            virtual ~StoredError() = default;
            virtual std::exception_ptr get() const noexcept = 0;
        };

        // Any other exception: kept as it is
        struct StoredPlain final : StoredError {
            explicit StoredPlain(std::exception_ptr e) noexcept
            : ptr(std::move(e)) {
            }

            std::exception_ptr get() const noexcept override {
                return ptr;
            }

            std::exception_ptr ptr;
        };

        // One tracked word, as an exception_ptr is one word: assigned from
        // an exception_ptr, tested as a bool, converted to an exception_ptr
        // where one is thrown or handed on (a stored error makes a new
        // bad_expected_access<E> sharing the error, never a copy of it)
        class StoredException {
        public:
            StoredException() noexcept = default;

            StoredException(std::nullptr_t) noexcept {
            }

            StoredException(std::exception_ptr e) noexcept {
                _set(std::move(e));
            }

            StoredException& operator=(std::exception_ptr e) noexcept {
                return _set(std::move(e));
            }

            SGCL_INLINE_HOT StoredException& operator=(std::nullptr_t) noexcept {
                _p = nullptr;
                return *this;
            }

            SGCL_INLINE_HOT explicit operator bool() const noexcept {
                return bool(_p);
            }

            SGCL_INLINE_HOT operator std::exception_ptr() const noexcept {
                return _p ? _p->get() : std::exception_ptr();
            }

        private:
            // e kept in place of what was: a bad_expected_access's error
            // traced, anything else as it is (one rethrow to tell which,
            // on the failure path), nothing for a null e; *this
            SGCL_API StoredException& _set(std::exception_ptr e) noexcept;

            tracked_ptr<StoredError> _p;
        };
    }
}
