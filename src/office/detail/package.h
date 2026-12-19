//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the zip package of an office
// document read part by part under the read limits (a part's size, a
// zip entry's ratio), and its XML through encoding's reader; shared by the
// spreadsheet formats and, later, the documents and presentations
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/zip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/encoding/xml.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace sgcl::inline v1::office::detail {
    // The limits a part is read under: its size decompressed, and its
    // ratio to what it takes in the zip (a stored entry's is 1)
    struct PartLimits {
        uint64_t max_part_bytes = uint64_t(2) << 30;
        uint32_t max_ratio = 1000;
    };

    // The bytes a part may inflate to: at most max_part_bytes and max_ratio
    // times its stored bytes (1 KiB at least, so that a part of a few
    // bytes reads); a part stored without compression (raw) at most its
    // stored bytes. The one bound of every part the module reads: a zip
    // entry opened (open_part), a decrypted part inflated (a workbook's,
    // decrypt_package's), an entry decrypt_package copies through (C2 of
    // the module review: copied with max_part_bytes alone, 5.5 KB of a
    // package held 2.7 GB)
    uint64_t part_bound(uint64_t stored, bool raw, const PartLimits& l) noexcept;

    // A part's stream with the bytes counted: past the limit the read
    // fails and `exceeded` says why. Its reads hand the caller's memory on
    // to the part's stream, cut to what the limit leaves; over a stream
    // with async_read alone it answers io's bounce question for it, and
    // its async_read hands the slice on, so that the derived reads
    // (read_all, read_full) run the source's async form once instead of a
    // block of the bounce per piece (io/reader.h: SourceBounce)
    class BoundedReader {
    public:
        using families = sgcl::families<io::family::reader>;

        BoundedReader(const io::reader& in, uint64_t limit) noexcept
        : _in(in), _limit(limit) {
        }

        expected<size_t, io::error> read(span<byte> b);

        async::task<expected<size_t, io::error>> async_read(slice<byte> b) noexcept;

        bool exceeded = false;
        uint64_t count = 0;

    private:
        friend struct io::detail::SourceBounce;

        // read hands the caller's span on to the part's stream, cut to
        // what the limit leaves; at the limit a read is the one byte that
        // says whether the part goes on, no bounce of the request's size
        bool _reads_through_async(size_t request) const noexcept {
            return count < _limit && io::detail::reads_through_async(_in, size_t(std::min<uint64_t>(request, _limit - count)));
        }

        io::reader _in;
        uint64_t _limit;
    };

    // The entry of a part by its name, exactly, else compared without case
    // (OPC's part names are case-insensitive, ECMA-376 Part 2, 9.1.1.1)
    optional<compress::zip::entry> find_part(const compress::zip::archive& z, std::string_view name);

    // A part opened as a stream under the limits; nullopt for a part that is not there
    struct PartStream {
        io::reader in;
        tracked_ptr<BoundedReader> guard;
    };

    expected<optional<PartStream>, error> open_part(const compress::zip::archive& z, const PartLimits& l, std::string_view name);

    // A part whole as text; nullopt for one that is not there
    expected<optional<std::string>, error> read_part(const compress::zip::archive& z, const PartLimits& l, std::string_view name);

    // What an XML reader's failure on a part is: limit_exceeded when the
    // guard stopped it, else corrupt with the reader's words
    error part_error(std::string_view part, const encoding::xml::reader& r, const BoundedReader* guard);

    // An error of the reason at a part (and a cell)
    error make_error(error::reason why, std::string_view part, std::string_view cell, std::string_view words);

    // The options an office part's XML is read with: no DTD (encoding's
    // reader interprets none), a depth of 64, comments and white space between elements left out
    encoding::xml::options part_xml_options() noexcept;

    // The text of a token as a std::string_view of its string
    SGCL_INLINE_HOT std::string_view view(const string& s) noexcept {
        return s.as_string_view();
    }

    // An attribute of a start tag by its local name (any prefix), or nullptr
    const encoding::xml::attr* attribute_local(const encoding::xml::token& t, std::string_view local) noexcept;

    // An attribute by its namespace and local name, or nullptr
    const encoding::xml::attr* attribute_ns(const encoding::xml::token& t, std::string_view uri, std::string_view local) noexcept;

    // The local part of a prefixed name ("table:name" → "name")
    std::string_view local_of(std::string_view name) noexcept;

    // The bytes written to an io::writer whole; the error of the first write that fails
    expected<void, io::error> write_all(const io::writer& out, std::string_view data);
}
