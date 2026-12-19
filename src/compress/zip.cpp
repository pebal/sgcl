//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/zip.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/coroutine.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/detail/zip_crypt.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zip.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/stored_exception.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/utf8.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/constant_time.h>
#include <sgcl/crypto/random.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/zone.h>
#include <src/compress/zip_state.h>
#include <src/compress/detail/stream_state.h>   // a deflated entry's reader set up through its state

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::zip::detail {
    string name_of(const uint8_t* p, size_t n, bool utf8) noexcept {
        if (utf8 || valid_utf8(p, n)) {
            return string(std::string_view(reinterpret_cast<const char*>(p), n));
        }
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            uint32_t c = p[i] < 0x80 ? p[i] : Cp437[p[i] - 0x80];
            if (c < 0x80) {
                s += char(c);
            } else if (c < 0x800) {
                s += char(0xC0 | (c >> 6));
                s += char(0x80 | (c & 0x3F));
            } else {
                s += char(0xE0 | (c >> 12));
                s += char(0x80 | ((c >> 6) & 0x3F));
                s += char(0x80 | (c & 0x3F));
            }
        }
        return string(s);
    }

    time::datetime from_dos(uint16_t date, uint16_t tm) noexcept {
        // the fields as they are, normalized as Go's time.Date does: a
        // month or a day of 0 is the one before (0/0/1980 is 1979-11-30)
        int64_t months = int64_t(1980 + (date >> 9)) * 12 + ((date >> 5) & 15) - 1;
        int64_t year = months >= 0 ? months / 12 : (months - 11) / 12;
        unsigned month = unsigned(months - year * 12) + 1;
        int64_t days = time::detail::days_from_civil(year, month) + int64_t(date & 31) - 1;
        int64_t seconds = days * 86400 + int64_t(tm >> 11) * 3600 + int64_t((tm >> 5) & 63) * 60 + int64_t(tm & 31) * 2;
        return time::datetime::from_unix(seconds, time::zone::utc());
    }

    pair<uint16_t, uint16_t> to_dos(const time::datetime& t) noexcept {
        int year = std::clamp(t.year(), 1980, 2107);
        uint16_t date = uint16_t((year - 1980) << 9 | int(t.month()) << 5 | t.day());
        uint16_t tm = uint16_t(t.hour() << 11 | t.minute() << 5 | t.second() / 2);
        if (t.year() < 1980) {
            date = uint16_t(0 << 9 | 1 << 5 | 1);
            tm = 0;
        }
        return {date, tm};
    }

    auto Opener::next() const noexcept -> optional<Read> {
        switch (_step) {
            case Step::tail: {
                size_t n = size_t(std::min<uint64_t>(_size, EndSize + MaxComment + 20));
                return Read{_size - n, n};
            }
            case Step::end64:
                return Read{_end64_offset, 56};
            case Step::directory:
            case Step::directory_retry: {
                // the directory in pieces, never the whole of it in one buffer
                uint64_t start = _base + _cd_offset + _dir_read;
                return Read{start, size_t(std::min<uint64_t>(_directory_end - start, DirectoryPiece))};
            }
            default:
                return nullopt;
        }
    }

    void Opener::feed(const uint8_t* p, size_t n) noexcept {
        const Bytes b{p, n};
        switch (_step) {
            case Step::tail:
                _tail(b);
                break;
            case Step::end64:
                _end64(b);
                break;
            case Step::directory:
            case Step::directory_retry:
                _directory(b);
                break;
            default:
                break;
        }
    }

    void Opener::_tail(const Bytes& b) noexcept {
        uint64_t tail_at = _size - b.size();
        if (b.size() < EndSize) {
            return _fail(errc::invalid_header, 0, "zip: not a zip file");
        }
        // the last signature; its comment must fit in the file (a
        // truncated comment is a truncated archive, as Go has it)
        size_t found = SIZE_MAX;
        for (size_t i = b.size() - EndSize + 1; i-- > 0;) {
            if (le32(b.data() + i) == EndSignature) {
                found = i;
                break;
            }
        }
        if (found == SIZE_MAX) {
            return _fail(errc::invalid_header, 0, "zip: not a zip file (no end of central directory)");
        }
        if (found + EndSize + le16(b.data() + found + 20) > b.size()) {
            return _fail(errc::invalid_header, tail_at + found, "zip: comment past the end of the file");
        }
        const uint8_t* e = b.data() + found;
        _end_at = tail_at + found;
        _count = le16(e + 10);
        _cd_size = le32(e + 12);
        _cd_offset = le32(e + 16);
        size_t clen = le16(e + 20);
        _comment = name_of(e + 22, clen, true);
        // a ZIP64 locator right before it
        if (found >= 20 && le32(b.data() + found - 20) == Locator64Signature) {
            _end64_offset = le64(b.data() + found - 20 + 8);
            if (_end_at < 56 || _end64_offset > _end_at - 56) {
                return _fail(errc::invalid_header, _end_at, "zip: ZIP64 end record past the end record");
            }
            _step = Step::end64;
            return;
        }
        _directory_at(_end_at);
    }

    void Opener::_directory(const Bytes& b) noexcept {
        if (_dir_read == 0) {
            if (!b.empty() && (b.size() < 4 || le32(b.data()) != CentralSignature)) {
                if (_step == Step::directory && _computed_base != 0) {
                    // no record at the offset itself: the archive has bytes in front of it
                    _base = _computed_base;
                    _step = Step::directory_retry;
                    _dir_read = 0;
                    return;
                }
                return _fail(errc::invalid_header, _base + _cd_offset, "zip: no central directory where the end record points");
            }
            _entries.clear();
            _entries.reserve(size_t(std::min<uint64_t>(_count, (_directory_end - _base - _cd_offset) / 46)));
        }
        _dir_read += b.size();
        _pending.insert(_pending.end(), b.begin(), b.end());
        const bool more = !b.empty() && _base + _cd_offset + _dir_read < _directory_end;
        size_t at = 0;
        bool stopped = false;
        while (at + 46 <= _pending.size()) {
            const uint8_t* r = _pending.data() + at;
            if (le32(r) != CentralSignature) {
                stopped = true;
                break;
            }
            size_t nlen = le16(r + 28), xlen = le16(r + 30), clen = le16(r + 32);
            if (at + 46 + nlen + xlen + clen > _pending.size()) {
                if (more) {
                    break;   // the rest of it comes with the next piece
                }
                return _fail(errc::invalid_header, _record_offset(at), "zip: central record past the directory");
            }
            if (!_record(r, nlen, xlen, clen, _record_offset(at))) {
                return;
            }
            at += 46 + nlen + xlen + clen;
        }
        if (!stopped && at + 4 <= _pending.size() && le32(_pending.data() + at) != CentralSignature) {
            stopped = true;
        }
        _parsed += at;
        _pending.erase(_pending.begin(), _pending.begin() + std::ptrdiff_t(at));
        if (more && !stopped) {
            return;
        }
        if (uint16_t(_entries.size()) != uint16_t(_count)) {   // compared in 16 bits, as Go does
            return _fail(errc::invalid_header, _record_offset(0), "zip: fewer central records than the end record counts");
        }
        _pending.clear();
        _pending.shrink_to_fit();
        _step = Step::done;
    }

    bool Opener::_record(const uint8_t* r, size_t nlen, size_t xlen, size_t clen, uint64_t at) noexcept {
        entry e;
        uint16_t made_by = le16(r + 4);
        uint16_t flags = le16(r + 8);
        e.method = zip::method(le16(r + 10));
        uint16_t tm = le16(r + 12), date = le16(r + 14);
        e.crc32 = le32(r + 16);
        e.compressed_size = le32(r + 20);
        e.size = le32(r + 24);
        uint32_t external = le32(r + 38);
        e.offset = le32(r + 42);
        const uint8_t* name = r + 46;
        e.name = name_of(name, nlen, flags & 0x800);
        const uint8_t* x = name + nlen;
        e.extra = to_vector(x, xlen);
        e.comment = name_of(x + xlen, clen, flags & 0x800);
        bool have_time = false;
        if (!_extras(e, x, xlen, have_time, at)) {
            return false;
        }
        if (!have_time) {
            e.modified = from_dos(date, tm);
        }
        if (flags & 1) {
            ZipAesInfo aes;
            if (flags & 0x40) {
                e.encryption = zip::encryption::other;   // strong encryption
            } else if (uint16_t(e.method) == AesMethod) {
                if (zip_aes_info(x, xlen, aes) && aes.strength >= 1 && aes.strength <= 3 && (aes.version == 1 || aes.version == 2)) {
                    e.encryption = zip::encryption(uint8_t(zip::encryption::aes128) + aes.strength - 1);
                    e.method = zip::method(aes.method);
                } else {
                    e.encryption = zip::encryption::other;
                }
            } else {
                e.encryption = zip::encryption::zip_crypto;
            }
        }
        uint8_t creator = uint8_t(made_by >> 8);
        if (creator == 3 || creator == 19) {
            // Unix and macOS: the mode and the type in the upper half of the attributes
            uint32_t mode = external >> 16;
            e.mode = io::permissions(mode & 07777);
            e.symlink = (mode & S_IFMT) == S_IFLNK;
        } else if (e.is_directory()) {
            e.mode = io::permissions(0755);
        }
        e.offset += _base;
        _entries.push_back(std::move(e));
        return true;
    }

    bool Opener::_extras(entry& e, const uint8_t* x, size_t n, bool& have_time, uint64_t at) noexcept {
        size_t i = 0;
        while (i + 4 <= n) {
            uint16_t id = le16(x + i), len = le16(x + i + 2);
            const uint8_t* d = x + i + 4;
            if (i + 4 + len > n) {
                break;   // a torn last field is left alone, as Go does
            }
            if (id == 0x0001) {
                size_t k = 0;
                auto take = [&](uint64_t& field) noexcept {
                    if (field == 0xFFFFFFFF) {
                        if (k + 8 > len) {
                            return false;
                        }
                        field = le64(d + k);
                        k += 8;
                    }
                    return true;
                };
                if (!take(e.size) || !take(e.compressed_size) || !take(e.offset)) {
                    _fail(errc::invalid_header, at, "zip: ZIP64 extra field too short");
                    return false;
                }
            } else if (id == 0x5455 && len >= 5 && (d[0] & 1)) {
                // the extended timestamp: the time since 1970
                e.modified = time::datetime::from_unix(int64_t(le32(d + 1)), time::zone::utc());   // unsigned, as Go reads it
                have_time = true;
            } else if ((id == 0x000d || id == 0x5855) && len >= 8) {
                // UNIX and Info-ZIP's Unix field: the access time, then the modification time
                e.modified = time::datetime::from_unix(int64_t(le32(d + 4)), time::zone::utc());
                have_time = true;
            } else if (id == 0x000a && len >= 4) {
                // NTFS: attributes after four reserved bytes; tag 1 holds
                // the times in 100 ns since 1601, the modification first
                size_t k = 4;
                while (k + 4 <= len) {
                    uint16_t tag = le16(d + k), size = le16(d + k + 2);
                    k += 4;
                    if (k + size > len) {
                        break;
                    }
                    if (tag == 1 && size == 24) {
                        uint64_t ticks = le64(d + k);
                        int64_t seconds = int64_t(ticks / 10000000) - 11644473600;
                        int64_t ns = int64_t(ticks % 10000000) * 100;
                        // nanoseconds in 64 bits reach 1678..2262; past that, the seconds alone
                        e.modified = seconds > -9000000000 && seconds < 9000000000
                            ? time::datetime::from_unix_nano(seconds * 1000000000 + ns, time::zone::utc())
                            : time::datetime::from_unix(seconds, time::zone::utc());
                        have_time = true;
                    }
                    k += size;
                }
            }
            i += 4 + len;
        }
        return true;
    }

    auto LzmaZipReader::read(span<byte> out) noexcept -> expected<size_t, io::error> {
        while (_got < ZipHeader) {
            auto n = _in.read(span<byte>(reinterpret_cast<byte*>(_zip + _got), ZipHeader - _got));
            if (!n) {
                return n;
            }
            if (auto e = _took(*n)) {
                return io::detail::fail(*e);
            }
        }
        if (_given < LzmaHeader) {
            return _give(out);
        }
        return _in.read(out);
    }

    auto LzmaZipReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        while (_got < ZipHeader) {
            // the caller's managed slice holds the bytes the read may write on the pool
            if (out.empty()) {
                co_return size_t(0);
            }
            auto room = out.first(std::min(out.size(), ZipHeader - _got));
            auto n = co_await _in.async_read(room);
            if (!n) {
                co_return n;
            }
            sgcl::detail::copy_bytes(_zip + _got, reinterpret_cast<const uint8_t*>(room.data()), *n);
            if (auto e = _took(*n)) {
                co_return io::detail::fail(*e);
            }
        }
        if (_given < LzmaHeader) {
            co_return _give(out);
        }
        co_return co_await _in.async_read(out);
    }

    auto LzmaZipReader::_took(size_t n) noexcept -> optional<io::error> {
        if (n == 0) {
            return io::error(make_error_code(errc::unexpected_end), "read", "zip LZMA entry");
        }
        _got += n;
        if (_got == ZipHeader) {
            if ((_zip[2] | _zip[3] << 8) != 5) {
                return io::error(make_error_code(errc::invalid_header), "read", "zip LZMA entry");
            }
            std::memcpy(_lzma, _zip + 4, 5);
            for (int i = 0; i < 8; ++i) {
                _lzma[5 + i] = uint8_t(_size >> (8 * i));
            }
        }
        return nullopt;
    }

    auto EntryReader::read(span<byte> out) -> expected<size_t, io::error> {
        _hold.enter();   // the keys this read's while it runs (KeysHold)
        auto n = _read(out);
        _leave();
        if (_thrown) [[unlikely]] {
            std::rethrow_exception(std::exception_ptr(_thrown));   // the source's class threw under this read or an earlier one: the same type and message
        }
        return n;
    }

    auto EntryReader::_read(span<byte> out) noexcept -> expected<size_t, io::error> {
        if (!_opened) {
            _opened = true;
            uint8_t head[30];
            auto r = archive_read_at(*_archive, head, 30, _entry.offset, _thrown);
            if (!r) {
                return _io_fail(r.error());
            }
            if (auto e = _header(head, *r)) {
                return io::detail::fail(*e);
            }
            // the name and the extra field (the local ZIP64 sizes are there)
            std::vector<uint8_t> name(_name_length + _extra_length);
            auto n = archive_read_at(*_archive, name.data(), name.size(), _entry.offset + 30, _thrown);
            if (!n) {
                return _io_fail(n.error());
            }
            if (auto e = _name(name.data(), _name_length, *n)) {
                return io::detail::fail(*e);
            }
            if (auto e = _agrees(name.data() + _name_length, _extra_length, *n - _name_length)) {
                return io::detail::fail(*e);
            }
            uint8_t prefix[MaxPrefix] = {};   // a salt and the check, or ZipCrypto's header
            if (_prefix) {
                auto p = archive_read_at(*_archive, prefix, _prefix, _start, _thrown);
                if (!p) {
                    return _io_fail(p.error());
                }
                if (*p < _prefix) {
                    return io::detail::fail(*_fail(errc::unexpected_end, _start, "data cut short"));
                }
            }
            if (auto e = _setup(prefix)) {
                return io::detail::fail(*e);
            }
        }
        if (_error) {
            return io::detail::fail(_io_error());
        }
        if (_ended) {
            return 0;
        }
        if ((_aes || _zc) && _archive->closed.load(std::memory_order_acquire)) [[unlikely]] {
            return _closed_under();
        }
        // These reads throw nothing (DESIGN 1151): a decoder's read throws
        // only by read_waited, the wait for a source that bounces (whose
        // read goes through async_read), and every decoder here reads the
        // entry's RangeReader, or LzmaZipReader over it, readers of this
        // file with a read of their own, noexcept, which store what the
        // archive's source throws in _thrown for read() to rethrow
        // rules-lint: ok E7: every decoder here reads RangeReader or LzmaZipReader, noexcept reads, never read_waited (DESIGN 1151, the reason above)
        auto n = _inflating ? _flate->read(out) : _decoder ? _decoder.read(out) : _range ? _range->read(out) : _raw_read(out);
        if (auto e = _took(n, out)) {
            return io::detail::fail(*e);
        }
        if (*n == 0 && !out.empty()) {
            if (auto e = _finish()) {
                return io::detail::fail(*e);
            }
            if (auto e = _end()) {
                return io::detail::fail(*e);
            }
        }
        return n;
    }

    void EntryReader::let_go() noexcept {
        if (_range) {
            _range->drop_keys();   // its pointers to them
        }
        _aes.reset();   // zeroed by their destructors
        _zc.reset();
    }

    auto EntryReader::_closed_under() noexcept -> expected<size_t, io::error> {
        let_go();
        return _io_fail(io::error(io::errc::closed, "read", "zip archive"));
    }

    void EntryReader::close_keys() noexcept {
        if (_hold.try_close()) {
            if (_aes || _zc) {
                (void)_closed_under();   // the reader's next read answers closed
            }
            _hold.end_close();
        }
        // else a read holds the keys: it finds the archive closed when it gives them back (_leave)
    }

    void EntryReader::_leave() noexcept {
        _hold.leave();
        if (_archive->closed.load(std::memory_order_seq_cst)) [[unlikely]] {
            // the keys read under the hold only (close() may be zeroing them). close() ran under this read and found the keys held: let go
            // now, the data this read gave kept; the next read answers closed
            _hold.enter();
            if (_aes || _zc) {
                (void)_closed_under();
            }
            _hold.leave();
        }
    }

    auto EntryReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (!_archive->source.input) {
            // bytes in memory: nothing waits and nothing runs on the
            // pool, so the thread's read serves (no managed block, no
            // frame a call); decompressing is work, so every 64 KB the
            // task lets the worker go
            auto n = read(out);
            if (n && (_since_yield += *n) >= YieldEvery) {
                _since_yield = 0;
                co_await async::yield();
            }
            co_return n;
        }
        _hold.enter();   // the keys this task's for the read, its waits included (KeysHold)
        auto n = co_await _async_read_held(std::move(out));
        _leave();
        co_return n;
    }

    auto EntryReader::_async_read_held(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (!_opened) {
            _opened = true;
            if (auto head = co_await _async_head(); !head) {
                co_return io::detail::fail(head);
            }
        }
        if (_error) {
            co_return io::detail::fail(_io_error());
        }
        if (_ended) {
            co_return 0;
        }
        if ((_aes || _zc) && _archive->closed.load(std::memory_order_acquire)) [[unlikely]] {
            co_return _closed_under();
        }
        auto n = _inflating ? co_await _flate->async_read(out)
               : _decoder   ? co_await _decoder.async_read(out)
               : _range     ? co_await _range->async_read(out)
                            : co_await _async_raw_read(out);
        if (auto e = _took(n, out)) {
            co_return io::detail::fail(*e);
        }
        if (*n == 0 && !out.empty()) {
            if (auto e = co_await _async_finish()) {
                co_return io::detail::fail(*e);
            }
            if (auto e = _end()) {
                co_return io::detail::fail(*e);
            }
        }
        co_return n;
    }

    auto EntryReader::_async_head() noexcept -> async::task<expected<void, io::error>> {
        if (!_head) {
            _head = make_tracked<HeadBlock>();
        }
        slice<byte> block(_head, _head->data(), HeadBytes);
        auto p = reinterpret_cast<const uint8_t*>(_head->data());
        auto r = co_await _archive->source.async_read_at(block.first(30), _entry.offset);
        if (!r) {
            co_return io::detail::fail(_io_fail(r.error()));
        }
        if (auto e = _header(p, *r)) {
            co_return io::detail::fail(*e);
        }
        const uint64_t at = _entry.offset + 30;
        const size_t named = _name_length + _extra_length;   // the name and the extra field (the local ZIP64 sizes are there)
        if (named <= HeadBytes) {
            auto n = co_await _archive->source.async_read_at(block.first(named), at);
            if (!n) {
                co_return io::detail::fail(_io_fail(n.error()));
            }
            if (auto e = _name(p, _name_length, *n)) {
                co_return io::detail::fail(*e);
            }
            if (auto e = _agrees(p + _name_length, _extra_length, *n - _name_length)) {
                co_return io::detail::fail(*e);
            }
        } else {
            std::vector<uint8_t> name(named);
            size_t got = 0;
            while (got < name.size()) {
                size_t k = std::min(name.size() - got, HeadBytes);
                auto n = co_await _archive->source.async_read_at(block.first(k), at + got);
                if (!n) {
                    co_return io::detail::fail(_io_fail(n.error()));
                }
                sgcl::detail::copy_bytes(name.data() + got, p, *n);
                got += *n;
                if (*n < k) {
                    break;
                }
            }
            if (auto e = _name(name.data(), _name_length, got)) {
                co_return io::detail::fail(*e);
            }
            if (auto e = _agrees(name.data() + _name_length, _extra_length, got - _name_length)) {
                co_return io::detail::fail(*e);
            }
        }
        if (_prefix) {
            auto n = co_await _archive->source.async_read_at(block.first(_prefix), _start);
            if (!n) {
                co_return io::detail::fail(_io_fail(n.error()));
            }
            if (*n < _prefix) {
                co_return io::detail::fail(*_fail(errc::unexpected_end, _start, "data cut short"));
            }
        }
        uint8_t prefix[MaxPrefix] = {};
        sgcl::detail::copy_bytes(prefix, p, _prefix);
        if (auto e = _setup(prefix)) {
            co_return io::detail::fail(*e);
        }
        co_return expected<void, io::error>();
    }

    // Whether a decoder's error names its data (a code of compress, not
    // errc::io) rather than the source it read from, whose own error it
    // passes on as it is
    static bool data_failed(const io::error& e) noexcept {
        return e.code().category() == compress_category() && errc(e.code().value()) != errc::io;
    }

    auto EntryReader::_io_error() const noexcept -> io::error {
        if (_error->io_error()) {
            return *_error->io_error();
        }
        return io::error(make_error_code(_error->code()), "read", _entry.name);
    }

    auto EntryReader::_header(const uint8_t* head, size_t got) noexcept -> optional<io::error> {
        if (got < 30 || le32(head) != LocalSignature) {
            return _fail(errc::invalid_header, _entry.offset, "no local header where the directory points");
        }
        _flags = le16(head + 6);
        _local_method = le16(head + 8);
        _time = le16(head + 10);
        _local_crc = le32(head + 14);
        _local_csize = le32(head + 18);
        _local_size = le32(head + 22);
        if ((_flags & 1) != (_entry.encryption != zip::encryption::none)) {
            return _fail(errc::corrupt, _entry.offset, "the local header and the directory differ on the encryption");
        }
        _name_length = le16(head + 26);
        _utf8 = _flags & 0x800;
        _extra_length = le16(head + 28);
        _start = _entry.offset + 30 + _name_length + _extra_length;
        if (_start > _archive->source.size || _entry.compressed_size > _archive->source.size - _start) {
            return _fail(errc::corrupt, _entry.offset, "data past the end of the archive");
        }
        return nullopt;
    }

    auto EntryReader::_agrees(const uint8_t* x, size_t xlen, size_t got) noexcept -> optional<io::error> {
        if (got < xlen) {
            return _fail(errc::unexpected_end, _entry.offset, "the local header cut short");
        }
        const bool aes = _entry.encryption == zip::encryption::aes128 || _entry.encryption == zip::encryption::aes192 ||
                         _entry.encryption == zip::encryption::aes256;
        if (_local_method != (aes ? AesMethod : uint16_t(_entry.method))) {
            return _fail(errc::corrupt, _entry.offset, "the local header and the directory differ on the method");
        }
        if (_flags & 8) {
            return nullopt;   // the CRC-32 and the sizes in a descriptor after the data
        }
        uint64_t size = _local_size, csize = _local_csize;
        if (size == 0xFFFFFFFF || csize == 0xFFFFFFFF) {
            bool found = false;
            for (size_t i = 0; i + 4 <= xlen && !found;) {
                const uint16_t id = le16(x + i), len = le16(x + i + 2);
                if (i + 4 + len > xlen) {
                    break;
                }
                if (id == 0x0001) {
                    const uint8_t* d = x + i + 4;
                    size_t k = 0;
                    found = true;
                    for (uint64_t* field : {&size, &csize}) {
                        if (*field == 0xFFFFFFFF) {
                            if (k + 8 > len) {
                                found = false;
                                break;
                            }
                            *field = le64(d + k);
                            k += 8;
                        }
                    }
                    break;
                }
                i += 4 + len;
            }
            if (!found) {
                return _fail(errc::corrupt, _entry.offset, "a local size of all ones without its ZIP64 extra field");
            }
        }
        if (_local_crc != _entry.crc32 || size != _entry.size || csize != _entry.compressed_size) {
            return _fail(errc::corrupt, _entry.offset, "the local header and the directory differ on the CRC-32 or the sizes");
        }
        return nullopt;
    }

    auto EntryReader::_name(const uint8_t* name, size_t size, size_t got) noexcept -> optional<io::error> {
        if (got < size || name_of(name, size, _utf8) != _entry.name) {
            return _fail(errc::corrupt, _entry.offset, "the local name differs from the central one");
        }
        switch (_entry.encryption) {
            case zip::encryption::none:
                break;
            case zip::encryption::zip_crypto:
                _prefix = ZipCrypto::HeaderSize;
                break;
            case zip::encryption::aes128:
            case zip::encryption::aes192:
            case zip::encryption::aes256: {
                if (!zip_aes_info(_entry.extra.empty() ? nullptr : reinterpret_cast<const uint8_t*>(_entry.extra.data()), _entry.extra.size(), _aes_info)) {
                    return _fail(errc::invalid_header, _entry.offset, "no AES extra field");
                }
                if (_aes_info.strength < 1 || _aes_info.strength > 3) {
                    // an entry the caller made or changed (archive::read and reader take any): the strength sizes the salt read into a buffer of MaxPrefix
                    return _fail(errc::invalid_header, _entry.offset, "an AES strength other than 1, 2 or 3");
                }
                _prefix = aes_salt_size(_aes_info.strength) + 2;
                _suffix = AesCodeSize;
                break;
            }
            default:
                return _fail(errc::unsupported, _entry.offset, "encrypted (strong encryption)");
        }
        if (_entry.encryption != zip::encryption::none && !_archive->password) {
            return _fail(errc::password_required, _entry.offset, "encrypted, no password given");
        }
        if (_entry.compressed_size < _prefix + _suffix) {
            return _fail(errc::corrupt, _start, "shorter than its encryption's header");
        }
        return nullopt;
    }

    auto EntryReader::_setup(uint8_t* prefix) noexcept -> optional<io::error> {
        const uint64_t data_at = _start + _prefix;
        const uint64_t data_size = _entry.compressed_size - _prefix - _suffix;
        // the archive's password copied under its lock, as close() clears
        // it from any thread (RULES 3.17); the keys made from the copy,
        // which is zeroed when it goes. After close() the read answers as
        // the read of a closed file does
        optional<ZipPassword> password;
        if (_entry.encryption != zip::encryption::none) {
            {
                std::lock_guard<std::mutex> lock(_archive->lock);
                if (!_archive->closed) {
                    password.emplace(_archive->password->text());
                    // close() reaches this reader's keys from now on (the
                    // registry holds it weakly; DESIGN 1023 B2): a reader
                    // dropped mid-entry has them let go at the close, not
                    // at the sweep
                    _archive->readers.add(tracked_ptr<EntryReader>(this));
                }
            }
            if (!password) {
                return _io_fail(io::error(io::errc::closed, "read", "zip archive")).error();
            }
        }
        if (_entry.encryption == zip::encryption::zip_crypto) {
            _zc = std::make_unique<ZipCrypto>(*password);
            _zc->open(prefix, ZipCrypto::HeaderSize);
            // the CRC's high byte; with bit 3, the DOS time's (APPNOTE
            // 6.1.6), which some writers set to the CRC's anyway
            uint8_t last = prefix[ZipCrypto::HeaderSize - 1];
            bool ok = last == uint8_t(_entry.crc32 >> 24) || ((_flags & 8) && last == uint8_t(_time >> 8));
            if (!ok) {
                return _fail(errc::wrong_password, _start, "wrong password");
            }
        } else if (_suffix) {
            uint8_t check[2];
            _aes = std::make_unique<ZipAes>(*password, prefix, _aes_info.strength, check);
            const size_t salt = aes_salt_size(_aes_info.strength);
            if (!crypto::constant_time::equal(span<const byte>(reinterpret_cast<const byte*>(check), 2),
                                              span<const byte>(reinterpret_cast<const byte*>(prefix + salt), 2))) {
                return _fail(errc::wrong_password, _start, "wrong password");
            }
            _code_at = data_at + data_size;
        }
        const bool encrypted = _zc || _aes;
        if (encrypted || _entry.method != method::store) {
            _range.emplace(_archive, data_at, data_size, _aes.get(), _zc.get(), &_thrown);
        }
        switch (_entry.method) {
            case method::store:
                if (data_size != _entry.size) {
                    return _fail(errc::corrupt, _entry.offset, "a stored entry whose sizes differ");
                }
                break;
            case method::deflate:
            case method::deflate64:
                _inflating = true;
                _flate.emplace(io::reader(tracked_ptr(&*_range)));   // a member of this managed object: the tracked_ptr to it keeps the whole object (RULES 3.5)
                if (_entry.method == method::deflate64) {
                    compress::detail::use_deflate64(*_flate);
                }
                if (data_size <= 8192) {
                    // a small entry's input: the block of 1 or 8 KB that holds it, not 16 KB
                    io::detail::HandleAccess::state(*_flate)->size_input(data_size <= 1024 ? 1024 : 8192);
                }
                break;
            // each a member, as _flate, referred to by _decoder
            case method::bzip2:
                _bzip2.emplace(io::reader(tracked_ptr(&*_range)));
                _decoder = io::reader(tracked_ptr(&*_bzip2));
                break;
            // the decoders whose header asks for memory (a dictionary, a
            // window) bound by the read's max_memory, refused before it is
            // taken (DESIGN 1016; before, the defaults whatever the read's)
            case method::lzma:
                _lzma_header.emplace(io::reader(tracked_ptr(&*_range)), (_flags & 2) ? UINT64_MAX : _entry.size);
                _lzma.emplace(io::reader(tracked_ptr(&*_lzma_header)), _limits);
                _decoder = io::reader(tracked_ptr(&*_lzma));
                break;
            case method::zstd:
                _zstd.emplace(io::reader(tracked_ptr(&*_range)), _limits);
                _decoder = io::reader(tracked_ptr(&*_zstd));
                break;
            case method::xz:
                _xz.emplace(io::reader(tracked_ptr(&*_range)), _limits);
                _decoder = io::reader(tracked_ptr(&*_xz));
                break;
            default:
                return _fail(errc::unsupported, _entry.offset, "method " + std::to_string(unsigned(_entry.method)));
        }
        return nullopt;
    }

    auto EntryReader::_async_raw_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        size_t n = size_t(std::min<uint64_t>(out.size(), _entry.compressed_size - _raw));
        auto r = co_await _archive->source.async_read_at(out.first(n), _start + _raw);   // the caller's slice, its owner with it
        if (r) {
            _raw += *r;
            if (*r < n) {
                co_return io::detail::fail(*_fail(errc::unexpected_end, _start + _raw, "data cut short"));
            }
        }
        co_return r;
    }

    auto EntryReader::_took(const expected<size_t, io::error>& n, span<const byte> out) noexcept -> optional<io::error> {
        if (!n) {
            if (_zc && data_failed(n.error())) {
                // the decoder refused what the password decrypted (the source itself did not fail)
                return _data_fail(errc::corrupt, _start, "the data does not decompress");
            }
            if (!_error) {
                if (_inflating && _flate->last_error()) {
                    _error = *_flate->last_error();
                } else {
                    _error = error(n.error(), _start);
                }
            }
            let_go();   // the first error kept (RULES 3.17; DESIGN 1016)
            return n.error();
        }
        if (*n) {
            _count += *n;
            if (_count > _entry.size) {
                return _data_fail(errc::corrupt, _start, "more data than the directory says");
            }
            _crc.update(out.first(*n));
        }
        return nullopt;
    }

    auto EntryReader::_end() noexcept -> optional<io::error> {
        if (_count != _entry.size) {
            return _data_fail(errc::corrupt, _start, "less data than the directory says");
        }
        if (!(_aes && _aes_info.version == 2) && _crc.value() != _entry.crc32) {
            return _data_fail(errc::checksum, _start, "CRC-32 mismatch");
        }
        // checked: the keys have no use left, zeroed now, not when the
        // collector sweeps this reader (RULES 3.17; DESIGN 1016)
        _ended = true;
        let_go();
        return nullopt;
    }

    auto EntryReader::_data_fail(errc code, uint64_t at, const char* text) noexcept -> optional<io::error> {
        if (_zc) {
            if (!_error) {
                _fail(errc::wrong_password, _start, "wrong password, or corrupt data");
            }
            return _io_error();
        }
        return _fail(code, at, text);
    }

    auto EntryReader::_finish() noexcept -> optional<io::error> {
        if (!_aes || _code_checked) {
            return nullopt;
        }
        _code_checked = true;
        std::byte rest[4096];
        while (_range->left()) {
            auto r = _range->read(span<byte>(rest, sizeof rest));
            if (!r) {
                return _io_fail(r.error()).error();
            }
            if (*r == 0) {
                return _fail(errc::unexpected_end, _code_at, "data cut short");
            }
        }
        uint8_t code[AesCodeSize];
        auto r = archive_read_at(*_archive, code, AesCodeSize, _code_at, _thrown);
        if (!r) {
            return _io_fail(r.error()).error();
        }
        return _check_code(code, *r);
    }

    auto EntryReader::_async_finish() noexcept -> async::task<optional<io::error>> {
        if (!_aes || _code_checked) {
            co_return nullopt;
        }
        _code_checked = true;
        slice<byte> room = managed_bytes<8192>(8192);   // the pool's reads write into it
        while (_range->left()) {
            auto r = co_await _range->async_read(room);
            if (!r) {
                co_return _io_fail(r.error()).error();
            }
            if (*r == 0) {
                co_return _fail(errc::unexpected_end, _code_at, "data cut short");
            }
        }
        auto r = co_await _archive->source.async_read_at(room.first(AesCodeSize), _code_at);
        if (!r) {
            co_return _io_fail(r.error()).error();
        }
        co_return _check_code(reinterpret_cast<const uint8_t*>(room.data()), *r);
    }

    auto EntryReader::_check_code(const uint8_t* code, size_t got) noexcept -> optional<io::error> {
        if (got < AesCodeSize) {
            return _fail(errc::unexpected_end, _code_at, "data cut short");
        }
        if (!_aes->code_matches(code)) {
            return _fail(errc::checksum, _code_at, "authentication code mismatch");
        }
        return nullopt;
    }

    auto EntryReader::RangeReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        size_t n = size_t(std::min<uint64_t>(out.size(), _left));
        auto r = co_await _archive->source.async_read_at(out.first(n), _at);   // the decoder's managed input, its owner with it
        if (r) {
            _took(reinterpret_cast<uint8_t*>(out.data()), *r);
        }
        co_return r;
    }
}

