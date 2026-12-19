//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): the state of the types of
// sgcl/compress/sevenzip.h, which the programs see declared only (DESIGN 571
// point 2; tools/move_bodies.py, HIDDEN)
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/files.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_folder.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/sevenzip_writer.h>
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/sevenzip.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/io/error.h>
#include <src/compress/detail/key_holders.h>
#include <sgcl/core/detail/connection_buffer.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::sevenzip::detail {
    // archive::read's decoder of a folder, left where its last entry ended,
    // for the read of a later entry of that folder with the same limits
    struct Resume {
        compress::detail::CountedEngine<sevenzip_folder::Decoder> decoder;   // counted, the count going with it from the reader that left it
        uint32_t folder = UINT32_MAX;
        uint64_t max_size = 0, max_memory = 0;
        bool decrypting = false;
    };

    struct Archive {
        Source source;
        fmt::Streams streams;
        // The entries, the slice of the buffer the open read them into,
        // taken over from its vector (detail::VectorRelease): no container
        // holds them any more, nothing destroys them one by one, and they
        // die with the buffer, which the collector frees when neither this
        // state nor a slice reaches it (RULES 3.7, elements shared with no
        // single owner: the state, its copies and every slice the program
        // took). entries() hands this slice out, whose owner is the buffer
        // itself, so a slice the program keeps reads every entry whatever
        // became of the archive. Kept in a vector (e054f9892, e05ec244a),
        // the entries were destroyed by the vector's destructor in the sweep
        // of a dropped archive's state, under a slice still read. An entry
        // holds managed words (its strings, its vector, its time's zone) and
        // plain values alone, so one never destroyed leaves nothing behind
        slice<const entry> entries;
        std::unique_ptr<sevenzip_aes::Keys> keys;   // the password's keys (plain memory, the password zeroed when dropped)
        // The open's limits: the bounds of read(), reader(), walk() and
        // async_walk() given none (DESIGN 1016; before, those took the
        // default limits whatever the open was given)
        limits limit;
        // the last read's decoder when its folder goes on: the entries of a
        // solid folder read one after another decode it once, not each from
        // its start with a decoder (a PPMd model, an LZMA dictionary) of its
        // own (the fuzzing's memory mode: 983 bytes made 32 PPMd models,
        // 168 MB in all). Taken by one read at a time (an exchange); dropped
        // with the archive, or by a read of another folder
        std::atomic<Resume*> resume{nullptr};
        // close() was called: the keys cleared, resume dropped, and a
        // decoder given back or taken after it dropped too (seq_cst on both
        // sides: close stores this, then takes resume; a read gives back or
        // takes resume, then loads this)
        std::atomic<bool> closed{false};
        // The readers and the walks whose decoders decrypt with a key of
        // the password, which close() reaches (under lock; held weakly;
        // DESIGN 1023 B2)
        std::mutex lock;
        KeyHolders<EntryReader> readers;
        KeyHolders<Walk> walks;

        Archive() = default;
        Archive(const Archive&) = delete;
        Archive& operator=(const Archive&) = delete;

        ~Archive() {
            delete resume.exchange(nullptr);
        }
    };

    // Whether an archive still holds the password, a key made from it or a
    // decoder decrypting with one (the tests: they are let go at close)
    struct ArchiveAccess {
        static bool holds_secrets(const archive& a) noexcept {
            const Archive& s = *a._impl;
            const Resume* r = s.resume.load();
            return (s.keys && s.keys->holds_secret()) || (r && r->decrypting);
        }

        // Whether some folder's decoders would take more than max_memory:
        // the sum a folder's Decoder holds against the limit when it is
        // made, asked by extract of every folder before anything is
        // written (DESIGN 1016). A coder the decoder would refuse (unknown,
        // damaged properties) is left to the read that reaches it
        static bool decoders_past(const archive& a, uint64_t max_memory) noexcept {
            for (const auto& f : a._impl->streams.folders) {
                uint64_t total = 0;
                for (size_t i = 0; i < f.coders.size() && i < f.sizes.size(); ++i) {
                    uint64_t bytes = 0;
                    std::string why;
                    if (!sevenzip_folder::memory(f.coders[i], f.sizes[i], bytes, why)) {
                        break;
                    }
                    total += bytes;
                }
                if (total > max_memory) {
                    return true;
                }
            }
            return false;
        }
    };
}
namespace sgcl::inline v1::compress::sevenzip::detail {
    // What a writer's state still holds (the tests: let go of at the first
    // error and the close)
    struct WriterHeld {
        bool key = false;       // the password's key, or an encoder holding it
        bool encoder = false;
        size_t records = 0;     // entries' and folders' records kept for the header
        size_t out_room = 0;    // the plain output's capacity
        bool password = false;  // the state's options hold a password: never (writer::_init keeps it out; package 1271)
        size_t counted = 0;     // what the state notes into the collector's count now (DESIGN 1417)
    };

