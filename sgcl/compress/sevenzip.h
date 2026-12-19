//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/coroutine.h>
#include <sgcl/compress/detail/sevenzip_aes.h>
#include <sgcl/compress/detail/sevenzip_header.h>
#include <sgcl/compress/detail/sevenzip_writer.h>   // IWYU pragma: keep (the namespace sevenzip_writing, aliased as writing: a namespace the tool does not count as a use)
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/family.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/detail/path.h>
#include <sgcl/compress/detail/counted_engine.h>
#include <sgcl/compress/detail/keys_hold.h>
#include <sgcl/compress/detail/sevenzip_folder.h>
#include <sgcl/compress/family.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/generator.h>
#include <sgcl/core/generator.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/file.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/stream.h>
#include <sgcl/time/datetime.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/stored_exception.h>
#include <sgcl/time/zone.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::sevenzip {
    using error = compress::error;

    // One entry of an archive: what its header says
    struct entry {
        string name;                                  // UTF-8 ("dir/file.txt"; the archive's UTF-16LE converted)
        uint64_t size = 0;                            // decompressed
        bool is_directory = false;
        bool is_anti = false;                         // an anti-item: an update's mark that the name was deleted
        optional<uint32_t> crc;                       // the CRC-32 of the data (none for directories and empty files)
        optional<time::datetime> modified;
        optional<time::datetime> created;
        optional<time::datetime> accessed;
        uint32_t attributes = 0;                      // Windows' in the low 16 bits; with 0x8000, POSIX st_mode in the high 16
        bool encrypted = false;                       // its folder is encrypted (7zAES): its data needs the password
        uint32_t folder = UINT32_MAX;                 // where its data lies (read): the folder, none for an entry without data
        uint64_t offset = 0;                          // and the byte of the folder's output where it starts

        // A symbolic link (POSIX attributes): the data is the target
        SGCL_INLINE_HOT bool is_symlink() const noexcept {
            return (attributes & 0x8000) && ((attributes >> 16) & 0170000) == 0120000;
        }

        // Whether the name may be joined to a directory without leaving
        // it, as Go's filepath.IsLocal (the rule of zip and tar): not
        // empty, not absolute, no NUL, no '\' (7z's names use '/'), no ".."
        // that climbs above the start
        SGCL_INLINE_HOT bool is_local() const noexcept {
            return sgcl::io::detail::is_local_path(name.as_string_view());
        }
    };
}

namespace sgcl::inline v1::compress::sevenzip {
    // The coder of a written archive's folders. BZip2's block is 100 KB
    // times the level (0 and 1: 100 KB, 9: 900 KB)
    enum class method : uint8_t {
        lzma2,
        lzma,
        ppmd,
        deflate,
        copy,
        bzip2
    };

    // How an archive is written, and what reading one needs (the password,
    // the limits); a reader takes only those two
    struct options {
        sevenzip::method method = sevenzip::method::lzma2;
        compress::level level;       // 0..9; LZMA and LZMA2 as xz's levels, PPMd's order and memory as 7-Zip's
        bool solid = true;           // entries one after another in a folder
        uint64_t solid_block = 0;    // the data a folder takes before a new one starts; 0: 7-Zip's for the settings
        bool auto_filters = true;    // a branch converter or Delta by what the entry's first bytes are (not with Copy)
        // 7zAES, UTF-8: to read encrypted entries and headers; to write,
        // every folder encrypted. A secret of the options' own
        // ({.password = "..."}; crypto::secret_text(s) from a string),
        // zeroed when the options go and copied with them; read when the
        // archive is opened or the writer made, and turned then into the
        // key derivation's UTF-16LE in plain memory, zeroed when the
        // archive goes (a writer's: once its key is made)
        optional<crypto::secret_text> password;
        bool encrypt_header = true;  // with a password, the header too (the names hidden), as 7-Zip's -mhe=on
        limits limit;                // reading: max_size, max_memory, max_entries
    };

    // What an entry is besides its name and data
    struct entry_info {
        optional<time::datetime> modified;   // none: now
        optional<time::datetime> created;
        optional<time::datetime> accessed;
        optional<io::permissions> mode;      // none: 0644, a directory's 0755, a link's 0777
        bool symlink = false;                // the data is the link's target
        optional<uint32_t> attributes;       // the archive's attributes as they are (Windows' and POSIX's), past mode
    };
}

namespace sgcl::inline v1::compress::sevenzip::detail {
    using namespace sgcl::compress::detail;
    namespace fmt = sevenzip_format;

    struct Archive;   // src/compress/sevenzip_state.h (the library's alone)
    struct ArchiveAccess;   // src/compress/sevenzip_state.h: the tests' look at what the state still holds

    // A failure of the data of an encrypted folder whose decoders were
    // made (a password given, the properties sound): damaged data and a
    // wrong password decrypt alike, so every failure of the data there is
    // one error, the same words in every path, and the place of the
    // failure (none for an entry's checksum)
    SGCL_API error password_error(const error& e) noexcept;

    // Called, when set, with each size an open's header block takes (the
    // next header read, a packed header's output: plain memory grown by
    // realloc, which tests/common/memory_meter.h counts only under a
    // sanitizer): the tests' figure of that memory. One relaxed load per
    // growth, never per byte (src/compress/sevenzip.cpp: HeaderBlock)
    SGCL_API extern constinit std::atomic<void (*)(size_t)> header_block_test_hook;

