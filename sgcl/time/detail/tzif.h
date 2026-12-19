//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/time/error.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// The reader of the Time Zone Information Format, versions 1 to 4
// (RFC 9636, which replaced RFC 8536): the files of the tz database that
// every Unix system keeps under /usr/share/zoneinfo. Written from the
// RFC. What it gives back is plain data, no managed object in it, so
// that a file from anywhere is read, checked and refused before anything
// is built from it; zone.h builds the zone.
namespace sgcl::inline v1::time::detail {
    // A local time type of the file: the offset from UTC in seconds east,
    // whether it is daylight saving time, and its designation ("CEST")
    struct TzifType {
        int32_t offset = 0;
        bool dst = false;
        std::string abbreviation;
    };

    struct TzifData {
        int version = 1;                    // 1, 2, 3 or 4
        std::vector<int64_t> at;            // the transitions, seconds since 1970 UTC, strictly ascending
        std::vector<uint8_t> type_of;       // the type each transition goes to
        std::vector<TzifType> types;       // at least one; type 0 is the time before the first transition
        std::string footer;                 // the POSIX TZ string of versions 2 and later, for after the last transition; may be empty
    };

    class TzifReader {
    public:
        SGCL_INLINE_HOT explicit TzifReader(span<const byte> bytes) noexcept
        : _p(reinterpret_cast<const unsigned char*>(bytes.data()))
        , _n(bytes.size()) {
        }

        SGCL_API expected<TzifData, error> read() noexcept;

    private:
        struct Header {
            int version = 1;
            uint32_t isutcnt = 0, isstdcnt = 0, leapcnt = 0, timecnt = 0, typecnt = 0, charcnt = 0;

            // The bytes of the data block that follows, for times of
            // `width` bytes; in 64 bits, the counts being 32-bit each
            SGCL_INLINE_HOT size_t size(size_t width) const noexcept {
                return size_t(timecnt) * width + timecnt + size_t(typecnt) * 6 + charcnt
                     + size_t(leapcnt) * (width + 4) + isstdcnt + isutcnt;
            }
        };

        SGCL_INLINE_HOT uint32_t _u32(size_t at) const noexcept {
            return (uint32_t(_p[at]) << 24) | (uint32_t(_p[at + 1]) << 16) | (uint32_t(_p[at + 2]) << 8) | uint32_t(_p[at + 3]);
        }

        SGCL_INLINE_HOT int64_t _time(size_t at, size_t width) const noexcept {
            if (width == 4) {
                return int64_t(int32_t(_u32(at)));
            }
            return int64_t((uint64_t(_u32(at)) << 32) | _u32(at + 4));
        }

        SGCL_API optional<error> _header(Header& h) noexcept;

        SGCL_API optional<error> _block(const Header& h, size_t width, TzifData& out) noexcept;

        const unsigned char* _p;
        size_t _n;
        size_t _i = 0;
    };

    SGCL_INLINE_HOT expected<TzifData, error> read_tzif(span<const byte> bytes) noexcept {
        return TzifReader(bytes).read();
    }
}