namespace sgcl::inline v1::compress::zip {
    expected<archive, error> archive::open(const string& path, const options& o) noexcept {
        return _open_path(path, _password(o), _limits(o));
    }

    expected<archive, error> archive::open(const string& path, const limits& l) noexcept {
        return _open_path(path, nullptr, l);
    }

    expected<archive, error> archive::_open_path(const string& path, Password pw, const limits& l) noexcept {
        auto f = io::open(path);
        if (!f) {
            return unexpected<error>(compress::detail::no_place(f.error()));
        }
        // rules-lint: ok the source is the library's own file, whose reads throw nothing: no exception of a source's class to rethrow
        auto a = _open_source(io::random_source(*f), std::move(pw), l);
        if (a) {
            a->_impl->source.file = *f;   // the archive's own: closed by its close()
        } else {
            (void)f->close();
        }
        return a;
    }

    expected<archive, error> archive::open(const io::random_source& source, const options& o) {
        return _open_source(source, _password(o), _limits(o));
    }

    expected<archive, error> archive::open(const io::random_source& source, const limits& l) {
        return _open_source(source, nullptr, l);
    }

    expected<archive, error> archive::_open_source(const io::random_source& source, Password pw, const limits& l) {
        (void)io::detail::kept(source, "compress::zip::archive", "random source");
        auto size = source.stream_size();
        if (!size) {
            return unexpected<error>(compress::detail::no_place(size.error()));
        }
        detail::Source s;
        s.input = source;
        s.size = *size;
        return _open(s, std::move(pw), l);
    }

