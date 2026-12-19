//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What an interface value of io (reader.h, writer.h, stream.h, virtual_fs.h)
// is made from, and how (MIXINS.md §8, DESIGN 763): a handle of the library
// (its state bound, never the handle object), a tracked_ptr or a root_ptr
// (the object held), a unique_ptr from make_tracked given as a temporary
// (taken over), a temporary or a callable (copied into a managed object of
// its own), a stream the library keeps for the life of the process (no
// owner needed). An lvalue of any other object is refused: a program's
// stream is made with make_tracked and passed as a tracked_ptr (DESIGN 734
// point 5). The forms are concepts here, one constructor of a value each.
// The values of other modules (slog::handler, net::imap::backend) are made
// the same way: their handles join through ValueHandle (DESIGN 783).
#pragma once

#include <sgcl/core/detail/api.h>  // SGCL_API
#include <sgcl/core/detail/os.h>   // SGCL_INLINE_HOT
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/root_ptr.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/unique_ptr.h>

#include <cerrno>
#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>
#include <fcntl.h>

namespace sgcl::inline v1::io::detail {
    // The handles of io (file, buffer, buffered_reader, buffered_writer,
    // pty, net::connection, …): one tracked word to a state that the copies
    // share. A value made of a handle binds the state, not the handle, so
    // that the handle may be a temporary or a local that goes before the
    // value does
    template<class T>
    inline constexpr bool IsStreamHandle = false;

    // The streams the library keeps in static storage for the life of the
    // process (io::stdin, io::stdout, io::stderr, io::discard; RULES 3.4): a
    // value made of one needs no owner and takes none. The library's alone:
    // a program's type is made with make_tracked
    template<class T>
    inline constexpr bool ProcessLifetime = false;

    // The values themselves (io::reader, …): copied, never bound
    template<class T>
    inline constexpr bool IsValue = false;

    // An operation on an empty handle (default-constructed) that its page
    // does not define: the std::logic_error naming the type with its
    // module ("io::file", "net::connection": "sgcl::net::connection: an
    // operation on an empty handle (default-constructed)"), thrown at the
    // call (DESIGN 780, 782). Out of line: an operation pays one test of
    // the word it loads anyway, and the throw's code stays out of its body
    [[noreturn]] SGCL_API void used_empty(const char* type);

    // The word of a handle, or used_empty(type) when it holds nothing: the
    // one test of an operation that loads the word anyway (DESIGN 782)
    template<class W>
    SGCL_INLINE_HOT const W& held(const W& word, const char* type) {
        if (!word) [[unlikely]] {
            used_empty(type);
        }
        return word;
    }

    // An operation on an empty interface value (default-constructed, or
    // made of a null pointer, an empty unique_ptr or an empty handle) other
    // than operator bool and ==: the std::logic_error naming the value
    // ("io::reader", "slog::handler"), thrown at the call, an async form's
    // before a task is made (DESIGN 781). One for every value: the test is
    // of the table word the indirect call loads anyway
    [[noreturn]] SGCL_API void used_empty_value(const char* type);

    // An empty interface value given to a constructor that keeps it (a
    // buffered reader over an empty reader): the std::invalid_argument
    // with the message, thrown at the call before anything is made
    // (DESIGN 781). Out of line, as used_empty_value
    [[noreturn]] SGCL_API void refused_empty_value(const char* message);

    // An empty value given where it is kept, the place named with its
    // module: "sgcl::<type>: an empty <what>" ("sgcl::slog::syslog: an
    // empty writer"), and the same for a stream of a family of formats,
    // "sgcl::<module>::<format>::<kind>: an empty <kind>" ("sgcl::compress::
    // gzip::writer: an empty writer"), whose base knows the format's name
    // alone (DESIGN 782). Out of line, as refused_empty_value
    [[noreturn]] SGCL_API void refused_empty(const char* type, const char* what);

    [[noreturn]] SGCL_API void refused_empty_stream(const char* module, const char* format, const char* kind);

    // The value v a constructor keeps, or refused_empty_value(message)
    // when it is empty
    template<class V>
    const V& nonempty(const V& v, const char* message) {
        if (!v) [[unlikely]] {
            refused_empty_value(message);
        }
        return v;
    }

    // The value v kept, or refused_empty(type, what) when it is empty
    template<class V>
    const V& kept(const V& v, const char* type, const char* what) {
        if (!v) [[unlikely]] {
            refused_empty(type, what);
        }
        return v;
    }

    // The values a stream keeps, each one checked (io::multi_reader's): the
    // container itself, or refused_empty(type, what) at the first empty one
    template<class C>
    C every_kept(C&& values, const char* type, const char* what) {
        for (const auto& v : values) {
            (void)kept(v, type, what);
        }
        return std::forward<C>(values);
    }

    // The value v a stream of a format keeps, or refused_empty_stream
    template<class V>
    const V& kept_by_stream(const V& v, const char* module, const char* format, const char* kind) {
        if (!v) [[unlikely]] {
            refused_empty_stream(module, format, kind);
        }
        return v;
    }

