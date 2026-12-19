//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/family.h>
#include <sgcl/slog/family.h>
#include <sgcl/slog/level.h>
#include <sgcl/slog/record.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>
#include <sgcl/io/detail/bind.h>

#include <type_traits>
#include <utility>

namespace sgcl::inline v1::slog {
    class handler;

    namespace detail {
        struct HandlerTable {
            void (*handle)(void* object, const record& r);
            bool (*enabled)(void* object, slog::level l);
        };

        // The table of an empty handler (default-constructed, or made of a
        // null pointer or an empty handle): a call is a mistake of the
        // program, the logic_error of an empty value
        // (io::detail::used_empty_value, DESIGN 781; an empty table rather
        // than a null one: a held handler's call has no test on its way).
        // Defined in the library (src/slog/handler.cpp), one per process:
        // operator bool tells an empty handler by its address, and an inline
        // constant would be a copy per image when the library is shared (a
        // handler made empty in the library looked held to the program)
        SGCL_API extern const HandlerTable EmptyHandlerTable;

        // The two operations of a handler of type T, called through the
        // object: its handle (a method on the const object, or a callable's
        // adapter of family_traits), its enabled or every level. One per
        // type; a handle's state has its own, defined by the library where
        // the state is complete (declared beside the handle)
        template<class T>
        const HandlerTable& handler_table() noexcept {
            static constexpr HandlerTable table{
                [](void* object, const record& r) {
                    if constexpr (MemberHandle<T>) {
                        static_cast<const T*>(object)->handle(r);
                    } else {
                        family_traits<T>::handle(*static_cast<T*>(object), r);
                    }
                },
                [](void* object, slog::level l) -> bool {
                    if constexpr (HasEnabled<T>) {
                        return static_cast<const T*>(object)->enabled(l);
                    } else {
                        (void)object;
                        (void)l;
                        return true;
                    }
                }};
            return table;
        }

        // The state of a handle of slog that is a handler (memory,
        // os_log_handler, syslog, journald), the word it holds it by
        struct HandlerAccess {
            template<class H>
            SGCL_INLINE_HOT static decltype(auto) state(const H& h) noexcept {
                return h._handler_state();
            }
        };

        // What a handle of slog gives a value (io::detail::ValueHandle,
        // DESIGN 783): its state, with the table the library defines for the
        // state's type; an empty handle binds nothing. Specialized beside
        // each handle: `template<> struct io::detail::ValueHandle<memory> :
        // HandlerHandle<memory> {};`
        template<class H>
        struct HandlerHandle {
            static constexpr bool is = true;
            using state_type = std::remove_cv_t<typename std::remove_cvref_t<decltype(HandlerAccess::state(std::declval<const H&>()))>::element_type>;

            SGCL_INLINE_HOT static io::detail::Bound bind(const H& h) noexcept {
                const auto& state = HandlerAccess::state(h);
                return io::detail::Bound{state, io::detail::object_of(state.get())};
            }
        };
    }

    // Any handler as a value (MIXINS.md §8): the tracked_ptr of what keeps
    // the object, the object, the table of its type's two operations; three
    // words, nothing virtual. A copy is the same handler; a field, a
    // capture, a coroutine parameter or another thread may hold it. Made
    // from: a handle of slog (memory, os_log_handler, syslog, journald: its
    // state bound, never the handle object, so the handle may go first and
    // every handler of one handle, or of its copies, is the same object); a
    // tracked_ptr or a root_ptr (the object held; a null one makes an empty
    // handler); a unique_ptr from make_tracked given as a temporary (taken
    // over); a temporary of a class of the program's, or a callable
    // void(const record&) (copied into a managed object of its own); a type
    // the program cannot change through sgcl::family_traits. A class of the
    // program's declares slog::family::handler in its families line. An
    // lvalue of any other object does not bind (a deleted constructor): a
    // handler of the program's is made with make_tracked and passed as a
    // tracked_ptr, or given as a temporary (DESIGN 734 point 5). handle()
    // is called on the thread that logs, from every thread that logs: a
    // handler of the program's takes records from many at once. An empty
    // handler (default-constructed, or made of a null pointer or an empty
    // handle): operator bool is false and == compares; handle() and
    // enabled() throw std::logic_error at the call (DESIGN 781).
    class handler {
    public:
        // the value is a handler itself: a handler of handlers takes it
        using families = sgcl::families<family::handler>;

