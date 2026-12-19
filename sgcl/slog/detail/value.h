//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/duration.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io/error.h>
#include <sgcl/time/datetime.h>
#include <sgcl/txt/format.h>

#include <chrono>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1::slog {
    template<class... A>
    class group;

    class value;
    class attr;
}

namespace sgcl::inline v1::encoding {
    class json;
}

// The attributes of a record as the module sees them: a key and a value of
// one of a few kinds, made on the stack of the call from its arguments and
// read by the handlers. Nothing here is managed or allocated for a value
// of the kinds that are data (numbers, texts, a duration, a time, a group,
// a type described by its fields); a type that makes its text as a string
// (to_text(), to_string(), an error's message) costs what that costs.
namespace sgcl::inline v1::slog::detail {
    using ValueOps = sgcl::detail::ValueOps;

    // What a value is. Record and Any are a value of the program read
    // through its operations (encoding's describe): a described type, and
    // any other kind a field may have (a container, a variant, a json);
    // Formatted writes itself into the line (write_text, format_value);
    // Owned is Any made text once, kept in a record's copy (clone());
    // Splice stands where the attributes of the call go in a logger's
    // attributes kept as a tree; Document is a json given as an
    // attribute's own value, read as its compact text (to_string()), made
    // when written, so that the logger's redaction looks at its member
    // names as at a document's in a container (DESIGN 1005).
    enum class Kind : uint8_t {
        Null,
        Bool,
        Int,
        Uint,
        Float,
        String,
        Duration,
        Time,
        Group,
        Record,
        Any,
        Formatted,
        Owned,
        Splice,
        Document
    };

    // The text of a value that writes itself, into out: its whole size,
    // written only when it fits in room (then called again with the room)
    using FormatFn = size_t (*)(const void* object, char* out, size_t room);

    struct Attr;

    struct Value {
        Kind kind = Kind::Null;
        uint32_t count = 0;        // Group: its attributes; Owned: the size of its text form
        union {
            // Record, Any: the views in force over the value (a call's
            // slog::value(v, view), the entries' views above it), nullptr
            // for the types' default views
            const sgcl::detail::ViewLink* view = nullptr;
            int32_t offset;        // Time: seconds east of UTC
        };
        union {
            bool b;
            int64_t i;
            uint64_t u;
            double d;
            int64_t ns;            // Duration, Time
            struct {
                const char* p;
                size_t n;
            } s;                   // String; Owned: its JSON form, the text form after it
            const Attr* g;         // Group
            struct {
                const void* p;
                const ValueOps* ops;
            } obj;                 // Record, Any, Document
            struct {
                const void* p;
                FormatFn fn;
            } fmt;                 // Formatted
        };

        // constexpr: value::Null constant-initialized, no initializer at start
        // in every object that includes slog (regress-modules 3)
        SGCL_INLINE_HOT constexpr Value() noexcept
        : s{nullptr, 0} {
        }
    };

    struct Attr {
        const char* key = "";
        size_t key_n = 0;
        Value value;
    };

    // An attribute that writes nothing: no key and no value (Go's
    // Any("", nil)), which both handlers skip
    SGCL_INLINE_HOT bool is_empty_attr(const Attr& a) noexcept {
        return a.key_n == 0 && a.value.kind == Kind::Null;
    }

    //--------------------------------------------------------------------
    // The kinds of the arguments
    //--------------------------------------------------------------------
    template<class T>
    inline constexpr bool IsCharacter = std::is_same_v<T, char> || std::is_same_v<T, wchar_t> || std::is_same_v<T, char8_t>
        || std::is_same_v<T, char16_t> || std::is_same_v<T, char32_t>;

    template<class T>
    inline constexpr bool IsGroup = false;

    template<class... A>
    inline constexpr bool IsGroup<slog::group<A...>> = true;

    template<class T>
    inline constexpr bool IsChronoDuration = false;

    template<class R, class P>
    inline constexpr bool IsChronoDuration<std::chrono::duration<R, P>> = true;

    // A key: a literal or a C string
    template<class T>
    inline constexpr bool IsKey = std::is_same_v<std::remove_cv_t<T>, const char*> || std::is_same_v<std::remove_cv_t<T>, char*>
        || (std::is_array_v<T> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<T>>, char>);