    class WriterState {
    public:
        static constexpr size_t FlushAt = size_t(256) << 10;   // the output written once it holds this much
        static constexpr size_t Head = 4096;   // the first bytes an entry's filter is judged by
        // The output's room kept between calls: twice FlushAt, the capacity
        // the doubling gives the output once it passes FlushAt by one
        // portion's coding (EntryWriter::Portion), so that the cycle of
        // writes and flushes reuses one block; a burst past it (a bzip2
        // block coded whole, up to 100 KB x level of input) is given back
        // at its flush (review D4)
        static constexpr size_t KeepOut = 2 * FlushAt;

        SGCL_INLINE_HOT WriterState(Sink sink, const options& o, std::unique_ptr<WriteKey> key = nullptr) noexcept
        : _sink(std::move(sink)), _o(o), _key(std::move(key)) {
        }

        optional<error> error_;

        // e kept, unless an error is kept already: a failure of the sink or
        // the caller's mistake, neither with a place (no data is read)
        void fail(const error& e) noexcept {
            if (!error_) {
                error_ = e;
            }
        }

        SGCL_INLINE_HOT bool ok() const noexcept {
            return !error_;
        }

        bool closed = false;
        uint64_t current = 0;   // the id of the entry being written (0: none)

        // The options checked and the encoder made, the signature header's
        // place taken
        void start() noexcept {
            int level = _o.level.value();
            if (level < 0) {
                fail(compress::detail::no_place(errc::invalid_argument, string("7z: a level of 0..9")));
                return;
            }
            if (uint8_t(_o.method) > uint8_t(method::bzip2)) {
                fail(compress::detail::no_place(errc::invalid_argument, string("7z: an unknown method")));
                return;
            }
            _encoder.make(writing::Method(_o.method), level);
            _block = _o.solid_block ? _o.solid_block : _encoder->solid_block();
            if (_key) {   // made by writer::_init, the options here without the password
                _encoder->encrypt(std::move(_key->key), _key->salt);
                _key.reset();
            }
            _out.assign(fmt::SignatureSize, 0);   // the signature header, written again at the end
            _note();
        }

        // A new entry (the one before ended); its id
        uint64_t begin(string_view name, const entry_info& info, bool directory) noexcept {
            const uint64_t id = _begin(name, info, directory);
            _note();
            return id;
        }

        // Data of entry id
        optional<io::error> write(uint64_t id, const uint8_t* p, size_t n) noexcept {
            auto e = _write(id, p, n);
            _note();
            return e;
        }

        // The entry being written ended: its record made
        void end() noexcept {
            _end();
            _note();
        }