    // FILETIME: 100 ns since 1601-01-01 UTC
    SGCL_INLINE_HOT time::datetime from_filetime(uint64_t t) noexcept {
        constexpr int64_t Epoch = 11644473600LL;   // seconds from 1601 to 1970
        int64_t seconds = int64_t(t / 10000000) - Epoch;
        int64_t rest = int64_t(t % 10000000) * 100;
        // within datetime's nanoseconds (1678..2262); past them, whole seconds
        if (seconds > -9000000000LL && seconds < 9000000000LL) {
            return time::datetime::from_unix_nano(seconds * 1000000000LL + rest, time::zone::utc());
        }
        return time::datetime::from_unix(seconds, time::zone::utc());
    }

    // The reads an open asks for, and the parse of what they bring: the
    // signature header, the header, and the streams of a packed header
    class Opener {
    public:
        SGCL_INLINE_HOT Opener(uint64_t size, const limits& l, sevenzip_aes::Keys* keys = nullptr) noexcept
        : _size(size), _limits(l), _keys(keys) {
        }

        SGCL_INLINE_HOT const optional<error>& failure() const noexcept {
            return _error;
        }

        // The signature header: where the header lies
        SGCL_API bool signature(const uint8_t* p, size_t n) noexcept;

        SGCL_INLINE_HOT bool empty() const noexcept {
            return _empty;
        }

        SGCL_INLINE_HOT uint64_t header_offset() const noexcept {
            return fmt::SignatureSize + _next_offset;
        }

        SGCL_INLINE_HOT uint64_t header_size() const noexcept {
            return _next_size;
        }

        // The header's bytes; true when they are the plain header. A packed
        // header leaves its streams in packed(), to be decoded (decode())
        SGCL_INLINE_HOT bool header(const uint8_t* p, size_t n, bool& plain) noexcept {
            if (n != _next_size) {
                return _fail(errc::unexpected_end, header_offset(), "7z: the archive ends in its header");
            }
            if (xz_crc(p, n) != _next_crc) {
                return _fail(errc::checksum, header_offset(), "7z: header CRC-32 mismatch");
            }
            return _header(p, n, header_offset(), plain);
        }

        // The header a packed one decodes to (from `source`, whose first
        // byte is the archive's byte `base`)
        SGCL_API bool decode(const Source& source, bool& plain, uint64_t base = 0) noexcept;

        SGCL_INLINE_HOT const fmt::Streams& packed() const noexcept {
            return _packed;
        }

        // What the source's class threw under decode's read of a packed
        // header (behind failure()); null when it threw none
        SGCL_INLINE_HOT const std::exception_ptr& thrown() const noexcept {
            return _thrown;
        }

        SGCL_INLINE_HOT fmt::Streams& streams() noexcept {
            return _streams;
        }

        // The entries of the files read
        SGCL_API bool entries(vector<entry>& out) noexcept;

        // The limits the open was given: the archive's for its reads
        SGCL_INLINE_HOT const limits& limit() const noexcept {
            return _limits;
        }

    private:
        static constexpr uint64_t MaxHeader = uint64_t(64) << 20;

