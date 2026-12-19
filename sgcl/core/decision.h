//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What a hook decided about its subject (DESIGN 534 suppl. 1): let it
// through, refuse it with the protocol's code and a reason, or replace it.
// One type for every module's hook that may replace its subject (a DNS
// answer, an SMTP recipient list, a log attribute, a path), so that a
// lambda of the program and a compiled rule set give the same thing back.
// Core defines the type only: each module declares its own hook field,
// `function<decision<X>(...)>`, in its options; a hook that only lets
// through or refuses stays a `bool`.
#pragma once

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>

#include <cstdint>
#include <type_traits>
#include <utility>

namespace sgcl::inline v1 {
    // The three outcomes of a hook
    enum class verdict : uint8_t {
        allow,      // the subject goes on as it is
        deny,       // refused: reason and code say why
        replace     // replaced: by value, or in place by the hook (decision<void>)
    };

    // A decision with a new subject: allow(), deny(reason, code),
    // replace(value). T is default-constructible (allow and deny hold T{});
    // a type without a default constructor is decided as optional<T>.
    // A plain value of fields: copied and moved as its members are
    template<class T = void>
    struct decision {
        static_assert(std::is_default_constructible_v<T>, "decision<T>: T must be default-constructible; decide an optional<T> instead");

        sgcl::verdict verdict = sgcl::verdict::allow;
        T value{};          // verdict::replace: the new subject
        string reason;      // verdict::deny: why, for the log and for the peer where the protocol carries text
        int code = 0;       // verdict::deny: the protocol's code (403, 550, an MQTT reason code); 0: the hook's default
        string rule;        // who decided: a rule's name; empty for a function of the program's

        // The subject goes on as it is
        SGCL_INLINE_HOT static decision allow() noexcept(std::is_nothrow_default_constructible_v<T>) {
            return decision();
        }

        // Refused, with why and the protocol's code (0: the hook's own
        // default). The reason is kept, so it is taken as kept text is,
        // `const string&` (RULES 4, Text in; DESIGN 962, 1025): a string's
        // object shared, one word; a literal, a slice, a std::string, a
        // text of the family made a string once at the call; a
        // std::string_view only as `string(sv)`
        SGCL_INLINE_HOT static decision deny(const string& reason, int code = 0) noexcept(std::is_nothrow_default_constructible_v<T>) {
            return _denied(reason, code);
        }

        // Replaced by the value
        SGCL_INLINE_HOT static decision replace(T value) noexcept(std::is_nothrow_default_constructible_v<T> && std::is_nothrow_move_assignable_v<T>) {
            decision d;
            d.verdict = sgcl::verdict::replace;
            d.value = std::move(value);
            return d;
        }

    private:
        SGCL_INLINE_HOT static decision _denied(const string& reason, int code) noexcept(std::is_nothrow_default_constructible_v<T>) {
            decision d;
            d.verdict = sgcl::verdict::deny;
            d.reason = reason;
            d.code = code;
            return d;
        }
    };

    // A decision about a subject the hook changes in place through its
    // setters (an HTTP request, a mapped object): no value; replace() says
    // the hook changed it
    template<>
    struct decision<void> {
        sgcl::verdict verdict = sgcl::verdict::allow;
        string reason;
        int code = 0;
        string rule;

        SGCL_INLINE_HOT static decision allow() noexcept {
            return decision();
        }

        // Refused, with why and the protocol's code: the reason taken as
        // kept text, `const string&`, as decision<T>::deny's
        SGCL_INLINE_HOT static decision deny(const string& reason, int code = 0) noexcept {
            return _denied(reason, code);
        }

        SGCL_INLINE_HOT static decision replace() noexcept {
            decision d;
            d.verdict = sgcl::verdict::replace;
            return d;
        }

    private:
        SGCL_INLINE_HOT static decision _denied(const string& reason, int code) noexcept {
            decision d;
            d.verdict = sgcl::verdict::deny;
            d.reason = reason;
            d.code = code;
            return d;
        }
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::decision<int>) == 32);
    static_assert(alignof(sgcl::decision<int>) == 8);
    static_assert(sizeof(sgcl::decision<void>) == 32);
    static_assert(alignof(sgcl::decision<void>) == 8);
}
#endif
// ABI layout end
