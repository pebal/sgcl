//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/core/detail/byte_class.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/net/http/headers.h>
#include <sgcl/net/url.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/string.h>
#include <src/core/detail/text_simd.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

// The parser of HTTP/1.1 (RFC 9112), pure: bytes in, a head or "not yet"
// or the status to refuse it with out. It knows nothing of sockets, so the
// rules are tested by vectors and a mutator, without a network.
//
// The rules against request smuggling, each where it is applied:
//
//   - the start line: one SP between the parts, a method that is a token,
//     a target without whitespace or controls in one of the four forms,
//     the version exactly HTTP/1.0 or HTTP/1.1 (another HTTP/x.y is 505,
//     anything else 400);
//   - the fields: a bare CR anywhere is 400; a bare LF ends a line (RFC
//     9112 §2.2 allows it, as Go and nginx do); whitespace between a name
//     and its colon, whitespace before the first field and obs-fold are
//     400; a name is a token; a value has no NUL, CR, LF or control but
//     HTAB (bytes 0x80 to 0xFF, obs-text, are let through);
//   - the framing of a request: Transfer-Encoding with Content-Length is
//     400 (RFC 9112 §6.3 lets a server take TE, a proxy in front may have
//     taken CL); a Transfer-Encoding other than exactly "chunked" is 501,
//     "chunked" twice 400, TE in an HTTP/1.0 request 400; a Content-Length
//     is 1*DIGIT with no sign or space, at most 2^63 - 1, and several of
//     them (fields or list items) must agree; none of the two is a body
//     of 0;
//   - chunked: a size of hex digits only, bounded; extensions by the
//     grammar, the line at most 4 KB; strictly CRLF after the size line
//     and after the data; trailers parsed as fields, with no framing field
//     (Content-Length, Transfer-Encoding, Host, Trailer) among them;
//   - Host: an HTTP/1.1 request without one, or with two, is 400, and the
//     value must be an authority (host and port).
//
// After any error of framing the connection is closed: where the next
// request would begin is no longer known.
namespace sgcl::inline v1::net::http::detail {
    namespace text_simd = sgcl::detail::text_simd;
    // The interim responses (1xx but 101) a client takes before the final
    // one, HTTP/1.1's and each HTTP/2 stream's; one more is
    // malformed_response (Go: max1xxResponses, 5)
    inline constexpr int Max1xx = 5;

    // The framing of a body. A word wide, as is BodyFraming whole: a
    // struct copied into a managed object carries its padding along, and
    // stale bytes of the stack there read as a pointer to the collector's
    // debug check of rule 2
    enum class Framing : uint64_t {
        none,           // no body: a request without CL and TE, a response to HEAD, 1xx, 204, 304
        length,         // Content-Length
        chunked,        // Transfer-Encoding: chunked
        until_close     // a response with neither: the body ends with the connection
    };

    struct BodyFraming {
        Framing kind = Framing::none;
        uint64_t length = 0;
    };

    // A number that may be absent, set into a managed object: emplace and
    // reset, never the assignment of an optional made on the stack, whose
    // payload (uninitialized when empty) the trivial copy would carry in
    SGCL_INLINE_HOT void set_optional(optional<uint64_t>& to, const optional<uint64_t>& from) noexcept {
        if (from) {
            to.emplace(*from);
        } else {
            to.reset();
        }
    }

    // The bytes of the start line and the fields, as offsets into the head
    struct RequestLine {
        size_t method_at = 0, method_size = 0;
        size_t target_at = 0, target_size = 0;
        int minor = 1;              // HTTP/1.x
    };

    struct StatusLine {
        int minor = 1;
        int status = 0;
        size_t reason_at = 0, reason_size = 0;
    };

    // Where the head ends in [p, p + n): the offset just past the empty
    // line that ends it, 0 when the bytes hold no whole head yet. `from`
    // is where the last search stopped (a byte before, since a line end
    // may be cut between two reads), so a head read in pieces is scanned
    // once.
    SGCL_API size_t find_head_end(const char* p, size_t n, size_t from = 0) noexcept;

    // A test hook: told (from, n) at each find_head_end, the bytes a search
    // is given, so that a test counts a reader's work; null in a program,
    // one relaxed load a search (DESIGN 1628)
    SGCL_API extern constinit std::atomic<void (*)(size_t, size_t)> head_search_test_hook;

