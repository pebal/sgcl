//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/net/http/form.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>

#include <sgcl/net/http/form.h>
#include <sgcl/io/file.h>
#include <string>
#include <string_view>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {

        // A quoted parameter's text of Content-Disposition: a backslash
        // before '"' and '\' (a quoted-string, RFC 9110 §5.6.4, as Go and
        // curl write it), a control byte but HTAB percent-encoded (CR and
        // LF as the HTML standard has them, the others the same way), so
        // that no name ends the line or makes it a field no parser takes
        SGCL_API void quote_param(std::string& out, std::string_view v) noexcept;

        // What comes before a part's content: the delimiter (CRLF before
        // it but for the first part), the fields, the empty line
        SGCL_API std::string form_part_head(const FormState& f, size_t i) noexcept;

        // The close delimiter after the last part (or alone, for no part)
        SGCL_API std::string form_tail(const FormState& f) noexcept;

        // The body as a stream: each part's head from memory, a field's
        // text, a file's bytes read from it (opened when its part is
        // reached, closed at its end), exactly the size it had when the
        // body's length was taken: a file grown since gives that many, one
        // shrunk is io::errc::unexpected_eof
        class FormReader final : public io::mixin::reader<FormReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_INLINE_HOT FormReader(const tracked_ptr<FormState>& form, vector<uint64_t> sizes) noexcept
            : _form(form)
            , _sizes(std::move(sizes)) {
                _start(0);
            }

            SGCL_API expected<size_t, io::error> read(span<byte> out);

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

        private:
            enum class Phase : uint8_t { head, content, done };

            SGCL_API const FormPart& _part() const noexcept;

            SGCL_API bool _is_file() const noexcept;

            // part i's head next, or the tail after the last
            SGCL_API void _start(size_t i) noexcept;

            // the part's content begun: a field's text, a file's size
            SGCL_API void _content() noexcept;

            // what of a head, a field's text or the tail goes in, from done
            SGCL_API size_t _copy_text(span<byte> out, size_t done) noexcept;

            // after a read of a file: its error, the end of the file before
            // its size, or the part done when its size is in
            SGCL_API optional<expected<size_t, io::error>> _after_file_read(const expected<size_t, io::error>& n);

            tracked_ptr<FormState> _form;
            vector<uint64_t> _sizes;
            size_t _index = 0;
            Phase _phase = Phase::head;
            // plain: one part's head or the form's tail, a few lines (DESIGN 886)
            std::string _text;        // a head or the tail
            std::string_view _cur;    // what is being given: _text, or a field's text in the form
            size_t _at = 0;
            io::file _file;
            uint64_t _left = 0;
        };

        // 16 random bytes in hex: a boundary of 32 characters, which no
        // part's content is to hold (RFC 2046 §5.1.1: at most 70)
        SGCL_API string form_boundary() noexcept;
    }
}

namespace sgcl::inline v1::net::http {
    namespace detail {
        struct FormState {
            vector<FormPart> parts;
            string boundary;
        };
    }
}
