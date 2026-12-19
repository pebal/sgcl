//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/net/http/multipart.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>
#include <sgcl/net/error.h>
#include <sgcl/net/http/headers.h>
#include <src/core/detail/text_simd.h>

#include <sgcl/net/http/multipart.h>
#include <sgcl/net/url.h>
#include <sgcl/encoding/mime.h>
#include <src/net/http/detail/parser.h>
#include <src/net/http/multipart_state.h>
#include <algorithm>

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::net::http {
    namespace detail {
        bool param_value(std::string_view v, size_t& at, std::string& out) noexcept {
            out.clear();
            if (at < v.size() && v[at] == '"') {
                for (++at; at < v.size(); ++at) {
                    char c = v[at];
                    if (c == '"') {
                        ++at;
                        return true;
                    }
                    if (c == '\\' && at + 1 < v.size()) {
                        c = v[++at];
                    }
                    out += c;
                }
                return false;   // no closing quote
            }
            while (at < v.size() && v[at] != ';' && v[at] != ' ' && v[at] != '\t') {
                out += v[at++];
            }
            return true;
        }

        optional<std::string> ext_value(std::string_view v) noexcept {
            auto q1 = v.find('\'');
            if (q1 == std::string_view::npos) {
                return nullopt;
            }
            auto q2 = v.find('\'', q1 + 1);
            if (q2 == std::string_view::npos) {
                return nullopt;
            }
            auto charset = v.substr(0, q1);
            if (!iequal(charset, "utf-8") && !iequal(charset, "us-ascii")) {
                return nullopt;
            }
            return net::detail::url_unescape(v.substr(q2 + 1));
        }

        std::string_view base_name(std::string_view f) noexcept {
            auto slash = f.find_last_of("/\\");
            if (slash != std::string_view::npos) {
                f.remove_prefix(slash + 1);
            }
            return f == "." || f == ".." ? std::string_view() : f;
        }

        void parse_disposition(std::string_view v, string& name, string& filename) noexcept {
            size_t at = v.find(';');
            std::string value;
            optional<std::string> plain_filename, ext_filename;
            optional<std::string> got_name;
            while (at != std::string_view::npos && at < v.size()) {
                ++at;   // past ';'
                while (at < v.size() && (v[at] == ' ' || v[at] == '\t')) {
                    ++at;
                }
                size_t eq = v.find('=', at);
                if (eq == std::string_view::npos) {
                    break;
                }
                std::string_view key = trim_ows(v.substr(at, eq - at));
                at = eq + 1;
                while (at < v.size() && (v[at] == ' ' || v[at] == '\t')) {
                    ++at;
                }
                if (!param_value(v, at, value)) {
                    break;
                }
                if (iequal(key, "name") && !got_name) {
                    got_name = value;
                } else if (iequal(key, "filename") && !plain_filename) {
                    plain_filename = value;
                } else if (iequal(key, "filename*") && !ext_filename) {
                    ext_filename = ext_value(value);
                }
                while (at < v.size() && v[at] != ';') {
                    ++at;
                }
            }
            name = got_name ? string(std::string_view(*got_name)) : string();
            const optional<std::string>& f = ext_filename ? ext_filename : plain_filename;
            filename = f ? string(base_name(*f)) : string();
        }

        MultipartStep multipart_fail(MultipartState& s, const io::error& e) noexcept {
            s.phase = MultipartState::Phase::failed;
            s.error = e;
            return MultipartStep::done;
        }

        int after_boundary(std::string_view w, size_t from, size_t& line, bool eof) noexcept {
            if (w.size() - from < 2) {
                if (w.size() - from == 1 && w[from] != '-' && w[from] != '\r' && w[from] != '\n' && w[from] != ' ' && w[from] != '\t') {
                    return 0;
                }
                return eof ? 0 : -1;
            }
            if (w[from] == '-' && w[from + 1] == '-') {
                line = 2;
                return 2;
            }
            size_t i = from;
            while (i < w.size() && (w[i] == ' ' || w[i] == '\t') && i - from <= MultipartMaxPadding) {
                ++i;
            }
            if (i - from > MultipartMaxPadding) {
                return 0;
            }
            if (i == w.size()) {
                return eof ? 0 : -1;
            }
            if (w[i] == '\n') {
                line = i + 1 - from;
                return 1;
            }
            if (w[i] == '\r') {
                if (i + 1 == w.size()) {
                    return eof ? 0 : -1;
                }
                if (w[i + 1] == '\n') {
                    line = i + 2 - from;
                    return 1;
                }
            }
            return 0;
        }

        void multipart_compact(MultipartState& s) noexcept {
            if (s.at == 0) {
                return;
            }
            size_t n = s.end - s.at;
            if (n) {
                sgcl::detail::move_bytes(s.block->data(), s.block->data() + s.at, n);
            }
            s.at = 0;
            s.end = n;
        }

        MultipartStep multipart_start(MultipartState& s) noexcept {
            const std::string dash = "--" + s.boundary;
            std::string_view w = s.window();
            size_t from = 0;
            for (;;) {
                size_t p = text_simd::find(w, dash, from);   // a prefilter of the first and last byte, 16 places a step
                if (p == std::string_view::npos) {
                    break;
                }
                if ((p ? w[p - 1] : s.before) != '\n') {
                    from = p + 1;   // inside a line of the preamble
                    continue;
                }
                size_t line = 0;
                int k = after_boundary(w, p + dash.size(), line, s.eof);
                if (k < 0) {
                    if (p) {
                        s.before = w[p - 1];
                        s.at += p;   // kept from the boundary
                    }
                    return MultipartStep::more;
                }
                if (k == 0) {
                    from = p + 1;
                    continue;
                }
                bool crlf = k == 2 || (line >= 2 && w[p + dash.size() + line - 2] == '\r');
                s.delimiter = (crlf ? "\r\n--" : "\n--") + s.boundary;
                s.at += p;
                s.match = dash.size();
                s.phase = MultipartState::Phase::delimiter;
                return MultipartStep::done;
            }
            if (s.eof) {
                return multipart_fail(s, multipart_error(errc::malformed_multipart));   // no boundary
            }
            // none here: the preamble dropped, the tail where a boundary may
            // begin kept, and the byte before it noted
            size_t keep = std::min(w.size(), dash.size());
            if (w.size() > keep) {
                s.before = w[w.size() - keep - 1];
                s.at = s.end - keep;
            }
            return MultipartStep::more;
        }

        size_t find_delimiter(const MultipartState& s, std::string_view w, size_t& safe, bool& undecided, size_t& line, int& kind) noexcept {
            undecided = false;
            const size_t dl = s.delimiter.size();
            size_t from = 0;
            for (;;) {
                size_t p = text_simd::find(w, s.delimiter, from);
                if (p == std::string_view::npos) {
                    // a delimiter cut at the window's end is kept back
                    size_t tail = std::min(w.size(), dl - 1);
                    size_t q = w.size() - tail;
                    for (; q < w.size(); ++q) {
                        if (w[q] == s.delimiter[0] && s.delimiter.compare(0, w.size() - q, w.substr(q)) == 0) {
                            break;
                        }
                    }
                    safe = s.eof ? w.size() : q;
                    return std::string_view::npos;
                }
                int k = after_boundary(w, p + dl, line, s.eof);
                if (k < 0) {
                    safe = p;
                    undecided = true;
                    return std::string_view::npos;
                }
                if (k > 0) {
                    kind = k;
                    safe = p;
                    return p;
                }
                from = p + 1;   // the boundary's text inside the content
            }
        }

        MultipartStep multipart_read(MultipartState& s, span<byte> out, size_t& got) noexcept {
            got = 0;
            std::string_view w = s.window();
            size_t safe = 0, line = 0;
            bool undecided = false;
            int kind = 0;
            size_t p = find_delimiter(s, w, safe, undecided, line, kind);
            if (p == 0) {
                s.match = s.delimiter.size();
                s.phase = MultipartState::Phase::delimiter;
                return MultipartStep::done;   // the content's end
            }
            if (safe == 0) {
                if (s.eof) {
                    return multipart_fail(s, io::error(io::errc::unexpected_eof, "multipart"));   // no close delimiter
                }
                return MultipartStep::more;
            }
            got = std::min(safe, out.size());
            sgcl::detail::copy_bytes(out.data(), w.data(), got);
            s.at += got;
            return MultipartStep::done;
        }

        MultipartStep multipart_delimiter(MultipartState& s, bool& finished) noexcept {
            finished = false;
            std::string_view w = s.window();
            size_t line = 0;
            int k = after_boundary(w, s.match, line, s.eof);
            if (k < 0) {
                if (w.size() >= MultipartMaxPadding + s.match + 2) {
                    return multipart_fail(s, multipart_error(errc::malformed_multipart));
                }
                return s.eof ? multipart_fail(s, io::error(io::errc::unexpected_eof, "multipart")) : MultipartStep::more;
            }
            if (k == 0) {
                return multipart_fail(s, multipart_error(errc::malformed_multipart));
            }
            if (k == 2) {
                s.phase = MultipartState::Phase::done;   // the epilogue is not read
                finished = true;
                return MultipartStep::done;
            }
            s.at += s.match + line;
            s.phase = MultipartState::Phase::head;
            s.head_searched = 0;
            return MultipartStep::done;
        }

        expected<string, errc> multipart_boundary(std::string_view v) noexcept {
            const string type = encoding::mime::essence_of(string(v));
            if (type.size() <= 10 || type.as_string_view().substr(0, 10) != "multipart/") {
                return unexpected(errc::not_multipart);
            }
            size_t at = v.find(';');
            std::string value;
            while (at != std::string_view::npos && at < v.size()) {
                ++at;
                while (at < v.size() && (v[at] == ' ' || v[at] == '\t')) {
                    ++at;
                }
                size_t eq = v.find('=', at);
                if (eq == std::string_view::npos) {
                    break;
                }
                std::string_view key = trim_ows(v.substr(at, eq - at));
                at = eq + 1;
                while (at < v.size() && (v[at] == ' ' || v[at] == '\t')) {
                    ++at;
                }
                if (!param_value(v, at, value)) {
                    break;
                }
                if (iequal(key, "boundary")) {
                    if (value.empty() || value.size() > 70) {
                        break;
                    }
                    return string(std::string_view(value));
                }
                while (at < v.size() && v[at] != ';') {
                    ++at;
                }
            }
            return unexpected(errc::malformed_multipart);
        }
    }

    multipart_reader::multipart_reader(const io::reader& body, string_view boundary, const limits& l)
    : _s(((void)io::detail::kept(body, "net::http::multipart_reader", "reader"), make_tracked<detail::MultipartState>())) {   // an empty body refused before the state is made (DESIGN 782)
        _s->source = body;
        _s->boundary = std::string(boundary);
        _s->max_parts = l.max_parts;
        _s->max_header_bytes = std::min(l.max_header_bytes, detail::MultipartWindow - 1);
        _s->block = make_tracked<detail::MultipartBlock>();
        if (_s->boundary.empty() || _s->boundary.size() > 70) {
            (void)detail::multipart_fail(*_s, detail::multipart_error(errc::malformed_multipart));   // RFC 2046: 1 to 70 characters
        }
    }

    auto multipart_reader::next() const -> expected<optional<part>, io::error> {
        detail::MultipartState& s = *io::detail::held(_s, "net::http::multipart_reader");
        for (;;) {
            optional<part> p;
            if (_step_next(s, p) == detail::MultipartStep::done) {
                return _result(s, std::move(p));
            }
            if (auto e = _fill(s)) {
                return unexpected(*e);
            }
        }
    }

    auto multipart_reader::read(span<byte> buffer) const -> expected<size_t, io::error> {
        detail::MultipartState& s = *io::detail::held(_s, "net::http::multipart_reader");
        for (;;) {
            size_t got = 0;
            if (_step_read(s, buffer, got) == detail::MultipartStep::done) {
                if (s.phase == detail::MultipartPhase::failed) {
                    return unexpected(*s.error);
                }
                return got;
            }
            if (auto e = _fill(s)) {
                return unexpected(*e);
            }
        }
    }

    auto multipart_reader::_co_read(tracked_ptr<detail::MultipartState> s, slice<byte> buffer) noexcept -> async::task<expected<size_t, io::error>> {
        for (;;) {
            size_t got = 0;
            if (_step_read(*s, buffer, got) == Step::done) {
                if (s->phase == Phase::failed) {
                    co_return unexpected(*s->error);
                }
                co_return got;
            }
            if (auto e = co_await _async_fill(s)) {
                co_return unexpected(*e);
            }
        }
    }

    auto multipart_reader::_step_next(detail::MultipartState& s, optional<part>& out) noexcept -> Step {
        for (;;) {
            switch (s.phase) {
                case Phase::failed:
                case Phase::done:
                    return Step::done;
                case Phase::start:
                    if (detail::multipart_start(s) == Step::more) {
                        return Step::more;
                    }
                    break;
                case Phase::content:
                    if (detail::multipart_skip(s) == Step::more) {
                        return Step::more;
                    }
                    break;
                case Phase::delimiter: {
                    bool finished = false;
                    if (detail::multipart_delimiter(s, finished) == Step::more) {
                        return Step::more;
                    }
                    break;
                }
                case Phase::head:
                    return _head(s, out);
            }
        }
    }

    auto multipart_reader::_head(detail::MultipartState& s, optional<part>& out) noexcept -> Step {
        std::string_view w = s.window();
        size_t end = 0;
        if (!w.empty() && w[0] == '\n') {
            end = 1;
        } else if (w.size() >= 2 && w[0] == '\r' && w[1] == '\n') {
            end = 2;
        } else {
            // on from where the last fill's search stopped: the window's
            // bytes stay in place from `at` across a fill (multipart_compact
            // moves them whole), so the search is linear in the head, each
            // byte searched at most three times
            const size_t n = std::min(w.size(), s.max_header_bytes + 1);
            end = detail::find_head_end(w.data(), n, std::min(s.head_searched, n));
            s.head_searched = detail::head_search_resume(n);
        }
        if (end == 0) {
            if (w.size() > s.max_header_bytes) {
                return detail::multipart_fail(s, net::detail::net_error(errc::header_too_large, "multipart"));
            }
            if (s.eof) {
                return detail::multipart_fail(s, io::error(io::errc::unexpected_eof, "multipart"));
            }
            return Step::more;
        }
        if (end > s.max_header_bytes) {
            return detail::multipart_fail(s, net::detail::net_error(errc::header_too_large, "multipart"));
        }
        if (++s.parts > s.max_parts) {
            return detail::multipart_fail(s, detail::multipart_error(errc::too_many_parts));
        }
        part p;
        string head(w.substr(0, end));
        size_t fields_end = 0;
        if (detail::parse_fields(head, 0, p.headers, false, fields_end)) {
            return detail::multipart_fail(s, detail::multipart_error(errc::malformed_multipart));
        }
        s.at += end;
        if (auto cd = detail::HeadersAccess::find(p.headers, "content-disposition")) {
            detail::parse_disposition(*cd, p.name, p.filename);
        }
        if (auto ct = detail::HeadersAccess::find(p.headers, "content-type")) {
            p.content_type = string(*ct);
        }
        s.phase = Phase::content;
        out.emplace(std::move(p));
        return Step::done;
    }

    auto multipart_reader::_step_read(detail::MultipartState& s, span<byte> buffer, size_t& got) noexcept -> Step {
        got = 0;
        if (s.phase != Phase::content || buffer.empty()) {
            return Step::done;
        }
        return detail::multipart_read(s, buffer, got);
    }

    auto multipart_reader::_result(const detail::MultipartState& s, optional<part> p) noexcept -> expected<optional<part>, io::error> {
        if (s.phase == Phase::failed) {
            return unexpected(*s.error);
        }
        return p;
    }

    auto multipart_reader::_fill(detail::MultipartState& s) -> optional<io::error> {
        detail::multipart_compact(s);
        auto n = s.source.read(span<byte>(s.block->data() + s.end, detail::MultipartWindow - s.end));   // the state holds the block
        return _filled(s, n);
    }

    auto multipart_reader::_async_fill(tracked_ptr<detail::MultipartState> s) noexcept -> async::task<optional<io::error>> {
        detail::multipart_compact(*s);
        auto n = co_await s->source.async_read(slice<byte>(s->block, s->block->data() + s->end, detail::MultipartWindow - s->end));
        co_return _filled(*s, n);
    }

    auto multipart_reader::_filled(detail::MultipartState& s, const expected<size_t, io::error>& n) noexcept -> optional<io::error> {
        if (!n) {
            (void)detail::multipart_fail(s, n.error());
            return n.error();
        }
        if (*n == 0) {
            s.eof = true;
        }
        s.end += *n;
        return nullopt;
    }

    namespace detail {
        MultipartStep multipart_skip(MultipartState& s) noexcept {
            for (;;) {
                std::string_view w = s.window();
                size_t safe = 0, line = 0;
                bool undecided = false;
                int kind = 0;
                size_t p = find_delimiter(s, w, safe, undecided, line, kind);
                if (p != std::string_view::npos) {
                    s.at += p;
                    s.match = s.delimiter.size();
                    s.phase = MultipartState::Phase::delimiter;
                    return MultipartStep::done;
                }
                s.at += safe;
                if (s.eof) {
                    return multipart_fail(s, io::error(io::errc::unexpected_eof, "multipart"));
                }
                return MultipartStep::more;
            }
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto multipart_reader::_co_next(tracked_ptr<detail::MultipartState> s) noexcept -> async::task<expected<optional<part>, io::error>> {
        for (;;) {
            optional<part> p;
            if (_step_next(*s, p) == Step::done) {
                co_return _result(*s, std::move(p));
            }
            if (auto e = co_await _async_fill(s)) {
                co_return unexpected(*e);
            }
        }
    }
}

namespace sgcl::inline v1::net::http {
    auto multipart_reader::async_next() const -> async::task<expected<optional<part>, io::error>> {
        return _co_next(io::detail::held(_s, "net::http::multipart_reader"));
    }

    auto multipart_reader::async_read(const slice<byte>& buffer) const -> async::task<expected<size_t, io::error>> {
        return _co_read(io::detail::held(_s, "net::http::multipart_reader"), buffer);
    }
}