        handler() noexcept = default;
        handler(const handler&) noexcept = default;
        handler(handler&&) noexcept = default;
        handler& operator=(const handler&) noexcept = default;
        handler& operator=(handler&&) noexcept = default;

        // A handle of slog: its state bound, never the handle object
        template<class H>
        requires io::detail::Handle<H> && io::detail::Lists<H> && req::declares<H, family::handler>
        SGCL_INLINE_HOT handler(const H& h) noexcept
        : handler(io::detail::bind_handle(h), &detail::handler_table<io::detail::TableType<H>>()) {
        }

        // A tracked_ptr, a root_ptr: the object held; a null pointer makes
        // an empty handler
        template<class T>
        requires io::detail::Lists<T> && req::declares<T, family::handler>
        SGCL_INLINE_HOT handler(const tracked_ptr<T>& p) noexcept
        : handler(io::detail::bind(p), &detail::handler_table<T>()) {
        }

        template<class T>
        requires io::detail::Lists<T> && req::declares<T, family::handler>
        SGCL_INLINE_HOT handler(const root_ptr<T>& p) noexcept
        : handler(io::detail::bind(p), &detail::handler_table<T>()) {
        }

        // A unique_ptr from make_tracked, given as a temporary: taken over
        template<class T>
        requires io::detail::Lists<T> && req::declares<T, family::handler>
        SGCL_INLINE_HOT handler(sgcl::unique_ptr<T>&& u) noexcept
        : handler(io::detail::bind(std::move(u)), &detail::handler_table<T>()) {
        }

        // A temporary, or a callable: copied into a managed object of its own
        template<class R>
        requires io::detail::Temporary<R> && io::detail::Lists<R> && req::declares<R, family::handler>
        SGCL_INLINE_HOT handler(R&& r) noexcept(io::detail::nothrow_bind<R>())
        : handler(io::detail::bind_temporary(std::forward<R>(r)), &detail::handler_table<io::detail::Plain<R>>()) {
        }

        // An lvalue of a plain object does not bind: make it with
        // make_tracked and pass the tracked_ptr, or give it as a temporary
        template<class R>
        requires io::detail::PlainLvalue<R&> && io::detail::Lists<R> && req::declares<R, family::handler>
        handler(R&) = delete;

        // A dead slot or frame roots nothing (RULES 3.5)
        SGCL_INLINE_HOT ~handler() {
            *const_cast<void* volatile*>(&_object) = nullptr;
        }

        SGCL_INLINE_HOT void handle(const record& r) const {
            _table->handle(_object, r);
        }

        SGCL_INLINE_HOT bool enabled(slog::level l) const {
            return _table->enabled(_object, l);
        }

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return _table != &detail::EmptyHandlerTable;
        }

        // The same handler: the same object (the state of a library handle,
        // whichever copy of it made the handler; a temporary of the program
        // is copied into an object of its own; two empty ones equal)
        SGCL_INLINE_HOT friend bool operator==(const handler& a, const handler& b) noexcept {
            return a._object == b._object;
        }

    private:
        // an empty handle, or a null pointer, makes an empty handler
        SGCL_INLINE_HOT handler(io::detail::Bound b, const detail::HandlerTable* table) noexcept
        : _owner(std::move(b.owner)), _object(b.object), _table(b.object ? table : &detail::EmptyHandlerTable) {
        }

        tracked_ptr<const void> _owner;
        void* _object = nullptr;
        const detail::HandlerTable* _table = &detail::EmptyHandlerTable;
    };
}

namespace sgcl::inline v1::io::detail {
    // The value is copied, never bound (bind.h)
    template<>
    inline constexpr bool IsValue<slog::handler> = true;
}
