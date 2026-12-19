//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API
#include <sgcl/core/detail/os.h>    // SGCL_INLINE_HOT

#include <concepts>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::compress::detail {
    // The bytes a stream's engine holds, brought to the collector's count of
    // plain memory (src/core/detail/counted_memory.h: counted_note; DESIGN
    // 1399, 1400): positive when taken, negative when given back, the same
    // bytes both ways
    SGCL_API void counted_engine_note(ptrdiff_t bytes) noexcept;

    // Plain memory a holder the collector destroys keeps on the ordinary
    // allocator and counts by its figure (RULES 3.6 e): the holder sets the
    // bytes its members hold after a call that may have changed them
    // (records a std type must take, a sink an engine writes into), and the
    // difference reaches the count; the destructor and set(0) give the
    // figure back. Moved, the figure goes with it; the moved-from one holds 0
    // counted: the figure set() is given, noted by counted_engine_note when it changed, given back by set(0) and the destructor
    class CountedBytes {
    public:
        CountedBytes() noexcept = default;

        CountedBytes(const CountedBytes&) = delete;
        CountedBytes& operator=(const CountedBytes&) = delete;

        CountedBytes(CountedBytes&& other) noexcept
        : _noted(std::exchange(other._noted, 0)) {
        }

        // the figure taken over, the one held given back (a move into itself
        // keeps its figure); out of line: rare, and longer than a forwarder
        SGCL_API CountedBytes& operator=(CountedBytes&& other) noexcept;

        ~CountedBytes() {
            set(0);
        }

        // The bytes held now brought to the count, where they changed: a
        // compare when nothing changed, one call of the library when
        // something did
        SGCL_INLINE_HOT void set(size_t now) noexcept {
            if (now != _noted) [[unlikely]] {
                counted_engine_note(ptrdiff_t(now) - ptrdiff_t(std::exchange(_noted, now)));
            }
        }

        // The bytes noted last
        SGCL_INLINE_HOT size_t noted() const noexcept {
            return _noted;
        }

    private:
        size_t _noted = 0;
    };

    // An engine that tells the plain memory it holds besides its object:
    // its tables, windows and buffers, by their sizes
    template<class T>
    concept CountedEngineType = requires(const T& e) {
        { e.held_bytes() } noexcept -> std::same_as<size_t>;
    };

    // A coder's engine held by a record the collector may destroy (a
    // stream's state, an archive's entry reader; RULES 3.6 e, DESIGN 1397):
    // the engine lies in a public header and is a local of the one-shot
    // forms too, whose memory a call frees before it returns and which is
    // never counted (RULES 3.6 d), so its own blocks stay on the ordinary
    // allocator and the holder counts them. A holder let go of before its
    // stream's end keeps the engine to its sweep, counted, so that holders
    // let go of bring their cycle as managed memory does; the end of the
    // work (a close, the first error, the end of the data) gives it back
    // at once by reset(). The holder calls note() after a call that may
    // have grown or shrunk the engine (a write, a read, a reset): a compare
    // when nothing changed, one call of the library when something did.
    // Moved, the count goes with the engine; the moved-from holder is empty
    template<CountedEngineType T>
    // counted: sizeof(T) and T::held_bytes() noted through CountedBytes when note() finds them changed, given back by reset()
    class CountedEngine {
    public:
        CountedEngine() noexcept = default;

        CountedEngine(const CountedEngine&) = delete;
        CountedEngine& operator=(const CountedEngine&) = delete;

        CountedEngine(CountedEngine&& other) noexcept
        : _engine(std::move(other._engine))
        , _noted(std::move(other._noted)) {
        }

        CountedEngine& operator=(CountedEngine&& other) noexcept {
            if (this != &other) {
                reset();
                _engine = std::move(other._engine);
                _noted = std::move(other._noted);
            }
            return *this;
        }

        ~CountedEngine() {
            reset();
        }

        // A new engine made from the arguments in place of the one held,
        // counted
        template<class... A>
        T& make(A&&... a) noexcept(std::is_nothrow_constructible_v<T, A...>) {
            reset();
            _engine = std::make_unique<T>(std::forward<A>(a)...);
            note();
            return *_engine;
        }

        // An engine made elsewhere taken over, counted
        void adopt(std::unique_ptr<T> e) noexcept {
            reset();
            _engine = std::move(e);
            note();
        }

        // The engine destroyed and its bytes given back; empty afterwards
        void reset() noexcept {
            _engine.reset();
            _noted.set(0);
        }

        // The engine's bytes now brought to the count, where they changed
        SGCL_INLINE_HOT void note() noexcept {
            _noted.set(_engine ? sizeof(T) + _engine->held_bytes() : 0);
        }

        // The bytes noted last
        SGCL_INLINE_HOT size_t noted() const noexcept {
            return _noted.noted();
        }

        SGCL_INLINE_HOT T* get() const noexcept {
            return _engine.get();
        }

        SGCL_INLINE_HOT T& operator*() const noexcept {
            return *_engine;
        }

        SGCL_INLINE_HOT T* operator->() const noexcept {
            return _engine.get();
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_engine);
        }

    private:
        std::unique_ptr<T> _engine;
        CountedBytes _noted;
    };
}