    template<class T>
    concept WritesText = requires(const T& v, char* out) {
        { T::MaxText } -> std::convertible_to<size_t>;
        { v.write_text(out) } -> std::convertible_to<size_t>;
    };

    template<class T>
    concept FormatsValue = txt::detail::has_format_value<T>;

    // A text the type makes of itself: a string, or a view (a string_view
    // converts to a string only explicitly, DESIGN 985), which the holder
    // copies into its string at once
    template<class T>
    concept HasToText = requires(const T& v) {
        requires std::convertible_to<decltype(v.to_text()), string> || std::convertible_to<decltype(v.to_text()), std::string_view>;
    };

    template<class T>
    concept HasToString = requires(const T& v) {
        requires std::convertible_to<decltype(v.to_string()), string> || std::same_as<std::remove_cvref_t<decltype(v.to_string())>, std::string>
            || std::convertible_to<decltype(v.to_string()), std::string_view>;
    };

    template<class T>
    concept Described = sgcl::detail::HasDescribe<T> || sgcl::detail::HasFreeDescribe<T>;

    enum class Category {
        Unsupported,
        Character,
        Null,
        Bool,
        Signed,
        Unsigned,
        Float,
        CString,
        CharArray,
        Text,          // string, std::string, std::string_view, string_slice
        Duration,
        Time,
        IoError,
        ErrorCode,
        Exception,
        Optional,
        Group,
        WritesText,
        FormatsValue,
        ToText,
        ToString,
        Document,      // encoding::json: its text, made when written (Kind::Document)
        Described,
        Value,         // slog::value(v, view): a value written through a view
        Error          // an error of the library's other than io::error (family::error): its message()
    };

    // The kind of an argument, first match wins: the exact types, then
    // what a type says of itself (a text of its own into a buffer, a
    // format_value, to_text, to_string), then fields. What matches none is
    // an error of the build, not a %v
    template<class T>
    constexpr Category category_of() noexcept {
        using U = std::remove_cv_t<T>;
        if constexpr (IsCharacter<U>) {
            return Category::Character;
        } else if constexpr (std::is_same_v<U, slog::value>) {
            return Category::Value;
        } else if constexpr (std::is_same_v<U, bool>) {
            return Category::Bool;
        } else if constexpr (std::is_same_v<U, std::nullptr_t>) {
            return Category::Null;
        } else if constexpr (std::is_integral_v<U>) {
            return std::is_signed_v<U> ? Category::Signed : Category::Unsigned;
        } else if constexpr (std::is_floating_point_v<U>) {
            return Category::Float;
        } else if constexpr (std::is_same_v<U, const char*> || std::is_same_v<U, char*>) {
            return Category::CString;
        } else if constexpr (std::is_array_v<U> && std::is_same_v<std::remove_cv_t<std::remove_extent_t<U>>, char>) {
            return Category::CharArray;
        } else if constexpr (std::is_same_v<U, string> || std::is_same_v<U, std::string> || std::is_same_v<U, std::string_view>
                             || std::is_same_v<U, string_slice> || std::is_same_v<U, slice<char>>) {
            return Category::Text;
        } else if constexpr (std::is_same_v<U, sgcl::duration> || IsChronoDuration<U>) {
            return Category::Duration;
        } else if constexpr (std::is_same_v<U, time::datetime>) {
            return Category::Time;
        } else if constexpr (std::is_same_v<U, io::error>) {
            return Category::IoError;
        } else if constexpr (std::is_same_v<U, std::error_code>) {
            return Category::ErrorCode;
        } else if constexpr (std::is_same_v<U, std::exception_ptr>) {
            return Category::Exception;
        } else if constexpr (sgcl::detail::IsOptional<U>) {
            return Category::Optional;
        } else if constexpr (IsGroup<U>) {
            return Category::Group;
        } else if constexpr (std::is_same_v<U, encoding::json>) {
            return Category::Document;
        } else if constexpr (WritesText<U>) {
            return Category::WritesText;
        } else if constexpr (FormatsValue<U>) {
            return Category::FormatsValue;
        } else if constexpr (HasToText<U>) {
            return Category::ToText;
        } else if constexpr (HasToString<U>) {
            return Category::ToString;
        } else if constexpr (Described<U>) {
            return Category::Described;
        } else if constexpr (sgcl::req::declares<U, sgcl::family::error>) {
            return Category::Error;
        } else {
            return Category::Unsupported;
        }
    }

