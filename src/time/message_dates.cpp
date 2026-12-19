//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/time/message_dates.h (DESIGN 570: the compiled library; tools/move_bodies.py)
// without the header's registration: a program's file that includes the
// header registers the hooks, the library never (DESIGN 931: the shared
// library ran it at its load, and every program had them)
#define SGCL_MESSAGE_DATES_UNIT
#include <sgcl/core/string.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/message_dates.h>
#include <sgcl/time/zone.h>
#include <sgcl/txt/locale.h>
#include <sgcl/txt/stencil.h>
#include <src/time/localized.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::time {
    namespace detail {
        std::string message_date_resolve(const txt::locale& l, bool time, int k, std::string_view text) {
            if (k >= 0 && k <= 3) {
                constexpr style styles[] = {style::brief, style::medium, style::detailed, style::full};
                cldr::Calendar c;
                string pattern;
                cldr::resolve_styles(c, pattern, l, time ? style::none : styles[k], time ? styles[k] : style::none);
                return std::string(pattern.as_string_view());
            }
            if (text.size() > 2 && text.substr(0, 2) == "::") {
                return std::string(cldr::pattern_of_skeleton(text.substr(2), cldr::calendar_of(l)).as_string_view());
            }
            return std::string(text);
        }

        bool message_date_write(std::string& out, const txt::value& v, const txt::locale& l,
                                       std::string_view pattern) {
            datetime t;
            if (v.kind() == txt::value_kind::integer || v.kind() == txt::value_kind::real) {
                double ms = v.kind() == txt::value_kind::integer ? double(*txt::detail::ValueReach::integer_of(v))
                                                                 : *txt::detail::ValueReach::real_of(v);
                if (!(ms > -9.2e15 && ms < 9.2e15)) {
                    return false;
                }
                int64_t whole = int64_t(ms);
                if (double(whole) > ms) {
                    --whole;   // the millisecond the instant is in
                }
                t = datetime::from_unix_milli(whole, zone::utc());
            } else if (const string* text = v.text()) {
                auto parsed = datetime::parse(*text, rfc3339);
                if (!parsed) {
                    return false;
                }
                t = *parsed;
            } else {
                return false;
            }
            string zone_name = t.zone().name();
            out.append(cldr::render(cldr::calendar_of(l), cldr::fields_of(t, zone_name), pattern).as_string_view());
            return true;
        }
    }
}