        SGCL_INLINE_HOT static uint32_t xz_crc(const uint8_t* p, size_t n) noexcept {
            return hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(p), n));
        }

        SGCL_INLINE_HOT static uint64_t le64(const uint8_t* p) noexcept {
            return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32;
        }

        SGCL_API bool _fail(errc code, uint64_t at, const char* text) noexcept;

        SGCL_API bool _header(const uint8_t* p, size_t n, uint64_t origin, bool& plain) noexcept;

        uint64_t _size;
        limits _limits;
        sevenzip_aes::Keys* _keys = nullptr;
        uint64_t _next_offset = 0;
        uint64_t _next_size = 0;
        uint32_t _next_crc = 0;
        bool _empty = false;
        int _rounds = 0;
        fmt::Streams _packed;
        fmt::Streams _streams;
        std::vector<fmt::File> _files;
        optional<error> _error;
        std::exception_ptr _thrown;
    };

    SGCL_INLINE_HOT std::string entry_text(const entry& e, const char* what) noexcept {
        return "7z: entry " + std::string(e.name.as_string_view()) + ": " + what;
    }

    // What reads an entry's data from its folder's decoder: a count of the
    // bytes left and the CRC-32 checked at the end
    struct Portion {
        uint64_t left = 0;
        hash::crc32 crc;
        bool checked = false;

        // After the entry's last byte: its CRC
        SGCL_INLINE_HOT optional<error> finish(const entry& e) noexcept {
            if (checked) {
                return nullopt;
            }
            checked = true;
            if (e.crc && crc.value() != *e.crc) {
                return compress::detail::no_place(errc::checksum, string(entry_text(e, "checksum mismatch")));
            }
            return nullopt;
        }
    };

    // Whether reading e decodes more than the limit: its folder from the
    // start to the entry's end, the bytes before it (the entries before it
    // in a solid folder) decoded and dropped too (audit compress-b 6)
    SGCL_INLINE_HOT bool past_limit(const entry& e, const limits& l) noexcept {
        return e.size > l.max_size || e.offset > l.max_size - e.size;
    }

    // The data of one entry: its folder decoded from the start, the bytes
    // before the entry dropped
    class EntryReader final
    : public io::mixin::reader<EntryReader> {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT EntryReader(const tracked_ptr<Archive>& archive, const entry& e, const limits& l) noexcept
        : _archive(archive), _entry(e), _limits(l) {
            _portion.left = e.size;
        }

        EntryReader(const EntryReader&) = delete;
        EntryReader& operator=(const EntryReader&) = delete;

        // An exception the archive's source threw under a read of the
        // folder (kept by the decoder, a read failure on its way) is
        // rethrown here, at this read and at every one after it (DESIGN 790)
        SGCL_API expected<size_t, io::error> read(span<byte> out);

        // A task's: an archive in memory decodes on the worker, letting it
        // go every 64 KB; an archive in a file decodes on the blocking pool,
        // where its reads of the file wait (the job holds this reader and
        // the slice of the caller's buffer, so a task let go of meanwhile
        // leaves the job nothing freed)
        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        // The bytes the reader counts now (the tests: the folder's decoder)
        SGCL_INLINE_HOT size_t counted_bytes() const noexcept {
            return _decoder.noted();
        }

        // The archive's close(), from any thread: an encrypted folder's
        // decoder (its CBC state) dropped now and the reader's later reads
        // answer io::errc::closed, unless a read holds it, which then does
        // so itself when it ends (KeysHold; DESIGN 1023 B2)
        SGCL_API void close_keys() noexcept;

    private:
        static constexpr size_t YieldEvery = size_t(64) << 10;

        SGCL_API expected<size_t, io::error> _read(span<byte> out) noexcept;

        // A read's hold given back; the archive closed meanwhile (close()
        // found the hold taken): the decoder dropped here
        SGCL_API void _leave() noexcept;

        SGCL_API expected<size_t, io::error> _fail(const error& e) noexcept;

        tracked_ptr<Archive> _archive;
        entry _entry;
        limits _limits;
        // The folder's coders, made per read, counted (counted_engine.h:
        // each read noted; managed, the same coders cost a small stream
        // 6-14 %, DESIGN 885); let go of at the entry's end, its first
        // error, the archive's close
        compress::detail::CountedEngine<sevenzip_folder::Decoder> _decoder;
        Portion _portion;
        bool _opened = false;
        bool _decrypting = false;   // an encrypted folder's decoders made: its failures are a wrong password
        KeysHold _hold;             // a read's or the archive's close(): who touches the decoder now
        size_t _since_yield = 0;
        optional<error> _error;
        // What the source threw under a read of this entry's folder,
        // rethrown by read: taken out of the decoder at the failure and kept
        // as the library keeps an exception in managed memory, so a
        // bad_expected_access whose error reaches back to what holds this
        // reader is an ordinary cycle, collected (RULES 3.4)
        sgcl::detail::StoredException _thrown;
    };

    // The walk's one decoder per folder, shared by the readers it hands
    // out; a reader serves only while its entry is the current one. A
    // reader's read and the walk's step hold the walk in turn (busy): a
    // read let go of still runs on the blocking pool while the program
    // goes on with the walk, and the step waits for it to end before it
    // drops the entry's rest or replaces the decoder (DESIGN 677; the
    // decoder was destroyed under the read)
    class Walk {
    public:
        SGCL_INLINE_HOT explicit Walk(const tracked_ptr<Archive>& a, const limits& l) noexcept
        : archive(a), limits_(l) {
        }

        // The decoder brought to entry e: the rest of the entry before it
        // dropped, a new decoder at a new folder
        SGCL_API void advance(const entry& e) noexcept;

        SGCL_API void _advance(const entry& e) noexcept;

        // The walk's end: no reader serves any more, the decoder released
        SGCL_API void finish() noexcept;

        // The walk held for a step or a read: 0 free, 1 held, 2 held with
        // a thread waiting (parked) for it. release() is sequentially
        // consistent: a step or a read then loads the archive's `closed`
        // (after_hold), as close() stores it and then tries the hold
        SGCL_API void hold() noexcept;
        SGCL_API void release() noexcept;

        // The archive's close(): the decoder of an encrypted folder dropped
        // now, the current entry's reader answering closed, unless a step
        // or a read holds the walk, which then does so itself (DESIGN 1023
        // B2)
        SGCL_API void close_keys() noexcept;

        // After a step's or a read's hold: the archive closed under it
        SGCL_API void after_hold() noexcept;

        tracked_ptr<Archive> archive;
        limits limits_;
        // The folder's coders, counted (counted_engine.h: each step and
        // read noted; managed, the same coders cost a small stream 6-14 %,
        // DESIGN 885); let go of at the walk's end and the archive's close
        compress::detail::CountedEngine<sevenzip_folder::Decoder> decoder;
        uint32_t folder = UINT32_MAX;
        bool decrypting = false;
        bool registered = false;   // in the archive's registry of walks (DESIGN 1023 B2)
        uint64_t generation = 0;
        entry current;
        Portion portion;
        optional<error> refused;   // the current entry's end past max_size: its reader's error
        // What the source threw under the decoder (the step's drop of an
        // entry's rest, a reader's read): taken out of the decoder under
        // the walk's hold, kept while the decoder serves, each reader that
        // meets the failure rethrowing it (RULES 3.4, as EntryReader's)
        sgcl::detail::StoredException thrown;
        std::atomic<uint32_t> busy{0};
    };

    class WalkReader final
    : public io::mixin::reader<WalkReader> {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT WalkReader(const tracked_ptr<Walk>& walk) noexcept
        : _walk(walk), _generation(walk->generation) {
        }

        WalkReader(const WalkReader&) = delete;
        WalkReader& operator=(const WalkReader&) = delete;

        // As EntryReader's: an exception of the source under the walk's
        // decoder (a read, or the step that dropped an entry's rest) is
        // rethrown by the reader that meets the failure (DESIGN 790)
        SGCL_API expected<size_t, io::error> read(span<byte> out);

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

    private:
        SGCL_API expected<size_t, io::error> _read(span<byte> out) noexcept;

        SGCL_API expected<size_t, io::error> _fail(const error& e) noexcept;

        tracked_ptr<Walk> _walk;
        uint64_t _generation;
        size_t _since_yield = 0;
        optional<error> _error;
        sgcl::detail::StoredException _thrown;   // the walk's, as it met this reader: rethrown by read
    };
}

