//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/string.h>
#include <sgcl/core/family.h>

#include <cstdint>

namespace sgcl::inline v1::office {
    namespace detail { using namespace sgcl::detail; }

    // The error of every format of the module (workbooks, Avro container
    // files, Arrow IPC): why, where — the part of the package ("xl/worksheets/
    // sheet2.xml", "content.xml", "block 3") and the cell ("B17") when it is
    // a cell's — and the words. A value: copied, compared, held in an expected.
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        enum class reason : uint8_t {
            io = 1,            // the file or the stream failed
            not_recognized,    // not a package of a format the module reads (not a zip, no workbook part, not Avro, not Arrow)
            corrupt,           // data the format does not allow: an index past a table, a reference past the grid, bad XML
            unsupported,       // valid data the module does not read: a big-endian Arrow file, a codec it lacks
            limit_exceeded,    // more than sheet_read_options allows: a part's size, the cells, a zip entry's ratio
            unsupported_encryption,   // encrypted in a way the module does not open: legacy ODF's Blowfish, PGP-keyed ODF,
                                      // OOXML's extensible, IRM or certificate-only encryption, the binary formats' RC4
            type_mismatch,     // a value that is not of the type asked for: a text where a field is a number
            invalid_argument,  // what a writer cannot write: a sheet name refused or given twice, overlapping merges, a write
                               // after close; a password that is not UTF-8 or longer than 255 characters
            password_required, // an encrypted workbook opened without a password (no key work done)
            wrong_password     // the password does not open it; where the format has no check of its own (an AES-GCM tag, a
                               // CBC padding) also "or the data is damaged": the two look alike
        };

        error() noexcept = default;

        SGCL_INLINE_HOT error(reason why, const string& part, const string& cell, const string& detail) noexcept
        : _part(part), _cell(cell), _detail(detail), _why(why) {
        }

        SGCL_INLINE_HOT reason why() const noexcept {
            return _why;
        }

        // The part of the package, the block or the message where it was found; empty when none
        SGCL_INLINE_HOT const string& part() const noexcept {
            return _part;
        }

        // "B17" when the error is a cell's, else empty
        SGCL_INLINE_HOT const string& cell() const noexcept {
            return _cell;
        }

        // "xl/worksheets/sheet2.xml B17: a shared string index past the table";
        // the reason's own words when there are no others
        SGCL_API string message() const;

        SGCL_INLINE_HOT friend bool operator==(const error& a, const error& b) noexcept {
            return a._why == b._why && a._part == b._part && a._cell == b._cell && a._detail == b._detail;
        }

    private:
        string _part;
        string _cell;
        string _detail;
        reason _why = reason{};
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::office::error) == 32);
    static_assert(alignof(sgcl::office::error) == 8);
}
#endif
// ABI layout end