        uint64_t _begin(string_view name, const entry_info& info, bool directory) noexcept {
            _end();
            if (!ok()) {
                return 0;
            }
            if (closed) {
                fail(compress::detail::no_place(io::error(io::errc::closed, "create", "7z")));
                return 0;
            }
            std::string n(name);
            while (n.size() > 1 && n.back() == '/') {
                n.pop_back();
            }
            writing::FileRecord r;
            if (n.empty() || n.find('\0') != std::string::npos || !writing::utf8_to_utf16(n, r.name)) {
                fail(compress::detail::no_place(errc::invalid_argument, string("7z: an entry name that is empty, has a NUL or is not UTF-8")));
                return 0;
            }
            // what extract refuses is not written either (audit compress-enc 10)
            if (!sgcl::io::detail::is_local_path(n)) {
                fail(compress::detail::no_place(errc::invalid_argument,
                                                string("7z: an entry name that leaves the directory (absolute, a '..' above the start, a '\\'): ") + name));
                return 0;
            }
            // a name through a symbolic link of the archive, or a link an
            // earlier name goes through, as extract refuses them (the
            // target is the data, not known here). A link is what extract
            // takes for one: `symlink`, or attributes given as they are with
            // POSIX's type of a link (entry::is_symlink)
            using Kind = compress::detail::WrittenNames::Kind;
            const bool link = info.symlink || (info.attributes && (*info.attributes & 0x8000) && ((*info.attributes >> 16) & 0170000) == 0120000);
            if (const char* why = _names.take(n, link && !directory ? Kind::symlink : Kind::other, {})) {
                fail(compress::detail::no_place(errc::invalid_argument, string("7z: ") + why + ": " + name));
                return 0;
            }
            r.directory = directory;
            r.has_time[2] = true;
            r.time[2] = info.modified ? writing::filetime_of_unix_nano(info.modified->unix_nano()) : writing::filetime_now();
            if (info.created) {
                r.has_time[0] = true;
                r.time[0] = writing::filetime_of_unix_nano(info.created->unix_nano());
            }
            if (info.accessed) {
                r.has_time[1] = true;
                r.time[1] = writing::filetime_of_unix_nano(info.accessed->unix_nano());
            }
            if (info.attributes) {
                r.attributes = *info.attributes;
            } else {
                unsigned mode = info.mode ? unsigned(*info.mode) : directory ? 0755u : info.symlink ? 0777u : 0644u;
                uint32_t type = directory ? 040000 : info.symlink ? 0120000 : 0100000;
                r.attributes = (directory ? 0x10u : 0x20u) | ((mode & 0200) ? 0u : 1u) | 0x8000u | ((type | (mode & 07777)) << 16);
            }
            _entry = std::move(r);
            _entry_crc = hash::crc32();
            _head.clear();
            _decided = false;
            _open = true;
            current = ++_ids;
            if (directory) {
                _end();
            }
            return current;
        }

        optional<io::error> _write(uint64_t id, const uint8_t* p, size_t n) noexcept {
            if (!ok()) {
                return _io_error();
            }
            if (id != current || !_open || closed) {
                return io::error(io::errc::closed, "write", "7z");   // the entry's own: the archive goes on
            }
            if (_entry.directory && n) {
                fail(compress::detail::no_place(errc::invalid_argument, string("7z: data for a directory")));
                return _io_error();
            }
            _entry_crc.update(span<const byte>(reinterpret_cast<const byte*>(p), n));
            _entry.size += n;
            if (!_decided) {
                size_t k = std::min(n, Head - _head.size());
                _head.insert(_head.end(), p, p + k);
                p += k;
                n -= k;
                if (_head.size() < Head) {
                    return nullopt;
                }
                _decide();
            }
            if (n) {
                _code(p, n);
            }
            return nullopt;
        }

        void _end() noexcept {
            if (!_open) {
                return;
            }
            _open = false;
            current = 0;
            if (!ok()) {
                return;
            }
            if (_entry.size || !_head.empty()) {
                if (!_decided) {
                    _decide();
                }
                _entry.stream = true;
                _entry.crc = _entry_crc.value();
                _folder.sizes.push_back(_entry.size);
                _folder.crcs.push_back(_entry.crc);
            }
            _files.push_back(std::move(_entry));
            _records_heap += heap_of(_files.back());
            _entry = writing::FileRecord();
        }

        // The bytes made and not yet written
        SGCL_INLINE_HOT std::vector<uint8_t>& out() noexcept {
            return _out;
        }