namespace sgcl::inline v1::compress::sevenzip {
    // An archive to read: its header read when it is opened, the entries
    // then open in any order and any number of times at once. A value,
    // copied cheaply (the entries are shared); it lives where a tracked_ptr
    // may. In a solid archive an entry's data lies inside a folder with
    // the entries before it: reader(e) and read(e) decode the folder from
    // its start, so reading every entry that way costs the square of a
    // folder's size; walk() reads them all in the archive's order with one
    // decoder a folder. The forms of reader, read, walk and async_walk
    // given no limits read with those the archive was opened with (the
    // defaults where the open took none).
    class archive {
    public:
        using families = sgcl::families<family::archive>;

        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path) noexcept;

        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path, const limits& l) noexcept;

        // With a password (encrypted entries and headers, 7zAES) and the
        // limits; the rest of the options is the writer's
        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path, const options& o) noexcept;

        SGCL_API static async::task<expected<archive, error>> async_open(string path) noexcept;

        SGCL_API static async::task<expected<archive, error>> async_open(string path, limits l) noexcept;

        // (the password's keys made at the call, the task holding them:
        // the options' password read before the task runs)
        SGCL_API static async::task<expected<archive, error>> async_open(string path, options o) noexcept;

        // From any source read at positions that knows its size: an
        // io::file (its state bound), an SFTP file, a class of the
        // program's that reads at offsets and seeks, made with make_tracked
        // (DESIGN 790). The archive holds the source as long as it lives,
        // and reads it with one call through the value per buffer; a source
        // the caller gave is the caller's to close. An empty source is the
        // program's mistake: std::invalid_argument at the call, before
        // anything is read (an async form before its task). An exception
        // the source's class throws reaches the caller of the open or of
        // the read that met it; the archive goes on serving its entries
        [[nodiscard]] SGCL_API static expected<archive, error> open(const io::random_source& source);

        [[nodiscard]] SGCL_API static expected<archive, error> open(const io::random_source& source, const limits& l);

        [[nodiscard]] SGCL_API static expected<archive, error> open(const io::random_source& source, const options& o);

        SGCL_API static async::task<expected<archive, error>> async_open(io::random_source source);

        // The reads of the signature header and the header into managed
        // memory (through the source's async_read_at: its own, or on the
        // pool; the slices hold the memory); a packed header's streams read
        // the same way, then decoded from memory
        SGCL_API static async::task<expected<archive, error>> async_open(io::random_source source, limits l);

        SGCL_API static async::task<expected<archive, error>> async_open(io::random_source source, options opt);

    private:
        using Keys = std::unique_ptr<detail::sevenzip_aes::Keys>;

        SGCL_API static expected<archive, error> _open_path(const string& path, const limits& l, Keys keys) noexcept;

        SGCL_API static async::task<expected<archive, error>> _async_open_path(string path, limits l, Keys keys) noexcept;

        SGCL_API static expected<archive, error> _open_source(const io::random_source& source, const limits& l, Keys keys);

        // own_file: the source is the archive's own io::file (the path
        // forms), its size taken in place (fstat); else on the blocking
        // pool, since a source's stream_size may wait (DESIGN 846)
        SGCL_API static async::task<expected<archive, error>> _async_open_source(io::random_source source, limits l, Keys keys, bool own_file) noexcept;

    public:
        // An archive in memory, kept by the archive for its life: the
        // bytes of an object that gives them (family::bytes: a
        // slice<const byte>, a vector<byte>, a string, a class of the
        // program) kept with their owner, no copy, where the object has an
        // as_slice() of its own, copied once where it has none (an
        // array<byte, N>); a piece keeps its whole owner alive while the
        // archive lives (DESIGN 887, 1023). Text without an owner (a
        // string_view, a literal, a std::string) does not compile: an
        // archive is bytes
        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const B& data) noexcept(noexcept(slice<const byte>(data))) {
            return _from(slice<const byte>(data), _with(limits{}));
        }

        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const B& data, const limits& l) noexcept(noexcept(slice<const byte>(data))) {
            return _from(slice<const byte>(data), _with(l));
        }

        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const B& data, const options& o) noexcept(noexcept(slice<const byte>(data))) {
            return _from(slice<const byte>(data), o);
        }

        // An expected of such an object, passed whole
        // (from(io::read_file(p))), is taken as its value: kept as the object
        // is; without a value, bad_expected_access<E> with the error's
        // message, as from(*e) throws (DESIGN 1079)
        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const expected<B, E>& data) {
            return from(data.value());
        }

        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const expected<B, E>& data, const limits& l) {
            return from(data.value(), l);
        }

        template<class B, class E>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const expected<B, E>& data, const options& o) {
            return from(data.value(), o);
        }

        // Bytes from anywhere else (a std::vector, a std::array, a buffer
        // on the stack): copied once into a buffer the archive keeps
        SGCL_API static expected<archive, error> from(span<const byte> data) noexcept;

        SGCL_API static expected<archive, error> from(span<const byte> data, const limits& l) noexcept;

        SGCL_API static expected<archive, error> from(span<const byte> data, const options& o) noexcept;

        SGCL_API slice<const entry> entries() const noexcept;

        // The first entry of that name
        SGCL_API optional<entry> find(string_view name) const noexcept;

        // A reader of the entry's data, decompressed and checked (its
        // folder decoded from the start: see the class's note)
        SGCL_API expected<io::reader, error> reader(const entry& e) const noexcept;

        SGCL_INLINE_HOT expected<io::reader, error> reader(const entry& e, const limits& l) const noexcept {
            return io::reader(make_tracked<detail::EntryReader>(_impl, e, l));
        }

        SGCL_INLINE_HOT expected<io::reader, error> reader(string_view name) const noexcept {
            auto e = find(name);
            if (!e) {
                return unexpected<error>(_missing(name));
            }
            return reader(*e);
        }

        // The entry's data whole; its end in its folder (offset and size:
        // what is decoded) against the limit before anything is read (with
        // no limit, data that grows past what a vector holds, PTRDIFF_MAX,
        // is the vector's length_error: the forms with limits may throw)
        SGCL_API expected<vector<byte>, error> read(const entry& e) const;

        SGCL_API expected<vector<byte>, error> read(const entry& e, const limits& l) const;

        SGCL_API expected<vector<byte>, error> read(string_view name) const;

        SGCL_INLINE_HOT expected<vector<byte>, error> read(string_view name, const limits& l) const {
            auto e = find(name);
            if (!e) {
                return unexpected<error>(_missing(name));
            }
            return read(*e, l);
        }

        // A task's: an archive in a file read on the blocking pool (the job
        // holds the archive and the result), one in memory on the worker
        SGCL_API async::task<expected<vector<byte>, error>> async_read(const entry& e) const noexcept;

        SGCL_API async::task<expected<vector<byte>, error>> async_read(entry e, limits l) const noexcept;

        // Every entry in the archive's order, each with a reader of its
        // data, one decoder a folder: `for (auto& [e, r] : a.walk())`. A
        // reader serves until the walk goes on (then errc::closed); what
        // it has not read of its entry is decoded and dropped then. A read
        // under way when the walk goes on (a task's read let go of, still
        // on the blocking pool) ends first: the step waits for it. An
        // entry that cannot be read (encrypted with no password or a wrong
        // one, an unsupported method, a damaged folder) has a reader that
        // fails, and the walk goes on.
        SGCL_API generator<pair<entry, io::reader>> walk() const noexcept;

        SGCL_API generator<pair<entry, io::reader>> walk(const limits& l) const noexcept;

        // The same for a task: `while (auto v = co_await g.next())`
        SGCL_API async::generator<pair<entry, io::reader>> async_walk() const noexcept;

        SGCL_API async::generator<pair<entry, io::reader>> async_walk(const limits& l) const noexcept;

        // Closes the file the archive opened itself (from a path); a file
        // given to open() is the caller's to close
        SGCL_API expected<void, error> close() noexcept;

    private:
        friend struct detail::ArchiveAccess;

        SGCL_INLINE_HOT explicit archive(const tracked_ptr<detail::Archive>& impl) noexcept
        : _impl(impl) {
        }

        // The handle's word, for the atomics (core/detail/handle_word.h)
        friend struct sgcl::detail::HandleWord;

        SGCL_INLINE_HOT archive(sgcl::detail::FromWord, const tracked_ptr<detail::Archive>& w) noexcept
        : _impl(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::Archive>& _handle_word() noexcept {
            return _impl;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::Archive>& _handle_word() const noexcept {
            return _impl;
        }

        static error _missing(string_view name) noexcept {
            return compress::detail::no_place(errc::invalid_argument, string("7z: no entry " + std::string(name)));
        }

        SGCL_API static generator<pair<entry, io::reader>> _walk(tracked_ptr<detail::Archive> impl, limits l) noexcept;

        SGCL_API static async::generator<pair<entry, io::reader>> _async_walk(tracked_ptr<detail::Archive> impl, limits l) noexcept;

        SGCL_INLINE_HOT static options _with(const limits& l) noexcept {
            options o;
            o.limit = l;
            return o;
        }

        // The password's keys, in plain memory (the password's bytes zeroed when they go)
        SGCL_INLINE_HOT static std::unique_ptr<detail::sevenzip_aes::Keys> _keys(const options& o) noexcept {
            if (!o.password) {
                return nullptr;
            }
            return std::make_unique<detail::sevenzip_aes::Keys>(o.password->as_string_view());
        }

        // The header read through s (an exception of the source's class
        // rethrown once the read is over)
        SGCL_API static expected<archive, error> _open(const detail::Source& s, const options& opt);

        // The archive over bytes in memory (nothing throws: no source of the program's)
        SGCL_API static expected<archive, error> _from(const slice<const byte>& data, const options& o) noexcept;

        SGCL_API static expected<archive, error> _open(const detail::Source& s, const limits& l, std::unique_ptr<detail::sevenzip_aes::Keys> keys);

        SGCL_API static expected<archive, error> _finish(const detail::Source& s, detail::Opener& o, std::unique_ptr<detail::sevenzip_aes::Keys> keys) noexcept;

        tracked_ptr<detail::Archive> _impl;
    };

    namespace detail {
        // A compress error back from the io::error a walk's reader failed
        // with (to_io_error keeps its code in compress's category); the
        // place in the archive does not come back with it (an entry's
        // offset is a byte of its folder's output, not of the archive), so
        // it has none; neither has a failure of the file written
        SGCL_API error from_reader(const io::error& e) noexcept;

        // Every entry of the archive under the directory, in the archive's
        // order (one decoder a folder): directories made, files written
        // with their mode (no set-id bits) and time, symbolic links made
        // last (no file is written through a link the archive made);
        // anti-items passed over. Every entry is made under the directory's
        // descriptor with no link followed (compress/detail/files.h,
        // TreeWriter). Every name is checked before anything is written:
        // one that would leave the directory (an absolute path, a ".."
        // climbing out, a '\\') or go through a symbolic link of the archive
        // is errc::insecure_path and nothing is written; a link whose target
        // leaves the directory, or goes through another link of the archive,
        // is errc::insecure_path when it is reached, and then no link is made.
        // The limits are the options': max_size the files together (0:
        // none), and the walk's, each folder's decoders under max_memory
        // and an entry's end in its folder under max_size (0: no bound)
        SGCL_API expected<void, error> extract_into(const archive& a, string_view directory, const limits& l);
    }

    // Every entry of the archive under the directory (made when it is not
    // there): directories, files with their mode (without setuid and setgid)
    // and modification time, symbolic links; a file there already is
    // replaced. A name that would leave the directory, or go through a
    // symbolic link of the archive, is errc::insecure_path, and then nothing
    // is written; a link whose target leaves it is too, when the link is
    // reached, the files before it written (no link made), and so is a link
    // there already on the way of an entry. A name longer than the system's
    // PATH_MAX is the system's ENAMETOOLONG when it is reached. The options give
    // the password (options::password) and the limits: past
    // limit.max_size of the files together (1 GiB by default: an archive
    // comes from outside; 0: none) nothing is written, errc::too_large;
    // limit.max_memory bounds each folder's decoders (a dictionary, a PPMd
    // model the header asks for: errc::too_large before it is made).
    //
    //     compress::sevenzip::extract("backup.7z", "restored", {.password = "correct horse"});
    // The archive is closed on every way out, its file and the keys made
    // from the password let go before the return (RULES 3.13, 3.17).
    SGCL_API expected<void, error> extract(string_view archive_path, string_view directory, const options& o = {});

    namespace detail {
        SGCL_API async::task<expected<void, error>> async_extract(async::task<expected<archive, error>> opening, string directory, limits l) noexcept;
    }

    // The same in a task, the files written on the blocking pool; the
    // password's keys made at the call, so the task holds no copy of the
    // password
    SGCL_API async::task<expected<void, error>> async_extract(string archive_path, string directory, options o = {}) noexcept;
}

