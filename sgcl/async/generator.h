//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/aliases.h>
#include <sgcl/core/coroutine.h>
#include <sgcl/core/detail/frame_word.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/stored_exception.h>   // traced store of a caught exception (fix-x X1)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/tracked_ptr.h>

#include <coroutine>
#include <exception>
#include <utility>

namespace sgcl::inline v1::async {
    namespace detail { using namespace sgcl::detail; }
    // A generator that may wait: a coroutine that co_yields values and
    // co_awaits between them (a channel, a sleep, a task), consumed from a
    // task with `while (auto v = co_await g.next())`. The consumer and the
    // generator hand control to each other directly: next() resumes the
    // generator on the consumer's worker, a co_yield resumes the consumer
    // where the generator is, and while the generator waits for something
    // the consumer waits with it, no thread held by either. Both frames
    // are on the managed heap: the generator's held by the generator
    // object, the consumer's by the generator's promise while it waits.
    template<class T>
    class generator {
    public:
        struct promise_type : managed_frame {
            optional<T> value;
            sgcl::detail::StoredException error;   // traced (core/detail/stored_exception.h)
            std::coroutine_handle<> consumer;               // the coroutine waiting in next()
            tracked_ptr<detail::FrameWord> consumer_frame;   // its frame, held for the length of the wait

            SGCL_INLINE_HOT generator get_return_object() noexcept {
                return generator(std::coroutine_handle<promise_type>::from_promise(*this));
            }

            SGCL_INLINE_HOT std::suspend_always initial_suspend() noexcept {
                return {};
            }

            // At a yield and at the end: back to the consumer, directly
            struct to_consumer {
                SGCL_INLINE_HOT bool await_ready() noexcept {
                    return false;
                }

                SGCL_INLINE_HOT std::coroutine_handle<> await_suspend(std::coroutine_handle<promise_type> h) noexcept {
                    auto& p = h.promise();
                    auto c = p.consumer;
                    p.consumer = {};
                    // The consumer's frame stays held here through its run:
                    // when the generator was resumed by the scheduler (after a
                    // wait of its own) the worker's stack holds the generator's
                    // buffer alone, and the consumer, handed the thread by the
                    // transfer, would run with its frame held by nothing (a
                    // handle is a pointer into the buffer, which keeps nothing:
                    // README, rule 4); the next next() replaces the word. The
                    // consumer runs as the current frame: its own locals
                    if (c) {
                        detail::current_frame = p.consumer_frame.get();
                    }
                    return c ? c : std::noop_coroutine();
                }

                SGCL_INLINE_HOT void await_resume() noexcept {
                }
            };

            SGCL_INLINE_HOT to_consumer yield_value(T v) noexcept(std::is_nothrow_move_constructible_v<T>) {
                value.emplace(std::move(v));
                return {};
            }

            SGCL_INLINE_HOT to_consumer final_suspend() noexcept {
                return {};
            }

            SGCL_INLINE_HOT void return_void() noexcept {
            }

            SGCL_INLINE_HOT void unhandled_exception() noexcept {
                error = std::current_exception();
            }
        };

        generator() noexcept = default;
        generator(generator&&) noexcept = default;
        generator& operator=(generator&&) noexcept = default;

        // `co_await g.next()`: the next value, or nothing at the end;
        // rethrows what the generator threw
        class next_op {
        public:
            SGCL_INLINE_HOT bool await_ready() const noexcept {
                return !_g._frame || _g._frame.done();
            }

            // The generator's frame takes the consumer's header (its
            // executor, its task-locals) at every next(): a wait of the
            // generator's own is enqueued and resumed by that frame, so
            // it goes where the consumer runs and the functions under it
            // (and the consumer, resumed by the yield on that thread) see
            // the consumer's locals; copied every time, since the consumer
            // may have moved or set a local since the last next(). The
            // generator is suspended and held by the consumer alone here,
            // so its header is the consumer's to write
            template<class P>
            std::coroutine_handle<> await_suspend(std::coroutine_handle<P> h) noexcept {
                auto& p = _g._frame.promise();
                p.value.reset();
                p.consumer = h;
                p.consumer_frame = detail::frame_of(h);
                auto& theirs = detail::frame_header(p.consumer_frame.get());
                auto& mine = detail::frame_header(p.self.get());
                mine.executor = theirs.executor;
                mine.locals = theirs.locals;
                return _g._frame.handle();   // the generator runs, here, until its next yield or wait
            }

            SGCL_INLINE_HOT optional<T> await_resume() {
                if (!_g._frame) {
                    return nullopt;
                }
                auto& p = _g._frame.promise();
                if (p.error) {
                    std::rethrow_exception(std::exchange(p.error, nullptr));
                }
                if (_g._frame.done()) {
                    return nullopt;
                }
                return std::move(p.value);
            }

        private:
            friend class generator;

            SGCL_INLINE_HOT explicit next_op(generator& g) noexcept
            : _g(g) {
            }

            generator& _g;
        };

        SGCL_INLINE_HOT next_op next() noexcept {
            return next_op(*this);
        }

        SGCL_INLINE_HOT bool done() const noexcept {
            return !_frame || _frame.done();
        }

    private:
        SGCL_INLINE_HOT explicit generator(std::coroutine_handle<promise_type> h) noexcept
        : _frame(h) {
        }

        frame_ptr<promise_type> _frame;
    };
}