        optional<io::error> flush() {
            if (_out.empty() || !ok()) {
                return ok() ? optional<io::error>() : _io_error();
            }
            auto r = _sink.write(span<const byte>(reinterpret_cast<const byte*>(_out.data()), _out.size()));
            _written += _out.size();
            _given_out();
            if (!r) {
                fail(compress::detail::no_place(r.error()));
                return _io_error();
            }
            return nullopt;
        }

        // A task's: the bytes through a managed block the write's slice holds
        async::task<optional<io::error>> async_flush() noexcept {
            if (_out.empty() || !ok()) {
                co_return ok() ? optional<io::error>() : _io_error();
            }
            size_t at = 0;
            while (at < _out.size()) {
                if (!_managed) {
                    _managed = make_tracked<ByteBlock<32768>>();
                }
                size_t k = std::min<size_t>(_out.size() - at, 32768);
                sgcl::detail::copy_bytes(_managed->data(), _out.data() + at, k);
                auto r = co_await _sink.async_write(slice<const byte>(_managed, _managed->data(), k));
                if (!r) {
                    _written += at;
                    _given_out();
                    fail(compress::detail::no_place(r.error()));
                    co_return _io_error();
                }
                at += k;
            }
            _written += _out.size();
            _given_out();
            co_return nullopt;
        }

        // The bytes made, written: emptied, and the room past KeepOut given
        // back (the same object: the encoder's range coder keeps its
        // address), so that a writer holds at most KeepOut of plain output
        // between calls (DESIGN 885; the shrink helper, review D4)
        SGCL_INLINE_HOT void _given_out() noexcept {
            sgcl::detail::clear_buffer(_out, KeepOut);
            _note();
        }

        // The last folder, the header packed, the signature header at the start
        void finish() noexcept {
            _end();
            if (!ok()) {
                _note();
                return;
            }
            _end_folder();
            auto plain = writing::header(_folders, _files);
            uint64_t pack = _position() - fmt::SignatureSize;
            std::vector<uint8_t> encoded;
            if (!_files.empty()) {
                std::vector<uint8_t> packed;
                bool hide = _encoder->key() && _o.encrypt_header;
                writing::packed_header(plain, pack, packed, encoded, hide ? _encoder->key() : nullptr, _encoder->salt());
                _out.insert(_out.end(), packed.begin(), packed.end());
                pack += packed.size();
                _out.insert(_out.end(), encoded.begin(), encoded.end());
            } else {
                pack = 0;
            }
            _start = writing::signature(pack, encoded);
            _note();
        }

        SGCL_INLINE_HOT optional<io::error> write_start() noexcept {
            if (!ok()) {
                return _io_error();
            }
            auto r = _sink.write_start(_start);
            if (!r) {
                fail(compress::detail::no_place(r.error()));
                return _io_error();
            }
            return nullopt;
        }

        // The work ended, by the close or the first kept error: the encoder
        // (its tables, the folder's key and CBC state), a key not given to
        // it yet, the records, the entry and the folder being written, the
        // names and the output given back now, plain memory the collector
        // counts and secrets (RULES 3.13, 3.17; review D2). After a
        // kept error no archive can be finished, so the records have no use
        // left; every later call answers the kept error before it reaches
        // any of them. Never run inside fail(), which may run under the
        // encoder's call: the calls that may keep an error end with settle()
        void release() noexcept {
            _encoder.reset();
            _key.reset();
            std::vector<writing::FileRecord>().swap(_files);
            std::vector<writing::FolderRecord>().swap(_folders);
            _entry = writing::FileRecord();
            _folder = writing::FolderRecord();
            _names.clear();
            std::vector<uint8_t>().swap(_out);   // the same object: an encoder made later keeps no address of it
            std::vector<uint8_t>().swap(_head);
            _records_heap = 0;
            _managed = nullptr;
            _released = true;
            _note();
        }

