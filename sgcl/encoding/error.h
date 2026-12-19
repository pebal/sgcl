//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API, SGCL_TYPE_VISIBLE

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/encoding/detail/position.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <sgcl/io/error.h>
#include <sgcl/core/family.h>

#include <cstdint>
#include <string>
#include <system_error>
#include <type_traits>

namespace sgcl::inline v1::encoding {
    namespace detail { using namespace sgcl::detail; }
    // What went wrong in the input of a format of the encoding module. One
    // list for every format, so that a program handling the errors of JSON,
    // CSV and base64 learns one set of names; a format uses the codes that
    // mean something for it and no other. The values start at 1: an
    // error_code of 0 is success, and a code of this list travels as an
    // error_code inside an io::error when a decoder is read as a stream.
    enum class SGCL_TYPE_VISIBLE errc : uint8_t {
        syntax = 1,             // a character the grammar does not allow here
        unexpected_end,         // the input ends in the middle of a value
        invalid_character,      // a byte outside the alphabet (base64, hex, ...)
        invalid_utf8,
        invalid_escape,         // \x in JSON, &#xD800; in XML
        depth_limit,
        duplicate_key,
        out_of_range,           // 1e400, 300 read into an uint8_t, a varint past 64 bits
        type_mismatch,          // "abc" where the field is a number
        missing_field,          // a field marked required() is absent
        unknown_field,          // only with options.reject_unknown_fields
        unsupported_value,      // NaN when writing, a cycle in a graph
        field_count,            // CSV: a row with more or fewer fields than the first
        mismatched_tag,         // XML: </b> after <a>
        undefined_entity,       // XML: &nbsp; with no DTD to define it
        unsupported_encoding,   // XML: encoding="Shift_JIS"
        io,                     // the source or the sink failed: io_error() says how
        limit_exceeded,         // a limit of the reading passed: a mail's head, its parts
        invalid_value           // a value outside its field's constraints (min, max, length, pattern, one_of)
    };

    namespace detail {
        class EncodingCategory
        : public std::error_category {
        public:
            const char* name() const noexcept override {
                return "encoding";
            }

            SGCL_API std::string message(int c) const noexcept override;
        };
    }

    SGCL_API const std::error_category& encoding_category() noexcept;

    inline error_code make_error_code(errc e) noexcept {
        return error_code(static_cast<int>(e), encoding_category());
    }
}

template<>
struct std::is_error_code_enum<sgcl::encoding::errc> : std::true_type {};

namespace sgcl::inline v1::encoding {
    namespace detail {
        using namespace sgcl::detail;

        struct ErrorAccess;
    }

    // The error of every format of the module, one type under each
    // format's name (base64::error, pem::error, later json::error and
    // csv::error): the code, the byte of the input where it was found,
    // the line and the column when the format has lines, the path inside
    // the structure when it has one, and the error of the stream when the
    // input came from one and that failed. A value: copied, compared,
    // held in an expected.
    //
    // A position costs nothing until something fails. The offset is what
    // a decoder has anyway; the line and the column are counted from the
    // text after the fact, on the path of the error alone (locate), so
    // that a decoding that succeeds never counts a line ending. An error
    // that did not come from an input text has no place at all: a value
    // written, a tree read into a type, a mistake of the calls to an
    // xml::writer, a file of load or save that does not open, read or
    // write. Its message is the path and the words.
    class SGCL_TYPE_VISIBLE error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        error() noexcept = default;

        // The code at the offset; the detail, when given, is what
        // message() says in place of the code's own words ("invalid
        // character '*'", "expected a number, found a string")
        SGCL_INLINE_HOT error(errc code, uint64_t offset, const string& detail = {}) noexcept
        : _code(code), _offset(offset), _detail(detail) {
        }

        // The source or the sink failed at the offset
        SGCL_INLINE_HOT error(const io::error& e, uint64_t offset) noexcept
        : _code(errc::io), _offset(offset), _io(e) {
        }

        SGCL_INLINE_HOT errc code() const noexcept {
            return _code;
        }

        // Bytes from the start of the input; 0 when the error did not come
        // from an input text
        SGCL_INLINE_HOT uint64_t offset() const noexcept {
            return _offset;
        }

        // From 1; 0 when the format has no lines (base64) or the input
        // was not text in memory
        SGCL_INLINE_HOT uint32_t line() const noexcept {
            return _line;
        }

        // From 1, in code points: the column a reader counts, not the
        // byte (which offset() gives)
        SGCL_INLINE_HOT uint32_t column() const noexcept {
            return _column;
        }

        // Where in the structure: "/users/3/age" (a JSON Pointer),
        // "/catalog/book[2]/@id" (XML); empty where it does not apply
        SGCL_INLINE_HOT const string& path() const noexcept {
            return _path;
        }

        SGCL_INLINE_HOT const optional<io::error>& io_error() const noexcept {
            return _io;
        }

        // "offset 17: invalid character '*'", "3:14: expected a number",
        // "3:14 /users/3/age: type mismatch"; with no place in a text
        // "/users/3/age: type mismatch", "input/output error: open
        // cfg.json: No such file or directory"
        SGCL_API string message() const noexcept;

        // The line and the column of offset() in the text the input was:
        // counted now, on the error's path, and never on the good one
        SGCL_INLINE_HOT error& locate(string_view text) noexcept {
            auto p = detail::position_of(text, _offset);
            _line = p.line;
            _column = p.column;
            return *this;
        }

        SGCL_INLINE_HOT error& set_position(uint32_t line, uint32_t column) noexcept {
            _line = line;
            _column = column;
            return *this;
        }

        SGCL_INLINE_HOT error& set_path(const string& path) noexcept {
            _path = path;
            return *this;
        }

        // Everything it says: the code, the place, the words and the
        // stream's error (by its code, as io::error compares)
        SGCL_INLINE_HOT friend bool operator==(const error& a, const error& b) noexcept {
            return a._code == b._code && a._no_place == b._no_place && a._offset == b._offset && a._line == b._line
                && a._column == b._column && a._path == b._path && a._detail == b._detail && a._io == b._io;
        }

    private:
        friend struct detail::ErrorAccess;

        errc _code = errc::syntax;
        bool _no_place = false;   // not from an input text: a value written, a tree read, a file
        uint32_t _line = 0;
        uint32_t _column = 0;
        uint64_t _offset = 0;
        string _detail;
        string _path;
        optional<io::error> _io;
    };

    namespace detail {
        // The formats' door to what error has no public setter for
        struct ErrorAccess {
            // The error moved to another offset of the input: what an error
            // of a translation of the text says of the text itself
            SGCL_INLINE_HOT static error& move_to(error& e, uint64_t offset) noexcept {
                e._offset = offset;
                return e;
            }

            // An error that did not come from an input text: no offset,
            // line or column, none in its message
            SGCL_INLINE_HOT static error& without_place(error& e) noexcept {
                e._no_place = true;
                e._offset = 0;
                e._line = 0;
                e._column = 0;
                return e;
            }
        };

        // The error as a stream reports it: a decoder read through
        // io::reader fails with an io::error of the encoding category
        // ("decode base64: invalid character"), the one of its source
        // passed on as it was
        SGCL_API io::error to_io_error(const error& e, const char* format) noexcept;

        // A byte as a message shows it: 'x' when it is printable ASCII,
        // 0xNN otherwise
        SGCL_API std::string quoted_byte(uint8_t b) noexcept;
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::encoding::error) == 80);
    static_assert(alignof(sgcl::encoding::error) == 8);
}
#endif
// ABI layout end
