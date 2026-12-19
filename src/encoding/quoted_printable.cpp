//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/quoted_printable.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/codec.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/quoted_printable.h>
#include <sgcl/encoding/detail/refill.h>
#include <sgcl/encoding/detail/text_buffer.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

namespace sgcl::inline v1::encoding {
    namespace detail {
        template<class Out>
        void QpEncoder::_feed(const uint8_t* p, size_t n, Out& out) noexcept {
            out.reserve(out.size() + n + n / 8 + 8);
            const uint8_t* end = p + n;
            while (p < end) {
                // a run of plain characters, the common case of text,
                // copied a line's room at a time
                if (pending_ws < 0 && !pending_cr) {
                    const uint8_t* q = p;
                    const uint8_t* stop = p + std::min<size_t>(size_t(end - p), MaxLine - column);
                    while (q < stop && *q >= 33 && *q <= 126 && *q != '=') {
                        ++q;
                    }
                    if (q != p) {
                        out.append(reinterpret_cast<const char*>(p), size_t(q - p));
                        column += unsigned(q - p);
                        p = q;
                        if (p == end) {
                            break;
                        }
                    }
                }
                const uint8_t c = *p++;
                if (!binary) {
                    if (pending_cr) {
                        pending_cr = false;
                        if (c == '\n') {
                            _break(out);
                            continue;
                        }
                        if (pending_ws >= 0) {
                            _literal(out, char(pending_ws));
                            pending_ws = -1;
                        }
                        _escaped(out, '\r');
                    }
                    if (c == '\r') {
                        pending_cr = true;
                        continue;
                    }
                    if (c == '\n') {
                        _break(out);
                        continue;
                    }
                }
                if (pending_ws >= 0) {
                    _literal(out, char(pending_ws));
                    pending_ws = -1;
                }
                if (c == ' ' || c == '\t') {
                    pending_ws = c;
                } else if (c >= 33 && c <= 126 && c != '=') {
                    _literal(out, char(c));
                } else {
                    _escaped(out, c);
                }
            }
        }

        template<class Out>
        void QpEncoder::_finish(Out& out) noexcept {
            if (pending_cr) {
                if (pending_ws >= 0) {
                    _literal(out, char(pending_ws));
                    pending_ws = -1;
                }
                _escaped(out, '\r');
                pending_cr = false;
            }
            if (pending_ws >= 0) {
                _escaped(out, uint8_t(pending_ws));
                pending_ws = -1;
            }
        }

        template<class Out>
        bool QpDecoder::_bad_escape(Out& out) noexcept {
            if (!lenient) {
                failed.emplace(errc::invalid_escape, eq_at, "invalid quoted-printable escape");
                return false;
            }
            out += '=';
            if (state == EqHex) {
                out += QpHex[hi];
            } else if (state == EqSpace || state == EqCr) {
                out += eq_ws;
                if (state == EqCr) {
                    out += '\r';
                }
            }
            eq_ws.clear();
            state = Plain;
            return true;
        }

        template<class Out>
        bool QpDecoder::_feed(const uint8_t* p, size_t n, Out& out) noexcept {
            if (failed) {
                return false;
            }
            out.reserve(out.size() + n);
            const uint8_t* end = p + n;
            while (p < end) {
                if (state == Plain && ws.empty() && !pending_cr) {
                    const uint8_t* q = p;
                    while (q < end && *q != '=' && *q != ' ' && *q != '\t' && *q != '\r' && *q != '\n') {
                        ++q;
                    }
                    if (q != p) {
                        out.append(reinterpret_cast<const char*>(p), size_t(q - p));
                        offset += uint64_t(q - p);
                        p = q;
                        if (p == end) {
                            break;
                        }
                    }
                }
                const uint8_t c = *p;
                switch (state) {
                    case Plain:
                        if (c == '\n') {
                            ws.clear();   // the transport's
                            if (pending_cr) {
                                out += "\r\n";
                                pending_cr = false;
                            } else {
                                out += '\n';
                            }
                        } else if (c == '\r') {
                            _flush_cr(out);
                            pending_cr = true;
                        } else if (c == ' ' || c == '\t') {
                            _flush_cr(out);
                            if (ws.size() >= MaxPendingSpace) {
                                _flush_ws(out);
                            }
                            ws += char(c);
                        } else {
                            _flush_cr(out);
                            _flush_ws(out);
                            if (c == '=') {
                                state = Eq;
                                eq_at = offset;
                            } else {
                                out += char(c);
                            }
                        }
                        break;
                    case Eq:
                        if (int v = qp_hex_value(c); v >= 0) {
                            hi = v;
                            state = EqHex;
                        } else if (c == '\n') {
                            state = Plain;   // a soft break
                        } else if (c == '\r') {
                            state = EqCr;
                        } else if (c == ' ' || c == '\t') {
                            state = EqSpace;
                            eq_ws += char(c);
                        } else {
                            if (!_bad_escape(out)) {
                                return false;
                            }
                            continue;   // the byte read again as text
                        }
                        break;
                    case EqHex:
                        if (int v = qp_hex_value(c); v >= 0) {
                            out += char(hi * 16 + v);
                            state = Plain;
                        } else {
                            if (!_bad_escape(out)) {
                                return false;
                            }
                            continue;
                        }
                        break;
                    case EqSpace:
                        if (c == ' ' || c == '\t') {
                            if (eq_ws.size() < MaxPendingSpace) {
                                eq_ws += char(c);
                            }
                        } else if (c == '\r') {
                            state = EqCr;
                        } else if (c == '\n') {
                            eq_ws.clear();
                            state = Plain;
                        } else {
                            if (!_bad_escape(out)) {
                                return false;
                            }
                            continue;
                        }
                        break;
                    case EqCr:
                        if (c == '\n') {
                            eq_ws.clear();
                            state = Plain;
                        } else {
                            if (!_bad_escape(out)) {
                                return false;
                            }
                            continue;
                        }
                        break;
                }
                ++p;
                ++offset;
            }
            return true;
        }