    expected<archive, error> archive::_from(const slice<const byte>& data, Password pw, const limits& l) noexcept {
        detail::Source s;
        s.memory = data;
        s.size = data.size();
        // rules-lint: ok bytes in memory: no source's class to throw, and so nothing to rethrow
        return _open(s, std::move(pw), l);   // bytes in memory: nothing throws
    }

    expected<archive, error> archive::from(span<const byte> data) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), nullptr, limits{});
    }

    expected<archive, error> archive::from(span<const byte> data, const limits& l) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), nullptr, l);
    }

    expected<archive, error> archive::from(span<const byte> data, const options& o) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), _password(o), _limits(o));
    }

    async::task<expected<archive, error>> archive::_async_open_path(string path, Password pw, limits l) noexcept {
        auto f = co_await io::async_open(path);
        if (!f) {
            co_return unexpected<error>(compress::detail::no_place(f.error()));
        }
        auto a = co_await _async_open_source(io::random_source(*f), std::move(pw), l, true);
        if (a) {
            a->_impl->source.file = *f;   // the archive's own: closed by its close()
        } else {
            (void)f->close();
        }
        co_return a;
    }

    async::task<expected<archive, error>> archive::_async_open_source(io::random_source source, Password pw, limits l, bool own_file) noexcept {
        auto size = own_file ? source.stream_size() : co_await compress::detail::async_stream_size(source);
        if (!size) {
            co_return unexpected<error>(compress::detail::no_place(size.error()));
        }
        detail::Source s;
        s.input = std::move(source);
        s.size = *size;
        detail::Opener o(s.size);
        // the reads run on the pool: into one managed buffer for the
        // open (made anew only when a read needs more), which the
        // slices given to them hold
        vector<byte> b;
        while (auto r = o.next()) {
            if (b.size() < r->size) {
                b = vector<byte>(r->size);
            }
            auto got = co_await s.async_read_at(b.as_slice(0, r->size), r->offset);
            if (!got) {
                co_return unexpected<error>(error(got.error(), r->offset));
            }
            o.feed(reinterpret_cast<const uint8_t*>(b.data()), *got);
        }
        co_return _finish(s, o, std::move(pw), l);
    }

    auto archive::entries() const noexcept -> slice<const entry> {
        return _impl->entries;
    }

    auto archive::find(string_view name) const noexcept -> optional<entry> {
        for (auto& e : _impl->entries) {
            if (e.name == name) {
                return e;
            }
        }
        return nullopt;
    }

    auto archive::comment() const noexcept -> const string& {
        return _impl->comment;
    }

    auto archive::read(const entry& e, const limits& l) const -> expected<vector<byte>, error> {
        if (e.size > l.max_size) {
            return unexpected<error>(error(errc::too_large, e.offset, string("zip: entry " + std::string(e.name.as_string_view()) + ": larger than the limit")));
        }
        // the entry's reader is managed: its decoders bind its members by tracked_ptr (RULES 3.5)
        tracked_ptr<detail::EntryReader> r = make_tracked<detail::EntryReader>(_impl, e, l);
        const sgcl::detail::IngressReserve reserve = _reserve(e);
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, reserve.initial());   // every byte written before it is returned: cut to what came below
        size_t got = 0;
        std::byte probe[1];
        for (;;) {
            if (got == out.size() && got < e.size) {
                sgcl::detail::VectorOverwrite::resize(out, reserve.next(got));
            }
            // past the size, a read of one byte more: 0 runs the end's checks
            auto room = got < out.size() ? span<byte>(out.data() + got, out.size() - got) : span<byte>(probe, 1);
            auto n = r->read(room);
            if (!n) {
                return unexpected<error>(r->last_error() ? *r->last_error() : error(n.error(), e.offset));
            }
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        out.resize(got);
        detail::give_back_room(out, 0);   // a room past twice the result given back: an archive's room comes from the size its header declares, never from the input (DESIGN 1016)
        return out;
    }

    auto archive::async_read(entry e, limits l) const noexcept -> async::task<expected<vector<byte>, error>> {
        if (e.size > l.max_size) {
            co_return unexpected<error>(error(errc::too_large, e.offset, string("zip: entry " + std::string(e.name.as_string_view()) + ": larger than the limit")));
        }
        // the entry's reader is managed and read through a tracked_ptr, as
        // in read: its first read binds its decoders to its members by
        // tracked_ptr, which the unique_ptr of make_tracked forbids (RULES 3.3)
        tracked_ptr<detail::EntryReader> r = make_tracked<detail::EntryReader>(_impl, e, l);
        const sgcl::detail::IngressReserve reserve = _reserve(e);
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, reserve.initial());   // every byte written before it is returned: cut to what came below
        size_t got = 0;
        vector<byte> probe(1);   // managed: the read is given a slice with its owner (DESIGN 825)
        for (;;) {
            if (got == out.size() && got < e.size) {
                sgcl::detail::VectorOverwrite::resize(out, reserve.next(got));
            }
            // the vector's slice holds it (a stored entry's read of a
            // file runs on the pool); the probe past the size is read
            // into by no file (0 bytes are left to read), it only runs
            // the end's checks
            auto room = got < out.size() ? out.as_slice(got) : probe.as_slice();
            auto n = co_await r->async_read(room);
            if (!n) {
                co_return unexpected<error>(r->last_error() ? *r->last_error() : error(n.error(), e.offset));
            }
            if (*n == 0) {
                break;
            }
            got += *n;
            // the work of decompressing: every 64 KB the task lets the worker go
            if ((got >> 16) != ((got - *n) >> 16)) {
                co_await async::yield();
            }
        }
        out.resize(got);
        detail::give_back_room(out, 0);
        co_return out;
    }

    auto archive::close() noexcept -> expected<void, error> {
        vector<weak_ptr<detail::EntryReader>> readers;
        {
            // the work done: the password zeroed now, not when the state is
            // swept (RULES 3.17); an entry's reader copies it under the lock
            std::lock_guard<std::mutex> lock(_impl->lock);
            _impl->closed.store(true, std::memory_order_seq_cst);   // before the holds are tried (KeysHold)
            if (_impl->password) {
                _impl->password->clear();
            }
            readers = _impl->readers.take();
        }
        // every reader still alive with keys: its keys let go now, or by
        // its read under way when that read ends (DESIGN 1023 B2)
        for (const auto& w : readers) {
            if (auto r = w.lock()) {
                r->close_keys();
            }
        }
        if (_impl->source.file) {
            auto r = _impl->source.file.close();
            if (!r) {
                return unexpected<error>(compress::detail::no_place(r.error()));
            }
        }
        return {};
    }

    auto archive::_reserve(const entry& e) const noexcept -> sgcl::detail::IngressReserve {
        const uint64_t ratio = e.method == method::store ? 1 : e.method == method::deflate || e.method == method::deflate64 ? 1032 : 0;
        // what of the entry's data is here: bytes in memory, all of them; a
        // source read at offsets (a file, an SFTP file, a program's class)
        // none before they arrive — its size is its own figure
        // (stream_size), which may claim bytes it never gives (149 bytes
        // claiming 60000 set 52 MB aside, review 2026-10-29 D2): the buffer
        // grows from 64 KiB with the data, as 7z's read does
        const uint64_t size = _impl->source.size;
        const uint64_t held = _impl->source.input ? 0 : std::min(e.compressed_size, size - std::min(size, e.offset));
        return {.declared = e.size, .arrived = held, .ratio = ratio};
    }

    expected<archive, error> archive::_open(const detail::Source& s, Password pw, const limits& l) {
        detail::Opener o(s.size);
        while (auto r = o.next()) {
            std::vector<uint8_t> b(r->size);
            std::exception_ptr thrown;
            auto got = s.read_at(b.data(), b.size(), r->offset, thrown);
            if (thrown) [[unlikely]] {
                std::rethrow_exception(thrown);   // the source's class threw: its exception, to the caller of open
            }
            if (!got) {
                return unexpected<error>(error(got.error(), r->offset));
            }
            o.feed(b.data(), *got);
        }
        return _finish(s, o, std::move(pw), l);
    }

    expected<archive, error> archive::_finish(const detail::Source& s, detail::Opener& o, Password pw, const limits& l) noexcept {
        if (o.failure()) {
            return unexpected<error>(*o.failure());
        }
        auto impl = make_tracked<detail::Archive>();
        impl->source = s;
        impl->entries = sgcl::detail::VectorRelease::release(o.entries());
        impl->comment = o.comment();
        impl->password = std::move(pw);
        impl->limit = l;
        return archive(tracked_ptr<detail::Archive>(std::move(impl)));
    }
}