namespace sgcl::inline v1::compress::sevenzip::detail {
    namespace writing = sevenzip_writing;

    // Where a written archive goes: a file, written in order and its
    // signature header at its start last (pwrite), or a buffer, sought back
    // to it. The archive starts where the file or the buffer stands.
    struct Sink {
        io::file file;
        io::buffer buffer;                      // when there is no file
        uint64_t base = 0;
        bool owned = false;

        SGCL_INLINE_HOT expected<size_t, io::error> write(span<const byte> b) {
            return file ? file.write(b) : buffer.write(b);
        }

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> b) noexcept;

        SGCL_API expected<void, io::error> write_start(const std::vector<uint8_t>& s) noexcept;
    };

    // A writer's key and salt, made from the password once (2^19 rounds of
    // SHA-256) in plain memory of one owner: by the writer when it is made,
    // or at the call of async_create, on the caller's thread, so that the
    // password's bytes never go to the blocking pool (DESIGN 300); moved
    // from there into the job and the writer it makes
    struct WriteKey {
        crypto::secret<32> key;
        uint8_t salt[16] = {};
    };

    SGCL_API std::unique_ptr<WriteKey> make_write_key(const crypto::secret_text& password) noexcept;

    struct WriterAccess;

    // The state of a writer: its sink, its encoder (plain memory), the
    // records of what was written (std strings in plain memory), the entry
    // and the folder being written, the first error
    class WriterState;   // src/compress/sevenzip_state.h (the library's alone)

    // The writer of one entry's data: a managed object of its own holding
    // the writer's state; its writes end when the next entry begins
    class EntryWriter final
    : public io::mixin::writer<EntryWriter> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<EntryWriter>::write;
        using io::mixin::writer<EntryWriter>::async_write;

        SGCL_INLINE_HOT EntryWriter(const tracked_ptr<WriterState>& s, uint64_t id) noexcept
        : _state(s), _id(id) {
        }

        SGCL_API expected<size_t, io::error> write(span<const byte> data);

        // A task's: the work in portions of 64 KB, the worker let go
        // between them, the output written through a managed block
        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> data) noexcept;

        // Ends the entry (the next create ends it too)
        SGCL_API expected<void, io::error> close() noexcept;

    private:
        static constexpr size_t Portion = size_t(64) << 10;

        tracked_ptr<WriterState> _state;
        uint64_t _id;
    };
}

