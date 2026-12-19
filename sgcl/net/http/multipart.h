//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/error.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/array.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

// A multipart body read as it comes (RFC 2046 §5.1, multipart/form-data of
// RFC 7578): its parts one after the other, each part's head parsed and
// its content read as a stream, nothing of the body held but a buffer of
// 32 KB, as Go's multipart.Reader.
namespace sgcl::inline v1::net::http {
    namespace detail {
        using namespace sgcl::detail;

        // The window over the body: two to a page
        inline constexpr size_t MultipartWindow = 32768;
        using MultipartBlock = array<byte, MultipartWindow>;

        // A transport padding after a boundary longer than this is not one
        inline constexpr size_t MultipartMaxPadding = 1024;

        // The value of a parameter: a token, or a quoted-string with its
        // backslashes taken out (RFC 9110 §5.6.4); `at` past it
        SGCL_API bool param_value(std::string_view v, size_t& at, std::string& out) noexcept;

        // RFC 8187's ext-value, UTF-8''%e2%82%ac.txt: the percent-decoded
        // text of a value in UTF-8 or US-ASCII; nullopt for another charset
        SGCL_API optional<std::string> ext_value(std::string_view v) noexcept;

        // The last element of a file's name, as Go's Part.FileName: the
        // part after the last '/' or '\', none for "." and ".."
        SGCL_API std::string_view base_name(std::string_view f) noexcept;

        // Content-Disposition's name and filename (filename* preferred):
        // `form-data; name="field"; filename="a.txt"`. Parameters past one
        // that cannot be read are not looked at, as Go's reader gives no
        // name for a field it cannot parse
        SGCL_API void parse_disposition(std::string_view v, string& name, string& filename) noexcept;

        // The reader's state: the window over the body, where the parse
        // is, the delimiter once the first boundary told the line ends
        enum class MultipartPhase : uint8_t { start, delimiter, head, content, done, failed };

        struct MultipartState;   // src/net/http/multipart_state.h (the library's alone)

        // What a step of the parse came to: more bytes wanted, or done
        // (its value or the state's error)
        enum class MultipartStep : uint8_t { more, done };

        SGCL_INLINE_HOT io::error multipart_error(errc e) noexcept {
            return net::detail::net_error(e, "multipart");
        }

        // A failure kept: every later step gives it
        SGCL_API MultipartStep multipart_fail(MultipartState& s, const io::error& e) noexcept;

        // What follows a boundary at w[from]: 2 the close delimiter ("--"),
        // 1 a boundary line (transport padding, then CRLF or LF), 0 not a
        // boundary (data, or a preamble's line), -1 not known yet; `line`
        // the bytes from `from` to the line's end
        SGCL_API int after_boundary(std::string_view w, size_t from, size_t& line, bool eof) noexcept;

        // The window's bytes moved to its front, room made for a read
        SGCL_API void multipart_compact(MultipartState& s) noexcept;

        // Phase start: the first boundary, "--" boundary at the body's
        // start or after a line break of the preamble; what it ends with
        // decides the delimiter's line break
        SGCL_API MultipartStep multipart_start(MultipartState& s) noexcept;

        // The next valid delimiter in the window from `from`: its place,
        // npos for none (`safe` then the bytes that are content for sure),
        // or `undecided` when one may be there and the bytes after it are
        // not in yet
        SGCL_API size_t find_delimiter(const MultipartState& s, std::string_view w, size_t& safe, bool& undecided, size_t& line, int& kind) noexcept;

        // Phase content, the content's bytes into out (0 at its end, the
        // delimiter then the next to read); or more wanted
        SGCL_API MultipartStep multipart_read(MultipartState& s, span<byte> out, size_t& got) noexcept;

        // Phase delimiter: the boundary line read (at the close delimiter
        // the end); then phase head
        SGCL_API MultipartStep multipart_delimiter(MultipartState& s, bool& finished) noexcept;

        SGCL_API MultipartStep multipart_skip(MultipartState& s) noexcept;

        // The values a request's form() keeps together, as Go's
        // ParseMultipartForm keeps 10 MB of them in memory
        inline constexpr size_t FormValuesMax = size_t(10) << 20;

        // The boundary of a multipart Content-Type (RFC 2046 §5.1.1: 1 to
        // 70 characters); not_multipart for another type, malformed_multipart
        // for none
        SGCL_API expected<string, errc> multipart_boundary(std::string_view v) noexcept;
    }

