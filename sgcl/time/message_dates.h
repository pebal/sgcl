//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The date and time arguments of txt::message_format ({d, date, long},
// {t, time, short}, {d, date, ::yMMMd}): a program that includes this header
// (in any one of its files) has them written as the locale writes dates
// (localized.h); without it a date argument is written as the value's text.
// The registration is the reason this is a header of its own: it reaches
// the whole of the localized formatting and its CLDR tables (about 1 MB),
// which a program that includes only sgcl/time.h no longer carries. Not part
// of sgcl/time.h.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/txt/locale.h>
#include <sgcl/txt/message_format.h>
#include <sgcl/txt/stencil.h>

#include <atomic>
#include <string>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail {
        // The date and time arguments of txt::message_format: a pattern
        // resolved once from ICU's style names (short, medium, long, full),
        // a skeleton after "::" or a pattern of the message's own, then a
        // value — milliseconds since 1970, in UTC, or RFC 3339 text with
        // its offset — written in it. Registered by the inclusion of this
        // header: txt does not depend on time.
        SGCL_API std::string message_date_resolve(const txt::locale& l, bool time, int k, std::string_view text);

        SGCL_API bool message_date_write(std::string& out, const txt::value& v, const txt::locale& l,
                                       std::string_view pattern);

        inline constexpr txt::detail::MessageDates MessageDateHooks{&message_date_resolve, &message_date_write};

        struct MessageDateRegistration {
            MessageDateRegistration() noexcept {
                txt::detail::message_dates().store(&MessageDateHooks, std::memory_order_release);
            }
        };

        // never in the library's unit of the bodies, so that no shared library registers it (DESIGN 931)
#if !defined(SGCL_MESSAGE_DATES_UNIT)
        inline MessageDateRegistration message_date_registration;
#endif
    }
}