namespace sgcl::inline v1::compress::sevenzip {
    // An archive written entry after entry, as 7-Zip writes it: the data of
    // entries into folders (solid by default, a new folder at a new filter
    // or past the block), encoded as it comes, never held whole; at close
    // the header, packed with LZMA, and the signature header at the start,
    // which is why the output must seek (a file, or an io::buffer).
    // Every error is kept as the first — a failure of the output, and the
    // caller's own (a name that is not UTF-8 or leaves the directory, data
    // for a directory, anything after close): every add, add_file,
    // add_directory and close after it returns it and writes nothing, and
    // create gives an entry writer whose writes give it.
    // A write to an entry that ended is that write's own io::errc::closed,
    // not kept: the archive goes on. No error of the writer has a place:
    // its message is the words alone. Moved, not copied.
    class writer {
    public:
        using families = sgcl::families<family::archive_writer>;

        SGCL_INLINE_HOT explicit writer(const string& path) noexcept
        : writer(path, options{}) {
        }

        // A file made at the path (closed by close()); failing to make it
        // is the writer's first error
        SGCL_API writer(const string& path, const options& o) noexcept;

        SGCL_INLINE_HOT explicit writer(const io::file& file)
        : writer(file, options{}) {
        }

        // Into a file from where it stands; the file is the caller's to close
        SGCL_API writer(const io::file& file, const options& o);