    // Where the search is to go on after a failed one over n bytes
    SGCL_INLINE_HOT size_t head_search_resume(size_t n) noexcept {
        return n >= 2 ? n - 2 : 0;
    }

    // Empty lines before a request line, which RFC 9112 §2.2 says a
    // server should skip (a client that ended a body with an extra CRLF):
    // how many bytes of them there are at the front
    SGCL_API size_t leading_empty_lines(const char* p, size_t n) noexcept;

    // The next line of [at, end): its end without the terminator, and
    // where the one after it begins; false for a bare CR in it (or, when
    // strict, a line ending in a bare LF) or no terminator
    inline bool next_line(std::string_view s, size_t at, size_t& line_end, size_t& next, bool strict) noexcept {
        auto nl = s.find('\n', at);
        if (nl == std::string_view::npos) {
            return false;
        }
        size_t e = nl;
        if (e > at && s[e - 1] == '\r') {
            --e;
        } else if (strict) {
            return false;
        }
        for (size_t i = at; i < e; ++i) {
            if (s[i] == '\r') {
                return false;
            }
        }
        line_end = e;
        next = nl + 1;
        return true;
    }

    // The bytes that stop the scan of a field line: the controls but HTAB
    // (CR and LF among them), DEL and ':'. A valid line stops at its colon
    // (and at a colon of its value), then at its CR and LF; any other stop
    // is a byte no field may hold
    SGCL_INLINE_HOT bool field_stop(uint8_t b) noexcept {
        return (b < 0x20 && b != '\t') || b == 0x7F || b == ':';
    }

#if defined(SGCL_TEXT_SIMD)
    SGCL_INLINE_HOT text_simd::Bytes16 field_stops(text_simd::Bytes16 v) noexcept {
        return v.below(0x20).but_not(v.eq('\t')) | v.eq(0x7F) | v.eq(':');
    }
#endif

    // tchar as 256 bits: a name checked a byte at a time without branches
    inline constexpr sgcl::detail::ByteClass TokenChars = [] {
        sgcl::detail::ByteClass c;
        for (unsigned b = 0; b < 256; ++b) {
            if (token_char(uint8_t(b))) {
                c.add(uint8_t(b));
            }
        }
        c.finish();
        return c;
    }();

    SGCL_INLINE_HOT bool token_run(const char* p, const char* end) noexcept {
        bool ok = p != end;
        for (; p != end; ++p) {
            ok &= TokenChars.contains(uint8_t(*p));
        }
        return ok;
    }

    // The field lines of s from `at` to the empty line that ends them,
    // added to h as slices of s: 0, or the status to refuse them with.
    // One pass: a mask of the stop bytes (field_stop) over 64 bytes at a
    // time, kept across the lines, finds each line's colon and end and
    // every byte a name or a value may not hold; only a name's bytes are
    // looked at one by one (tchar is not a range)
    inline int parse_fields(const string& s, size_t at, headers& h, bool strict, size_t& end) noexcept {
        auto v = s.as_string_view();
        const char* const base = v.data();
        const char* const last = base + v.size();
        // room for a field a line, made once: the lines counted first (the
        // empty one that ends them among them), so that the list does not
        // grow a field at a time through four buffers
        const size_t lines = text_simd::count_of(base + at, last, text_simd::small_set('\n'));
        if (lines > 1) {
            auto& fields = HeadersAccess::fields(h);
            fields.reserve(fields.size() + lines - 1);
        }
#if defined(SGCL_TEXT_SIMD)
        text_simd::BlockScanner stops(base + at, last, [](text_simd::Bytes16 b) { return field_stops(b); },
                                      [](uint8_t b) { return field_stop(b); });
#else
        text_simd::BlockScanner stops(base + at, last, nullptr, [](uint8_t b) { return field_stop(b); });
#endif
        const char* line = base + at;
        for (;;) {
            const char* q = stops.next();
            if (q == last) {
                return 400;   // no line end
            }
            if (*q != ':') {
                // the empty line that ends the fields, or a line without a
                // colon, a bare CR or a control in a name: 400
                if (q == line && *q == '\r' && q + 1 != last && q[1] == '\n') {
                    end = size_t(q + 2 - base);
                    return 0;
                }
                if (q == line && *q == '\n' && !strict) {
                    end = size_t(q + 1 - base);
                    return 0;
                }
                return 400;
            }
            // a name is a token: no whitespace before it or before the colon
            // (obs-fold and a leading SP or HTAB among them)
            if (!token_run(line, q)) {
                return 400;
            }
            const char* colon = q;
            do {
                q = stops.next();
            } while (q != last && *q == ':');
            const char* e = q;
            const char* next;
            if (q == last) {
                return 400;
            }
            if (*q == '\r' && q + 1 != last && q[1] == '\n') {
                next = stops.next() + 1;   // the LF at q + 1, the next stop
            } else if (*q == '\n' && !strict) {
                next = q + 1;
            } else {
                return 400;   // a bare CR, a control in the value, a bare LF when strict
            }
            const char* vb = colon + 1;
            while (vb < e && (*vb == ' ' || *vb == '\t')) {
                ++vb;
            }
            while (e > vb && (e[-1] == ' ' || e[-1] == '\t')) {
                --e;
            }
            HeadersAccess::add(h, s.as_slice(size_t(line - base), size_t(colon - line)),
                               s.as_slice(size_t(vb - base), size_t(e - vb)));
            line = next;
        }
    }