namespace sgcl::inline v1::compress::zip::detail {
    namespace {
        // A sealing writer whose keys are let go of: its entry ended
        unexpected<io::error> sealer_closed() noexcept {
            return io::detail::fail(io::error(io::errc::closed, "write", "zip entry"));
        }
    }

    auto Sink::write(span<const byte> d) -> expected<size_t, io::error> {
        if (_s->error) {
            return io::detail::fail(*_s->error);
        }
        if (!_s->head.empty()) {
            // a task's create, a thread's write after it: the header first
            auto h = _s->out.write(view(_s->head));
            _s->drop_head();   // written: let go of
            if (!h) {
                return io::detail::fail(_s->keep(h.error()));
            }
        }
        auto r = _s->out.write(d);
        if (!r) {
            return io::detail::fail(_s->keep(r.error()));
        }
        _s->offset += *r;
        return r;
    }

    auto Sink::async_write(slice<const byte> d) noexcept -> async::task<expected<size_t, io::error>> {
        if (_s->error) {
            co_return io::detail::fail(*_s->error);
        }
        if (_s->head.empty()) {
            co_return co_await _async_put(d, 0);
        }
        if (_s->head.size() + d.size() > HeadWithData) {
            auto h = co_await _async_put(_s->stage.stage(_s->head), _s->head.size());
            if (!h) {
                co_return h;
            }
            co_return co_await _async_put(d, 0);
        }
        co_return co_await _async_put(_s->stage.stage(_s->head, d), _s->head.size());
    }

