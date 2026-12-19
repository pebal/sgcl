//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The family of slog (DESIGN 783, MIXINS.md §2–§3): a handler is whatever
// declares slog::family::handler in one line, `using families =
// sgcl::families<slog::family::handler>;`, and meets its contract —
// handle(const record&) on a const object, enabled(level) where it has one
// — checked where the handler is passed (req::declares<T,
// slog::family::handler>). Membership is nominal: a type with the methods
// and no line is refused. A callable void(const record&) joins through the
// one specialization of sgcl::family_traits below; a type the program
// cannot change through its own specialization (MIXINS.md §4, "Foreign
// types"). The family is dynamic: its value is slog::handler (handler.h).
#pragma once

#include <sgcl/slog/level.h>
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/family.h>
#include <sgcl/io/family.h>        // io::detail::StreamCallable, the callables of io's families

#include <concepts>
#include <type_traits>

namespace sgcl::inline v1::slog {
    class record;   // record.h, complete where the contract is checked

    namespace detail {
        // handle as a method of the class, called on a const object
        template<class T>
        concept MemberHandle = requires(const T& h, const record& r) { h.handle(r); };

        // handle as an adapter of a family_traits specialization (a
        // callable, a vendor's type under another name)
        template<class T>
        concept TraitHandle = requires(T& h, const record& r) { family_traits<T>::handle(h, r); };

        // enabled(level), optional: asked before a record is made
        template<class T>
        concept HasEnabled = requires(const T& h, slog::level l) { { h.enabled(l) } -> std::convertible_to<bool>; };

        // The contract (a concept: a compound requirement left unsatisfied
        // in a constexpr variable crashes Apple clang's AST dump, DESIGN 763
        // point 1)
        template<class T>
        concept HandlerContract = MemberHandle<T> || TraitHandle<T>;

        // A callable of a handler's shape: a complete class (sizeof: an
        // incomplete type asked by a std trait is no callable) without a
        // handle member and outside io's callables, invocable with a const
        // record& and answering nothing (what it does with the record is
        // its own)
        template<class F>
        concept HandlerCallable = std::is_class_v<F> && requires { sizeof(F); } && !requires { &F::handle; } && !MemberHandle<F>
                               && !io::detail::StreamCallable<F> && requires(F& f, const record& r) { { f(r) } -> std::same_as<void>; };
    }

    namespace family {
        // What takes records (Go's slog.Handler): handle(const record&),
        // called on a const object from every thread that logs, the record
        // valid for the call; enabled(level) optional, asked before a record
        // is made (none: every level). A callable void(const record&) is a
        // member through family_traits below
        struct handler {
            template<class T>
            static constexpr bool contract = detail::HandlerContract<T>;
        };
    }
}

namespace sgcl::inline v1 {
    // A callable void(const slog::record&) is a handler through this one
    // specialization (MIXINS.md §4, "Foreign types"): slog::handler's table
    // calls the adapter; enabled is every level. A program's own type with
    // handle() declares the family in its class instead
    template<slog::detail::HandlerCallable F>
    struct family_traits<F> {
        using families = sgcl::families<slog::family::handler>;

        SGCL_INLINE_HOT static void handle(F& f, const slog::record& r) noexcept(noexcept(f(r))) {
            f(r);
        }
    };
}