        SGCL_INLINE_HOT explicit writer(const io::buffer& b) noexcept
        : writer(b, options{}) {
        }

        // Into a buffer from its write position; the writer holds the
        // buffer (a handle: the same buffer as the caller's)
        SGCL_INLINE_HOT writer(const io::buffer& b, const options& o) noexcept {
            detail::Sink s;
            s.buffer = b;
            s.base = *s.buffer.tell();
            _init(std::move(s), o);
        }

        writer(const writer&) = delete;
        writer& operator=(const writer&) = delete;

        // The other is left closed, with no archive: its create, add and
        // add_directory are refused as after a close, and its close does
        // nothing
        SGCL_INLINE_HOT writer(writer&& o) noexcept
        : _state(std::move(o._state)) {
            o._left_closed();
        }

        SGCL_INLINE_HOT writer& operator=(writer&& o) noexcept {
            if (this != &o) {
                _state = std::move(o._state);
                o._left_closed();
            }
            return *this;
        }

        // A writer of the entry's data (the entry before it ended); a name
        // ending in '/' a directory, which takes no data. The error of this
        // entry (a name refused, a create after the close) is kept and
        // returned; once an error was kept before, an entry writer whose
        // writes give it, so that a program writing freely and checking at
        // the close never throws from `*w` (zip's form, DESIGN 1023). No
        // async_create: a 7z entry's start writes nothing to the output
        // (the one before it ends into the folder's records), so it does
        // not wait, and RULES §4 "Waiting" gives no task form to what does
        // not wait; zip's create writes the entry's local header
        SGCL_INLINE_HOT expected<io::writer, error> create(string_view name) noexcept {
            return create(name, entry_info{});
        }

        SGCL_API expected<io::writer, error> create(string_view name, const entry_info& info) noexcept;

        // A whole entry; a name ending in '/' a directory (data for it is
        // errc::invalid_argument, kept). The writer's kept error, of this
        // call or of one before it: a name refused, an entry after the
        // close (the io error io::errc::closed in the compress error), a
        // failure of the output when this add's data took the gathered
        // output past a quarter of a megabyte and it was written. A success
        // says the entry was taken and coded, not that its bytes reached
        // the output: the last quarter megabyte, the header and the
        // signature header are written at close(), whose result says that
        SGCL_INLINE_HOT expected<void, error> add(string_view name, span<const byte> data) {
            return add(name, data, entry_info{});
        }

        SGCL_API expected<void, error> add(string_view name, span<const byte> data, const entry_info& info);

        // The task's forms: the data coded in portions of 64 KB, the worker
        // let go between them, the output written through a managed block;
        // the task holds the writer's state, never the writer, which may be
        // moved or let go of meanwhile
        SGCL_API async::task<expected<void, error>> async_add(string name, slice<const byte> data) noexcept;

        SGCL_API async::task<expected<void, error>> async_add(string name, slice<const byte> data, entry_info info) noexcept;

        // The file at path as a whole entry, with its mode and its time,
        // read a block at a time: named by the file's own name
        // (path::base), or by `name`. A path that is not a regular file
        // (links followed) or does not open is the error of this call
        // alone, nothing begun and the archive going on; a writer that
        // failed or is closed gives its error, and a read that fails once
        // the entry has begun is kept, as every error of the archive
        SGCL_API expected<void, error> add_file(string_view path);

        SGCL_API expected<void, error> add_file(string_view path, string_view name);