    // What a provider's form (mixin::reader, mixin::writer) does on an
    // empty handle H: with `name` (the type with its module, "io::file"),
    // it throws used_empty(name) at the call, as the handle's own
    // operations do — a stream handle of io's (IsStreamHandle) or a handle
    // the provider binds as a plain class (net::smtp::message); with
    // `stream()`, it binds that stream instead (a port of nothing fails as
    // a closed one); with neither (a class that is never empty), it binds
    // the class as it is (DESIGN 780, 782)
    template<class H>
    struct EmptyHandle {
        static constexpr const char* name = nullptr;
    };

    // Whether a provider's form cannot throw for H: only an empty handle
    // with a name throws
    template<class H>
    inline constexpr bool NothrowEmpty = EmptyHandle<H>::name == nullptr;

    // Whether an empty H is bound to a stream of its own (EmptyHandle<H>::stream())
    template<class H>
    concept EmptyStream = requires { EmptyHandle<H>::stream(); };

    // A provider's test of an empty handle with a name: the logic_error at
    // the call, before any value or task is made
    template<class H>
    SGCL_INLINE_HOT void check_empty(const H& h) noexcept(NothrowEmpty<H>) {
        if constexpr (EmptyHandle<H>::name != nullptr) {
            if (!h) [[unlikely]] {
                used_empty(EmptyHandle<H>::name);
            }
        }
    }

    // The handle h, or the logic_error of an empty one with a name: a
    // function that takes a handle and passes it on (a client's
    // async_connect over a connection) tests it at the call (DESIGN 782)
    template<class H>
    SGCL_INLINE_HOT const H& checked(const H& h) noexcept(NothrowEmpty<H>) {
        check_empty(h);
        return h;
    }

    // The library's look into a value (src/io: the words of a reader, a
    // writer, a stream, a random source, a file system)
    struct ValueAccess;

    struct HandleAccess {
        // The state of a handle, the word it holds its object by
        template<class H>
        SGCL_INLINE_HOT static decltype(auto) state(const H& h) noexcept {
            return h._stream_state();
        }
    };

    template<class T>
    inline constexpr bool IsTrackedPtr = false;

    template<class T>
    inline constexpr bool IsTrackedPtr<tracked_ptr<T>> = true;

    template<class T>
    inline constexpr bool IsUniquePtr = false;

    template<class T>
    inline constexpr bool IsUniquePtr<sgcl::unique_ptr<T>> = true;

    template<class T>
    inline constexpr bool IsRootPtr = false;

    template<class T>
    inline constexpr bool IsRootPtr<root_ptr<T>> = true;

    template<class R>
    using Plain = std::remove_cvref_t<R>;

    // Where a value's object is and what keeps it
    struct Bound {
        tracked_ptr<const void> owner;
        void* object = nullptr;
    };

    // The object word of a value from a pointer to the object. The const
    // overload removes a const that no call writes through: a handle's
    // state (its primitives are const), a const plain object bound by a
    // provider or the const object of a pointer a value binds — each with
    // the table of the const type, whose every call (the primitives, the
    // class's own derived operations, fd) is chosen on the const object
    // (mixin/reader.h, mixin/writer.h, reader.h, writer.h, stream.h;
    // family.h: ReaderPointee, …; DESIGN 774) — or one io::fs's table
    // calls through const alone
    SGCL_INLINE_HOT void* object_of(void* p) noexcept {
        return p;
    }

    SGCL_INLINE_HOT void* object_of(const void* p) noexcept {
        return const_cast<void*>(p);
    }

    // A handle of the library a value binds (MIXINS.md §8, DESIGN 783):
    // its state, never the handle object (RULES 3.5), so that the handle
    // may be a temporary or a local that goes before the value does, and
    // every value of one handle, or of its copies, is the same object.
    // `is` says that T is one; `state_type` is the type of its state, the
    // type the value's table is made for (the library defines that table
    // where the state is complete); `bind(h)` gives the state and its
    // owner, nothing for an empty handle. io's stream handles through the
    // specialization over IsStreamHandle that follows; another module's
    // handles (slog's, imap's) through a specialization of their own
    // beside the handle
    template<class T>
    struct ValueHandle {
        static constexpr bool is = false;
    };

    template<class T>
    requires IsStreamHandle<T>
    struct ValueHandle<T> {
        static constexpr bool is = true;
        using state_type = std::remove_cv_t<typename std::remove_cvref_t<decltype(HandleAccess::state(std::declval<const T&>()))>::element_type>;

        SGCL_INLINE_HOT static Bound bind(const T& h) noexcept {
            const auto& state = HandleAccess::state(h);
            return Bound{state, object_of(state.get())};
        }
    };

    // A type that lists families at all (core/family.h: the cheap test in
    // front of req::declares in a converting constructor's constraint, which
    // std traits probe with any type; DESIGN 744 point 1)
    template<class R>
    concept Lists = sgcl::detail::ListsFamilies<Plain<R>>;

