//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>

#include <concepts>
#include <cstddef>
#include <cstdint>

namespace sgcl::inline v1::io {
    class file;
}

// The Compound File Binary format ("OLE2", [MS-CFB]): a file system in one
// file, storages (directories) and streams (files) in sectors chained by a
// table. What .xls, .doc, .ppt and .msg files are, and the container of an
// encrypted OOXML package (EncryptionInfo, EncryptedPackage)
namespace sgcl::inline v1::encoding {
    namespace detail {
        struct CompoundFileAccess;
    }

    // What reading a compound file accepts: a stream's bytes read whole
    // (compound_file::stream; the reader of open_stream has no bound), the
    // storages and streams
    struct compound_file_limits {
        uint64_t max_stream = uint64_t(256) << 20;
        size_t max_entries = 100000;
    };

    // A compound file read: its directory when it is opened, a stream's
    // bytes when asked. Version 3 (512-byte sectors) and 4 (4096). A path
    // is the storages' names and the entry's joined by '/', a character no
    // name holds ("\x06DataSpaces/Version"); names compare as the format
    // compares them, without case (each UTF-16 unit by Unicode's simple
    // uppercase mapping). A handle of one word
    class compound_file {
    public:
        using error = encoding::error;

        // A storage or a stream of the file
        struct entry {
            string path;
            bool storage = false;
            uint64_t size = 0;          // a stream's bytes; 0 for a storage
        };

        using limits = compound_file_limits;

        // A file in memory, kept by the compound file while it is used: the
        // bytes of an object with an owner (a vector, a slice, a string)
        // shared where they lie, no copy; a span copied once into a vector
        // of its own (RULES 4 "Bytes in", DESIGN 887)
        static expected<compound_file, error> read(const req::declares<sgcl::family::bytes> auto& file, const limits& l = {}) noexcept {
            return _read(slice<const byte>(file), l);
        }

        // An expected of such an object, passed whole
        // (read(io::read_file(p))), is taken as its value: kept as the object
        // is; without a value, bad_expected_access<E> with the error's
        // message, as read(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires req::declares<B, sgcl::family::bytes>
        static expected<compound_file, error> read(const expected<B, E>& file, const limits& l = {}) {
            return read(file.value(), l);
        }

        SGCL_API static expected<compound_file, error> read(span<const byte> file, const limits& l = {}) noexcept;

        // A file open for reading: its tables read now (the allocation
        // table kept: 4 bytes a sector), a stream's sectors when the stream
        // is read; the file is the caller's to keep open
        [[nodiscard]] SGCL_API static expected<compound_file, error> open(const io::file& file, const limits& l = {});

        // A file by its path, read into memory whole
        SGCL_API static expected<compound_file, error> load(string_view path, const limits& l = {});

        // Every storage and stream but the root, in the format's order of
        // paths (a level's shorter name first, then by uppercase units)
        SGCL_API slice<const entry> entries() const noexcept;

        // The entry of a path; nullopt when there is none
        SGCL_API optional<entry> find(string_view path) const;
        // No path of a null pointer: a view takes one (C++20) and reads
        // address 0; each lookup by a path below refuses it beside its view
        optional<entry> find(std::same_as<std::nullptr_t> auto) const = delete;

        // A stream's bytes; errc::missing_field when there is no stream of
        // the path, errc::limit_exceeded past limits::max_stream
        SGCL_API expected<vector<byte>, error> stream(string_view path) const;
        expected<vector<byte>, error> stream(std::same_as<std::nullptr_t> auto) const = delete;

        // A stream as it is read, a few sectors at a time; ends with the
        // stream's size
        [[nodiscard]] SGCL_API expected<io::reader, error> open_stream(string_view path) const;
        expected<io::reader, error> open_stream(std::same_as<std::nullptr_t> auto) const = delete;

    private:
        friend struct detail::CompoundFileAccess;
        struct State;   // src/encoding/compound_file_state.h (the library's alone)

        SGCL_API static expected<compound_file, error> _read(const slice<const byte>& file, const limits& l) noexcept;

        tracked_ptr<State> _s;
    };

    // A compound file built in memory and written once, version 3 (512-byte
    // sectors; a file below 2 GB): the directory and the small streams'
    // mini stream first, the streams of 4096 bytes and more after them, in
    // the order they were added. A handle of one word
    class compound_file_writer {
    public:
        using error = encoding::error;

        SGCL_API compound_file_writer();

        // A storage; the storages of its path made as needed. A name of 1 to
        // 31 UTF-16 units, none of / \ : !, not twice in a storage
        // (errc::invalid_value)
        SGCL_API expected<void, error> add_storage(string_view path);

        // A stream of the bytes given (taken over, not copied); the storages
        // of its path made as needed
        SGCL_API expected<void, error> add_stream(string_view path, vector<byte>&& data);

        // The file; errc::limit_exceeded for one of 2 GB or more
        SGCL_API expected<void, error> write(const io::writer& out) const;

        SGCL_API expected<vector<byte>, error> to_bytes() const;

    private:
        struct State;   // src/encoding/compound_file_state.h (the library's alone)

        tracked_ptr<State> _s;
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::compound_file) == 8);
    static_assert(alignof(sgcl::encoding::compound_file) == 8);
    static_assert(sizeof(sgcl::encoding::compound_file_writer) == 8);
    static_assert(alignof(sgcl::encoding::compound_file_writer) == 8);
}
#endif
// ABI layout end