    auto Sink::async_write_made(const std::vector<uint8_t>& made) noexcept -> async::task<expected<size_t, io::error>> {
        if (_s->error) {
            co_return io::detail::fail(*_s->error);
        }
        co_return co_await _async_put(_s->stage.stage(_s->head, view(made)), _s->head.size());
    }

    auto Sink::async_write_made(slice<const byte> made) noexcept -> async::task<expected<size_t, io::error>> {
        if (_s->error) {
            co_return io::detail::fail(*_s->error);
        }
        if (_s->head.empty()) {
            co_return co_await _async_put(made, 0);   // managed: written as it is
        }
        co_return co_await _async_put(_s->stage.stage(_s->head, made), _s->head.size());
    }

    auto Sink::_async_put(slice<const byte> b, size_t head) noexcept -> async::task<expected<size_t, io::error>> {
        auto r = co_await _s->out.async_write(b);
        if (head) {
            _s->drop_head();   // written: let go of
        }
        if (!r) {
            co_return io::detail::fail(_s->keep(r.error()));
        }
        size_t n = *r - std::min(*r, head);
        _s->offset += n;
        co_return n;
    }

    ZipSealWriter::ZipSealWriter(const io::writer& out, const ZipPassword& password, uint8_t strength) noexcept
    : _out(out) {
        const size_t salt = aes_salt_size(strength);
        crypto::random::fill(span<byte>(reinterpret_cast<byte*>(_prefix), salt));
        _aes = std::make_unique<ZipAes>(password, _prefix, strength, _prefix + salt);
        _pending = salt + 2;
    }

    auto ZipSealWriter::write(span<const byte> d) -> expected<size_t, io::error> {
        if (!_aes) {
            return _closed();
        }
        size_t done = 0;
        do {
            auto b = _chunk(d, done);
            auto r = _out.write(b);
            if (!r) {
                _fail(r.error());   // the keys zeroed now, not at the entry's close or sweep (RULES 3.17, review D1)
                return r;
            }
        } while (done < d.size());
        return d.size();
    }

    auto ZipSealWriter::async_write(slice<const byte> d) noexcept -> async::task<expected<size_t, io::error>> {
        if (!_aes) {
            co_return _closed();
        }
        size_t done = 0;
        do {
            auto b = _chunk(d, done);
            auto r = co_await _out.async_write(b);
            if (!r) {
                _fail(r.error());   // the keys zeroed now (RULES 3.17, review D1)
                co_return r;
            }
        } while (done < d.size());
        co_return d.size();
    }

    auto ZipSealWriter::finish() -> expected<void, io::error> {
        if (!_aes) {
            return _closed();
        }
        auto tail = _tail();
        _aes.reset();   // the code made: the keys zeroed now (RULES 3.17)
        auto r = _out.write(tail);
        if (!r) {
            return io::detail::fail(r);
        }
        return {};
    }

    auto ZipSealWriter::async_finish() noexcept -> async::task<expected<void, io::error>> {
        if (!_aes) {
            co_return _closed();
        }
        auto tail = _tail();
        _aes.reset();   // the code made: the keys zeroed now (RULES 3.17)
        auto r = co_await _out.async_write(tail);
        if (!r) {
            co_return io::detail::fail(r);
        }
        co_return expected<void, io::error>();
    }

    void ZipSealWriter::_fail(const io::error& e) noexcept {
        _aes.reset();
        _failure = e;
    }

    auto ZipSealWriter::_closed() const noexcept -> unexpected<io::error> {
        return _failure ? io::detail::fail(*_failure) : sealer_closed();
    }

    auto ZipSealWriter::_chunk(span<const byte> d, size_t& done) noexcept -> slice<const byte> {
        _room();
        size_t k = std::min(d.size() - done, Chunk);
        uint8_t* p = reinterpret_cast<uint8_t*>(_block.data());
        size_t at = 0;
        if (_pending) {
            sgcl::detail::copy_bytes(p, _prefix, _pending);
            at = _pending;
            _pending = 0;
        }
        sgcl::detail::copy_bytes(p + at, reinterpret_cast<const uint8_t*>(d.data()) + done, k);
        _aes->seal(p + at, k);
        done += k;
        return _block.first(at + k);
    }

    auto ZipSealWriter::_tail() noexcept -> slice<const byte> {
        _room();
        uint8_t* p = reinterpret_cast<uint8_t*>(_block.data());
        size_t at = 0;
        if (_pending) {
            sgcl::detail::copy_bytes(p, _prefix, _pending);
            at = _pending;
            _pending = 0;
        }
        _aes->code(p + at);
        return _block.first(at + AesCodeSize);
    }

    auto LzmaZipWriter::write(span<const byte> d) -> expected<size_t, io::error> {
        if (_seen == LzmaHeader) {
            return _out.write(d);
        }
        auto b = _take(d);
        if (!b.empty()) {
            auto r = _out.write(b);
            if (!r) {
                return r;
            }
        }
        return d.size();
    }

    auto LzmaZipWriter::async_write(slice<const byte> d) noexcept -> async::task<expected<size_t, io::error>> {
        if (_seen == LzmaHeader) {
            co_return co_await _out.async_write(d);
        }
        auto b = _take(d);
        if (!b.empty()) {
            auto r = co_await _out.async_write(b);
            if (!r) {
                co_return r;
            }
        }
        co_return d.size();
    }

    auto LzmaZipWriter::_take(span<const byte> d) noexcept -> slice<const byte> {
        size_t k = std::min(d.size(), LzmaHeader - _seen);
        sgcl::detail::copy_bytes(_lzma + _seen, reinterpret_cast<const uint8_t*>(d.data()), k);
        _seen += k;
        if (_seen < LzmaHeader) {
            return {};
        }
        size_t rest = d.size() - k;
        slice<byte> b = managed_bytes<32768>(ZipHeader + rest);
        uint8_t* p = reinterpret_cast<uint8_t*>(b.data());
        p[0] = 9;    // the LZMA SDK's version, 9.20
        p[1] = 20;
        p[2] = 5;    // the properties' size
        p[3] = 0;
        std::memcpy(p + 4, _lzma, 5);
        sgcl::detail::copy_bytes(p + ZipHeader, reinterpret_cast<const uint8_t*>(d.data()) + k, rest);
        return b;
    }

    EntryWriter::EntryWriter(const tracked_ptr<WriterState>& s, const entry& e, uint64_t number, uint64_t header_offset, bool utf8, bool descriptor) noexcept
    : _s(s), _sink(s), _entry(e), _number(number), _header(header_offset), _utf8(utf8), _descriptor(descriptor) {
    }

    void EntryWriter::bind() noexcept {
        // this object is held by the state's entry_writer (a tracked_ptr), no longer
        // by the unique_ptr of make_tracked: a tracked_ptr to a member may be
        // made now (RULES 3.3)
        const entry& e = _entry;
        if (e.is_directory()) {
            return;
        }
        if (_s->password && zip_aes_strength(_s->encryption)) {
            _strength = zip_aes_strength(_s->encryption);
            _crypt.emplace(io::writer(tracked_ptr(&_sink)), *_s->password, _strength);   // a member, referred to as _deflate refers to _sink
        }
        io::writer to = _crypt ? io::writer(tracked_ptr(&*_crypt)) : io::writer(tracked_ptr(&_sink));
        const auto& l = _s->level;
        switch (e.method) {
            case method::deflate:
                _deflate.emplace(to, flate::options{l.value_or(compress::level())});   // a member, referred to: no object of its own
                break;
            // each a member, as _deflate, referred to by _coder
            case method::bzip2:
                _bzip2.emplace(to, bzip2::options{.level = zip_tool_level(l, bzip2::level::standard)});
                _coder = io::writer(tracked_ptr(&*_bzip2));
                break;
            case method::lzma:
                _lzma_header.emplace(to);
                _lzma.emplace(io::writer(tracked_ptr(&*_lzma_header)), lzma::options{.level = zip_lzma_level(l)});
                _coder = io::writer(tracked_ptr(&*_lzma));
                break;
            case method::zstd:
                _zstd.emplace(to, zstd::options{.level = zip_tool_level(l, zstd::level::standard)});
                _coder = io::writer(tracked_ptr(&*_zstd));
                break;
            case method::xz:
                _xz.emplace(to, xz::options{.level = zip_lzma_level(l)});
                _coder = io::writer(tracked_ptr(&*_xz));
                break;
            default:
                break;   // store
        }
    }

    auto EntryWriter::write(span<const byte> d) -> expected<size_t, io::error> {
        if (auto e = _check(d)) {
            return io::detail::fail(*e);
        }
        _crc.update(d);
        _size += d.size();
        auto r = _deflate ? _deflate->write(d) : _coder ? _coder.write(d) : _crypt ? _crypt->write(d) : _sink.write(d);
        if (!r) {
            return r;
        }
        return d.size();
    }

    auto EntryWriter::async_write(slice<const byte> d) noexcept -> async::task<expected<size_t, io::error>> {
        if (auto e = _check(d)) {
            co_return io::detail::fail(*e);
        }
        _crc.update(d);
        _size += d.size();
        auto r = _deflate ? co_await _deflate->async_write(d)
               : _coder   ? co_await _coder.async_write(d)
               : _crypt   ? co_await _crypt->async_write(d)
                          : co_await _sink.async_write(d);
        if (!r) {
            co_return r;
        }
        co_return d.size();
    }