    // The length of a literal or a character array: to its first NUL, never
    // past its end
    template<size_t N>
    constexpr size_t array_length(const char (&a)[N]) noexcept {
        size_t n = 0;
        while (n < N && a[n]) {
            ++n;
        }
        return n;
    }

    // The text an exception says of itself, as on_unhandled writes it:
    // its type and what()
    SGCL_API std::string exception_text(const std::exception_ptr& e) noexcept;

    // io::error's message() without the managed string it makes
    SGCL_API std::string io_error_text(const io::error& e) noexcept;

    template<class T>
    SGCL_INLINE_HOT size_t write_text_of(const void* p, char* out, size_t room) noexcept(noexcept(std::declval<const T&>().write_text(out))) {
        if (room < T::MaxText) {
            return T::MaxText;
        }
        return static_cast<const T*>(p)->write_text(out);
    }

    template<class T>
    SGCL_INLINE_HOT size_t format_value_of(const void* p, char* out, size_t room) noexcept(noexcept(format_value(std::declval<txt::format_sink&>(), std::declval<const T&>(), txt::format_spec{}))) {
        txt::format_sink sink(out, room);
        format_value(sink, *static_cast<const T*>(p), txt::format_spec{});
        return sink.size();
    }

    template<class T, Category C = category_of<T>()>
    struct Holder;

    template<class T, Category C>
    struct Holder {
        static_assert(C != Category::Character, "slog: a character as a value; give a string, or an integer for its code");
        static_assert(C != Category::Unsupported,
                      "slog: a value of a kind a record does not take: a number, bool, a string, a duration, a datetime, "
                      "an error (io::error, an error of the library's, std::error_code, std::exception_ptr), optional, a type with write_text, "
                      "format_value, to_text() or to_string(), or a type with describe()");
    };

    SGCL_INLINE_HOT void set_string(Value& v, const char* p, size_t n) noexcept {
        v.kind = Kind::String;
        v.s.p = p;
        v.s.n = n;
    }

    template<class T>
    struct Holder<T, Category::Null> {
        SGCL_INLINE_HOT Holder(const T&) noexcept {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Null;
        }
    };