    // "HTTP/1.0", "HTTP/1.1": the minor; -1 for another HTTP/x.y (505),
    // -2 for anything else (400)
    SGCL_INLINE_HOT int parse_version(std::string_view v) noexcept {
        if (v.size() != 8 || v.substr(0, 5) != "HTTP/" || v[6] != '.' || v[5] < '0' || v[5] > '9' || v[7] < '0' || v[7] > '9') {
            return -2;
        }
        if (v[5] == '1' && (v[7] == '0' || v[7] == '1')) {
            return v[7] - '0';
        }
        return -1;
    }

    // A request head: the request line and the fields. 0, or the status
    SGCL_API int parse_request_head(const string& s, RequestLine& line, headers& h) noexcept;

    // A response head. 0, or 1 for a head that breaks RFC 9112
    SGCL_API int parse_response_head(const string& s, StatusLine& line, headers& h) noexcept;

    // Every Content-Length of h, fields and list items, must be 1*DIGIT and
    // agree: the value, or nullopt when there is none; false when they break it
    inline bool content_length(const headers& h, optional<uint64_t>& out) noexcept {
        out = nullopt;
        for (auto& f : HeadersAccess::fields(h)) {
            if (!iequal(f.first.as_string_view(), "content-length")) {
                continue;
            }
            std::string_view v = f.second.as_string_view();
            for (;;) {
                auto comma = v.find(',');
                auto item = trim_ows(v.substr(0, comma));
                if (item.size() > 19) {
                    // 1*DIGIT: leading zeros are digits but not of the
                    // number's 19 (a value of nothing but zeros is 0)
                    const size_t zeros = item.find_first_not_of('0');
                    item.remove_prefix(zeros == std::string_view::npos ? item.size() - 1 : zeros);
                }
                if (item.empty() || item.size() > 19) {
                    return false;
                }
                uint64_t n = 0;
                for (char c : item) {
                    if (c < '0' || c > '9') {
                        return false;
                    }
                    n = n * 10 + uint64_t(c - '0');
                }
                if (n > uint64_t(std::numeric_limits<int64_t>::max())) {
                    return false;
                }
                if (out && *out != n) {
                    return false;
                }
                out = n;
                if (comma == std::string_view::npos) {
                    break;
                }
                v.remove_prefix(comma + 1);
            }
        }
        return true;
    }

    // The codings of every Transfer-Encoding of h: 0 when there is none,
    // 1 for exactly "chunked", 400 for chunked twice or no coding at all,
    // 501 for anything else
    SGCL_API int transfer_encoding(const headers& h) noexcept;

    // The framing of a request's body (RFC 9112 §6.3): 0, or the status
    SGCL_API int request_framing(const headers& h, int minor, BodyFraming& out) noexcept;

    // The framing of a response's body (RFC 9112 §6.3), the same rules a
    // request is held to; false for a response that breaks them
    SGCL_API bool response_framing(const headers& h, int status, bool head_request, BodyFraming& out) noexcept;

    // The value of Host (RFC 9110 §7.2): uri-host [":" port], where the
    // host is an IP literal in brackets or a reg-name (unreserved,
    // sub-delims, %XX), possibly empty
    SGCL_API bool valid_host(std::string_view v) noexcept;