    auto EntryWriter::async_close() noexcept -> async::task<expected<void, io::error>> {
        if (_done) {
            co_return _kept();
        }
        _done = true;
        if (_deflate || _coder) {
            auto r = _deflate ? co_await _deflate->async_close() : co_await _coder.async_close();
            _release();
            if (!r) {
                _let_go_keys();
                co_return r;
            }
        }
        if (_crypt) {
            if (auto r = co_await _crypt->async_finish(); !r) {   // the keys zeroed either way
                co_return r;
            }
        }
        auto d = _finish();
        if (d.empty() && _s->head.empty()) {
            co_return _kept();   // no descriptor, the local header written
        }
        auto r = co_await _sink.async_write_made(d);   // the descriptor, or the local header still waiting
        if (!r) {
            co_return io::detail::fail(r);
        }
        co_return expected<void, io::error>();
    }

    void EntryWriter::_release() noexcept {
        _coder = io::writer();
        _deflate.reset();
        _bzip2.reset();
        _lzma.reset();
        _lzma_header.reset();
        _zstd.reset();
        _xz.reset();
    }

    auto EntryWriter::_kept() const noexcept -> expected<void, io::error> {
        if (_s->error) {
            return io::detail::fail(*_s->error);
        }
        return {};
    }

    auto EntryWriter::_check(span<const byte> d) noexcept -> optional<io::error> {
        if (_s->error) {
            return _s->error;
        }
        if (_done || _s->current != _number) {
            return io::error(io::errc::closed, "write", "zip entry");   // the entry's own: the archive goes on
        }
        if (!d.empty() && _entry.is_directory()) {
            return _s->keep(io::error(make_error_code(errc::invalid_argument), "write", "zip directory entry"),
                            compress::detail::no_place(errc::invalid_argument, string("zip: entry " + std::string(_entry.name.as_string_view()) + ": data for a directory")));
        }
        if (!d.empty() && !_descriptor && _s->sized_entry != _number) {
            // its local header said it is empty (add's own writer: never reached)
            return _s->keep(io::error(make_error_code(errc::invalid_argument), "write", "zip entry"),
                            compress::detail::no_place(errc::invalid_argument, string("zip: entry " + std::string(_entry.name.as_string_view()) + ": data for an empty entry")));
        }
        return nullopt;
    }

    auto EntryWriter::_end() -> expected<void, io::error> {
        auto d = _finish();
        if (d.empty() && _s->head.empty()) {
            return _kept();   // no descriptor, the local header written
        }
        auto r = _sink.write(view(d));   // the descriptor, or a task's local header still waiting
        if (!r) {
            return io::detail::fail(r);
        }
        return {};
    }

    auto EntryWriter::_finish() noexcept -> std::vector<uint8_t> {
        uint64_t data_end = _s->offset;
        // a whole stored entry (WriterAccess::add_stored) takes its size,
        // stored as it is; its local header has no extra field, so the
        // data does not start where _data_start() counts the timestamp's
        uint64_t csize = _s->sized_entry == _number ? _size : data_end - _data_start();
        bool zip64 = _size >= 0xFFFFFFFF || csize >= 0xFFFFFFFF;
        std::vector<uint8_t> d;
        if (!_descriptor) {
            // the local header holds the CRC and the sizes (all 0): no descriptor
            _central(csize);
            _s->current = 0;
            return d;
        }
        put_le32(d, DescriptorSignature);
        put_le32(d, _crc_written());
        if (zip64) {
            put64(d, csize);
            put64(d, _size);
        } else {
            put_le32(d, uint32_t(csize));
            put_le32(d, uint32_t(_size));
        }
        _central(csize);
        _s->current = 0;
        return d;
    }

    void EntryWriter::_central(uint64_t csize) noexcept {
        bool big_size = _size >= 0xFFFFFFFF, big_csize = csize >= 0xFFFFFFFF, big_offset = _header >= 0xFFFFFFFF;
        bool zip64 = big_size || big_csize || big_offset;
        auto& o = _s->central;
        auto [date, tm] = to_dos(_entry.modified);
        uint32_t mode = uint32_t(_entry.mode) | (_entry.is_directory() ? S_IFDIR : _entry.symlink ? S_IFLNK : S_IFREG);
        const uint16_t version = zip_version_needed(_entry.method, zip64, bool(_crypt));
        put_le32(o, CentralSignature);
        put16(o, (3u << 8) | version);
        put16(o, version);
        put16(o, zip_flags(_entry.method, _utf8, bool(_crypt), _descriptor));
        put16(o, _crypt ? AesMethod : uint16_t(_entry.method));
        put16(o, tm);
        put16(o, date);
        put_le32(o, _crc_written());
        put_le32(o, big_csize ? 0xFFFFFFFF : uint32_t(csize));
        put_le32(o, big_size ? 0xFFFFFFFF : uint32_t(_size));
        put16(o, uint32_t(_entry.name.size()));
        size_t z64 = (big_size ? 8 : 0) + (big_csize ? 8 : 0) + (big_offset ? 8 : 0);
        size_t xlen = (zip64 ? 4 + z64 : 0) + (_timestamp() ? 9 : 0) + (_crypt ? 11 : 0);
        put16(o, uint32_t(xlen));
        put16(o, uint32_t(_entry.comment.size()));
        put16(o, 0);
        put16(o, 0);
        // the Unix mode in the upper half, and in the low byte the DOS
        // bits Go and Info-ZIP set: 0x10 a directory, 0x01 read-only
        uint32_t dos = (_entry.is_directory() ? 0x10u : 0u) | ((uint32_t(_entry.mode) & 0222) == 0 ? 0x01u : 0u);
        put_le32(o, mode << 16 | dos);
        put_le32(o, big_offset ? 0xFFFFFFFF : uint32_t(_header));
        auto n = _entry.name.as_string_view();
        o.insert(o.end(), n.begin(), n.end());
        if (zip64) {
            put16(o, 0x0001);
            put16(o, uint32_t(z64));
            if (big_size) put64(o, _size);
            if (big_csize) put64(o, csize);
            if (big_offset) put64(o, _header);
        }
        if (_timestamp()) {
            put16(o, 0x5455);
            put16(o, 5);
            o.push_back(1);
            put_le32(o, uint32_t(_entry.modified.unix_seconds()));
        }
        if (_crypt) {
            put_aes_extra(o, _strength, _entry.method);
        }
        auto c = _entry.comment.as_string_view();
        o.insert(o.end(), c.begin(), c.end());
        ++_s->count;
    }
}

namespace sgcl::inline v1::compress::zip {
    writer::writer(const io::writer& out)
    : _s(((void)io::detail::kept_by_stream(out, "compress", "zip", "writer"), make_tracked<detail::WriterState>())) {   // an empty out refused before the state is made (DESIGN 782)
        _s->out = out;
    }

    writer::writer(const io::writer& out, const options& o)
    : _s(((void)io::detail::kept_by_stream(out, "compress", "zip", "writer"), make_tracked<detail::WriterState>())) {   // an empty out refused before the state is made (DESIGN 782)
        _s->out = out;
        _s->method = o.method;
        _s->level = o.level;
        _s->encryption = o.encryption;
        if (o.password) {
            _s->password = std::make_unique<detail::ZipPassword>(*o.password);
        }
    }

    auto writer::_held() const -> detail::WriterState& {
        return *io::detail::held(_s, "compress::zip::writer");
    }

    auto writer::_named(const string& name, bool empty) const -> entry {
        entry e;
        e.name = name;
        e.method = empty ? method::store : _s->method;
        e.modified = time::now();
        if (e.is_directory()) {
            e.method = method::store;
            e.mode = io::permissions(0755);
        }
        return e;
    }

    auto writer::create(const string& name) const -> expected<io::writer, error> {
        _held();
        return create(_named(name, false));
    }

    auto writer::async_create(string name) const -> async::task<expected<io::writer, error>> {
        _held();
        return _co_create(*this, _named(name, false));
    }

    auto writer::create(const entry& e) const -> expected<io::writer, error> {
        _held();
        _end_current();   // an error kept
        return _create(e, false, false);
    }

    namespace {
        // add's data under a name ending in '/' (a directory): refused and
        // kept, as 7z's and tar's add refuse it (DESIGN 1023 Q5); after the
        // close or a kept error, the create's answer stands
        expected<void, error> refuse_directory_data(detail::WriterState& s, const entry& e, bool data) noexcept {
            if (!data || !e.is_directory() || s.closed || s.failure) {
                return {};
            }
            const error refused = compress::detail::no_place(errc::invalid_argument, string("zip: data for a directory: ") + e.name);
            s.keep(io::error(make_error_code(errc::invalid_argument), "add", e.name), refused);
            return unexpected<error>(refused);
        }
    }

    auto writer::add(const string& name, span<const byte> data) const -> expected<void, error> {
        _held();
        entry e = _named(name, data.empty());
        _end_current();   // an error kept
        if (auto no = refuse_directory_data(*_s, e, !data.empty()); !no) {
            return no;
        }
        auto w = _create(e, false, data.empty());   // an empty one: no descriptor
        if (!w) {
            return unexpected<error>(w.error());
        }
        if (auto r = w->write(data); !r) {
            return _kept();
        }
        return _end_current();
    }

    auto detail::WriterAccess::add(const writer& w, const entry& e, span<const byte> data) -> expected<void, error> {
        w._held();
        entry s = e;
        if (data.empty()) {
            s.method = method::store;
        }
        w._end_current();   // an error kept
        if (auto no = refuse_directory_data(*w._s, s, !data.empty()); !no) {
            return no;
        }
        auto x = w._create(s, false, data.empty());   // an empty one: no descriptor
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (auto r = x->write(data); !r) {
            return w._kept();
        }
        return w._end_current();
    }

    auto detail::WriterAccess::add_stored(const writer& w, const entry& e, span<const byte> data) -> expected<void, error> {
        w._held();
        entry s = e;
        s.method = method::store;
        w._end_current();   // an error kept
        if (!w._s->password && !s.is_directory() && data.size() < 0xFFFFFFFF) {
            hash::crc32 crc;
            crc.update(data);
            w._s->sized.emplace(crc.value(), uint64_t(data.size()));
        }
        auto x = w._create(s, false, data.empty());
        w._s->sized.reset();   // a create refused before its header
        if (!x) {
            return unexpected<error>(x.error());
        }
        if (auto r = x->write(data); !r) {
            return w._kept();
        }
        return w._end_current();
    }

    auto writer::async_add(string name, slice<const byte> data) const -> async::task<expected<void, error>> {
        _held();
        return _co_add(*this, std::move(name), std::move(data));
    }

    auto writer::_co_add(writer z, string name, slice<const byte> data) noexcept -> async::task<expected<void, error>> {
        entry e = z._named(name, data.empty());
        co_await _co_end_current(z._s);   // an error kept
        if (auto no = refuse_directory_data(*z._s, e, !data.empty()); !no) {
            co_return no;
        }
        auto w = z._create(e, true, data.empty());   // an empty one: no descriptor
        if (!w) {
            co_return unexpected<error>(w.error());
        }
        if (auto r = co_await w->async_write(data); !r) {
            co_return z._kept();
        }
        co_return co_await _co_end_current(z._s);
    }