        template<class Out>
        bool QpDecoder::_finish(Out& out) noexcept {
            if (failed) {
                return false;
            }
            ws.clear();
            _flush_cr(out);
            if (state == EqHex || state == EqCr) {
                if (!lenient) {
                    failed.emplace(errc::unexpected_end, offset, "quoted-printable escape cut short");
                    return false;
                }
                _bad_escape(out);
            }
            state = Plain;
            eq_ws.clear();
            return true;
        }

        void QpEncoder::feed(const uint8_t* p, size_t n, std::string& out) noexcept {
            _feed(p, n, out);
        }

        void QpEncoder::feed(const uint8_t* p, size_t n, CharBuffer& out) noexcept {
            _feed(p, n, out);
        }

        void QpEncoder::finish(std::string& out) noexcept {
            _finish(out);
        }

        void QpEncoder::finish(CharBuffer& out) noexcept {
            _finish(out);
        }

        bool QpDecoder::feed(const uint8_t* p, size_t n, std::string& out) noexcept {
            return _feed(p, n, out);
        }

        bool QpDecoder::feed(const uint8_t* p, size_t n, CharBuffer& out) noexcept {
            return _feed(p, n, out);
        }

        bool QpDecoder::finish(std::string& out) noexcept {
            return _finish(out);
        }

        bool QpDecoder::finish(CharBuffer& out) noexcept {
            return _finish(out);
        }

        auto QpReader::read(span<byte> buffer) -> expected<size_t, io::error> {
            if (buffer.empty()) {
                return 0;
            }
            for (;;) {
                if (auto r = _give(buffer)) {
                    return std::move(*r);
                }
                _received(refill(_in, slice<byte>(_block, _block->data(), _block->size())));   // over a bouncing source, its async_read on the block itself
            }
        }

        auto QpReader::async_read(slice<byte> buffer) noexcept -> async::task<expected<size_t, io::error>> {
            if (buffer.empty()) {
                co_return 0;
            }
            for (;;) {
                if (auto r = _give(buffer)) {
                    co_return std::move(*r);
                }
                _received(co_await _in.async_read(slice<byte>(_block, _block->data(), _block->size())));   // with its owner: a read on the pool goes into the block itself, not through io's staged copy
            }
        }

        auto QpReader::_give(span<byte> buffer) -> optional<expected<size_t, io::error>> {
            if (_at < _out.size()) {
                size_t n = std::min(buffer.size(), _out.size() - _at);
                copy_bytes(buffer.data(), _out.data() + _at, n);
                _at += n;
                return expected<size_t, io::error>(n);
            }
            _out.clear();
            _at = 0;
            if (_error) {
                _out.clear_keeping(0);   // the work ended: the block given back (RULES 3.6 e)
                return expected<size_t, io::error>(unexpected(to_io_error(*_error, "quoted-printable")));
            }
            if (_eof) {
                _out.clear_keeping(0);   // the input read out: the block given back (RULES 3.6 e)
                return expected<size_t, io::error>(size_t(0));
            }
            return nullopt;
        }

        void QpReader::_received(const expected<size_t, io::error>& r) {
            if (!r) {
                _error.emplace(r.error(), _dec.offset);
                return;
            }
            if (*r == 0) {
                _eof = true;
                if (!_dec.finish(_out)) {
                    _error = _dec.failed;
                }
                return;
            }
            if (!_dec.feed(reinterpret_cast<const uint8_t*>(_block->data()), *r, _out)) {
                _error = _dec.failed;
            }
        }

        expected<vector<byte>, error> qp_decode(const char* p, size_t n, bool lenient) noexcept {
            QpDecoder d;
            d.lenient = lenient;
            std::string out;
            if (!d.feed(reinterpret_cast<const uint8_t*>(p), n, out) || !d.finish(out)) {
                return unexpected(*d.failed);
            }
            vector<byte> v;
            VectorOverwrite::resize(v, out.size());
            copy_bytes(v.data(), out.data(), out.size());
            return v;
        }

        string qp_encode(const uint8_t* p, size_t n, bool binary) {
            QpEncoder e;
            e.binary = binary;
            std::string out;
            e.feed(p, n, out);
            e.finish(out);
            return string(out);
        }
    }
}

namespace sgcl::inline v1::encoding {
    namespace detail {
        QpReader::QpReader(bool lenient, const io::reader& in) noexcept
        : _in(in), _block(make_tracked<CodecBlock>()) {
            _dec.lenient = lenient;
        }
    }
}