        // The task's forms: the file's stat, open and close on the blocking
        // pool, its data read by the file's async_read
        SGCL_API async::task<expected<void, error>> async_add_file(string path) noexcept;

        SGCL_API async::task<expected<void, error>> async_add_file(string path, string name) noexcept;

        // A directory; the writer's kept error, as add's. No task form: it
        // writes nothing to the output, so it does not wait (RULES §4
        // "Waiting")
        SGCL_INLINE_HOT expected<void, error> add_directory(string_view name) noexcept {
            return add_directory(name, entry_info{});
        }

        SGCL_API expected<void, error> add_directory(string_view name, const entry_info& info) noexcept;

        // The last entry and folder ended, the header and the signature
        // header written; a file made from a path closed. The first error,
        // if any. A second close does nothing more.
        SGCL_API expected<void, error> close();

        // The task's form, holding the writer's state, never the writer
        SGCL_API async::task<expected<void, error>> async_close() noexcept;

        // Whether close() was called (it ran, whether or not it succeeded)
        SGCL_API bool is_closed() const noexcept;

        // The first error, kept
        SGCL_API const optional<error>& last_error() const noexcept;

    private:
        friend struct detail::WriterAccess;

        // async_create's writer, its key made at the call: every constructor
        // makes the state, and a move leaves the other a closed one of its
        // own (_left_closed), so no writer is ever empty
        SGCL_INLINE_HOT writer(detail::Sink s, const options& o, std::unique_ptr<detail::WriteKey> key) noexcept {
            _init(std::move(s), o, std::move(key));
        }

        // Moved from: a state of its own, closed, with no sink and no encoder
        SGCL_API void _left_closed() noexcept;

        SGCL_API void _init(detail::Sink s, const options& o, std::unique_ptr<detail::WriteKey> key = nullptr) noexcept;

        // The task's forms: the state held by value for the whole of the
        // task, never this (the writer may be moved or let go of before
        // the task first runs: DESIGN 866, 1023)
        SGCL_API static async::task<expected<void, error>> _co_add(tracked_ptr<detail::WriterState> s, string name, slice<const byte> data, entry_info info) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_add_file(tracked_ptr<detail::WriterState> s, string path, string name) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_close(tracked_ptr<detail::WriterState> s) noexcept;

        tracked_ptr<detail::WriterState> _state;
    };
}

namespace sgcl::inline v1::compress::sevenzip::detail {
    struct WriterHeld;   // src/compress/sevenzip_state.h

    // A writer at a path with a key made before it (async_create); the
    // tests' look at what its state still holds
    struct WriterAccess {
        SGCL_API static writer make(const string& path, const options& o, std::unique_ptr<WriteKey> key) noexcept;
        SGCL_API static WriterHeld held(const writer& w) noexcept;
    };
}

namespace sgcl::inline v1::compress::detail {
    SGCL_API expected<void, error> sevenzip_create(string_view directory, string_view archive_path, const sevenzip::options& o,
                                                 std::unique_ptr<sevenzip::detail::WriteKey> key = nullptr);
}

namespace sgcl::inline v1::compress::sevenzip {
    namespace detail {
        inline async::task<expected<void, error>> sevenzip_create_task(string directory, string archive_path, options o, std::unique_ptr<WriteKey> key) noexcept {
            co_return co_await async::spawn_blocking([directory, archive_path, o, key = std::move(key)]() mutable { return compress::detail::sevenzip_create(directory, archive_path, o, std::move(key)); });
        }
    }

    // The directory packed into a 7z file: sevenzip::create("photos",
    // "photos.7z"), with the writer's options (LZMA2, level 6 and solid by
    // default, as 7-Zip's; a password encrypts it, the header too). The
    // entries named from the directory, in lexical order, with their mode
    // and time; symbolic links as links; a socket, a device or a fifo left
    // out. A failure removes the file.
    SGCL_API expected<void, error> create(string_view directory, string_view archive_path, const options& o = {});

    // The same in a task, on the blocking pool. A password's key is made
    // at the call, on this thread (about 12 ms), as async_extract makes
    // its keys: the password never goes to the pool (DESIGN 300), the
    // options' copy zeroed here
    SGCL_INLINE_HOT async::task<expected<void, error>> async_create(string directory, string archive_path, options o = {}) noexcept {
        std::unique_ptr<detail::WriteKey> key = o.password ? detail::make_write_key(*o.password) : nullptr;
        o.password.reset();
        return detail::sevenzip_create_task(std::move(directory), std::move(archive_path), std::move(o), std::move(key));
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::sevenzip::entry) == 128);
    static_assert(alignof(sgcl::compress::sevenzip::entry) == 8);
    static_assert(sizeof(sgcl::compress::sevenzip::options) == 160);
    static_assert(alignof(sgcl::compress::sevenzip::options) == 8);
    static_assert(sizeof(sgcl::compress::sevenzip::entry_info) == 96);
    static_assert(alignof(sgcl::compress::sevenzip::entry_info) == 8);
    static_assert(sizeof(sgcl::compress::sevenzip::archive) == 8);
    static_assert(alignof(sgcl::compress::sevenzip::archive) == 8);
    static_assert(sizeof(sgcl::compress::sevenzip::writer) == 8);
    static_assert(alignof(sgcl::compress::sevenzip::writer) == 8);
}
#endif
// ABI layout end
