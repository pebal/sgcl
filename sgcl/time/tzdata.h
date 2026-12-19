//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The tz database built into the program, Go's time/tzdata: a program that
// includes this header (in any one of its files) loads every zone of the
// database by name with zone::load, lists them with zone::available and has
// its local zone on Windows, where the system keeps no database, and in a
// container with no /usr/share/zoneinfo. The system's database comes first
// where it has the name, as in Go; this one answers what it does not have.
// About 150 KB of source; nothing of it is in a program that does not
// include it. Not part of sgcl/time.h.
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/time/detail/tzdata_tables.h>
#include <sgcl/time/error.h>
#include <sgcl/time/zone.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::time {
    // The release of the tz database built in by this header: "2026f"
    inline constexpr const char* tzdata_version = detail::tzdata::Version;
}

namespace sgcl::inline v1::time::detail::tzdata {
    // The value of a digit of a record (tz_tables.py's DIGITS)
    SGCL_INLINE_HOT constexpr uint32_t digit(char c) noexcept {
        return c >= '0' && c <= '9' ? uint32_t(c - '0')
             : c >= 'A' && c <= 'Z' ? uint32_t(c - 'A' + 10)
             : c >= 'a' && c <= 'z' ? uint32_t(c - 'a' + 36)
             : c == '-' ? 62u : 63u;
    }

    // The numbers of a record, one after another: a number is a run of
    // digits of five bits each, the lowest first, every one but the last
    // with its sixth bit set
    struct Reader {
        const char* p;

        SGCL_INLINE_HOT uint64_t next() noexcept {
            uint64_t v = 0;
            for (unsigned shift = 0;; shift += 5) {
                uint32_t d = digit(*p++);
                v |= uint64_t(d & 31) << shift;
                if (!(d & 32)) {
                    return v;
                }
            }
        }
    };

    SGCL_INLINE_HOT int64_t unzigzag(uint64_t v) noexcept {
        return int64_t(v >> 1) ^ -int64_t(v & 1);
    }

    SGCL_API const Name* find(std::string_view name) noexcept;

    // The zone of a name of the database: its record read as a TZif file's
    // data would be, and built as one
    SGCL_API expected<tracked_ptr<ZoneData>, error> load(const string& name) noexcept;

    SGCL_API std::vector<std::string> names() noexcept;

    inline constexpr EmbeddedZones table{&load, &names};

    struct Registration {
        Registration() noexcept {
            embedded_zones().store(&table, std::memory_order_release);
        }

        Registration(const Registration&) = delete;
        Registration& operator=(const Registration&) = delete;
    };

    // the database registered when the header is included, once a program.
    // A dynamic initialization, which C++ does not order against the
    // globals of other files: a zone asked by another file's global
    // initializer may come first, and zone::local settled then is settled
    // without the database for good (audit time 10; the pages of tzdata
    // and zone::local say so). A constant registration needs a symbol the
    // linker resolves to this table or to none (a weak symbol; MSVC's
    // /alternatename), left to the owner's decision
    inline Registration registration;
}