        // The tests' look at the plain bytes the state counts now, the
        // encoder's and the rest's
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _encoder.noted() + _counted.noted() + _names.noted();
        }

        // The end of a call that may have kept an error: what release()
        // gives back, given back at that error (review D2)
        SGCL_INLINE_HOT void settle() noexcept {
            if (error_ && !_released) {
                release();
            }
        }

        // The tests' look at what the state still holds (WriterAccess::held)
        SGCL_INLINE_HOT WriterHeld held() const noexcept {
            return WriterHeld{.key = _key || (_encoder && _encoder->key()), .encoder = bool(_encoder),
                              .records = _files.size() + _folders.size(), .out_room = _out.capacity(), .password = _o.password.has_value(),
                              .counted = counted_bytes()};
        }

        SGCL_INLINE_HOT optional<error> close_sink() noexcept {
            if (_sink.owned && _sink.file) {
                auto r = _sink.file.close();
                if (!r && ok()) {
                    fail(compress::detail::no_place(r.error()));
                }
            }
            return error_;
        }

        io::error _io_error() const noexcept {
            return to_io_error(*error_, "7z");
        }

    private:
        SGCL_INLINE_HOT uint64_t _position() const noexcept {
            return _written + _out.size();
        }

        // The entry's filter judged by its first bytes, and the folder it
        // goes into: a new one when the archive is not solid, the filter
        // differs from the folder's, or the folder took its block
        void _decide() noexcept {
            _decided = true;
            writing::FilterChoice f;
            bool coded = _o.method != method::copy;   // as 7-Zip: a filter before every coder but Copy
            if (_o.auto_filters && coded && !_entry.directory && (_entry.attributes >> 16 & 0170000) != 0120000) {
                f = writing::detect(_head.data(), _head.size());
            }
            if (_folder_open && (!_o.solid || !(f == _folder_filter) || _encoder->unpacked() >= _block)) {
                _end_folder();
            }
            if (!_folder_open) {
                _encoder->start(f);
                _folder_filter = f;
                _folder_open = true;
                _folder = writing::FolderRecord();
                _folder_start = _position();
            }
            if (!_head.empty()) {
                _code(_head.data(), _head.size());
            }
        }

        SGCL_INLINE_HOT void _code(const uint8_t* p, size_t n) noexcept {
            _encoder->write(p, n, _out);
        }

        void _end_folder() noexcept {
            if (!_folder_open) {
                return;
            }
            _encoder->finish(_out);
            _folder.coders = _encoder->coders();
            _folder.coder_sizes = _encoder->coder_sizes();
            _folder.unpacked = _encoder->unpacked();
            _folder.packed = _position() - _folder_start;
            _folders.push_back(std::move(_folder));
            _records_heap += heap_of(_folders.back());
            _folder = writing::FolderRecord();
            _folder_open = false;
        }

        // A record's blocks past its object: an entry's name, a folder's
        // coders (their properties), sizes and CRCs
        SGCL_INLINE_HOT static size_t heap_of(const writing::FileRecord& r) noexcept {
            return r.name.capacity() > std::u16string().capacity() ? (r.name.capacity() + 1) * sizeof(char16_t) : 0;
        }

        SGCL_INLINE_HOT static size_t heap_of(const writing::FolderRecord& r) noexcept {
            size_t n = r.coders.capacity() * sizeof(writing::CoderRecord) + r.coder_sizes.capacity() * sizeof(uint64_t) + r.sizes.capacity() * sizeof(uint64_t) +
                       r.crcs.capacity() * sizeof(uint32_t);
            for (const auto& c : r.coders) {
                n += c.props.capacity();
            }
            return n;
        }

        // The plain memory the state holds on the ordinary allocator that
        // grows with what is written, by the rooms: the output, the records,
        // the folder being written (an entry's record, its first bytes and
        // the signature header are fixed and small: not counted)
        SGCL_INLINE_HOT size_t _plain_bytes() const noexcept {
            return _out.capacity() + _files.capacity() * sizeof(writing::FileRecord) + _folders.capacity() * sizeof(writing::FolderRecord) + _records_heap +
                   heap_of(_folder);
        }