    auto writer::add_file(string_view path, const string& name) const -> expected<void, error> {
        if (_held().failure) {
            return _kept();
        }
        if (_s->closed) {
            auto w = create(name);   // the error of a create after close, kept
            return unexpected<error>(w.error());
        }
        auto source = compress::detail::open_source(path, name, "zip");
        if (!source) {
            return unexpected<error>(source.error());
        }
        entry e;
        e.name = name;
        e.method = source->info.size == 0 ? method::store : _s->method;
        e.modified = compress::detail::datetime_of(source->info.modified);
        e.mode = io::permissions(unsigned(source->info.mode) & 07777);
        auto w = create(e);
        if (!w) {
            (void)source->file.close();
            return unexpected<error>(w.error());
        }
        auto copied = io::copy(*w, source->file);
        (void)source->file.close();
        if (!copied && !_s->failure) {
            // the read failed: the entry would end short of the file
            _s->keep(copied.error(), compress::detail::archive_error(copied.error()));
        }
        if (_s->failure) {
            return _kept();
        }
        return _end_current();
    }

    auto writer::async_add_file(string path) const -> async::task<expected<void, error>> {
        _held();
        string name(io::path::detail::base_view(path.as_string_view()));
        return _co_add_file(*this, std::move(path), std::move(name));
    }

    auto writer::async_add_file(string path, string name) const -> async::task<expected<void, error>> {
        _held();
        return _co_add_file(*this, std::move(path), std::move(name));
    }

    auto writer::_co_add_file(writer z, string path, string name) noexcept -> async::task<expected<void, error>> {
        auto& s = *z._s;
        if (s.failure) {
            co_return z._kept();
        }
        if (s.closed) {
            auto w = z._create(z._named(name, false), true, false);   // the error of a create after close, kept
            co_return unexpected<error>(w.error());
        }
        auto source = co_await compress::detail::async_open_source(path, name, "zip");
        if (!source) {
            co_return unexpected<error>(source.error());
        }
        entry e;
        e.name = name;
        e.method = source->info.size == 0 ? method::store : s.method;
        e.modified = compress::detail::datetime_of(source->info.modified);
        e.mode = io::permissions(unsigned(source->info.mode) & 07777);
        co_await _co_end_current(z._s);   // an error kept
        auto w = z._create(e, true, false);
        if (!w) {
            (void)source->file.close();
            co_return unexpected<error>(w.error());
        }
        auto copied = co_await io::async_copy(*w, source->file);
        (void)source->file.close();
        if (!copied && !s.failure) {
            // the read failed: the entry would end short of the file
            s.keep(copied.error(), compress::detail::archive_error(copied.error()));
        }
        if (s.failure) {
            co_return z._kept();
        }
        co_return co_await _co_end_current(z._s);
    }

    auto writer::set_comment(const string& comment) const -> expected<void, error> {
        if (_held().failure) {
            return _kept();
        }
        if (_s->closed) {
            // the end record is written: the one answer after the close of
            // the three writers, as _check gives it (DESIGN 1023 point 7)
            const io::error closed(io::errc::closed, "set_comment", "zip");
            _s->keep(closed, compress::detail::no_place(closed));
            return _kept();
        }
        if (comment.size() > detail::MaxComment) {
            _s->keep(io::error(make_error_code(errc::invalid_argument), "set_comment", "zip"),
                     compress::detail::no_place(errc::invalid_argument, string("zip: comment longer than 65535 bytes")));
            return _kept();
        }
        _s->comment = comment;
        return {};
    }

    auto writer::close() const -> expected<void, error> {
        auto& s = _held();
        if (!s.closed) {
            _end_current();
            s.closed = true;
            _directory();
            detail::Sink(_s).write(s.central.bytes());
            s.let_go();   // the work done: the secret zeroed now, not when the state is swept (RULES 3.17), the records and the names let go of
        }
        return _kept();
    }

    auto writer::async_close() const -> async::task<expected<void, error>> {
        _held();
        return _co_close(*this);
    }

    auto writer::_co_close(writer z) noexcept -> async::task<expected<void, error>> {
        auto& s = *z._s;
        if (!s.closed) {
            co_await _co_end_current(z._s);
            s.closed = true;
            z._directory();
            co_await detail::Sink(z._s).async_write_made(s.central.bytes());
            s.let_go();   // the work done: the secret zeroed now, not when the state is swept (RULES 3.17), the records and the names let go of
        }
        co_return z._kept();
    }

    bool writer::is_closed() const {
        return _held().closed;
    }

    auto writer::last_error() const -> const optional<error>& {
        return _held().failure;
    }

    auto writer::_kept() const noexcept -> expected<void, error> {
        if (_s->failure) {
            return unexpected<error>(*_s->failure);
        }
        return {};
    }

    auto writer::_create(const entry& e, bool task, bool empty) const -> expected<io::writer, error> {
        if (!_s->failure) {
            if (auto r = _check(e); !r) {
                _s->keep(r.error().io_error() ? *r.error().io_error() : io::error(make_error_code(r.error().code()), "create", e.name), r.error());
                return unexpected<error>(r.error());
            }
        }
        return io::writer(_begin(e, task, empty));
    }

    auto writer::_check(const entry& e) const noexcept -> expected<void, error> {
        if (_s->closed) {
            return unexpected<error>(compress::detail::no_place(io::error(io::errc::closed, "create", "zip")));   // one answer after the close in the three writers (DESIGN 1023)
        }
        if (e.name.size() > 65535 || e.comment.size() > 65535) {
            return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: name or comment longer than 65535 bytes")));
        }
        // what extract refuses is not written either, and the UTF-8 flag
        // only for UTF-8 (audit compress-enc 10)
        if (!e.is_local()) {
            return unexpected<error>(compress::detail::no_place(
                errc::invalid_argument, string("zip: a name that leaves the directory (absolute, a '..' above the start, a '\\' or a NUL): ") + e.name));
        }
        if (!sgcl::utf8::valid(e.name.as_string_view()) || !sgcl::utf8::valid(e.comment.as_string_view())) {
            return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: a name or comment that is not UTF-8")));
        }
        switch (e.method) {
            case method::store:
            case method::deflate:
            case method::bzip2:
            case method::lzma:
            case method::zstd:
            case method::xz:
                break;
            case method::deflate64:
                return unexpected<error>(compress::detail::no_place(errc::unsupported, string("zip: deflate64 is read, not written")));
            default:
                return unexpected<error>(compress::detail::no_place(errc::unsupported, string("zip: method " + std::to_string(unsigned(e.method)) + " is not written")));
        }
        if (_s->password) {
            if (_s->encryption == encryption::zip_crypto) {
                return unexpected<error>(compress::detail::no_place(errc::unsupported, string("zip: ZipCrypto is read, not written")));
            }
            if (_s->encryption != encryption::aes128 && _s->encryption != encryption::aes192 && _s->encryption != encryption::aes256) {
                return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: a password and no encryption to write with")));
            }
        }
        // a name through a symbolic link of the archive, or a link an
        // earlier name goes through, as extract refuses them (the target
        // is the data, not known here); counted once the entry is taken
        using Kind = compress::detail::WrittenNames::Kind;
        if (const char* why = _s->names.take(e.name.as_string_view(), e.symlink && !e.is_directory() ? Kind::symlink : Kind::other, {})) {
            return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: ") + why + ": " + e.name));
        }
        return {};
    }

    auto writer::_begin(const entry& e, bool task, bool empty) const -> tracked_ptr<detail::EntryWriter> {
        bool utf8 = false;
        for (char c : e.name.as_string_view()) {
            utf8 |= uint8_t(c) >= 0x80;
        }
        for (char c : e.comment.as_string_view()) {
            utf8 |= uint8_t(c) >= 0x80;
        }
        uint64_t header = _s->offset;
        std::vector<uint8_t> h;
        auto [date, tm] = detail::to_dos(e.modified);
        int64_t t = e.modified.unix_seconds();
        bool stamp = t >= 0 && t <= int64_t(UINT32_MAX);
        const method m = e.is_directory() ? method::store : e.method;
        const uint8_t strength = _s->password && !e.is_directory() ? detail::zip_aes_strength(_s->encryption) : 0;
        const bool encrypted = strength != 0;
        // a directory and add's empty entry have no data: their local
        // header's CRC and sizes (0) are right, and no descriptor follows
        // (stored, as both are; not encrypted: AE-2 data has a salt and a MAC)
        // a whole stored entry (WriterAccess::add_stored): its CRC and sizes known, in the header
        const bool sized = _s->sized && m == method::store && !encrypted && !e.is_directory() && _s->sized->second < 0xFFFFFFFF;
        const uint32_t crc = sized ? _s->sized->first : 0;
        const uint32_t size = sized ? uint32_t(_s->sized->second) : 0;
        _s->sized.reset();
        const bool descriptor = !(e.is_directory() || (empty && !encrypted && m == method::store) || sized);
        // the whole stored entry's local header has no extra field, so that
        // its name and data stand at fixed offsets (an OpenDocument
        // package's mimetype, ODF 1.3 Part 2, 3.3: the media type at 38);
        // its extended timestamp is in the central record alone
        const bool local_stamp = stamp && !sized;
        detail::put_le32(h, detail::LocalSignature);
        detail::put16(h, detail::zip_version_needed(m, false, encrypted));
        detail::put16(h, detail::zip_flags(m, utf8, encrypted, descriptor));
        detail::put16(h, encrypted ? detail::AesMethod : uint16_t(m));
        detail::put16(h, tm);
        detail::put16(h, date);
        detail::put_le32(h, crc);
        detail::put_le32(h, size);
        detail::put_le32(h, size);
        detail::put16(h, uint32_t(e.name.size()));
        detail::put16(h, (local_stamp ? 9 : 0) + (encrypted ? 11 : 0));
        auto n = e.name.as_string_view();
        h.insert(h.end(), n.begin(), n.end());
        if (local_stamp) {
            detail::put16(h, 0x5455);
            detail::put16(h, 5);
            h.push_back(1);
            detail::put_le32(h, uint32_t(t));
        }
        if (encrypted) {
            detail::put_aes_extra(h, strength, m);
        }
        if (!task) {
            detail::Sink(_s).write(detail::view(h));   // a failure kept in _s->error
        } else if (!_s->error) {
            _s->offset += h.size();
            _s->set_head(std::move(h));
        }
        entry copy = e;
        copy.method = m;
        copy.encryption = encrypted ? _s->encryption : encryption::none;   // what the entry writer encrypts by: the same test
        uint64_t number = ++_s->number;
        _s->current = number;
        _s->sized_entry = sized ? number : 0;
        _s->entry_writer = make_tracked<detail::EntryWriter>(_s, copy, number, header, utf8, descriptor);
        _s->entry_writer->bind();   // the coders over the members, now that the state's tracked_ptr holds the object (RULES 3.3)
        return _s->entry_writer;
    }

    auto writer::_end_current() const -> expected<void, error> {
        if (!_s->entry_writer) {
            return {};
        }
        auto c = _s->entry_writer;
        _s->entry_writer = nullptr;
        c->close();   // an error kept
        return _kept();
    }

    auto writer::_co_end_current(tracked_ptr<detail::WriterState> s) noexcept -> async::task<expected<void, error>> {
        if (s->entry_writer) {
            auto c = s->entry_writer;
            s->entry_writer = nullptr;
            co_await c->async_close();   // an error kept
        }
        if (s->failure) {
            co_return unexpected<error>(*s->failure);
        }
        co_return expected<void, error>();
    }