    // The forms, each a constructor of a value
    template<class R>
    concept Handle = ValueHandle<Plain<R>>::is;

    template<class R>
    concept Static = ProcessLifetime<Plain<R>>;

    template<class R>
    concept Pointer = IsTrackedPtr<Plain<R>> || IsUniquePtr<Plain<R>> || IsRootPtr<Plain<R>>;

    template<class R>
    concept Temporary = std::is_rvalue_reference_v<R&&> && std::is_class_v<Plain<R>> && !Pointer<R> && !Handle<R> && !Static<R> && !IsValue<Plain<R>>;

    // An lvalue of a plain object, a const one, an lvalue unique_ptr, a
    // pointer: the deleted overload (the message names make_tracked)
    template<class R>
    concept PlainLvalue = std::is_lvalue_reference_v<R> && !IsTrackedPtr<Plain<R>> && !IsRootPtr<Plain<R>> && !Handle<R> && !Static<R> && !IsValue<Plain<R>>;

    // The type a binding's table is made for: a handle's state, a
    // pointer's object, else the type itself
    template<class R>
    struct TableTypeOf {
        using type = Plain<R>;
    };

    template<Handle R>
    struct TableTypeOf<R> {
        using type = typename ValueHandle<Plain<R>>::state_type;
    };

    template<Pointer R>
    struct TableTypeOf<R> {
        using type = std::remove_cv_t<typename Plain<R>::element_type>;
    };

    template<class R>
    using TableType = typename TableTypeOf<R>::type;

    // A callable, or a stream given as a temporary, kept where a value can
    // hold it: in a managed object of its own
    template<class T>
    struct Boxed {
        template<class U>
        SGCL_INLINE_HOT explicit Boxed(U&& u) noexcept(std::is_nothrow_constructible_v<T, U&&>)
        : value(std::forward<U>(u)) {
        }

        T value;
    };

    template<Handle H>
    SGCL_INLINE_HOT Bound bind_handle(const H& h) noexcept {
        return ValueHandle<H>::bind(h);
    }

    template<class T>
    SGCL_INLINE_HOT Bound bind_pointer(const tracked_ptr<T>& p) noexcept {
        return Bound{p, object_of(p.get())};
    }

    template<class T>
    SGCL_INLINE_HOT Bound bind_pointer(const root_ptr<T>& r) noexcept {
        tracked_ptr<T> p(r);
        return bind_pointer(p);
    }

    // A unique_ptr from make_tracked: held from now on
    template<class T>
    SGCL_INLINE_HOT Bound bind_pointer(sgcl::unique_ptr<T>&& u) noexcept {
        tracked_ptr<T> p(std::move(u));
        return bind_pointer(p);
    }

    template<class R>
    SGCL_INLINE_HOT Bound bind_temporary(R&& r) noexcept(std::is_nothrow_constructible_v<Plain<R>, R&&>) {
        tracked_ptr<Boxed<Plain<R>>> box(make_tracked<Boxed<Plain<R>>>(std::forward<R>(r)));
        return Bound{box, std::addressof(box->value)};
    }

    template<class S>
    SGCL_INLINE_HOT Bound bind_static(S& s) noexcept {
        return Bound{tracked_ptr<const void>(), object_of(std::addressof(s))};
    }

    // Whether a form's binding cannot throw: only the copy of a temporary or
    // a callable into its box can, the copy being the program's
    template<class R>
    constexpr bool nothrow_bind() noexcept {
        if constexpr (Temporary<R>) {
            return std::is_nothrow_constructible_v<Plain<R>, R&&>;
        } else {
            return true;
        }
    }

    // The one binding over the forms, for a value's constructors
    template<class R>
    SGCL_INLINE_HOT Bound bind(R&& r) noexcept(nothrow_bind<R>()) {
        if constexpr (Handle<R>) {
            return bind_handle(r);
        } else if constexpr (IsUniquePtr<Plain<R>>) {
            return bind_pointer(std::move(r));
        } else if constexpr (Pointer<R>) {
            if (!r) {
                return Bound{};   // a null pointer binds nothing: the value is empty
            }
            return bind_pointer(r);
        } else if constexpr (Static<R>) {
            return bind_static(r);
        } else {
            return bind_temporary(std::forward<R>(r));
        }
    }

    // The class of a member pointer: whether a derived operation the table
    // may take (read_full, read_all, write_to, …) is the class's own, or an
    // inherited forwarder of a provider (mixin::reader<D>: then the generic
    // body). An overload set or a template in the class is its own
    template<class M>
    struct MemberClass;

    template<class T, class C>
    struct MemberClass<T C::*> {
        using type = C;
    };

    // The descriptor under a stream that has one (a file, a standard
    // stream, a socket), which a child process can take as it is
    template<class T>
    SGCL_INLINE_HOT int fd_of(void* object) noexcept {
        if constexpr (requires(T& t) { t.fd(); requires std::convertible_to<decltype(t.fd()), int>; }) {
            return static_cast<T*>(object)->fd();
        } else {
            (void)object;
            return -1;
        }
    }
}