        // What the encoder and the rest hold now brought to the count, where
        // it changed (DESIGN 1417): after every call that may grow or shrink
        // them
        SGCL_INLINE_HOT void _note() noexcept {
            _encoder.note();
            _counted.set(_plain_bytes());
        }

        Sink _sink;
        // rules-lint: ok no secret here: _o.password is always empty. writer::_init makes the key (make_write_key: a
        // secret<32> in _key, plain memory of one owner, released at close and at the first error) and hands the state
        // options whose password it reset; _left_closed hands empty options (WriterHeld::password, tested)
        options _o;
        std::unique_ptr<WriteKey> _key;   // the key made before the state (writer::_init, async_create), plain memory of one owner
        // The folder's coder, counted (counted_engine.h, DESIGN 1417): its
        // engines (LZMA, LZMA2, bzip2, PPMd, the Deflater but its
        // ManagedTable tables) the ones the lzma, xz and bzip2 streams count,
        // whose managed form cost a small lzma or xz encode 8.6-10 % and left
        // bzip2's 8.8 MB of tables a one-shot to the sweep (DESIGN 885 point
        // 2); a PPMd model's arena is raw bytes the model places its contexts
        // in (RULES 3.6). Given back at the close and at the first kept error
        // (release()); a writer let go of open keeps it, counted, until its
        // sweep. The range coder's raw address of _out is no collector
        // reference
        compress::detail::CountedEngine<writing::FolderEncoder> _encoder;
        uint64_t _block = 0;
        std::vector<uint8_t> _out;   // plain: counted by _counted (the coders' sink, a std vector they take); the coder's output, written at FlushAt (256 KB) after every portion of a write, so less than FlushAt after one (a folder a new entry ends adds its last bytes until the next write or the close), its room past KeepOut (512 KB) given back at each flush (_given_out); the coders' sink, whose address the LZMA coders keep between calls (emptied or swapped, never replaced)
        uint64_t _written = 0;
        tracked_ptr<ByteBlock<32768>> _managed;
        // The header's records, an entry's and a folder's, written at the
        // close, given back at the close or at the end of the call that kept
        // the first error (release(), review D2): plain, about 200 B an entry
        // (a waited collection after 4000 entries of 100 B: 212 B an entry),
        // read by writing::header, which takes the std vectors (the name is a
        // std::u16string); a writer let go of open keeps them until its sweep
        std::vector<writing::FileRecord> _files;       // plain: counted by _counted; about 200 B an entry (DESIGN 885), given back at the close and the first error (CompressCounted_Tests)
        std::vector<writing::FolderRecord> _folders;   // plain: counted by _counted; a folder's coders and sizes, given back at the close and the first error (DESIGN 885)
        writing::FileRecord _entry;                    // plain: the entry being written, its name
        hash::crc32 _entry_crc;
        std::vector<uint8_t> _head;   // plain: an entry's first bytes, at most Head (4 KB)
        bool _decided = false;
        bool _open = false;
        uint64_t _ids = 0;
        bool _folder_open = false;
        writing::FilterChoice _folder_filter;
        writing::FolderRecord _folder;   // plain: counted by _counted; the folder being written, its coders (at most 4) and its entries' sizes and CRCs (DESIGN 885)
        uint64_t _folder_start = 0;
        std::vector<uint8_t> _start;   // plain: the signature header, 32 bytes
        compress::detail::WrittenNames _names;   // the names written, against the archive's symbolic links (as extract checks them)
        bool _released = false;   // release() ran: the work ended
        // The members above that grow on the ordinary allocator (_out, the
        // records, the folder), a std type the header's writer and the
        // coders take, counted by their figure
        // (_plain_bytes, set by _note after each call that changes them):
        // a writer let go of open keeps them, counted, until its sweep
        size_t _records_heap = 0;   // the blocks of the records in _files and _folders, added as each is kept
        compress::detail::CountedBytes _counted;
    };
}