    void writer::_directory() const noexcept {
        auto& o = _s->central;
        uint64_t cd_offset = _s->offset;
        uint64_t cd_size = o.size();
        uint64_t count = _s->count;
        bool zip64 = count >= 0xFFFF || cd_size >= 0xFFFFFFFF || cd_offset >= 0xFFFFFFFF;
        if (zip64) {
            uint64_t end64 = cd_offset + cd_size;
            detail::put_le32(o, detail::End64Signature);
            detail::put64(o, 44);
            detail::put16(o, (3u << 8) | 45);
            detail::put16(o, 45);
            detail::put_le32(o, 0);
            detail::put_le32(o, 0);
            detail::put64(o, count);
            detail::put64(o, count);
            detail::put64(o, cd_size);
            detail::put64(o, cd_offset);
            detail::put_le32(o, detail::Locator64Signature);
            detail::put_le32(o, 0);
            detail::put64(o, end64);
            detail::put_le32(o, 1);
        }
        detail::put_le32(o, detail::EndSignature);
        detail::put16(o, 0);
        detail::put16(o, 0);
        detail::put16(o, zip64 ? 0xFFFF : uint32_t(count));
        detail::put16(o, zip64 ? 0xFFFF : uint32_t(count));
        detail::put_le32(o, zip64 ? 0xFFFFFFFF : uint32_t(cd_size));
        detail::put_le32(o, zip64 ? 0xFFFFFFFF : uint32_t(cd_offset));
        detail::put16(o, uint32_t(_s->comment.size()));
        auto c = _s->comment.as_string_view();
        o.insert(o.end(), c.begin(), c.end());
    }
}

namespace sgcl::inline v1::compress::detail {
    expected<void, error> zip_extract(string_view archive_path, string_view directory, const zip::options& o) {
        const uint64_t max_size = o.max_size;
        auto a = zip::archive::open(string(archive_path), o);   // closed before the return: the path's copy beside the open (DESIGN 967)
        if (!a) {
            return unexpected(a.error());
        }
        struct Close {
            zip::archive& a;
            ~Close() {
                (void)a.close();
            }
        } close{*a};
        // every name checked, the entries counted, the sizes summed, and
        // every link's target read and checked, before anything is written
        const auto& entries = a->entries();
        if (o.max_entries && entries.size() > o.max_entries) {
            return unexpected(no_place(errc::too_large, string("zip: more entries than max_entries")));
        }
        ArchiveLinks links;   // the symbolic links with their targets, handed to the writer
        uint64_t total = 0;
        for (const auto& e : entries) {
            if (!e.is_local()) {
                return unexpected(no_place(errc::insecure_path, string("zip: an entry's name leaves the directory: ") + e.name));
            }
            // against what is left of the bound: a sum past 2^64 would wrap below it
            if (max_size && e.size > max_size - total) {
                return unexpected(no_place(errc::too_large, string("zip: the files are larger than max_size")));
            }
            total += e.size;
            if (e.encryption != zip::encryption::none && !o.password) {
                return unexpected(no_place(errc::password_required, string("zip: entry ") + e.name + ": encrypted, no password given"));
            }
            if (e.is_symlink() && !e.is_directory()) {
                auto target = a->read(e, limits{4096, o.max_memory, limits{}.max_entries});
                if (!target) {
                    return unexpected(target.error());
                }
                std::string t(reinterpret_cast<const char*>(target->data()), target->size());
                if (!sgcl::io::detail::link_stays_inside(e.name.as_string_view(), t)) {
                    return unexpected(no_place(errc::insecure_path, string("zip: a link's target leaves the directory: ") + e.name));
                }
                // rules-lint: ok no secret: t is a symbolic link's target, the archive's own data (a plaintext, no secret by RULES 3.17's
                // module rule); the password stays in o.password (secret_text) and in the archive's detail::ZipPassword (secret_text), never in links
                links.symlink(e.name.as_string_view(), t);
            }
        }
        // every name against every symbolic link of the archive (all are known now), and the links' chains
        for (const auto& e : entries) {
            if (links.through_link(e.name.as_string_view())) {
                return unexpected(no_place(errc::insecure_path, string("zip: an entry's name goes through a symbolic link of the archive: ") + e.name));
            }
        }
        if (const std::string* bad = links.escaping()) {
            return unexpected(no_place(errc::insecure_path, string("zip: a link's target goes through a symbolic link of the archive: " + *bad)));
        }
        TreeWriter out;
        if (auto started = out.start(directory); !started) {
            return started;
        }
        out.take_links(std::move(links));
        for (const auto& e : entries) {
            std::string_view name = e.name.as_string_view();
            if (e.is_directory()) {
                if (auto made = out.directory(name, e.mode); !made) {
                    return made;
                }
                continue;
            }
            if (e.is_symlink()) {
                continue;   // listed with its target in the first round, made by finish
            }
            // the entry's reader itself, held by its tracked_ptr: its last_error is the whole error
            tracked_ptr<zip::detail::EntryReader> r = make_tracked<zip::detail::EntryReader>(a->_impl, e, a->_impl->limit);   // the options' max_memory reaches the decoders (DESIGN 1023 B3)
            auto made = out.file(name, e.mode, optional<time::datetime>(e.modified), r, e.offset);
            // its keys let go of when the file is done, however it ended: a
            // reader read to its end or failed has let them go itself, one
            // whose file failed to be written has not (RULES 3.17; DESIGN 1016)
            r->let_go();
            if (!made) {
                return made;
            }
        }
        return out.finish();
    }

    expected<void, error> zip_create(string_view directory, string_view archive_path, const zip::options& o) {
        auto tree = list_tree(directory);
        if (!tree) {
            return unexpected(tree.error());
        }
        auto file = io::create(string(archive_path));   // closed before the return: the path's copy beside the system call (DESIGN 967)
        if (!file) {
            return unexpected(no_place(file.error()));
        }
        auto write_all = [&]() -> expected<void, error> {
            zip::writer w(*file, o);
            for (const auto& t : *tree) {
                zip::entry e;
                e.modified = datetime_of(t.modified);
                e.mode = io::permissions(unsigned(t.mode) & 07777);
                e.method = o.method;
                if (t.type == io::file_type::directory) {
                    e.name = string(t.name + "/");
                    e.method = zip::method::store;
                } else {
                    e.name = string(t.name);
                    e.symlink = t.type == io::file_type::symlink;
                    if (t.type == io::file_type::regular && t.size == 0) {
                        e.method = zip::method::store;   // as add() stores an empty entry
                    }
                }
                auto out = w.create(e);
                if (!out) {
                    return unexpected(out.error());
                }
                if (t.type == io::file_type::symlink) {
                    (void)out->write(span<const byte>(reinterpret_cast<const byte*>(t.target.data()), t.target.size()));
                } else if (t.type == io::file_type::regular) {
                    auto in = io::open(string(t.path));
                    if (!in) {
                        return unexpected(no_place(in.error()));
                    }
                    auto copied = io::copy(*out, *in);
                    (void)in->close();
                    if (!copied) {
                        return unexpected(archive_error(copied.error()));
                    }
                }
            }
            return w.close();
        };
        auto r = write_all();
        if (auto c = file->close(); r && !c) {
            r = unexpected(no_place(c.error()));
        }
        if (!r) {
            (void)io::remove(archive_path);
        }
        return r;
    }
}

namespace sgcl::inline v1::compress::zip::detail {
    expected<size_t, io::error> archive_read_at(const Archive& a, uint8_t* dst, size_t n, uint64_t off, sgcl::detail::StoredException& thrown) noexcept {
        std::exception_ptr caught;   // on this stack: never kept raw in the reader (a managed object)
        auto r = a.source.read_at(dst, n, off, caught);
        if (caught) [[unlikely]] {
            thrown = std::move(caught);
        }
        return r;
    }
}

namespace sgcl::inline v1::compress::zip::detail {
    void Opener::_fail(errc c, uint64_t at, const char* text) noexcept {
        _error = error(c, at, string(text));
        _step = Step::done;
    }

    // The first error kept: every later read answers it, so the keys are
    // let go of here (RULES 3.17; DESIGN 1016)
    auto EntryReader::_io_fail(const io::error& e) noexcept -> expected<size_t, io::error> {
        _error = error(e, _entry.offset);
        let_go();
        return io::detail::fail(e);
    }

    auto EntryReader::_fail(errc code, uint64_t at, const std::string& text) noexcept -> optional<io::error> {
        _error = error(code, at, string("zip: entry " + std::string(_entry.name.as_string_view()) + ": " + text));
        let_go();
        return _io_error();
    }
}

namespace sgcl::inline v1::compress::zip {
    auto writer::async_create(entry e) const -> async::task<expected<io::writer, error>> {
        _held();
        return _co_create(*this, std::move(e));
    }

    auto writer::_co_create(writer z, entry e) noexcept -> async::task<expected<io::writer, error>> {
        co_await _co_end_current(z._s);   // an error kept
        co_return z._create(e, true, false);
    }
}

namespace sgcl::inline v1::compress::zip {
    expected<archive, error> archive::open(const string& path) noexcept {
        return open(path, options{});
    }

    async::task<expected<archive, error>> archive::async_open(string path) noexcept {
        return _async_open_path(std::move(path), nullptr, limits{});
    }

    async::task<expected<archive, error>> archive::async_open(string path, limits l) noexcept {
        return _async_open_path(std::move(path), nullptr, l);
    }

    expected<archive, error> archive::open(const io::random_source& source) {
        return _open_source(source, nullptr, limits{});
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source) {
        (void)io::detail::kept(source, "compress::zip::archive", "random source");   // an empty source: invalid_argument at the call, before the task
        return _async_open_source(std::move(source), nullptr, limits{}, false);
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source, limits l) {
        (void)io::detail::kept(source, "compress::zip::archive", "random source");
        return _async_open_source(std::move(source), nullptr, l, false);
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source, options o) {
        (void)io::detail::kept(source, "compress::zip::archive", "random source");
        return _async_open_source(std::move(source), _password(o), _limits(o), false);
    }

    auto archive::reader(const entry& e) const noexcept -> expected<io::reader, error> {
        return reader(e, _impl->limit);
    }

    auto archive::read(const entry& e) const -> expected<vector<byte>, error> {
        return read(e, _impl->limit);
    }

    auto archive::async_read(const entry& e) const noexcept -> async::task<expected<vector<byte>, error>> {
        return async_read(e, _impl->limit);
    }

    auto archive::read(string_view name) const -> expected<vector<byte>, error> {
        return read(name, _impl->limit);
    }

    auto writer::add_file(string_view path) const -> expected<void, error> {
        return add_file(path, string(io::path::detail::base_view(path)));   // the name a string of its own, as the entry keeps it
    }
}

namespace sgcl::inline v1::compress::zip {
    expected<void, error> extract(string_view archive_path, string_view directory, const options& o) {
        return compress::detail::zip_extract(archive_path, directory, o);
    }

    expected<void, error> create(string_view directory, string_view archive_path, const options& o) {
        return compress::detail::zip_create(directory, archive_path, o);
    }
}

namespace sgcl::inline v1::compress::zip::detail {
    namespace {
        // pw reset on every way out of the call on the pool (RULES 3.17)
        struct LetGo {
            TakenPassword& pw;

            ~LetGo() {
                pw.reset();
            }
        };
    }

    expected<void, error> zip_extract_letting_go(string_view archive_path, string_view directory, const options& o, TakenPassword& pw) {
        LetGo let_go{pw};
        return compress::detail::zip_extract(archive_path, directory, with_password(o, pw));
    }

    expected<void, error> zip_create_letting_go(string_view directory, string_view archive_path, const options& o, TakenPassword& pw) {
        LetGo let_go{pw};
        return compress::detail::zip_create(directory, archive_path, with_password(o, pw));
    }
}
