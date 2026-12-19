//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/detail/item_stream.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/detail/item_stream.h>
#include <sgcl/encoding/error.h>
#include <sgcl/io/error.h>
#include <sgcl/io/reader.h>

#include <cstddef>
#include <cstdint>
#include <utility>

namespace sgcl::inline v1::encoding::detail {
    void ItemScan::_item_done() noexcept {
        while (!_open.empty()) {
            if (_open.back() == Indefinite) {
                return;
            }
            if (--_open.back() > 0) {
                return;
            }
            _open.pop_back();
        }
        _finished = true;
    }

    bool ItemScan::_push(uint64_t n, size_t at, error& e) noexcept {
        if (n == 0) {
            _item_done();
            return true;
        }
        if (_open.size() + 1 > _max_depth) {
            e = error(errc::depth_limit, at, string("items nested deeper than max_depth"));
            return false;
        }
        _open.push_back(n);
        return true;
    }

    uint64_t ItemScan::_big_endian(const uint8_t* p, size_t n) noexcept {
        uint64_t v = 0;
        for (size_t i = 0; i < n; ++i) {
            v = v << 8 | p[i];
        }
        return v;
    }

    bool CborItemScan::take(const uint8_t* p, size_t n, size_t at, error& e) noexcept {
        switch (_state) {
            case State::head: {
                uint8_t b = p[0];
                if (b == 0xFF) {
                    if (!_open.empty() && _open.back() == Indefinite) {
                        _open.pop_back();
                        _item_done();
                    } else {
                        _stop = true;
                    }
                    return true;
                }
                _major = b >> 5;
                uint8_t info = b & 31;
                if (info < 24) {
                    return _dispatch(info, false, at, e);
                }
                if (info <= 27) {
                    _want = size_t(1) << (info - 24);
                    _state = State::argument;
                    return true;
                }
                if (info == 31 && _major >= 2 && _major <= 5) {
                    return _dispatch(0, true, at, e);
                }
                _stop = true;
                return true;
            }
            case State::argument:
                _state = State::head;
                _want = 1;
                return _dispatch(_big_endian(p, n), false, at, e);
            case State::data:
                _state = State::head;
                _want = 1;
                _item_done();
                return true;
        }
        return true;
    }

    bool CborItemScan::_dispatch(uint64_t arg, bool indefinite, size_t at, error& e) noexcept {
        switch (_major) {
            case 2:
            case 3:
                if (indefinite) {
                    return _push(Indefinite, at, e);
                }
                if (arg == 0) {
                    _item_done();
                    return true;
                }
                if (arg > uint64_t(SIZE_MAX / 2)) {
                    e = error(errc::limit_exceeded, at, string("an item longer than max_size"));
                    return false;
                }
                _want = size_t(arg);
                _state = State::data;
                return true;
            case 4:
                if (!indefinite && arg == Indefinite) {
                    // 2^64 - 1 items: no input holds them, and the count
                    // would read as the mark of an indefinite array
                    e = error(errc::limit_exceeded, at, string("an array of 2^64 - 1 items"));
                    return false;
                }
                return _push(indefinite ? Indefinite : arg, at, e);
            case 5:
                if (!indefinite && arg > (uint64_t(1) << 62)) {
                    e = error(errc::limit_exceeded, at, string("an item longer than max_size"));
                    return false;
                }
                return _push(indefinite ? Indefinite : arg * 2, at, e);
            case 6:
                return _push(1, at, e);
            default:
                _item_done();
                return true;
        }
    }

    bool MsgpackItemScan::take(const uint8_t* p, size_t n, size_t at, error& e) noexcept {
        switch (_state) {
            case State::head:
                return _head(p[0], at, e);
            case State::length: {
                uint64_t len = _big_endian(p, n);
                _state = State::head;
                _want = 1;
                switch (_kind) {
                    case Kind::data:
                        return _data(len + _extra, at, e);
                    case Kind::array:
                        return _push(len, at, e);
                    case Kind::map:
                        return _push(len * 2, at, e);
                }
                return true;
            }
            case State::data:
                _state = State::head;
                _want = 1;
                _item_done();
                return true;
        }
        return true;
    }

    bool MsgpackItemScan::_data(uint64_t len, size_t at, error& e) noexcept {
        if (len == 0) {
            _item_done();
            return true;
        }
        if (len > uint64_t(SIZE_MAX / 2)) {
            e = error(errc::limit_exceeded, at, string("an item longer than max_size"));
            return false;
        }
        _want = size_t(len);
        _state = State::data;
        return true;
    }

    bool MsgpackItemScan::_length(size_t k, Kind kind, size_t extra) noexcept {
        _want = k;
        _kind = kind;
        _extra = extra;
        _state = State::length;
        return true;
    }

    bool MsgpackItemScan::_head(uint8_t b, size_t at, error& e) noexcept {
        if (b <= 0x7F || b >= 0xE0 || b == 0xC0 || b == 0xC2 || b == 0xC3) {
            _item_done();
            return true;
        }
        if (b <= 0x8F) {
            return _push(uint64_t(b & 15) * 2, at, e);
        }
        if (b <= 0x9F) {
            return _push(b & 15, at, e);
        }
        if (b <= 0xBF) {
            return _data(b & 31, at, e);
        }
        switch (b) {
            case 0xC4: case 0xC5: case 0xC6: return _length(size_t(1) << (b - 0xC4), Kind::data, 0);
            case 0xC7: case 0xC8: case 0xC9: return _length(size_t(1) << (b - 0xC7), Kind::data, 1);
            case 0xCA: return _data(4, at, e);
            case 0xCB: return _data(8, at, e);
            case 0xCC: case 0xCD: case 0xCE: case 0xCF: return _data(size_t(1) << (b - 0xCC), at, e);
            case 0xD0: case 0xD1: case 0xD2: case 0xD3: return _data(size_t(1) << (b - 0xD0), at, e);
            case 0xD4: case 0xD5: case 0xD6: case 0xD7: case 0xD8: return _data(1 + (size_t(1) << (b - 0xD4)), at, e);
            case 0xD9: case 0xDA: case 0xDB: return _length(size_t(1) << (b - 0xD9), Kind::data, 0);
            case 0xDC: return _length(2, Kind::array, 0);
            case 0xDD: return _length(4, Kind::array, 0);
            case 0xDE: return _length(2, Kind::map, 0);
            case 0xDF: return _length(4, Kind::map, 0);
            default:
                _stop = true;   // 0xC1: the parse says why
                return true;
        }
    }

    expected<vector<byte>, error> read_item_waited(const io::reader& in, CborItemScan scan, size_t max_size) {
        return std::move(async::spawn(async_read_item(in, std::move(scan), max_size)).wait());
    }

    expected<vector<byte>, error> read_item_waited(const io::reader& in, MsgpackItemScan scan, size_t max_size) {
        return std::move(async::spawn(async_read_item(in, std::move(scan), max_size)).wait());
    }

    error item_read_error(const io::error& got, size_t at) noexcept {
        if (got.is_eof()) {
            return error(errc::unexpected_end, at + got.count(), string("unexpected end of the stream inside an item"));
        }
        return error(got, at + got.count());
    }
}