    // The decoder of chunked (RFC 9112 §7.1) as a state machine over the
    // bytes given it, so that a body cut anywhere, a byte at a time, reads
    // the same. step() takes what it can of `in`: the size lines, the
    // CRLFs and the trailers are consumed and kept in the decoder, the
    // data is handed back as a span of `in` (at most `room` bytes of it).
    class ChunkedDecoder {
    public:
        static constexpr size_t MaxLine = 4096;
        static constexpr uint64_t MaxExcess = 16 * 1024;   // the framing's bytes past what the data forgives (_count_excess)

        struct Step {
            size_t consumed = 0;        // bytes of in taken
            size_t data_at = 0;         // the data among them
            size_t data_size = 0;
            bool done = false;          // the last chunk and the trailers read
            int error = 0;              // 400: the framing is broken
        };

        SGCL_INLINE_HOT explicit ChunkedDecoder(size_t max_trailer = 32 * 1024) noexcept
        : _max_trailer(max_trailer) {
        }

        Step step(std::string_view in, size_t room) noexcept {
            Step r;
            size_t i = 0;
            while (i < in.size() && !r.done && !r.error) {
                switch (_state) {
                    case State::size_line: {
                        auto nl = in.find('\n', i);
                        size_t take = (nl == std::string_view::npos ? in.size() : nl + 1) - i;
                        if (_line.size() + take > MaxLine) {
                            r.error = 400;
                            break;
                        }
                        _line.append(in.substr(i, take));
                        i += take;
                        if (nl == std::string_view::npos) {
                            break;
                        }
                        if (!_size_line() || !_count_excess()) {
                            r.error = 400;
                            break;
                        }
                        _line.clear();
                        _state = _remaining ? State::data : State::trailers;
                        break;
                    }
                    case State::data: {
                        if (r.data_size) {
                            // one span a step: the caller copies it out first
                            r.consumed = i;
                            return r;
                        }
                        size_t n = size_t(std::min<uint64_t>(_remaining, std::min(in.size() - i, room)));
                        if (n == 0) {
                            r.consumed = i;
                            return r;
                        }
                        r.data_at = i;
                        r.data_size = n;
                        i += n;
                        _remaining -= n;
                        if (_remaining == 0) {
                            _state = State::data_cr;
                        }
                        break;
                    }
                    case State::data_cr:
                        if (in[i] != '\r') {
                            r.error = 400;
                            break;
                        }
                        ++i;
                        _state = State::data_lf;
                        break;
                    case State::data_lf:
                        if (in[i] != '\n') {
                            r.error = 400;
                            break;
                        }
                        ++i;
                        _state = State::size_line;
                        break;
                    case State::trailers: {
                        // the trailer section, to the empty line, strictly CRLF
                        size_t was = _trailer.size();
                        auto nl = in.find('\n', i);
                        size_t take = (nl == std::string_view::npos ? in.size() : nl + 1) - i;
                        if (was + take > _max_trailer) {
                            r.error = 400;
                            break;
                        }
                        _trailer.append(in.substr(i, take));
                        i += take;
                        if (nl == std::string_view::npos) {
                            break;
                        }
                        // a whole line came: the empty one ends the section
                        size_t line_start = _trailer.rfind('\n', _trailer.size() - 2);
                        line_start = line_start == std::string::npos ? 0 : line_start + 1;
                        if (_trailer.size() - line_start == 2 && _trailer[line_start] == '\r') {
                            if (!_parse_trailers()) {
                                r.error = 400;
                                break;
                            }
                            _state = State::done;
                            r.done = true;
                        } else if (_trailer.size() - line_start < 2 || _trailer[_trailer.size() - 2] != '\r') {
                            r.error = 400;   // a bare LF
                        }
                        break;
                    }
                    case State::done:
                        r.done = true;
                        break;
                }
            }
            if (_state == State::done) {
                r.done = true;
            }
            r.consumed = i;
            return r;
        }

        SGCL_INLINE_HOT bool done() const noexcept {
            return _state == State::done;
        }

        // The data of the current chunk still to come past the bytes given
        // so far: a reader whose buffer is empty takes it straight from its
        // source into the caller's memory, then tells data_taken (no copy
        // through the buffer, reads of the caller's size)
        SGCL_INLINE_HOT uint64_t data_left() const noexcept {
            return _state == State::data ? _remaining : 0;
        }

