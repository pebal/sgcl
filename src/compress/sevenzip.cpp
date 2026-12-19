//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/sevenzip.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/generator.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_folder.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/core/weak_ptr.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/functions.h>
#include <sgcl/io/path.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/io/writer.h>

#include <sgcl/compress/sevenzip.h>
#include <sgcl/compress/detail/files.h>
#include <src/compress/sevenzip_state.h>
#include <sgcl/core/detail/park.h>
#include <src/io/pool.h>
#include <cstdlib>
#include <memory>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::sevenzip::detail {
    constinit std::atomic<void (*)(size_t)> header_block_test_hook = {nullptr};

    namespace {
        // A header's bytes for the call that reads or decodes them (the next
        // header, a packed header's output): plain memory freed when the
        // call returns, grown by realloc - in place where the allocator can,
        // else one move of the bytes held, the old block given back at once.
        // A vector's resize made the new block beside the old one, copied
        // and freed it, and malloc kept the freed blocks of a doubling
        // resident: 64 MiB more for one open at the 64 MiB cap (review
        // 2026-10-29). Never zeroed: every byte read is written first
        class HeaderBlock {
        public:
            uint8_t* data() const noexcept {
                return _p.get();
            }

            size_t size() const noexcept {
                return _n;
            }

            // n bytes, the first size() kept; a refused allocation ends the
            // program (os::memory_refused)
            void resize(size_t n) noexcept {
                if (n == _n) {
                    return;
                }
                void* p = std::realloc(_p.get(), n ? n : 1);
                if (!p) [[unlikely]] {
                    sgcl::detail::os::memory_refused("a 7z header", n);
                }
                (void)_p.release();   // realloc took the old block
                _p.reset(static_cast<uint8_t*>(p));
                _n = n;
                if (auto hook = header_block_test_hook.load(std::memory_order_relaxed)) [[unlikely]] {
                    hook(n);   // the tests' figure of this memory (sevenzip.h)
                }
            }

        private:
            struct Free {
                void operator()(uint8_t* p) const noexcept {
                    std::free(p);
                }
            };

            std::unique_ptr<uint8_t, Free> _p;   // plain bytes of one call, no tracked word (RULES 3.2)
            size_t _n = 0;
        };
    }

    error password_error(const error& e) noexcept {
        switch (e.code()) {
            case errc::corrupt:
            case errc::checksum:
            case errc::unexpected_end:
            case errc::invalid_header: {   // a stream's own header decrypted wrong: BZip2's "BZh" and level
                error w(errc::wrong_password, e.offset(), string("7z: wrong password"));
                return compress::detail::ErrorAccess::has_place(e) ? w : compress::detail::no_place(w);
            }
            default:
                return e;
        }
    }

    bool Opener::signature(const uint8_t* p, size_t n) noexcept {
        if (n < fmt::SignatureSize) {
            return _fail(errc::unexpected_end, 0, "7z: shorter than the signature header");
        }
        if (std::memcmp(p, fmt::Signature, 6) != 0) {
            return _fail(errc::invalid_header, 0, "7z: not a 7z archive");
        }
        if (p[6] != 0) {
            return _fail(errc::unsupported, 6, "7z: an archive of a later major version");
        }
        if (xz_crc(p + 12, 20) != le32(p + 8)) {
            return _fail(errc::checksum, 8, "7z: signature header CRC-32 mismatch");
        }
        _next_offset = le64(p + 12);
        _next_size = le64(p + 20);
        _next_crc = le32(p + 28);
        if (_next_size == 0) {
            _empty = true;
            return true;
        }
        uint64_t at = fmt::SignatureSize + _next_offset;
        if (_next_offset > _size || at > _size || _next_size > _size - at) {
            return _fail(errc::unexpected_end, 12, "7z: the header lies past the archive's end");
        }
        if (_next_size > MaxHeader) {
            return _fail(errc::too_large, 20, "7z: a header past 64 MiB");
        }
        return true;
    }

    bool Opener::decode(const Source& source, bool& plain, uint64_t base) noexcept {
        if (++_rounds > 4) {
            return _fail(errc::corrupt, header_offset(), "7z: a header packed too many times");
        }
        const auto& s = _packed;
        if (s.folders.empty()) {
            return _fail(errc::corrupt, header_offset(), "7z: a packed header without its folder");
        }
        const bool encrypted = s.folders[0].encrypted();
        uint64_t size = s.folders[0].size();
        if (size > MaxHeader) {
            return _fail(errc::too_large, header_offset(), "7z: a packed header past 64 MiB decompressed");
        }
        limits l = _limits;
        fmt::Streams copy = s;
        for (auto& off : copy.pack_offsets) {
            if (off < base) {
                return _fail(errc::corrupt, header_offset(), "7z: a packed header before its streams");
            }
            off -= base;
        }
        sevenzip_folder::Decoder d(source, copy, 0, l, _keys);
        bool decrypting = false;
        auto failed = [&](const error& e) noexcept {
            _error = decrypting ? password_error(e) : e;
            return false;
        };
        if (d.failure()) {
            return failed(d.failure()->to_error());
        }
        decrypting = encrypted;
        // the output grows with what the decoder gives: IngressReserve's
        // 64 KiB first (the whole of a smaller header), then doubling,
        // never past the size the folder states. That size is the
        // archive's own figure: a folder of a few bytes may state 64 MiB,
        // which made whole and zeroed before the first byte was decoded
        // cost every open of such an archive 64 MiB before its stream
        // ended early (the next header's read, DESIGN 790, likewise). A
        // plain block grown by realloc (HeaderBlock): a vector's chain of
        // freed blocks stayed resident, 64 MiB at the cap
        const sgcl::detail::IngressReserve reserve{.declared = size};
        HeaderBlock out;
        out.resize(reserve.initial());
        size_t got = 0;
        while (got < size) {
            if (got == out.size()) {
                out.resize(reserve.next(got));
            }
            size_t k;
            if (!d.read(out.data() + got, out.size() - got, k)) {
                _thrown = d.thrown();   // the source threw: kept for the open to rethrow
                return failed(d.failure()->to_error());
            }
            if (k == 0) {
                return failed(error(errc::corrupt, header_offset(), string("7z: a packed header shorter than its size")));
            }
            got += k;
        }
        if (s.folders[0].has_crc && xz_crc(out.data(), out.size()) != s.folders[0].crc) {
            return failed(error(errc::checksum, header_offset(), string("7z: the packed header's CRC-32 does not match")));
        }
        if (!_header(out.data(), out.size(), header_offset(), plain)) {
            return decrypting ? failed(*_error) : false;
        }
        return true;
    }

    bool Opener::entries(vector<entry>& out) noexcept {
        out.clear();
        out.reserve(_files.size());
        size_t sub = 0;
        size_t folder = 0;
        uint64_t in_folder = 0;   // substreams of the current folder taken
        uint64_t offset = 0;
        auto& s = _streams;
        for (auto& f : _files) {
            entry e;
            auto name = fmt::utf16_to_utf8(f.name);
            if (!name) {
                return _fail(errc::corrupt, header_offset(), "7z: a name with an unpaired surrogate");
            }
            e.name = string(*name);
            if (f.has_attributes) {
                e.attributes = f.attributes;
            }
            if (f.has_time[0]) e.created = from_filetime(f.time[0]);
            if (f.has_time[1]) e.accessed = from_filetime(f.time[1]);
            if (f.has_time[2]) e.modified = from_filetime(f.time[2]);
            if (f.empty_stream) {
                // no data: a directory, unless the header says an empty file
                e.is_directory = !f.empty_file;
                e.is_anti = f.anti;
            } else {
                while (folder < s.folders.size() && in_folder == s.folders[folder].substreams) {
                    ++folder;
                    in_folder = 0;
                    offset = 0;
                }
                if (folder == s.folders.size()) {
                    return _fail(errc::corrupt, header_offset(), "7z: the files do not match the streams");
                }
                e.folder = uint32_t(folder);
                e.offset = offset;
                e.size = s.sub_sizes[sub];
                if (s.sub_has_crc[sub]) {
                    e.crc = s.sub_crc[sub];
                }
                e.encrypted = s.folders[folder].encrypted();
                offset += e.size;
                ++in_folder;
                ++sub;
                if (f.has_attributes && (f.attributes & 0x10)) {
                    e.is_directory = true;
                }
            }
            out.push_back(std::move(e));
        }
        return true;
    }

    bool Opener::_fail(errc code, uint64_t at, const char* text) noexcept {
        if (!_error) {
            _error = error(code, at, string(text));
        }
        return false;
    }

    bool Opener::_header(const uint8_t* p, size_t n, uint64_t origin, bool& plain) noexcept {
        fmt::HeaderReader r(p, n, origin, _limits);
        uint8_t id;
        if (!r.byte(id)) {
            _error = *r.failure();
            return false;
        }
        if (id == fmt::kEncodedHeader) {
            _packed = fmt::Streams();
            if (!r.streams(_packed)) {
                _error = *r.failure();
                return false;
            }
            plain = false;
            return true;
        }
        if (id != fmt::kHeader) {
            return _fail(errc::corrupt, origin, "7z: not a header");
        }
        plain = true;
        for (;;) {
            if (!r.byte(id)) {
                break;
            }
            if (id == fmt::kEnd) {
                return true;
            }
            if (id == fmt::kArchiveProperties) {
                for (;;) {
                    uint64_t type, size;
                    if (!r.number(type) || type == 0) {
                        break;
                    }
                    if (!r.number(size) || !r.skip(size)) {
                        break;
                    }
                }
                if (r.failure()) {
                    break;   // a property past the header's end: the header refused, not read on from there (audit compress-b 8)
                }
            } else if (id == fmt::kAdditionalStreamsInfo) {
                fmt::Streams extra;
                if (!r.streams(extra)) {
                    break;
                }
            } else if (id == fmt::kMainStreamsInfo) {
                if (!r.streams(_streams)) {
                    break;
                }
            } else if (id == fmt::kFilesInfo) {
                if (!r.files(_streams, _files)) {
                    break;
                }
            } else {
                r.fail(errc::corrupt, "7z: an unexpected property in the header");
                break;
            }
        }
        _error = r.failure() ? *r.failure() : error(errc::corrupt, origin, string("7z: corrupt header"));
        return false;
    }

    auto EntryReader::read(span<byte> out) -> expected<size_t, io::error> {
        _hold.enter();   // the decoder this read's while it runs (KeysHold)
        auto n = _read(out);
        _leave();
        if (_thrown) [[unlikely]] {
            std::rethrow_exception(std::exception_ptr(_thrown));   // the source's class threw under this read or an earlier one: the same type and message
        }
        return n;
    }

    auto EntryReader::_read(span<byte> out) noexcept -> expected<size_t, io::error> {
        if (_error) {
            return io::detail::fail(to_io_error(*_error, "7z"));
        }
        if (!_opened) {
            _opened = true;
            if (_entry.folder != UINT32_MAX) {
                if (past_limit(_entry, _limits)) {
                    return _fail(compress::detail::no_place(errc::too_large, string(entry_text(_entry, "its folder decoded to its end passes the limit"))));
                }
                // the decoder an earlier read left in this folder before the
                // entry, else one from the folder's start
                std::unique_ptr<Resume> resume(_archive->resume.exchange(nullptr));
                if (resume && _archive->closed.load()) {
                    resume.reset();   // closed: its keys not used past close()
                }
                if (resume && resume->folder == _entry.folder && resume->max_size == _limits.max_size && resume->max_memory == _limits.max_memory &&
                    !resume->decoder->failure() && resume->decoder->done() <= _entry.offset) {
                    _decoder = std::move(resume->decoder);
                    _decrypting = resume->decrypting;
                } else {
                    resume.reset();   // its memory gone before a new decoder's
                    _decoder.make(_archive->source, _archive->streams, _entry.folder, _limits, _archive->keys.get());
                    _decrypting = _entry.encrypted && !_decoder->failure();
                }
                if (_decrypting) {
                    // close() reaches this reader's decoder from now on (the
                    // registry holds it weakly; DESIGN 1023 B2); after the
                    // close, the test below answers this read
                    std::lock_guard<std::mutex> lock(_archive->lock);
                    if (!_archive->closed.load()) {
                        _archive->readers.add(tracked_ptr<EntryReader>(this));
                    }
                }
                const bool skipped = !_decoder->failure() && _decoder->skip(_entry.offset - _decoder->done());
                _decoder.note();
                if (!skipped) {
                    return _fail(_decoder->failure()->to_error());
                }
            }
        }
        if (_decrypting && _decoder && _archive->closed.load()) [[unlikely]] {
            // the archive closed: its keys are gone, and so goes the key this
            // decoder made from them (its CBC state) — the read answers as
            // the read of a closed file does (RULES 3.17; DESIGN 1016)
            return _fail(compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive")));
        }
        if (_portion.left == 0 || out.empty()) {
            if (auto e = _portion.finish(_entry)) {
                return _fail(*e);
            }
            return 0;
        }
        size_t got;
        size_t n = size_t(std::min<uint64_t>(out.size(), _portion.left));
        const bool read = _decoder->read(reinterpret_cast<uint8_t*>(out.data()), n, got);
        _decoder.note();
        if (!read) {
            return _fail(_decoder->failure()->to_error());
        }
        if (got == 0) {
            return _fail(compress::detail::no_place(errc::corrupt, string(entry_text(_entry, "the folder ends before the entry"))));
        }
        _portion.crc.update(span<const byte>(out.data(), got));
        _portion.left -= got;
        if (_portion.left == 0) {
            // its plain memory now, not when the collector takes the reader:
            // given to the archive while the folder goes on (Archive::resume),
            // dropped at the folder's end
            if (!_decoder->failure() && _decoder->done() < _archive->streams.folders[_entry.folder].size()) {
                auto* r = new Resume{std::move(_decoder), _entry.folder, _limits.max_size, _limits.max_memory, _decrypting};
                Resume* none = nullptr;
                if (!_archive->resume.compare_exchange_strong(none, r)) {
                    delete r;
                } else if (_archive->closed.load()) {
                    delete _archive->resume.exchange(nullptr);   // close() ran meanwhile: not kept past it
                }
            }
            _decoder.reset();
            if (auto e = _portion.finish(_entry)) {
                return _fail(*e);
            }
        }
        return got;
    }

    auto EntryReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (!_archive->source.input) {
            auto n = read(out);
            if (n && (_since_yield += *n) >= YieldEvery) {
                _since_yield = 0;
                co_await async::yield();
            }
            co_return n;
        }
        tracked_ptr<EntryReader> self(this);
        // on the pool: into out, whose owner the job holds
        co_return co_await io::detail::read_via_pool(out, [self](span<byte> b) {
            return self->read(b);
        });
    }

    void EntryReader::close_keys() noexcept {
        if (_hold.try_close()) {
            if (_decrypting && _decoder) {
                (void)_fail(compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive")));   // the decoder and its key gone; the next read answers closed
            }
            _hold.end_close();
        }
        // else a read holds the decoder: it finds the archive closed when it gives it back (_leave)
    }

    void EntryReader::_leave() noexcept {
        _hold.leave();
        if (_archive->closed.load(std::memory_order_seq_cst)) [[unlikely]] {
            // the decoder read under the hold only (close() may be dropping it). close() ran under this read and found the hold taken: the
            // decoder goes now, the data this read gave kept
            _hold.enter();
            if (_decrypting && _decoder) {
                (void)_fail(compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive")));
            }
            _hold.leave();
        }
    }

    auto EntryReader::_fail(const error& e) noexcept -> expected<size_t, io::error> {
        _error = _decrypting ? password_error(e) : e;
        if (_decoder && _decoder->thrown()) {
            _thrown = _decoder->take_thrown();   // the source threw under the decoder: read rethrows it
        }
        _decoder.reset();
        return io::detail::fail(to_io_error(*_error, "7z"));
    }

    // A lock of three states: one compare-exchange when nobody waits, a
    // wake only when someone does
    void Walk::hold() noexcept {
        uint32_t c = 0;
        if (busy.compare_exchange_strong(c, 1, std::memory_order_acquire, std::memory_order_relaxed)) {
            return;
        }
        if (c != 2) {
            c = busy.exchange(2, std::memory_order_acquire);
        }
        while (c != 0) {
            sgcl::detail::parked([this] { busy.wait(2, std::memory_order_relaxed); });   // a read or a step under way, a decode of at most one read's bytes: parked (DESIGN 598)
            c = busy.exchange(2, std::memory_order_acquire);
        }
    }

    void Walk::release() noexcept {
        if (busy.exchange(0, std::memory_order_seq_cst) == 2) {   // seq_cst: the archive's `closed` is loaded after it (after_hold)
            busy.notify_one();
        }
    }

    void Walk::close_keys() noexcept {
        uint32_t c = 0;
        if (!busy.compare_exchange_strong(c, 1, std::memory_order_seq_cst)) {
            return;   // a step or a read holds the walk: it finds the archive closed after its hold (after_hold)
        }
        if (decrypting && decoder) {
            decoder.reset();   // the folder's key with it
            refused = compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive"));
        }
        release();
    }

    void Walk::after_hold() noexcept {
        if (archive->closed.load(std::memory_order_seq_cst)) [[unlikely]] {
            hold();   // the decoder read under the hold only: close() may be dropping it
            if (decrypting && decoder) {
                decoder.reset();
                refused = compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive"));
            }
            release();
        }
    }

    namespace {
        struct WalkHold {
            explicit WalkHold(Walk& w) noexcept
            : walk(w) {
                walk.hold();
            }

            WalkHold(const WalkHold&) = delete;
            WalkHold& operator=(const WalkHold&) = delete;

            ~WalkHold() {
                walk.release();
            }

            Walk& walk;
        };
    }

    void Walk::finish() noexcept {
        WalkHold hold(*this);
        ++generation;
        decoder.reset();
        thrown = nullptr;
    }

    void Walk::advance(const entry& e) noexcept {
        _advance(e);
        after_hold();   // close() under the step, which found the walk held
    }

    void Walk::_advance(const entry& e) noexcept {
        WalkHold hold(*this);
        // the archive closed: the decoder of an encrypted folder goes
        // before the step, which would decrypt the rest of the entry before
        // it with the key made before the close (the review of 1016, D-3);
        // the next entry's decoder is made from the cleared keys and
        // answers closed itself. One load a step
        if (decrypting && decoder && archive->closed.load()) [[unlikely]] {
            decoder.reset();
        }
        ++generation;
        current = e;
        portion = Portion();
        portion.left = e.size;
        refused = nullopt;
        if (e.folder == UINT32_MAX) {
            return;
        }
        if (past_limit(e, limits_)) {
            // its end in the folder past max_size: no skip to it (a tiny
            // entry at 2^40 would decode a terabyte in this step); its
            // reader fails, and so do the later entries of the folder,
            // further on still (audit compress-b 6, the walk)
            refused = compress::detail::no_place(errc::too_large, string(entry_text(e, "its folder decoded to its end passes the limit")));
            return;
        }
        if (!decoder || folder != e.folder) {
            folder = e.folder;
            decoder.make(archive->source, archive->streams, e.folder, limits_, archive->keys.get());
            decrypting = e.encrypted && !decoder->failure();
            thrown = nullptr;   // the earlier folder's, gone with its decoder
            if (decrypting && !registered) {
                // close() reaches the walk's decoder from now on (held weakly; DESIGN 1023 B2)
                std::lock_guard<std::mutex> lock(archive->lock);
                if (!archive->closed.load()) {
                    archive->walks.add(tracked_ptr<Walk>(this));
                    registered = true;
                }
            }
        }
        if (!decoder->failure() && decoder->done() < e.offset) {
            (void)decoder->skip(e.offset - decoder->done());
            decoder.note();
        }
        if (decoder->thrown()) [[unlikely]] {
            thrown = decoder->take_thrown();   // the source threw under the drop: the next reader rethrows it
        }
    }

    auto WalkReader::read(span<byte> out) -> expected<size_t, io::error> {
        auto n = _read(out);
        _walk->after_hold();   // close() under the read, which found the walk held
        if (_thrown) [[unlikely]] {
            std::rethrow_exception(std::exception_ptr(_thrown));   // the source's class threw under this read or an earlier one: the same type and message
        }
        return n;
    }

    auto WalkReader::_read(span<byte> out) noexcept -> expected<size_t, io::error> {
        if (_error) {
            return io::detail::fail(to_io_error(*_error, "7z"));
        }
        Walk& w = *_walk;
        WalkHold hold(w);   // the walk's step waits for this read (a read let go of runs on while the walk goes on)
        if (w.generation != _generation) {
            return io::detail::fail(io::error(io::errc::closed, "read", "7z"));   // the walk went on
        }
        const entry& e = w.current;
        if (w.refused) {
            return _fail(*w.refused);
        }
        if (w.decrypting && w.decoder && w.archive->closed.load()) [[unlikely]] {
            // the archive closed: the folder's key, in the walk's decoder,
            // goes now; a later entry's decoder is made from the cleared
            // keys and answers closed itself (RULES 3.17; DESIGN 1016)
            w.decoder.reset();
            w.refused = compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive"));
            return _fail(*w.refused);
        }
        if (w.portion.left == 0 || out.empty()) {
            if (auto err = w.portion.finish(e)) {
                return _fail(*err);
            }
            return 0;
        }
        if (!w.decoder) {
            return _fail(compress::detail::no_place(io::error(io::errc::closed, "read", "7z archive")));   // let go of at the archive's close, by a read above
        }
        if (w.decoder->failure()) {
            return _fail(w.decoder->failure()->to_error());
        }
        size_t got;
        size_t n = size_t(std::min<uint64_t>(out.size(), w.portion.left));
        const bool read = w.decoder->read(reinterpret_cast<uint8_t*>(out.data()), n, got);
        w.decoder.note();
        if (!read) {
            return _fail(w.decoder->failure()->to_error());
        }
        if (got == 0) {
            return _fail(compress::detail::no_place(errc::corrupt, string(entry_text(e, "the folder ends before the entry"))));
        }
        w.portion.crc.update(span<const byte>(out.data(), got));
        w.portion.left -= got;
        if (w.portion.left == 0) {
            if (auto err = w.portion.finish(e)) {
                return _fail(*err);
            }
        }
        return got;
    }

    auto WalkReader::async_read(slice<byte> out) noexcept -> async::task<expected<size_t, io::error>> {
        if (!_walk->archive->source.input) {
            auto n = read(out);
            if (n && (_since_yield += *n) >= (size_t(64) << 10)) {
                _since_yield = 0;
                co_await async::yield();
            }
            co_return n;
        }
        tracked_ptr<WalkReader> self(this);
        // on the pool: into out, whose owner the job holds
        co_return co_await io::detail::read_via_pool(out, [self](span<byte> b) {
            return self->read(b);
        });
    }

    auto WalkReader::_fail(const error& e) noexcept -> expected<size_t, io::error> {
        _error = _walk->current.encrypted && _walk->decrypting ? password_error(e) : e;
        Walk& w = *_walk;   // held by _read's hold, under which every _fail runs
        if (w.decoder && w.decoder->thrown()) {
            w.thrown = w.decoder->take_thrown();   // the source threw under this read: the walk keeps it while its decoder serves
        }
        if (w.thrown) {
            _thrown = w.thrown;   // the source threw under the walk's decoder (a read, or the step's drop): read rethrows it
        }
        return io::detail::fail(to_io_error(*_error, "7z"));
    }
}

namespace sgcl::inline v1::compress::sevenzip {
    namespace {
        // A stream the header declares (the next header, a packed header's
        // streams), `declared` bytes at `off`, read into a buffer that grows
        // with the bytes that arrive: IngressReserve's 64 KiB first (the
        // whole of a smaller stream, one read as before), then doubling,
        // never past `declared`; the first short read ends it, its caller
        // failing on the bytes missing as before. A size the source states
        // (stream_size: a peer's figure, a program's class) bounds `declared`
        // but never what is set aside: a source of 32 bytes that claims
        // 64 MiB costs 64 KiB and one read of it (review 2026-10-29 D2).
        // Bytes in memory (no input) are no claim: their size is exact and
        // the signature checked `declared` against it, so they are read in
        // one piece of that size (re-review 2026-10-29 R1). The bytes lie in
        // a plain block grown by realloc (detail::HeaderBlock), so a source's
        // doubling keeps no chain of freed blocks; the bytes read are
        // out.data()[0, the result)
        expected<size_t, io::error> read_declared(const detail::Source& s, detail::HeaderBlock& out, uint64_t declared, uint64_t off,
                                                  std::exception_ptr& thrown) {
            const sgcl::detail::IngressReserve reserve{.declared = declared, .arrived = s.input ? 0 : declared};
            out.resize(reserve.initial());
            size_t got = 0;
            for (;;) {
                auto r = s.read_at(out.data() + got, out.size() - got, off + got, thrown);
                if (!r) {
                    return r;
                }
                got += *r;
                if (got < out.size() || got == declared) {
                    break;
                }
                out.resize(reserve.next(got));
            }
            return got;
        }

        // The task's: into managed memory, whose slices the source's reads
        // hold (they may run on the pool)
        async::task<expected<vector<byte>, io::error>> async_read_declared(detail::Source s, uint64_t declared, uint64_t off) noexcept {
            const sgcl::detail::IngressReserve reserve{.declared = declared};
            vector<byte> out;
            out.resize(reserve.initial());
            size_t got = 0;
            for (;;) {
                auto r = co_await s.async_read_at(out.as_slice(got), off + got);
                if (!r) {
                    co_return io::detail::fail(r);
                }
                got += *r;
                if (got < out.size() || got == declared) {
                    break;
                }
                out.resize(reserve.next(got));
            }
            out.resize(got);
            co_return out;
        }
    }

    expected<archive, error> archive::_open_path(const string& path, const limits& l, Keys keys) noexcept {
        auto f = io::open(path);
        if (!f) {
            return unexpected<error>(compress::detail::no_place(f.error()));
        }
        // rules-lint: ok the source is the library's own file, whose reads throw nothing: no exception of a source's class to rethrow
        auto a = _open_source(io::random_source(*f), l, std::move(keys));
        if (a) {
            a->_impl->source.file = *f;   // the archive's own: closed by its close()
        } else {
            (void)f->close();
        }
        return a;
    }

    async::task<expected<archive, error>> archive::_async_open_path(string path, limits l, Keys keys) noexcept {
        auto f = co_await io::async_open(path);
        if (!f) {
            co_return unexpected<error>(compress::detail::no_place(f.error()));
        }
        auto a = co_await _async_open_source(io::random_source(*f), l, std::move(keys), true);
        if (a) {
            a->_impl->source.file = *f;   // the archive's own: closed by its close()
        } else {
            (void)f->close();
        }
        co_return a;
    }

    expected<archive, error> archive::_open_source(const io::random_source& source, const limits& l, Keys keys) {
        auto size = source.stream_size();
        if (!size) {
            return unexpected<error>(compress::detail::no_place(size.error()));
        }
        detail::Source s;
        s.input = source;
        s.size = *size;
        return _open(s, l, std::move(keys));
    }

    async::task<expected<archive, error>> archive::_async_open_source(io::random_source source, limits l, Keys keys, bool own_file) noexcept {
        auto size = own_file ? source.stream_size() : co_await compress::detail::async_stream_size(source);
        if (!size) {
            co_return unexpected<error>(compress::detail::no_place(size.error()));
        }
        detail::Source s;
        s.input = std::move(source);
        s.size = *size;
        detail::Opener o(s.size, l, keys.get());
        vector<byte> head(detail::fmt::SignatureSize);
        auto got = co_await s.async_read_at(head.as_slice(), 0);
        if (!got) {
            co_return unexpected<error>(error(got.error(), 0));
        }
        if (!o.signature(reinterpret_cast<const uint8_t*>(head.data()), *got)) {
            co_return unexpected<error>(*o.failure());
        }
        if (!o.empty()) {
            auto h = co_await async_read_declared(s, o.header_size(), o.header_offset());
            if (!h) {
                co_return unexpected<error>(error(h.error(), o.header_offset()));
            }
            bool plain = false;
            if (!o.header(reinterpret_cast<const uint8_t*>(h->data()), h->size(), plain)) {
                co_return unexpected<error>(*o.failure());
            }
            while (!plain) {
                // the packed header's streams into memory, at the offsets they have
                const auto& p = o.packed();
                uint64_t first = p.pack_offsets.empty() ? 0 : p.pack_offsets.front();
                uint64_t total = 0;
                for (auto v : p.pack_sizes) {
                    total += v;
                }
                if (first > s.size || total > s.size - first || total > (uint64_t(64) << 20)) {
                    co_return unexpected<error>(error(errc::corrupt, o.header_offset(), string("7z: a packed header past the archive's end")));
                }
                auto packed = co_await async_read_declared(s, total, first);
                if (!packed) {
                    co_return unexpected<error>(error(packed.error(), first));
                }
                // what was read, not what was asked for: a file that
                // shrank since its size was taken gives fewer bytes,
                // and the decoder sees the stream end there, as the
                // synchronous open's reads from the file do
                detail::Source m;
                m.memory = packed->as_slice();
                m.size = packed->size();
                if (!o.decode(m, plain, first)) {
                    co_return unexpected<error>(*o.failure());
                }
            }
        }
        co_return _finish(s, o, std::move(keys));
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

    auto archive::read(const entry& e, const limits& l) const -> expected<vector<byte>, error> {
        if (e.size > l.max_size) {
            return unexpected<error>(compress::detail::no_place(errc::too_large, string(detail::entry_text(e, "larger than the limit"))));
        }
        if (detail::past_limit(e, l)) {
            return unexpected<error>(compress::detail::no_place(errc::too_large, string(detail::entry_text(e, "its folder decoded to its end passes the limit"))));
        }
        tracked_ptr<detail::EntryReader> rp = make_tracked<detail::EntryReader>(_impl, e, l);   // held through the value by its tracked_ptr (DESIGN 763)
        detail::EntryReader& r = *rp;
        // the size the header gives set aside only as the data comes:
        // 64 KB first, doubling (a header of 150 bytes may say 1 GiB;
        // made whole and zeroed, the old read took it before the first
        // byte failed)
        const sgcl::detail::IngressReserve reserve{.declared = e.size, .ratio = 0};
        vector<byte> out;
        sgcl::detail::VectorOverwrite::resize(out, reserve.initial());   // every byte written before it is returned: cut to what came below
        size_t got = 0;
        std::byte probe[1];
        for (;;) {
            if (got == out.size() && got < e.size) {
                sgcl::detail::VectorOverwrite::resize(out, reserve.next(got));
            }
            auto room = got < out.size() ? span<byte>(out.data() + got, out.size() - got) : span<byte>(probe, 1);
            auto n = r.read(room);
            if (!n) {
                return unexpected<error>(r.last_error() ? *r.last_error() : compress::detail::no_place(n.error()));
            }
            if (*n == 0) {
                break;
            }
            got += *n;
        }
        out.resize(got);
        compress::detail::give_back_room(out, 0);   // a room past twice the result given back: an archive's room comes from the size its header declares, never from the input (DESIGN 1016)
        return out;
    }

    auto archive::async_read(entry e, limits l) const noexcept -> async::task<expected<vector<byte>, error>> {
        archive self = *this;
        if (!_impl->source.input) {
            co_return self.read(e, l);
        }
        co_return co_await async::spawn_blocking([self, e, l]() {
            return self.read(e, l);
        });
    }

    auto archive::close() noexcept -> expected<void, error> {
        // the work done: the password, the keys made from it and a decoder
        // left in a folder (decrypting with one) let go now, not when the
        // state is swept (RULES 3.17)
        if (_impl->keys) {
            _impl->keys->clear();
        }
        vector<weak_ptr<detail::EntryReader>> readers;
        vector<weak_ptr<detail::Walk>> walks;
        {
            std::lock_guard<std::mutex> lock(_impl->lock);
            _impl->closed.store(true);   // seq_cst, before the holds are tried (KeysHold)
            readers = _impl->readers.take();
            walks = _impl->walks.take();
        }
        delete _impl->resume.exchange(nullptr);
        // every reader and walk still alive decrypting: its decoder, the
        // key with it, dropped now, or by its read or step under way when
        // that ends (DESIGN 1023 B2)
        for (const auto& w : readers) {
            if (auto r = w.lock()) {
                r->close_keys();
            }
        }
        for (const auto& w : walks) {
            if (auto k = w.lock()) {
                k->close_keys();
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

    auto archive::_walk(tracked_ptr<detail::Archive> impl, limits l) noexcept -> generator<pair<entry, io::reader>> {
        tracked_ptr<detail::Walk> w = make_tracked<detail::Walk>(impl, l);
        for (auto& e : impl->entries) {
            w->advance(e);
            co_yield pair<entry, io::reader>(e, io::reader(make_tracked<detail::WalkReader>(w)));
        }
        w->finish();
    }

    auto archive::_async_walk(tracked_ptr<detail::Archive> impl, limits l) noexcept -> async::generator<pair<entry, io::reader>> {
        tracked_ptr<detail::Walk> w = make_tracked<detail::Walk>(impl, l);
        for (size_t i = 0; i < impl->entries.size(); ++i) {
            entry e = impl->entries[i];
            if (impl->source.input) {
                // the drop of the last entry's rest reads the source: on the pool
                co_await async::spawn_blocking([w, e]() {
                    w->advance(e);
                    return 0;
                });
            } else {
                w->advance(e);
            }
            co_yield pair<entry, io::reader>(e, io::reader(make_tracked<detail::WalkReader>(w)));
        }
        w->finish();
    }

    expected<archive, error> archive::_open(const detail::Source& s, const limits& l, std::unique_ptr<detail::sevenzip_aes::Keys> keys) {
        detail::Opener o(s.size, l, keys.get());
        uint8_t head[detail::fmt::SignatureSize];
        std::exception_ptr thrown;
        auto got = s.read_at(head, sizeof(head), 0, thrown);
        if (thrown) [[unlikely]] {
            std::rethrow_exception(thrown);   // the source's class threw: its exception, to the caller of open
        }
        if (!got) {
            return unexpected<error>(error(got.error(), 0));
        }
        if (!o.signature(head, *got)) {
            return unexpected<error>(*o.failure());
        }
        if (!o.empty()) {
            detail::HeaderBlock h;
            auto hg = read_declared(s, h, o.header_size(), o.header_offset(), thrown);
            if (thrown) [[unlikely]] {
                std::rethrow_exception(thrown);
            }
            if (!hg) {
                return unexpected<error>(error(hg.error(), o.header_offset()));
            }
            bool plain = false;
            if (!o.header(h.data(), *hg, plain)) {
                return unexpected<error>(*o.failure());
            }
            while (!plain) {
                if (!o.decode(s, plain)) {
                    if (o.thrown()) [[unlikely]] {
                        std::rethrow_exception(o.thrown());
                    }
                    return unexpected<error>(*o.failure());
                }
            }
        }
        return _finish(s, o, std::move(keys));
    }

    expected<archive, error> archive::_finish(const detail::Source& s, detail::Opener& o, std::unique_ptr<detail::sevenzip_aes::Keys> keys) noexcept {
        if (o.failure()) {
            return unexpected<error>(*o.failure());
        }
        auto impl = make_tracked<detail::Archive>();
        impl->source = s;
        vector<entry> read;
        if (!o.entries(read)) {
            return unexpected<error>(*o.failure());
        }
        impl->entries = sgcl::detail::VectorRelease::release(read);
        impl->streams = std::move(o.streams());
        impl->keys = std::move(keys);
        impl->limit = o.limit();   // the archive's for its reads given no limits (DESIGN 1016)
        return archive(tracked_ptr<detail::Archive>(std::move(impl)));
    }

    namespace detail {
        error from_reader(const io::error& e) noexcept {
            if (&e.code().category() == &compress_category()) {
                const auto code = static_cast<errc>(e.code().value());
                return code == errc::wrong_password ? compress::detail::no_place(errc::wrong_password, string("7z: wrong password"))
                       : code == errc::password_required ? compress::detail::no_place(errc::password_required, string("7z: password required"))
                                                         : compress::detail::no_place(code, string());
            }
            return compress::detail::no_place(e);
        }

        expected<void, error> extract_into(const archive& a, string_view directory, const limits& l) {
            const uint64_t max_size = l.max_size;   // the files together; 0: none
            uint64_t total = 0;
            compress::detail::ArchiveLinks symlinks;   // their names, from the header; the targets are in the data
            for (const auto& e : a.entries()) {
                if (!e.is_anti && !e.is_local()) {
                    return unexpected<error>(compress::detail::no_place(errc::insecure_path, string("7z: an entry's name leaves the directory: ") + e.name));
                }
                // against what is left of the bound: a sum past 2^64 would wrap below it
                if (max_size && e.size > max_size - total) {
                    return unexpected<error>(compress::detail::no_place(errc::too_large, string("7z: the files are larger than max_size")));
                }
                total += e.size;
                if (!e.is_anti && !e.is_directory && e.is_symlink()) {
                    symlinks.symlink(e.name.as_string_view(), std::string_view());
                }
            }
            for (const auto& e : a.entries()) {
                if (!e.is_anti && symlinks.through_link(e.name.as_string_view())) {
                    return unexpected<error>(compress::detail::no_place(errc::insecure_path, string("7z: an entry's name goes through a symbolic link of the archive: ") + e.name));
                }
            }
            // every folder's decoders against max_memory, as each decoder
            // holds itself when it is made: refused before anything is written
            if (ArchiveAccess::decoders_past(a, l.max_memory)) {
                return unexpected<error>(compress::detail::no_place(errc::too_large, string("7z: a folder's decoders need more memory than the limit allows")));
            }
            compress::detail::TreeWriter out;
            if (auto started = out.start(directory); !started) {
                return started;
            }
            // the folders' decoders under the options' max_memory, and an
            // entry's end in its folder under their max_size, 0 there being
            // no bound (the files' total above holds it); before DESIGN 1016
            // the walk took the default limits, whatever the options said
            limits walked = l;
            if (!walked.max_size) {
                walked.max_size = UINT64_MAX;
            }
            for (auto [e, r] : a.walk(walked)) {
                if (e.is_anti) {
                    continue;
                }
                const std::string_view name = e.name.as_string_view();
                const auto posix = io::permissions((e.attributes & 0x8000) ? (e.attributes >> 16) & 07777 : 0);
                if (e.is_directory) {
                    if (auto made = out.directory(name, posix); !made) {
                        return made;
                    }
                    continue;
                }
                if (e.is_symlink()) {
                    std::string target;
                    byte buf[4096];
                    for (;;) {
                        auto n = r.read(buf);
                        if (!n) {
                            return unexpected<error>(from_reader(n.error()));
                        }
                        if (*n == 0) {
                            break;
                        }
                        target.append(reinterpret_cast<const char*>(buf), *n);
                        if (target.size() > 4096) {
                            return unexpected<error>(compress::detail::no_place(errc::too_large, string("7z: a link's target of more than 4096 bytes")));
                        }
                    }
                    if (!sgcl::io::detail::link_stays_inside(name, target)) {
                        return unexpected<error>(compress::detail::no_place(errc::insecure_path, string("7z: a link's target leaves the directory: ") + e.name));
                    }
                    out.symlink(name, target);
                    continue;
                }
                auto f = out.create(name, posix);
                if (!f) {
                    return unexpected<error>(f.error());
                }
                auto copied = io::copy(*f, r);
                if (!copied) {
                    (void)f->close();
                    return unexpected<error>(from_reader(copied.error()));
                }
                if (e.modified) {
                    compress::detail::TreeWriter::set_modified(*f, *e.modified);
                }
                if (auto closed = f->close(); !closed) {
                    return unexpected<error>(compress::detail::no_place(closed.error()));
                }
            }
            return out.finish();
        }

        // An archive the call opened from a path closed when the call ends, as
        // zip_extract and tar_extract close theirs: the close's own error is
        // dropped, the file having been only read (DESIGN 967)
        struct ArchiveClose {
            archive& a;
            ~ArchiveClose() {
                (void)a.close();
            }
        };

        async::task<expected<void, error>> async_extract(async::task<expected<archive, error>> opening, string directory, limits l) noexcept {
            auto a = co_await std::move(opening);
            if (!a) {
                co_return unexpected<error>(a.error());
            }
            archive opened = *a;
            co_return co_await async::spawn_blocking([opened, directory, l]() mutable {
                ArchiveClose close{opened};   // the archive opened from the path closed on every way out (RULES 3.13)
                return extract_into(opened, directory, l);
            });
        }
    }
}

namespace sgcl::inline v1::compress::sevenzip::detail {
    auto Sink::async_write(slice<const byte> b) noexcept -> async::task<expected<size_t, io::error>> {
        if (file) {
            co_return co_await file.async_write(b);
        }
        co_return buffer.write(b);
    }

    auto Sink::write_start(const std::vector<uint8_t>& s) noexcept -> expected<void, io::error> {
        span<const byte> b(reinterpret_cast<const byte*>(s.data()), s.size());
        if (file) {
            auto r = file.write_at(b, base);
            if (!r) {
                return io::detail::fail(r);
            }
            return {};
        }
        auto at = buffer.seek(int64_t(base));
        if (!at) {
            return io::detail::fail(at);
        }
        (void)buffer.write(b);
        (void)buffer.seek(0, io::seek_from::end);
        return {};
    }

    std::unique_ptr<WriteKey> make_write_key(const crypto::secret_text& password) noexcept {
        sevenzip_aes::Props p;
        p.k = sevenzip_aes::WriteRounds;
        p.salt_size = 16;
        sevenzip_aes::random_bytes(p.salt, 16);
        sevenzip_aes::Password pw(password.as_string_view());
        auto k = std::make_unique<WriteKey>(WriteKey{sevenzip_aes::derive(pw, p), {}});
        for (int i = 0; i < 16; ++i) {
            k->salt[i] = p.salt[i];
        }
        return k;
    }

    // In portions, as the task's form: the output written at FlushAt
    // between them, so that it never holds more than a portion's coding
    // past FlushAt, whatever the write's length (review D4)
    auto EntryWriter::write(span<const byte> data) -> expected<size_t, io::error> {
        auto& s = *_state;
        size_t at = 0;
        do {
            size_t k = std::min<size_t>(data.size() - at, Portion);
            if (auto e = s.write(_id, reinterpret_cast<const uint8_t*>(data.data()) + at, k)) {
                s.settle();
                return io::detail::fail(*e);
            }
            at += k;
            if (s.out().size() >= WriterState::FlushAt) {
                if (auto e = s.flush()) {
                    s.settle();
                    return io::detail::fail(*e);
                }
            }
        } while (at < data.size());
        return data.size();
    }

    auto EntryWriter::async_write(slice<const byte> data) noexcept -> async::task<expected<size_t, io::error>> {
        size_t at = 0;
        do {
            size_t k = std::min<size_t>(data.size() - at, Portion);
            if (auto e = _state->write(_id, reinterpret_cast<const uint8_t*>(data.data()) + at, k)) {
                _state->settle();
                co_return io::detail::fail(*e);
            }
            at += k;
            if (_state->out().size() >= WriterState::FlushAt) {
                if (auto e = co_await _state->async_flush()) {
                    _state->settle();
                    co_return io::detail::fail(*e);
                }
            }
            if (at < data.size()) {
                co_await async::yield();
            }
        } while (at < data.size());
        co_return data.size();
    }

    auto EntryWriter::close() noexcept -> expected<void, io::error> {
        if (_state->current == _id) {
            _state->end();
        }
        if (!_state->ok()) {
            _state->settle();
            return io::detail::fail(_state->_io_error());
        }
        return {};
    }
}

namespace sgcl::inline v1::compress::sevenzip {
    writer::writer(const string& path, const options& o) noexcept {
        detail::Sink s;
        auto f = io::create(path);
        if (f) {
            s.file = *f;
            s.owned = true;
        }
        _init(std::move(s), o);
        if (!f) {
            _state->fail(compress::detail::no_place(f.error()));
            _state->settle();
        }
    }

    writer::writer(const io::file& file, const options& o) {
        detail::Sink s;
        s.file = file;
        auto at = file.seek(0, io::seek_from::current);
        s.base = at ? *at : 0;
        _init(std::move(s), o);
        if (!at) {
            _state->fail(compress::detail::no_place(at.error()));
            _state->settle();
        }
    }

    namespace {
        // The writer's kept error, as every operation answers it
        expected<void, error> kept(const detail::WriterState& s) noexcept {
            if (s.error_) {
                return unexpected<error>(*s.error_);
            }
            return {};
        }

        // A name ending in '/' is a directory's, in the three writers (DESIGN 1023)
        bool directory_name(string_view name) noexcept {
            return !name.empty() && name.back() == '/';
        }

        // The data of an entry add() began: none for a directory, refused
        // when there is some
        void data_for_directory(detail::WriterState& s, bool given) noexcept {
            if (given) {
                s.fail(compress::detail::no_place(errc::invalid_argument, string("7z: data for a directory")));
            }
        }
    }

    auto writer::create(string_view name, const entry_info& info) noexcept -> expected<io::writer, error> {
        const bool was_ok = _state->ok();
        uint64_t id = _state->begin(name, info, directory_name(name));
        _state->settle();
        if (was_ok && !_state->ok()) {
            return unexpected<error>(*_state->error_);   // this entry's own error, kept
        }
        return io::writer(make_tracked<detail::EntryWriter>(_state, id));
    }

    auto writer::add(string_view name, span<const byte> data, const entry_info& info) -> expected<void, error> {
        const bool dir = directory_name(name);
        uint64_t id = _state->begin(name, info, dir);   // a directory's ends at once: id 0
        if (dir) {
            data_for_directory(*_state, !data.empty());   // after an error of begin, that one stays
        } else if (id) {
            detail::EntryWriter w(_state, id);
            (void)w.write(data);   // a failure kept
            _state->end();
        }
        _state->settle();
        return kept(*_state);
    }

    auto writer::async_add(string name, slice<const byte> data) noexcept -> async::task<expected<void, error>> {
        return _co_add(_state, std::move(name), std::move(data), entry_info{});
    }

    auto writer::async_add(string name, slice<const byte> data, entry_info info) noexcept -> async::task<expected<void, error>> {
        return _co_add(_state, std::move(name), std::move(data), std::move(info));
    }

    auto writer::_co_add(tracked_ptr<detail::WriterState> s, string name, slice<const byte> data, entry_info info) noexcept -> async::task<expected<void, error>> {
        const bool dir = directory_name(name.as_string_view());
        uint64_t id = s->begin(name.as_string_view(), info, dir);   // a directory's ends at once: id 0
        if (dir) {
            data_for_directory(*s, !data.empty());   // after an error of begin, that one stays
        } else if (id) {
            tracked_ptr<detail::EntryWriter> w = make_tracked<detail::EntryWriter>(s, id);
            (void)co_await w->async_write(std::move(data));   // a failure kept
            s->end();
        }
        s->settle();
        co_return kept(*s);
    }

    auto writer::add_file(string_view path, string_view name) -> expected<void, error> {
        auto& s = *_state;
        if (!s.ok() || s.closed) {
            (void)s.begin(name, entry_info{}, false);   // the kept error, or the one of an entry after close
            s.settle();
            return unexpected<error>(*s.error_);
        }
        auto source = compress::detail::open_source(path, name, "7z");
        if (!source) {
            return unexpected<error>(source.error());
        }
        entry_info info;
        info.modified = compress::detail::datetime_of(source->info.modified);
        info.mode = io::permissions(unsigned(source->info.mode) & 07777);
        uint64_t id = s.begin(name, info, false);
        if (id) {
            tracked_ptr<detail::EntryWriter> w = make_tracked<detail::EntryWriter>(_state, id);
            auto copied = io::copy(w, source->file);
            if (!copied && s.ok()) {
                s.fail(compress::detail::archive_error(copied.error()));   // the read failed: the entry would end short
            }
            s.end();
        }
        (void)source->file.close();
        if (!s.ok()) {
            s.settle();
            return unexpected<error>(*s.error_);
        }
        return {};
    }

    auto writer::async_add_file(string path) noexcept -> async::task<expected<void, error>> {
        string name(io::path::detail::base_view(path.as_string_view()));
        return _co_add_file(_state, std::move(path), std::move(name));
    }

    auto writer::async_add_file(string path, string name) noexcept -> async::task<expected<void, error>> {
        return _co_add_file(_state, std::move(path), std::move(name));
    }

    auto writer::_co_add_file(tracked_ptr<detail::WriterState> keep, string path, string name) noexcept -> async::task<expected<void, error>> {
        auto& s = *keep;
        if (!s.ok() || s.closed) {
            (void)s.begin(name.as_string_view(), entry_info{}, false);   // the kept error, or the one of an entry after close
            s.settle();
            co_return unexpected<error>(*s.error_);
        }
        auto source = co_await compress::detail::async_open_source(path, name, "7z");
        if (!source) {
            co_return unexpected<error>(source.error());
        }
        entry_info info;
        info.modified = compress::detail::datetime_of(source->info.modified);
        info.mode = io::permissions(unsigned(source->info.mode) & 07777);
        uint64_t id = s.begin(name.as_string_view(), info, false);
        if (id) {
            tracked_ptr<detail::EntryWriter> w = make_tracked<detail::EntryWriter>(keep, id);
            auto copied = co_await io::async_copy(io::writer(w), source->file);
            if (!copied && s.ok()) {
                s.fail(compress::detail::archive_error(copied.error()));   // the read failed: the entry would end short
            }
            s.end();
        }
        (void)source->file.close();
        s.settle();
        co_return kept(s);
    }

    auto writer::add_directory(string_view name, const entry_info& info) noexcept -> expected<void, error> {
        (void)_state->begin(name, info, true);
        _state->settle();
        return kept(*_state);
    }

    auto writer::close() -> expected<void, error> {
        auto& s = *_state;
        if (!s.closed) {
            s.finish();
            (void)s.flush();
            (void)s.write_start();
            s.closed = true;
            (void)s.close_sink();
            s.release();
        }
        return kept(s);
    }

    auto writer::async_close() noexcept -> async::task<expected<void, error>> {
        return _co_close(_state);   // the state, read now: the writer may be moved before the task runs
    }

    auto writer::_co_close(tracked_ptr<detail::WriterState> keep) noexcept -> async::task<expected<void, error>> {
        auto& s = *keep;
        if (!s.closed) {
            s.finish();
            (void)co_await s.async_flush();
            (void)s.write_start();
            s.closed = true;
            (void)s.close_sink();
            s.release();
        }
        co_return kept(s);
    }

    bool writer::is_closed() const noexcept {
        return _state->closed;
    }

    auto writer::last_error() const noexcept -> const optional<error>& {
        return _state->error_;
    }

    void writer::_left_closed() noexcept {
        _state = make_tracked<detail::WriterState>(detail::Sink(), options());
        _state->closed = true;
    }

    void writer::_init(detail::Sink s, const options& o, std::unique_ptr<detail::WriteKey> key) noexcept {
        // The key made here, and the state's options without the password:
        // the secret never lies in the managed state (the copy on this
        // stack zeroed at once)
        if (!key && o.password) {
            key = detail::make_write_key(*o.password);
        }
        options settings(o);
        settings.password.reset();
        _state = make_tracked<detail::WriterState>(std::move(s), settings, std::move(key));
        _state->start();
        _state->settle();
    }
}

namespace sgcl::inline v1::compress::sevenzip::detail {
    auto WriterAccess::make(const string& path, const options& o, std::unique_ptr<WriteKey> key) noexcept -> writer {
        if (!key) {
            return writer(path, o);
        }
        Sink s;
        auto f = io::create(path);
        if (f) {
            s.file = *f;
            s.owned = true;
        }
        writer w(std::move(s), o, std::move(key));
        if (!f) {
            w._state->fail(compress::detail::no_place(f.error()));
            w._state->settle();
        }
        return w;
    }

    auto WriterAccess::held(const writer& w) noexcept -> WriterHeld {
        return w._state->held();
    }
}

namespace sgcl::inline v1::compress::detail {
    expected<void, error> sevenzip_create(string_view directory, string_view archive_path, const sevenzip::options& o,
                                                 std::unique_ptr<sevenzip::detail::WriteKey> key) {
        auto tree = list_tree(directory);
        if (!tree) {
            return unexpected(tree.error());
        }
        // the writer, and the file it makes, closed before the return: the path's copy beside the system call (DESIGN 967)
        sevenzip::writer w = sevenzip::detail::WriterAccess::make(string(archive_path), o, std::move(key));
        for (const auto& t : *tree) {
            sevenzip::entry_info info;
            info.modified = datetime_of(t.modified);
            info.mode = io::permissions(unsigned(t.mode) & 07777);
            if (t.type == io::file_type::directory) {
                w.add_directory(t.name, info);
                continue;
            }
            info.symlink = t.type == io::file_type::symlink;
            io::writer out = w.create(t.name, info);
            if (info.symlink) {
                (void)out.write(span<const byte>(reinterpret_cast<const byte*>(t.target.data()), t.target.size()));
                continue;
            }
            auto in = io::open(string(t.path));
            if (!in) {
                (void)w.close();
                (void)io::remove(archive_path);
                return unexpected(no_place(in.error()));
            }
            auto copied = io::copy(out, *in);
            (void)in->close();
            if (!copied) {
                // the writer's own failure is its first error; otherwise the read failed
                error e = w.last_error() ? *w.last_error() : archive_error(copied.error());
                (void)w.close();
                (void)io::remove(archive_path);
                return unexpected(std::move(e));
            }
        }
        auto r = w.close();
        if (!r) {
            (void)io::remove(archive_path);
        }
        return r;
    }
}

namespace sgcl::inline v1::compress::sevenzip {
    expected<archive, error> archive::open(const string& path) noexcept {
        return open(path, limits{});
    }

    expected<archive, error> archive::open(const string& path, const limits& l) noexcept {
        return open(path, _with(l));
    }

    expected<archive, error> archive::open(const string& path, const options& o) noexcept {
        return _open_path(path, o.limit, _keys(o));
    }

    async::task<expected<archive, error>> archive::async_open(string path) noexcept {
        return async_open(std::move(path), limits{});
    }

    async::task<expected<archive, error>> archive::async_open(string path, limits l) noexcept {
        return async_open(std::move(path), _with(l));
    }

    async::task<expected<archive, error>> archive::async_open(string path, options o) noexcept {
        return _async_open_path(std::move(path), o.limit, _keys(o));
    }

    expected<archive, error> archive::open(const io::random_source& source) {
        return open(source, limits{});
    }

    expected<archive, error> archive::open(const io::random_source& source, const limits& l) {
        return open(source, _with(l));
    }

    expected<archive, error> archive::open(const io::random_source& source, const options& o) {
        (void)io::detail::kept(source, "compress::sevenzip::archive", "random source");   // an empty source: invalid_argument at the call
        return _open_source(source, o.limit, _keys(o));
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source) {
        return async_open(std::move(source), limits{});
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source, limits l) {
        return async_open(std::move(source), _with(l));
    }

    async::task<expected<archive, error>> archive::async_open(io::random_source source, options opt) {
        (void)io::detail::kept(source, "compress::sevenzip::archive", "random source");   // an empty source: invalid_argument at the call, before the task
        return _async_open_source(std::move(source), opt.limit, _keys(opt), false);
    }

    expected<archive, error> archive::_from(const slice<const byte>& data, const options& o) noexcept {
        detail::Source s;
        s.memory = data;
        s.size = data.size();
        // rules-lint: ok bytes in memory: no source's class to throw, and so nothing to rethrow
        return _open(s, o);
    }

    expected<archive, error> archive::from(span<const byte> data) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), _with(limits{}));
    }

    expected<archive, error> archive::from(span<const byte> data, const limits& l) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), _with(l));
    }

    expected<archive, error> archive::from(span<const byte> data, const options& o) noexcept {
        return _from(sgcl::detail::copy_into_slice(data), o);
    }

    // The forms given no limits read with the open's (detail::Archive::limit;
    // DESIGN 1016)
    auto archive::reader(const entry& e) const noexcept -> expected<io::reader, error> {
        return reader(e, _impl->limit);
    }

    auto archive::read(const entry& e) const -> expected<vector<byte>, error> {
        return read(e, _impl->limit);
    }

    auto archive::read(string_view name) const -> expected<vector<byte>, error> {
        return read(name, _impl->limit);
    }

    auto archive::async_read(const entry& e) const noexcept -> async::task<expected<vector<byte>, error>> {
        return async_read(e, _impl->limit);
    }

    auto archive::walk() const noexcept -> generator<pair<entry, io::reader>> {
        return _walk(_impl, _impl->limit);
    }

    auto archive::walk(const limits& l) const noexcept -> generator<pair<entry, io::reader>> {
        return _walk(_impl, l);
    }

    auto archive::async_walk() const noexcept -> async::generator<pair<entry, io::reader>> {
        return _async_walk(_impl, _impl->limit);
    }

    auto archive::async_walk(const limits& l) const noexcept -> async::generator<pair<entry, io::reader>> {
        return _async_walk(_impl, l);
    }

    expected<archive, error> archive::_open(const detail::Source& s, const options& opt) {
        return _open(s, opt.limit, _keys(opt));
    }

    auto writer::add_file(string_view path) -> expected<void, error> {
        return add_file(path, io::path::detail::base_view(path));
    }
}

namespace sgcl::inline v1::compress::sevenzip {
    expected<void, error> extract(string_view archive_path, string_view directory, const options& o) {
        auto a = archive::open(string(archive_path), o);   // closed before the return: the path's copy beside the open (DESIGN 967)
        if (!a) {
            return unexpected<error>(a.error());
        }
        detail::ArchiveClose close{*a};
        return detail::extract_into(*a, directory, o.limit);
    }

    async::task<expected<void, error>> async_extract(string archive_path, string directory, options o) noexcept {
        return detail::async_extract(archive::async_open(std::move(archive_path), o), std::move(directory), o.limit);
    }

    expected<void, error> create(string_view directory, string_view archive_path, const options& o) {
        return compress::detail::sevenzip_create(directory, archive_path, o);
    }
}
