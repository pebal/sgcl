//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/net/imap/detail/io.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/io/error.h>
#include <src/net/detail/wiping_text.h>
#include <src/net/imap/detail/io.h>
#include <src/core/detail/counted_memory.h>
#include <src/core/detail/text_simd.h>
#include <src/net/detail/lent.h>
#include <src/net/imap/detail/syntax.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace sgcl::inline v1::net::imap::detail {
    const char* Reader::_find_lf() noexcept {
        const char* const data = _data.data();
        size_t at = _begin;
        for (;;) {
            if (at - _scan_at >= 64 || _scan_at + 64 > _end) {   // no mask of buffered bytes covers `at`
                if (_end - at < 64) {
                    _scan_at = NoScan;
                    return static_cast<const char*>(std::memchr(data + at, '\n', _end - at));
                }
                const char* p = data + at;
                _scan_at = at;
#if defined(SGCL_TEXT_SIMD)
                using sgcl::detail::text_simd::Bytes16;
                _scan_mask = sgcl::detail::text_simd::mask64(Bytes16::load(p).eq('\n'), Bytes16::load(p + 16).eq('\n'),
                                                             Bytes16::load(p + 32).eq('\n'), Bytes16::load(p + 48).eq('\n'));
#else
                _scan_mask = 0;
                for (unsigned i = 0; i < 64; ++i) {
                    _scan_mask |= uint64_t(p[i] == '\n') << i;
                }
#endif
            }
            if (const uint64_t m = _scan_mask & (~uint64_t(0) << (at - _scan_at))) {
                return data + _scan_at + std::countr_zero(m);
            }
            at = _scan_at + 64;
        }
    }

    size_t Reader::complete_response(uint64_t max) const noexcept {
        const char* p = _data.data() + _begin;
        const size_t n = _end - _begin;
        size_t at = 0;
        uint64_t literals = 0;
        for (;;) {
            const char* lf = static_cast<const char*>(std::memchr(p + at, '\n', n - at));
            if (!lf) {
                return 0;
            }
            const size_t end = size_t(lf - p);
            if (end == at || p[end - 1] != '\r') {
                return 0;
            }
            LiteralHead h = literal_at_end(std::string_view(p + at, end - 1 - at));
            at = end + 1;
            if (!h.found) {
                return at;
            }
            literals += h.size;
            if (h.overflow || h.size > max || literals > max || n - at < h.size) {
                return 0;
            }
            at += size_t(h.size);
        }
    }

    template<class S>
    void Reader::_take_response(S& out, size_t size) {
        out.assign(_data.data() + _begin, size - 2);
        _begin += size;
        if (_begin == _end) {
            _begin = _end = 0;
        }
    }

    void Reader::take_response(std::string& out, size_t size) {
        _take_response(out, size);
    }

    void Reader::take_response(sgcl::detail::CountedString& out, size_t size) {
        _take_response(out, size);
    }

    auto Reader::read_exact(std::string& out, size_t n) noexcept -> async::task<expected<bool, io::error>> {
        return _read_exact(out, n);
    }

    auto Reader::read_exact(sgcl::detail::CountedString& out, size_t n) noexcept -> async::task<expected<bool, io::error>> {
        return _read_exact(out, n);
    }

    template<class S>
    auto Reader::_read_exact(S& out, size_t n) noexcept -> async::task<expected<bool, io::error>> {
        const size_t have = std::min(n, _end - _begin);
        _append(out, _data.data() + _begin, have);
        _begin += have;
        if (_begin == _end) {
            _begin = _end = 0;
        }
        size_t left = n - have;
        if (left == 0) {
            co_return true;
        }
        const size_t at = out.size();
        size_t got = 0;
        while (got < left) {
            if (out.size() == at + got) {
                const size_t grown = at + got + std::min(left - got, std::max(_cap, got));
                if (secret_lines) {
                    net::detail::wiping_reserve(out, grown);   // a LOGIN's literal: no copy left in a block freed unzeroed
                }
                out.resize(grown);
            }
            // straight into out: the frame holds out's owner while the read runs
            auto r = co_await net::detail::async_lent_read(_c, span<byte>(reinterpret_cast<byte*>(out.data() + at + got), out.size() - (at + got)));
            if (!r) {
                out.resize(at + got);
                co_return unexpected(r.error());
            }
            if (*r == 0) {
                out.resize(at + got);
                co_return false;
            }
            got += *r;
        }
        co_return true;
    }

    auto Reader::skip(uint64_t n) noexcept -> async::task<expected<bool, io::error>> {
        while (n) {
            if (_begin == _end) {
                auto r = co_await _fill();
                if (!r) {
                    co_return unexpected(r.error());
                }
                if (*r == 0) {
                    co_return false;
                }
            }
            const size_t take = size_t(std::min<uint64_t>(n, _end - _begin));
            _begin += take;
            n -= take;
        }
        if (_begin == _end) {
            _begin = _end = 0;
        }
        co_return true;
    }
}