        SGCL_INLINE_HOT void data_taken(size_t n) noexcept {
            _remaining -= n;
            if (_remaining == 0) {
                _state = State::data_cr;
            }
        }

        SGCL_INLINE_HOT const headers& trailers() const noexcept {
            return _trailers;
        }

    private:
        enum class State : uint8_t {
            size_line, data, data_cr, data_lf, trailers, done
        };

        // chunk-size [ chunk-ext ] CRLF, the line in _line with its CRLF
        bool _size_line() noexcept {
            std::string_view v(_line);
            if (v.size() < 2 || v[v.size() - 2] != '\r') {
                return false;
            }
            v.remove_suffix(2);
            size_t i = 0;
            uint64_t size = 0;
            size_t digits = 0;
            while (i < v.size()) {
                int d = net::detail::url_hex(uint8_t(v[i]));
                if (d < 0) {
                    break;
                }
                if (size >> 59) {
                    return false;   // past 2^63
                }
                size = size * 16 + uint64_t(d);
                ++digits;
                ++i;
            }
            if (!digits) {
                return false;
            }
            // chunk-ext = *( BWS ";" BWS ext-name [ BWS "=" BWS ext-val ] )
            auto ows = [&] {
                while (i < v.size() && (v[i] == ' ' || v[i] == '\t')) {
                    ++i;
                }
            };
            auto token = [&] {
                size_t from = i;
                while (i < v.size() && token_char(uint8_t(v[i]))) {
                    ++i;
                }
                return i > from;
            };
            while (i < v.size()) {
                ows();
                if (i >= v.size() || v[i] != ';') {
                    return false;
                }
                ++i;
                ows();
                if (!token()) {
                    return false;
                }
                ows();
                if (i < v.size() && v[i] == '=') {
                    ++i;
                    ows();
                    if (i < v.size() && v[i] == '"') {
                        ++i;
                        bool closed = false;
                        while (i < v.size()) {
                            uint8_t c = uint8_t(v[i]);
                            if (c == '"') {
                                closed = true;
                                ++i;
                                break;
                            }
                            if (c == '\\') {
                                if (i + 1 >= v.size() || !field_value_char(uint8_t(v[i + 1]))) {
                                    return false;
                                }
                                i += 2;
                                continue;
                            }
                            if (!field_value_char(c)) {
                                return false;
                            }
                            ++i;
                        }
                        if (!closed) {
                            return false;
                        }
                    } else if (!token()) {
                        return false;
                    }
                }
            }
            _remaining = size;
            return true;
        }

        // The bytes of the framing against the data (Go's rule, CVE-2023-39326):
        // a size line and the CRLF after its data count, 16 bytes and twice
        // the chunk's size are forgiven; past MaxExcess of the rest, the body
        // is refused. One byte a chunk ("1\r\nX\r\n") passes; size lines of
        // 4 KB of extensions around a byte each, a hundred megabytes on the
        // wire for a body of a few kilobytes, do not
        bool _count_excess() noexcept {
            _excess += _line.size() + 2;
            const uint64_t forgiven = _remaining > (UINT64_MAX - 16) / 2 ? UINT64_MAX : 16 + 2 * _remaining;
            _excess = _excess > forgiven ? _excess - forgiven : 0;
            return _excess <= MaxExcess;
        }

        bool _parse_trailers() noexcept {
            // the section ends in the empty line: fields as a head's, then
            // no framing field among them
            if (_trailer == "\r\n") {
                return true;
            }
            auto s = string(std::string_view(_trailer));
            size_t end;
            if (parse_fields(s, 0, _trailers, true, end)) {
                return false;
            }
            for (auto& f : HeadersAccess::fields(_trailers)) {
                auto n = f.first.as_string_view();
                if (iequal(n, "content-length") || iequal(n, "transfer-encoding") || iequal(n, "host") || iequal(n, "trailer")) {
                    return false;
                }
            }
            return true;
        }

        State _state = State::size_line;
        uint64_t _remaining = 0;
        uint64_t _excess = 0;
        std::string _line;
        std::string _trailer;
        headers _trailers;
        size_t _max_trailer;
    };

    // Everything a server checks of a request's head before a handler
    // sees it: the lines, the framing, Host. 0, or the status to refuse
    // it with (and close)
    SGCL_API int check_request_head(const string& head, RequestLine& line, headers& h, BodyFraming& framing) noexcept;
}
