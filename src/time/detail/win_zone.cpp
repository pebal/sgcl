//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/time/detail/win_zone.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <src/time/detail/win_zone.h>

#include <string>

namespace sgcl::inline v1::time::detail::win {
    std::string offset_name(long east) {
        std::string s = "<";
        s += east < 0 ? '-' : '+';
        long a = east < 0 ? -east : east;
        s += char('0' + a / 600);
        s += char('0' + a / 60 % 10);
        if (a % 60) {
            s += char('0' + a % 60 / 10);
            s += char('0' + a % 10);
        }
        return s + ">";
    }

    std::string posix_offset(long west) {
        std::string s = west < 0 ? "-" : "";
        long a = west < 0 ? -west : west;
        s += std::to_string(a / 60);
        if (a % 60) {
            s += ':' + std::to_string(a % 60 / 10) + std::to_string(a % 10);
        }
        return s;
    }

    std::string rule_of(const DynamicZoneInformation& info) {
        long standard = info.bias + info.standard_bias;
        long daylight = info.bias + info.daylight_bias;
        std::string rule = offset_name(-standard) + posix_offset(standard);
        bool dst = info.daylight_date.month != 0 && info.daylight_date.year == 0 && info.standard_date.year == 0
                && !info.dynamic_daylight_time_disabled && daylight != standard;
        if (dst) {
            rule += offset_name(-daylight) + posix_offset(daylight) + "," + posix_date(info.daylight_date) + ","
                  + posix_date(info.standard_date);
        }
        return rule;
    }

    std::string key_of(const DynamicZoneInformation& info) {
        std::string key;
        for (wchar_t c : info.key_name) {
            if (c == 0) {
                break;
            }
            key += (unsigned(c) < 128) ? char(c) : '?';
        }
        return key;
    }

#if (defined(_WIN32))
    bool local_zone(LocalZone& out) {
        DynamicZoneInformation info{};
        if (GetDynamicTimeZoneInformation(reinterpret_cast<::_TIME_DYNAMIC_ZONE_INFORMATION*>(&info)) == TimeZoneIdInvalid) {
            return false;
        }
        out.key = key_of(info);
        out.rule = rule_of(info);
        return true;
    }
#endif
}