    // A multipart body read part by part, as it comes: multipart/form-data
    // of a request (request::multipart), or any multipart body over a
    // stream with its boundary. next() goes to the next part, past what
    // was left of the current one, and gives its head; the reads give that
    // part's content to its end, as a stream (io::copy of it to a file
    // holds 32 KB at a time). Go's multipart.Reader and its Part in one, as
    // compress::tar::reader is. A handle of one word: copies are the same
    // reader. The preamble before the first boundary and the epilogue
    // after the last are dropped; line breaks are CRLF, or LF alone when
    // the first boundary's line ends so (as Go reads them).
    class multipart_reader : public io::mixin::reader<multipart_reader> {
    public:
        using families = sgcl::families<io::family::reader>;

        // What a part's head says: Content-Disposition's name and filename
        // (its last element; filename* preferred), Content-Type as sent
        // (empty when none: text/plain by RFC 7578), and every field
        struct part {
            string name;
            string filename;
            string content_type;
            http::headers headers;
        };

        // How much a body may hold: parts (Go's default, 1000), and the
        // bytes of one part's head (at most the buffer's 32 KB). The body's
        // whole size is its stream's to bound: a request's is the server's
        // max_body_bytes
        struct limits {
            size_t max_parts = 1000;
            size_t max_header_bytes = 16384;
        };

        // No body: operator bool is false; every other operation throws
        // std::logic_error at the call, an async form before a task is made
        // (DESIGN 782)
        multipart_reader() noexcept = default;

        // The parts of body, delimited by boundary (the Content-Type's
        // boundary parameter)
        SGCL_INLINE_HOT multipart_reader(const io::reader& body, string_view boundary)
        : multipart_reader(body, boundary, limits()) {
        }

        SGCL_API multipart_reader(const io::reader& body, string_view boundary, const limits& l);

        // The next part's head, nullopt after the last; what was left of
        // the current part's content is read past
        // `next(...)` on this thread, `co_await async_next(...)` in a task
        SGCL_API expected<optional<part>, io::error> next() const;

        SGCL_API async::task<expected<optional<part>, io::error>> async_next() const;

        // The current part's content, at most buffer.size() bytes; 0 at its
        // end, and before the first part and after the last
        // `read(...)` on this thread, `co_await async_read(...)` in a task
        SGCL_API expected<size_t, io::error> read(span<byte> buffer) const;

        SGCL_API async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;

        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return (bool)_s;
        }

    private:
        using Phase = detail::MultipartPhase;
        using Step = detail::MultipartStep;

        SGCL_API static async::task<expected<optional<part>, io::error>> _co_next(tracked_ptr<detail::MultipartState> s) noexcept;

        SGCL_API static async::task<expected<size_t, io::error>> _co_read(tracked_ptr<detail::MultipartState> s, slice<byte> buffer) noexcept;

        // A step of next: the current part's rest read past, the boundary's
        // line, the head parsed
        SGCL_API static Step _step_next(detail::MultipartState& s, optional<part>& out) noexcept;

        // The head of a part: its fields up to the empty line, within the
        // limit of its bytes, through the HTTP field parser (no obs-fold)
        SGCL_API static Step _head(detail::MultipartState& s, optional<part>& out) noexcept;

        SGCL_API static Step _step_read(detail::MultipartState& s, span<byte> buffer, size_t& got) noexcept;

        SGCL_API static expected<optional<part>, io::error> _result(const detail::MultipartState& s, optional<part> p) noexcept;

        // More bytes into the window: the source's read; its end noted.
        // A step keeps far less than the window (a delimiter cut at its
        // end, a head within its limit), so there is always room
        SGCL_API static optional<io::error> _fill(detail::MultipartState& s);

        SGCL_API static async::task<optional<io::error>> _async_fill(tracked_ptr<detail::MultipartState> s) noexcept;

        SGCL_API static optional<io::error> _filled(detail::MultipartState& s, const expected<size_t, io::error>& n) noexcept;

        tracked_ptr<detail::MultipartState> _s;
    };

    namespace detail {
        // Phase content, read past to the delimiter: what is safe dropped
        SGCL_API MultipartStep multipart_skip(MultipartState& s) noexcept;
    }
}

// An empty reader: the forms of mixin::reader throw at the call, as its own
// operations do (DESIGN 782)
namespace sgcl::inline v1::io::detail {
    template<>
    struct EmptyHandle<net::http::multipart_reader> {
        static constexpr const char* name = "net::http::multipart_reader";
    };
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::net::http::multipart_reader) == 8);
    static_assert(alignof(sgcl::net::http::multipart_reader) == 8);
    static_assert(sizeof(sgcl::net::http::multipart_reader::part) == 48);
    static_assert(alignof(sgcl::net::http::multipart_reader::part) == 8);
    static_assert(sizeof(sgcl::net::http::multipart_reader::limits) == 16);
    static_assert(alignof(sgcl::net::http::multipart_reader::limits) == 8);
}
#endif
// ABI layout end