    template<class T>
    struct Holder<T, Category::Bool> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : value(x) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Bool;
            v.b = value;
        }

        bool value;
    };

    template<class T>
    struct Holder<T, Category::Signed> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : value(int64_t(x)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Int;
            v.i = value;
        }

        int64_t value;
    };

    template<class T>
    struct Holder<T, Category::Unsigned> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : value(uint64_t(x)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Uint;
            v.u = value;
        }

        uint64_t value;
    };

    template<class T>
    struct Holder<T, Category::Float> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : value(double(x)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Float;
            v.d = value;
        }

        double value;
    };

    template<class T>
    struct Holder<T, Category::CString> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(x ? x : ""), n(x ? std::strlen(x) : 0) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, p, n);
        }

        const char* p;
        size_t n;
    };

    template<class T>
    struct Holder<T, Category::CharArray> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(x), n(array_length(x)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, p, n);
        }

        const char* p;
        size_t n;
    };

    template<class T>
    struct Holder<T, Category::Text> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(x.data()), n(x.size()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, p, n);
        }

        const char* p;
        size_t n;
    };

    template<class T>
    struct Holder<T, Category::Duration> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : ns(sgcl::duration(x).nanoseconds()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Duration;
            v.ns = ns;
        }

        int64_t ns;
    };

    template<class T>
    struct Holder<T, Category::Time> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : ns(x.unix_nano()), offset(int32_t(x.offset().nanoseconds() / 1000000000)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Time;
            v.ns = ns;
            v.offset = offset;
        }

        int64_t ns;
        int32_t offset;
    };

    template<class T>
    struct Holder<T, Category::IoError> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : text(io_error_text(x)) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, text.data(), text.size());
        }

        std::string text;
    };

    template<class T>
    struct Holder<T, Category::ErrorCode> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : text(x.message()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, text.data(), text.size());
        }

        std::string text;
    };

    template<class T>
    struct Holder<T, Category::Exception> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : null(!x), text(x ? exception_text(x) : std::string()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            if (null) {
                v.kind = Kind::Null;
            } else {
                set_string(v, text.data(), text.size());
            }
        }

        bool null;
        std::string text;
    };

    template<class T>
    struct Holder<T, Category::Optional> {
        using Inner = typename T::value_type;

        SGCL_INLINE_HOT Holder(const T& x) noexcept(std::is_nothrow_constructible_v<Holder<Inner>, const Inner&>) {
            if (x) {
                inner.emplace(*x);
            }
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            if (inner) {
                inner->fill(v);
            } else {
                v.kind = Kind::Null;
            }
        }

        std::optional<Holder<Inner>> inner;
    };

    template<class T>
    struct Holder<T, Category::WritesText> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(&x) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Formatted;
            v.fmt.p = p;
            v.fmt.fn = &write_text_of<T>;
        }

        const T* p;
    };

    template<class T>
    struct Holder<T, Category::FormatsValue> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(&x) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Formatted;
            v.fmt.p = p;
            v.fmt.fn = &format_value_of<T>;
        }

        const T* p;
    };

    template<class T>
    struct Holder<T, Category::ToText> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept(noexcept(string(std::declval<const T&>().to_text())))
        : text(x.to_text()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, text.data(), text.size());
        }

        string text;
    };

    template<class T>
    struct Holder<T, Category::ToString> {
        using Text = std::conditional_t<std::is_same_v<std::remove_cvref_t<decltype(std::declval<const T&>().to_string())>, std::string>, std::string, string>;

        SGCL_INLINE_HOT Holder(const T& x) noexcept(noexcept(Text(std::declval<const T&>().to_string())))
        : text(x.to_string()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, text.data(), text.size());
        }

        Text text;
    };

    // A document: its address, its text made when a handler or writer
    // reads it (render.cpp: document_text), the logger's redaction applied
    template<class T>
    struct Holder<T, Category::Document> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(&x) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Document;
            v.view = nullptr;
            v.obj.p = p;
            v.obj.ops = sgcl::detail::value_ops<std::remove_cv_t<T>>();
        }

        const T* p;
    };

    template<class T>
    struct Holder<T, Category::Described> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept
        : p(&x) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            v.kind = Kind::Record;
            v.view = nullptr;
            v.obj.p = p;
            v.obj.ops = sgcl::detail::value_ops<std::remove_cv_t<T>>();
        }

        const T* p;
    };

    // An error of the library's (it declares family::error), the text
    // its message() gives, as an uncaught bad_expected_access shows it;
    // last, so that what a type says of itself first (to_string, a
    // describe()) is taken as before
    template<class T>
    struct Holder<T, Category::Error> {
        SGCL_INLINE_HOT Holder(const T& x) noexcept(noexcept(string(std::declval<const T&>().message())))
        : text(x.message()) {
        }

        SGCL_INLINE_HOT void fill(Value& v) const noexcept {
            set_string(v, text.data(), text.size());
        }

        string text;
    };

    // slog::value(v, view): record.h, where slog::value is
    template<class T>
    struct Holder<T, Category::Value>;

    //--------------------------------------------------------------------
    // The arguments of a call: keys, values and groups
    //--------------------------------------------------------------------
    enum class Role : uint8_t {
        Key,
        Value,
        Group
    };

    template<size_t N>
    struct Layout {
        Role role[N ? N : 1] = {};
        size_t index[N ? N : 1] = {};   // the attribute each argument goes to
        size_t count = 0;               // attributes
        int error = 0;                  // 1: a key without a value; 2: not a key where one is due; 3: a group given as a value
    };

    template<class... A>
    constexpr Layout<sizeof...(A)> layout_of() noexcept {
        constexpr size_t N = sizeof...(A);
        Layout<N> l;
        constexpr bool keys[N ? N : 1] = {IsKey<A>...};
        constexpr bool groups[N ? N : 1] = {IsGroup<std::remove_cv_t<A>>...};
        bool want_value = false;
        for (size_t i = 0; i < N; ++i) {
            if (want_value) {
                if (groups[i]) {
                    l.error = 3;
                    return l;
                }
                l.role[i] = Role::Value;
                l.index[i] = l.count - 1;
                want_value = false;
            } else if (groups[i]) {
                l.role[i] = Role::Group;
                l.index[i] = l.count++;
            } else if (keys[i]) {
                l.role[i] = Role::Key;
                l.index[i] = l.count++;
                want_value = true;
            } else {
                l.error = 2;
                return l;
            }
        }
        if (want_value) {
            l.error = 1;
        }
        return l;
    }

    // The holders of a call's arguments and the attributes made of them,
    // on the stack of the call. Neither copied nor moved: an attribute of
    // a group points into its holder
    template<class... A>
    struct Pack {
        static constexpr Layout<sizeof...(A)> L = layout_of<A...>();
        static_assert(L.error != 1, "slog: a key without a value: the attributes are pairs, key then value");
        static_assert(L.error != 2, "slog: a key must be a literal (or a const char*), or the argument a slog::group; the attributes are pairs, key then value");
        static_assert(L.error != 3, "slog: a group stands on its own, with its name inside: slog::group(\"req\", \"id\", id), not a value after a key");
        static constexpr size_t Count = L.count;

        // Whether the holders are made without a throw: what a value of
        // the program says of itself (to_text, to_string) may throw
        static constexpr bool NothrowHolders = (std::is_nothrow_constructible_v<Holder<A>, const A&> && ...);

        SGCL_INLINE_HOT explicit Pack(const A&... a) noexcept(NothrowHolders)
        : holders(a...) {
            _fill(std::index_sequence_for<A...>{});
        }

        template<class Tuple>
        SGCL_INLINE_HOT explicit Pack(const Tuple& t, int) noexcept(NothrowHolders)
        : Pack(t, std::index_sequence_for<A...>{}) {
        }

        Pack(const Pack&) = delete;
        Pack& operator=(const Pack&) = delete;

        std::tuple<Holder<A>...> holders;
        Attr attrs[Count ? Count : 1];

    private:
        template<class Tuple, size_t... I>
        SGCL_INLINE_HOT Pack(const Tuple& t, std::index_sequence<I...>) noexcept(NothrowHolders)
        : holders(std::get<I>(t)...) {
            _fill(std::index_sequence_for<A...>{});
        }

        template<size_t... I>
        SGCL_INLINE_HOT void _fill(std::index_sequence<I...>) noexcept {
            (_one<I>(), ...);
        }

        template<size_t I>
        void _one() noexcept {
            using T = std::tuple_element_t<I, std::tuple<A...>>;
            Attr& a = attrs[L.index[I]];
            const auto& h = std::get<I>(holders);
            if constexpr (L.role[I] == Role::Key) {
                if constexpr (IsKey<T>) {
                    a.key = h.p;
                    a.key_n = h.n;
                }
            } else if constexpr (L.role[I] == Role::Group) {
                if constexpr (IsGroup<std::remove_cv_t<T>>) {
                    h.fill_group(a);
                }
            } else {
                h.fill(a.value);
            }
        }
    };

    // A group's own holders, made from the references it keeps
    template<class... B>
    struct Holder<slog::group<B...>, Category::Group> {
        Holder(const slog::group<B...>& g) noexcept(Pack<B...>::NothrowHolders);

        SGCL_INLINE_HOT void fill_group(Attr& a) const noexcept {
            a.key = name;
            a.key_n = name_n;
            a.value.kind = Kind::Group;
            a.value.g = pack.attrs;
            a.value.count = uint32_t(Pack<B...>::Count);
        }

        SGCL_INLINE_HOT void fill(Value&) const noexcept {
        }

        const char* name;
        size_t name_n;
        Pack<B...> pack;
    };
}

namespace sgcl::inline v1::slog::detail {
    template<class... B>
    SGCL_INLINE_HOT Holder<slog::group<B...>, Category::Group>::Holder(const slog::group<B...>& g) noexcept(Pack<B...>::NothrowHolders)
    : name(g._name), name_n(g._name_n), pack(g._args, 0) {
    }
}

// slog::group, defined in its public header (DESIGN 1036: public types are declared in public headers)
#include <sgcl/slog/group.h>
