//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/async/blocking.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/detail/block.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/level.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/lzma.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/compress/detail/keys_hold.h>
#include <sgcl/compress/detail/zip_crypt.h>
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
#include <sgcl/compress/detail/source.h>
#include <sgcl/compress/family.h>
#include <sgcl/core/utf8.h>
#include <sgcl/crypto/secret.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/error.h>
#include <sgcl/io/family.h>
#include <sgcl/io/fs.h>
#include <sgcl/io/mixin/reader.h>
#include <sgcl/io/mixin/writer.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/stream.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/detail/checked.h>
#include <sgcl/core/detail/handle_word.h>
#include <sgcl/core/detail/stored_exception.h>

#include <sys/stat.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress::zip {
    using error = compress::error;

    // How an entry's data is kept (APPNOTE 4.4.5): the values of the
    // format, every one of which the library reads and writes but
    // Deflate64 (PKWARE's enhanced deflate, as 7-Zip writes it), read only.
    // LZMA is written with its end marker (general purpose bit 1), as
    // 7-Zip and Python write it.
    enum class method : uint16_t {
        store = 0,
        deflate = 8,
        deflate64 = 9,
        bzip2 = 12,
        lzma = 14,
        zstd = 93,
        xz = 95
    };

    // How an entry is encrypted: WinZip's AES (AE-1 and AE-2 read, AE-2
    // written), PKWARE's traditional encryption (ZipCrypto, read only: a
    // few bytes of known plaintext break it), or another kind the library
    // does not read (PKWARE's strong encryption)
    enum class encryption : uint8_t {
        none,
        zip_crypto,
        aes128,
        aes192,
        aes256,
        other
    };

    // One entry of an archive: what its central directory record says
    struct entry {
        string name;                  // "dir/file.txt", '/' between the parts; a directory ends in '/'
        string comment;
        time::datetime modified;      // the extended timestamp when there is one, else the DOS fields read as UTC (as Go reads them); written in its own zone
        uint64_t size = 0;            // decompressed
        uint64_t compressed_size = 0;
        uint32_t crc32 = 0;
        zip::method method = zip::method::deflate;   // under AES too: the method of its 0x9901 field (the record's own says 99)
        zip::encryption encryption = zip::encryption::none;   // read from the flags and the extra field; a writer encrypts as its options say
        io::permissions mode = io::permissions(0644);
        bool symlink = false;         // the data is the target (Unix attributes)
        vector<byte> extra;           // the central record's extra field, as it is
        uint64_t offset = 0;          // where its local header starts in the archive (read)

        SGCL_INLINE_HOT bool is_directory() const noexcept {
            return !name.empty() && name.as_string_view().back() == '/';
        }

        SGCL_INLINE_HOT bool is_symlink() const noexcept {
            return symlink;
        }

        // Whether the name may be joined to a directory without leaving
        // it, as Go's filepath.IsLocal (the rule tar's entries use too):
        // not empty, not absolute, no NUL, no '\' (APPNOTE's names use
        // '/'), no ".." that climbs above the start. zip::extract checks
        // every entry by it (errc::insecure_path, nothing written); a
        // program that writes the entries out itself checks them here.
        SGCL_INLINE_HOT bool is_local() const noexcept {
            return sgcl::io::detail::is_local_path(name.as_string_view());
        }
    };

    // What the archive, the writer, extract and create take: the method
    // and level of what is written, the password of what is encrypted,
    // extract's bound
    struct options {
        zip::method method = zip::method::deflate;      // create, writer::create(name): how the files are stored
        optional<compress::level> level;                // the method's level as its tool's -N; none: its own default (deflate 6, bzip2 9, lzma 6, zstd 3, xz 6); 0 and huffman_only are bzip2's and zstd's 1, huffman_only lzma's and xz's 0
        uint64_t max_size = limits{}.max_size;          // extract: the files' bytes together past which nothing is written (errc::too_large); 1 GiB, 0: none
        uint64_t max_entries = limits{}.max_entries;    // extract: the entries past which nothing is written (errc::too_large); 1 000 000, 0: none
        // To read encrypted entries; to write, every entry with data
        // encrypted as `encryption` says. A secret of the options' own
        // ({.password = "..."}; crypto::secret_text(s) from a string),
        // zeroed when the options go and copied with them; copied once
        // more when the archive is opened or the writer made, into plain
        // memory of its own, zeroed when that goes
        optional<crypto::secret_text> password;
        zip::encryption encryption = zip::encryption::aes256;   // what a writer with a password writes: aes128, aes192 or aes256
        uint64_t max_memory = limits{}.max_memory;      // the archive's reads and extract: what an entry's decoder may take (an LZMA dictionary, an xz or zstd window; errc::too_large before it is taken); 1 GiB
    };
}

namespace sgcl::inline v1::compress::detail {
    SGCL_API expected<void, error> zip_extract(string_view archive_path, string_view directory, const zip::options& o);
}

namespace sgcl::inline v1::compress::zip::detail {
    using namespace sgcl::compress::detail;

    inline constexpr uint32_t LocalSignature = 0x04034b50;
    inline constexpr uint32_t CentralSignature = 0x02014b50;
    inline constexpr uint32_t EndSignature = 0x06054b50;
    inline constexpr uint32_t End64Signature = 0x06064b50;
    inline constexpr uint32_t Locator64Signature = 0x07064b50;
    inline constexpr uint32_t DescriptorSignature = 0x08074b50;
    inline constexpr size_t EndSize = 22;
    inline constexpr size_t MaxComment = 65535;

    SGCL_INLINE_HOT uint16_t le16(const uint8_t* p) noexcept {
        return uint16_t(p[0] | p[1] << 8);
    }

    SGCL_INLINE_HOT uint64_t le64(const uint8_t* p) noexcept {
        return uint64_t(le32(p)) | uint64_t(le32(p + 4)) << 32;
    }

    template<class Out>
    SGCL_INLINE_HOT void put16(Out& o, uint32_t v) noexcept {
        o.push_back(uint8_t(v));
        o.push_back(uint8_t(v >> 8));
    }

    template<class Out>
    SGCL_INLINE_HOT void put64(Out& o, uint64_t v) noexcept {
        put_le32(o, uint32_t(v));
        put_le32(o, uint32_t(v >> 32));
    }

    // The upper half of code page 437, for names without the UTF-8 flag
    // that are not UTF-8 either (APPNOTE appendix D)
    inline constexpr uint16_t Cp437[128] = {
        0x00C7, 0x00FC, 0x00E9, 0x00E2, 0x00E4, 0x00E0, 0x00E5, 0x00E7, 0x00EA, 0x00EB, 0x00E8, 0x00EF, 0x00EE, 0x00EC, 0x00C4, 0x00C5,
        0x00C9, 0x00E6, 0x00C6, 0x00F4, 0x00F6, 0x00F2, 0x00FB, 0x00F9, 0x00FF, 0x00D6, 0x00DC, 0x00A2, 0x00A3, 0x00A5, 0x20A7, 0x0192,
        0x00E1, 0x00ED, 0x00F3, 0x00FA, 0x00F1, 0x00D1, 0x00AA, 0x00BA, 0x00BF, 0x2310, 0x00AC, 0x00BD, 0x00BC, 0x00A1, 0x00AB, 0x00BB,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255D, 0x255C, 0x255B, 0x2510,
        0x2514, 0x2534, 0x252C, 0x251C, 0x2500, 0x253C, 0x255E, 0x255F, 0x255A, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256C, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256B, 0x256A, 0x2518, 0x250C, 0x2588, 0x2584, 0x258C, 0x2590, 0x2580,
        0x03B1, 0x00DF, 0x0393, 0x03C0, 0x03A3, 0x03C3, 0x00B5, 0x03C4, 0x03A6, 0x0398, 0x03A9, 0x03B4, 0x221E, 0x03C6, 0x03B5, 0x2229,
        0x2261, 0x00B1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00F7, 0x2248, 0x00B0, 0x2219, 0x00B7, 0x221A, 0x207F, 0x00B2, 0x25A0, 0x00A0};

    // UTF-8 as core has it: overlongs and surrogates are not UTF-8 (a
    // name with them goes the way of code page 437)
    SGCL_INLINE_HOT bool valid_utf8(const uint8_t* p, size_t n) noexcept {
        return sgcl::utf8::valid(std::string_view(reinterpret_cast<const char*>(p), n));
    }

    // A name or a comment: UTF-8 as it is (flagged, or valid anyway, as
    // most writers make it without the flag), else code page 437
    SGCL_API string name_of(const uint8_t* p, size_t n, bool utf8) noexcept;

    // The DOS date and time (APPNOTE 4.4.6), which name no zone: read as
    // UTC, as Go reads them
    SGCL_API time::datetime from_dos(uint16_t date, uint16_t tm) noexcept;

    SGCL_API pair<uint16_t, uint16_t> to_dos(const time::datetime& t) noexcept;

    // Opening an archive, as the reads it asks for: the tail (the end of
    // central directory record and its comment), maybe the ZIP64 record,
    // and the central directory. A driver (a thread's or a task's) does
    // the reads; this parses what they bring.
    class Opener {
    public:
        struct Read {
            uint64_t offset;
            size_t size;
        };

        SGCL_INLINE_HOT explicit Opener(uint64_t size) noexcept
        : _size(size) {
        }

        // The next read, or nullopt when done (the entries, or an error)
        SGCL_API optional<Read> next() const noexcept;

        SGCL_API void feed(const uint8_t* p, size_t n) noexcept;

        SGCL_INLINE_HOT const optional<error>& failure() const noexcept {
            return _error;
        }

        SGCL_INLINE_HOT vector<entry>& entries() noexcept {
            return _entries;
        }

        SGCL_INLINE_HOT const string& comment() const noexcept {
            return _comment;
        }

    private:
        // What a read brought
        struct Bytes {
            const uint8_t* p;
            size_t n;

            SGCL_INLINE_HOT const uint8_t* data() const noexcept {
                return p;
            }

            SGCL_INLINE_HOT size_t size() const noexcept {
                return n;
            }

            SGCL_INLINE_HOT bool empty() const noexcept {
                return n == 0;
            }

            SGCL_INLINE_HOT const uint8_t* begin() const noexcept {
                return p;
            }

            SGCL_INLINE_HOT const uint8_t* end() const noexcept {
                return p + n;
            }
        };

        enum class Step : uint8_t {
            tail,
            end64,
            directory,
            directory_retry,
            done
        };

        SGCL_API void _fail(errc c, uint64_t at, const char* text) noexcept;

        SGCL_API void _tail(const Bytes& b) noexcept;

        SGCL_INLINE_HOT void _end64(const Bytes& b) noexcept {
            if (b.size() < 56 || le32(b.data()) != End64Signature) {
                return _fail(errc::invalid_header, _end64_offset, "zip: invalid ZIP64 end of central directory");
            }
            _count = le64(b.data() + 32);
            _cd_size = le64(b.data() + 40);
            _cd_offset = le64(b.data() + 48);
            _directory_at(_end64_offset);
        }

        // Where the directory ends and what it says fix the base: the
        // bytes an archive has in front of it (a self-extractor's)
        SGCL_INLINE_HOT void _directory_at(uint64_t directory_end) noexcept {
            if (_cd_size > directory_end || _cd_offset > directory_end - _cd_size) {
                return _fail(errc::invalid_header, directory_end, "zip: central directory past its end record");
            }
            // A base read from the sizes may be wrong: when the directory's
            // offset alone finds a record, that is taken first (base 0),
            // as Go does; the base the sizes give is the second try
            _computed_base = directory_end - _cd_size - _cd_offset;
            _base = 0;
            _directory_end = directory_end;
            _step = Step::directory;
        }

        // The records from the directory's start to its end record, as many
        // as there are (Go's reading, which a wrong size or base in the end
        // record does not stop), read in pieces: a record cut between two is
        // kept for the next, and the reading stops at the first bytes that
        // are no record. The count is checked at the end; nothing is
        // reserved past what the directory's bytes can hold (46 a record).
        SGCL_API void _directory(const Bytes& b) noexcept;

        SGCL_INLINE_HOT uint64_t _record_offset(size_t at) const noexcept {
            return _base + _cd_offset + _parsed + at;
        }

        // One central record into an entry
        SGCL_API bool _record(const uint8_t* r, size_t nlen, size_t xlen, size_t clen, uint64_t at) noexcept;

        // ZIP64 sizes and offset (in that order, those whose field is all
        // ones), and the time from the fields that carry one (the last of
        // them wins, as in Go)
        SGCL_API bool _extras(entry& e, const uint8_t* x, size_t n, bool& have_time, uint64_t at) noexcept;

        uint64_t _size;
        Step _step = Step::tail;
        uint64_t _end_at = 0;
        uint64_t _end64_offset = 0;
        uint64_t _count = 0;
        uint64_t _cd_size = 0;
        uint64_t _cd_offset = 0;
        uint64_t _base = 0;
        uint64_t _directory_end = 0;
        uint64_t _computed_base = 0;
        uint64_t _dir_read = 0;          // the directory's bytes read so far
        uint64_t _parsed = 0;            // of those, the ones parsed into entries
        std::vector<uint8_t> _pending;   // a record cut between two pieces
        static constexpr size_t DirectoryPiece = size_t(256) << 10;
        string _comment;
        vector<entry> _entries;
        optional<error> _error;
    };

    struct Archive;   // src/compress/zip_state.h (the library's alone)
    struct ArchiveAccess;   // src/compress/zip_state.h: the tests' look at what the state still holds

    // A read of the archive's bytes at an offset: the entry readers' one
    // touch of the hidden state, once per read of a buffer; an exception
    // of the source's class (caught by Source::read_at into a local of this
    // call) moved into thrown, the entry reader's, on the failure path only
    SGCL_API expected<size_t, io::error> archive_read_at(const Archive& a, uint8_t* dst, size_t n, uint64_t off, sgcl::detail::StoredException& thrown) noexcept;

    // LZMA's data in a zip entry (APPNOTE 5.8.8): the LZMA SDK's version
    // (two bytes), the properties' size (two, little-endian: 5) and the
    // five bytes of properties, then the range coder's bytes. Read as the
    // 13-byte header of .lzma that lzma::reader takes: the properties and
    // the size, unknown (all ones) when bit 1 says an end marker follows
    class LzmaZipReader final
    : public io::mixin::reader<LzmaZipReader> {
    public:
        using families = sgcl::families<io::family::reader>;

        SGCL_INLINE_HOT LzmaZipReader(const io::reader& in, uint64_t size) noexcept
        : _in(in), _size(size) {
        }

        SGCL_API expected<size_t, io::error> read(span<byte> out) noexcept;

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

    private:
        friend struct io::detail::SourceBounce;

        // io's bounce question (io::detail::SourceBounce): past the
        // header, read hands the caller's span on to in
        SGCL_INLINE_HOT bool _reads_through_async(size_t request) const noexcept {
            return _in && io::detail::reads_through_async(_in, request);
        }

        static constexpr size_t ZipHeader = 9;
        static constexpr size_t LzmaHeader = 13;

        SGCL_API optional<io::error> _took(size_t n) noexcept;

        SGCL_INLINE_HOT size_t _give(span<byte> out) noexcept {
            size_t k = std::min(out.size(), LzmaHeader - _given);
            sgcl::detail::copy_bytes(reinterpret_cast<uint8_t*>(out.data()), _lzma + _given, k);
            _given += k;
            return k;
        }

        io::reader _in;
        uint64_t _size;
        uint8_t _zip[ZipHeader] = {};
        uint8_t _lzma[LzmaHeader] = {};
        size_t _got = 0;
        size_t _given = 0;
    };

    // The data of one entry, read: its local header found, the bytes of
    // the entry decrypted (WinZip AES, ZipCrypto) and decompressed (every
    // method of zip::method), counted and checked against the central
    // record's size and CRC-32 at the end, and an AES entry's
    // authentication code before its end is given
    class EntryReader final
    : public io::mixin::reader<EntryReader> {
    public:
        using families = sgcl::families<io::family::reader>;

        // l bounds the decoders an entry's data asks for (max_memory: an
        // LZMA dictionary, an xz block's, a zstd window; DESIGN 1016)
        SGCL_INLINE_HOT EntryReader(const tracked_ptr<Archive>& archive, const entry& e, const limits& l = limits{}) noexcept
        : _archive(archive), _entry(e), _limits(l) {
        }

        // Neither copied nor moved, and always a managed object (made by
        // make_tracked) read only through a tracked_ptr or a value that
        // holds it, never through the unique_ptr make_tracked returned: the
        // first read binds the decoders to the range reader beside them by
        // a tracked_ptr to the member, which keeps this whole object (RULES
        // 3.3, 3.5)
        EntryReader(const EntryReader&) = delete;
        EntryReader& operator=(const EntryReader&) = delete;

        // An exception the archive's source threw under a read (kept, a
        // read failure on its way through the decoders) is rethrown here,
        // at this read and at every one after it (DESIGN 790)
        SGCL_API expected<size_t, io::error> read(span<byte> out);

        SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

        SGCL_INLINE_HOT const optional<error>& last_error() const noexcept {
            return _error;
        }

        // The keys made from the password (AES's key schedule and HMAC
        // state, ZipCrypto's three keys) zeroed and freed now: done by the
        // reader itself at the end of the data after its checks, at its
        // first error and at a read that finds the archive closed (RULES
        // 3.17; DESIGN 1016), and by extract for a reader it stops reading
        SGCL_API void let_go() noexcept;

        // The archive's close(), from any thread: the keys let go now and
        // the reader's later reads answer io::errc::closed, unless a read
        // holds them, which then does so itself when it ends (KeysHold;
        // DESIGN 1023 B2)
        SGCL_API void close_keys() noexcept;

    private:
        SGCL_API expected<size_t, io::error> _read(span<byte> out) noexcept;

        // A read's hold of the keys given back; the archive closed
        // meanwhile (close() found the hold taken): the keys let go here
        SGCL_API void _leave() noexcept;

        // A task's read of an archive in a file, under the keys' hold the
        // caller took (async_read: enter, this, _leave — no guard in a frame,
        // whose destructor a sweep of an unreachable frame would run beside
        // the dying reader, RULES 3.8)
        SGCL_API async::task<expected<size_t, io::error>> _async_read_held(slice<byte> out) noexcept;

        // The archive closed under an encrypted entry being read: its keys
        // let go, io::errc::closed kept as the reader's error and returned,
        // as _setup answers a read begun after the close
        SGCL_API expected<size_t, io::error> _closed_under() noexcept;

        static constexpr size_t HeadBytes = 512;   // the local header and a name of up to 482 bytes; a longer name goes through it in pieces
        using HeadBlock = ByteBlock<HeadBytes>;
        static constexpr size_t MaxPrefix = 16 + 2;   // AES-256's salt and the check; ZipCrypto's 12 bytes fit
        static_assert(MaxPrefix >= ZipCrypto::HeaderSize);

        // The local header, its name and the encryption's prefix, read by a
        // task: a file's reads run on the pool, so they go into a managed
        // block of the reader's own (made by the first), which the slices
        // given to them hold
        SGCL_API async::task<expected<void, io::error>> _async_head() noexcept;

        SGCL_API expected<size_t, io::error> _io_fail(const io::error& e) noexcept;

        SGCL_API optional<io::error> _fail(errc code, uint64_t at, const std::string& text) noexcept;

        // A failure of the data after the password check — the decoder,
        // the count, the CRC-32. Under ZipCrypto the one check byte lets a
        // wrong password through once in 256 (twice with bit 3, APPNOTE
        // 6.1.6) and the data fails right after, so it is reported as
        // errc::wrong_password, "wrong password, or corrupt data", at the
        // entry's start as the check byte reports it: the format cannot
        // tell the two apart, and with a password given the wrong one is
        // the far likelier cause (DESIGN 741). Under AES and without
        // encryption the code is the failure's own
        SGCL_API optional<io::error> _data_fail(errc code, uint64_t at, const char* text) noexcept;

        // What a read through an io handle reports: the error's code, the
        // entry's name as the path ("read dir/a.txt: checksum mismatch")
        SGCL_API io::error _io_error() const noexcept;

        // The local header: where the data starts (its own name and extra
        // lengths), its flags and time (bit 1, LZMA's end marker; bit 3 and
        // the time, ZipCrypto's check byte), its method, CRC-32 and sizes
        // (held against the central record's by _agrees)
        SGCL_API optional<io::error> _header(const uint8_t* head, size_t got) noexcept;

        // The local header says what the central record says (audit
        // compress-a 11): the method (99 under AES, as in the central
        // record), and with no data descriptor (bit 3 clear) the CRC-32 and
        // both sizes, the ZIP64 ones from the local extra field where the
        // 32-bit fields are all ones (those, the uncompressed first, as the
        // central record's field has them). The data is read by the central
        // record, as Go reads it; an archive whose local headers say
        // otherwise is another archive to a tool that reads those alone (a
        // streaming unzip, a scanner): errc::corrupt
        SGCL_API optional<io::error> _agrees(const uint8_t* x, size_t xlen, size_t got) noexcept;

        // The local name is the central one (in the form both were read);
        // what the encryption puts before and after the data
        SGCL_API optional<io::error> _name(const uint8_t* name, size_t size, size_t got) noexcept;

        // The password checked against the prefix, and the data's readers set up
        SGCL_API optional<io::error> _setup(uint8_t* prefix) noexcept;

        // bytes of the data as they are (store)
        SGCL_INLINE_HOT expected<size_t, io::error> _raw_read(span<byte> out) noexcept {
            size_t n = size_t(std::min<uint64_t>(out.size(), _entry.compressed_size - _raw));
            auto r = archive_read_at(*_archive, reinterpret_cast<uint8_t*>(out.data()), n, _start + _raw, _thrown);
            if (r) {
                _raw += *r;
                if (*r < n) {
                    return io::detail::fail(*_fail(errc::unexpected_end, _start + _raw, "data cut short"));
                }
            }
            return r;
        }

        SGCL_API async::task<expected<size_t, io::error>> _async_raw_read(slice<byte> out) noexcept;

        // What a read gave: counted and checksummed
        SGCL_API optional<io::error> _took(const expected<size_t, io::error>& n, span<const byte> out) noexcept;

        // The end: the sizes and the CRC-32 (none under AE-2, whose
        // authentication code stands for it)
        SGCL_API optional<io::error> _end() noexcept;

        // An AES entry's encrypted bytes the decoder left (none, as a rule)
        // authenticated too, then its code read and compared
        SGCL_API optional<io::error> _finish() noexcept;

        SGCL_API async::task<optional<io::error>> _async_finish() noexcept;

        SGCL_API optional<io::error> _check_code(const uint8_t* code, size_t got) noexcept;

        // The compressed bytes of the entry, decrypted when they are
        // encrypted, for the decoder (or as they are, a stored entry's)
        class RangeReader final
        : public io::mixin::reader<RangeReader> {
        public:
            using families = sgcl::families<io::family::reader>;

            SGCL_INLINE_HOT RangeReader(const tracked_ptr<Archive>& a, uint64_t start, uint64_t size, ZipAes* aes, ZipCrypto* zc, sgcl::detail::StoredException* thrown) noexcept
            : _archive(a), _at(start), _left(size), _aes(aes), _zc(zc), _thrown(thrown) {
            }

            SGCL_INLINE_HOT expected<size_t, io::error> read(span<byte> out) noexcept {
                size_t n = size_t(std::min<uint64_t>(out.size(), _left));
                auto r = archive_read_at(*_archive, reinterpret_cast<uint8_t*>(out.data()), n, _at, *_thrown);
                if (r) {
                    _took(reinterpret_cast<uint8_t*>(out.data()), *r);
                }
                return r;
            }

            SGCL_API async::task<expected<size_t, io::error>> async_read(slice<byte> out) noexcept;

            SGCL_INLINE_HOT uint64_t left() const noexcept {
                return _left;
            }

            // The entry reader's keys about to go: no pointer to them kept
            SGCL_INLINE_HOT void drop_keys() noexcept {
                _aes = nullptr;
                _zc = nullptr;
            }

        private:
            SGCL_INLINE_HOT void _took(uint8_t* p, size_t n) noexcept {
                _at += n;
                _left -= n;
                if (_aes) {
                    _aes->open(p, n);
                } else if (_zc) {
                    _zc->open(p, n);
                }
            }

            tracked_ptr<Archive> _archive;
            uint64_t _at;
            uint64_t _left;
            ZipAes* _aes;      // the entry reader's, which outlives this member of it
            ZipCrypto* _zc;
            sgcl::detail::StoredException* _thrown;   // the entry reader's, the same way: where a throw of the source is kept
        };

        tracked_ptr<Archive> _archive;
        entry _entry;
        limits _limits;
        tracked_ptr<HeadBlock> _head;   // a task's read of the local header and the name (made by the first)
        std::unique_ptr<ZipAes> _aes;   // the keys in plain memory, zeroed when they go: let_go()
        std::unique_ptr<ZipCrypto> _zc;
        KeysHold _hold;                 // a read's or the archive's close(): who touches the keys now
        optional<RangeReader> _range;   // before the decoders, which read through it
        optional<flate::reader> _flate;   // holds io::reader(tracked_ptr(&*_range)), a tracked_ptr to the member, bound in _setup once a tracked_ptr holds this object (RULES 3.3): it never leaves this object (no copy, no move, never returned)
        optional<bzip2::reader> _bzip2;   // the other decoders, the same way
        optional<LzmaZipReader> _lzma_header;
        optional<lzma::reader> _lzma;
        optional<zstd::reader> _zstd;
        optional<xz::reader> _xz;
        io::reader _decoder;              // the one of them made, referred to
        hash::crc32 _crc;
        ZipAesInfo _aes_info;
        uint64_t _start = 0;
        uint64_t _code_at = 0;
        size_t _prefix = 0;               // what the encryption puts before the data: AES's salt and check, ZipCrypto's header
        size_t _suffix = 0;               // and after it: AES's code
        size_t _name_length = 0;
        size_t _extra_length = 0;
        uint16_t _flags = 0;
        uint16_t _time = 0;
        uint16_t _local_method = 0;       // the local header's own, against the central record's (_agrees)
        uint32_t _local_crc = 0;
        uint32_t _local_csize = 0;
        uint32_t _local_size = 0;
        bool _utf8 = false;
        uint64_t _raw = 0;
        uint64_t _count = 0;
        bool _opened = false;
        bool _inflating = false;
        bool _code_checked = false;
        bool _ended = false;   // the data read to its end and checked: every later read gives 0
        static constexpr size_t YieldEvery = size_t(64) << 10;
        size_t _since_yield = 0;   // bytes a task's reads of an archive in memory handed out since it last let the worker go
        optional<error> _error;
        // What the source threw under a read of this entry, rethrown by
        // read: kept as the library keeps an exception in managed memory,
        // so a bad_expected_access whose error reaches back to what holds
        // this reader is an ordinary cycle, collected (RULES 3.4)
        sgcl::detail::StoredException _thrown;
    };
}

namespace sgcl::inline v1::compress::zip {
    // An archive to read: its central directory read when it is opened,
    // the entries then open in any order and any number of times at once.
    // A value, copied cheaply (the entries are shared); it lives where a
    // tracked_ptr may.
    class archive {
    public:
        using families = sgcl::families<family::archive>;

        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path) noexcept;

        // With the limits of its reads: read(), reader() and extract given
        // none read with them (max_size, max_memory; DESIGN 1023)
        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path, const limits& l) noexcept;

        // With the password of the encrypted entries (options::password)
        // and the limits of its reads (options::max_size, 0 none, and
        // options::max_memory); the rest of the options is the writer's and
        // extract's
        [[nodiscard]] SGCL_API static expected<archive, error> open(const string& path, const options& o) noexcept;

        SGCL_API static async::task<expected<archive, error>> async_open(string path) noexcept;

        SGCL_API static async::task<expected<archive, error>> async_open(string path, limits l) noexcept;

        // (the password copied at the call, the options' copy zeroed
        // when they go)
        static async::task<expected<archive, error>> async_open(string path, options o) noexcept {
            return _async_open_path(std::move(path), _password(o), _limits(o));
        }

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

        SGCL_API static async::task<expected<archive, error>> async_open(io::random_source source, limits l);

        SGCL_API static async::task<expected<archive, error>> async_open(io::random_source source, options o);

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
            return _from(slice<const byte>(data), nullptr, limits{});
        }

        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const B& data, const limits& l) noexcept(noexcept(slice<const byte>(data))) {
            return _from(slice<const byte>(data), nullptr, l);
        }

        template<class B>
        requires sgcl::detail::ListsFamilies<B> && req::declares<B, sgcl::family::bytes>
        static expected<archive, error> from(const B& data, const options& o) noexcept(noexcept(slice<const byte>(data))) {
            return _from(slice<const byte>(data), _password(o), _limits(o));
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

    private:
        // its entries read through their EntryReader, whose last_error is the whole error
        friend expected<void, error> compress::detail::zip_extract(string_view, string_view, const zip::options&);
        friend struct detail::ArchiveAccess;

        using Password = std::unique_ptr<detail::ZipPassword>;

        SGCL_INLINE_HOT static Password _password(const options& o) noexcept {
            return o.password ? std::make_unique<detail::ZipPassword>(*o.password) : nullptr;
        }

        // The limits of an archive opened with options: their max_size (0:
        // none) and max_memory; max_entries is extract's alone (the
        // directory's records are bounded by its bytes)
        SGCL_INLINE_HOT static limits _limits(const options& o) noexcept {
            return limits{o.max_size ? o.max_size : UINT64_MAX, o.max_memory, limits{}.max_entries};
        }

        SGCL_API static expected<archive, error> _from(const slice<const byte>& data, Password pw, const limits& l) noexcept;

        SGCL_API static expected<archive, error> _open_path(const string& path, Password pw, const limits& l) noexcept;

        SGCL_API static expected<archive, error> _open_source(const io::random_source& source, Password pw, const limits& l);

        SGCL_API static async::task<expected<archive, error>> _async_open_path(string path, Password pw, limits l) noexcept;

        // own_file: the source is the archive's own io::file (the path
        // forms), its size taken in place (fstat); else on the blocking
        // pool, since a source's stream_size may wait (DESIGN 846)
        SGCL_API static async::task<expected<archive, error>> _async_open_source(io::random_source source, Password pw, limits l, bool own_file) noexcept;

    public:
        SGCL_API slice<const entry> entries() const noexcept;

        // The first entry of that name
        SGCL_API optional<entry> find(string_view name) const noexcept;

        SGCL_API const string& comment() const noexcept;

        // A reader of the entry's data, decompressed and checked, its
        // decoders under the archive's limits (max_memory)
        SGCL_API expected<io::reader, error> reader(const entry& e) const noexcept;

        // Its decoders under l's max_memory (an LZMA dictionary, an xz
        // block's, a zstd window the entry's data asks for: past it
        // errc::too_large before it is taken)
        SGCL_INLINE_HOT expected<io::reader, error> reader(const entry& e, const limits& l) const noexcept {
            return io::reader(make_tracked<detail::EntryReader>(_impl, e, l));
        }

        SGCL_INLINE_HOT expected<io::reader, error> reader(string_view name) const noexcept {
            auto e = find(name);
            if (!e) {
                return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: no entry " + std::string(name))));
            }
            return reader(*e);
        }

        // The entry's data whole, under the archive's limits (the forms
        // given limits under those); its size against the limit before anything
        // is read (with no limit, data that grows past what a vector holds,
        // PTRDIFF_MAX, is the vector's length_error: the forms with limits
        // may throw)
        SGCL_API expected<vector<byte>, error> read(const entry& e) const;

        SGCL_API expected<vector<byte>, error> read(const entry& e, const limits& l) const;

        SGCL_API async::task<expected<vector<byte>, error>> async_read(const entry& e) const noexcept;

        SGCL_API async::task<expected<vector<byte>, error>> async_read(entry e, limits l) const noexcept;

        SGCL_API expected<vector<byte>, error> read(string_view name) const;

        SGCL_INLINE_HOT expected<vector<byte>, error> read(string_view name, const limits& l) const {
            auto e = find(name);
            if (!e) {
                return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zip: no entry " + std::string(name))));
            }
            return read(*e, l);
        }

        // Closes the file the archive opened itself (from a path); a file
        // given to open() is the caller's to close
        SGCL_API expected<void, error> close() noexcept;

    private:
        // What read() sets aside for an entry before its data comes: the
        // size the central record gives only as far as the entry's
        // compressed bytes can make it — stored, themselves; deflate, 1032
        // to 1; the other methods (which may make far more) 64 KB — and
        // the room grown by doubling as the data comes, so that a record
        // that says 1 GiB over ten bytes costs no gigabyte (audit compress-a
        // 4). The compressed size is the record's too, checked against the
        // archive only at the first read: no more of it is believed than
        // the archive holds from the entry's offset on — in memory; a
        // source read at offsets holds what it gives, not the size it
        // states (stream_size), so its entries start at 64 KB
        SGCL_API sgcl::detail::IngressReserve _reserve(const entry& e) const noexcept;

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

        // The directory read through s (an exception of the source's class
        // rethrown once the read is over)
        SGCL_API static expected<archive, error> _open(const detail::Source& s, Password pw, const limits& l);

        SGCL_API static expected<archive, error> _finish(const detail::Source& s, detail::Opener& o, Password pw, const limits& l) noexcept;

        tracked_ptr<detail::Archive> _impl;
    };
}

namespace sgcl::inline v1::compress::zip::detail {
    // AES's strength in the 0x9901 field: 1, 2, 3 for 128, 192, 256 bits;
    // 0 for what is not AES
    SGCL_INLINE_HOT uint8_t zip_aes_strength(zip::encryption e) noexcept {
        switch (e) {
            case zip::encryption::aes128: return 1;
            case zip::encryption::aes192: return 2;
            case zip::encryption::aes256: return 3;
            default: return 0;
        }
    }

    // The 0x9901 field of an AES entry, AE-2, as the writer writes it
    template<class Out>
    SGCL_INLINE_HOT void put_aes_extra(Out& o, uint8_t strength, zip::method m) noexcept {
        put16(o, AesExtraId);
        put16(o, 7);
        put16(o, 2);
        o.push_back('A');
        o.push_back('E');
        o.push_back(strength);
        put16(o, uint16_t(m));
    }

    // The general purpose flags the writer sets: 3 (the sizes and the CRC
    // in a descriptor after the data; not for an entry known to be empty, a
    // directory or an empty add(), whose local header holds them: Java's
    // ZipInputStream refuses a stored entry with a descriptor), 0 under
    // encryption, 1 for LZMA (its end marker), 11 for a name or comment in
    // UTF-8
    SGCL_INLINE_HOT uint16_t zip_flags(zip::method m, bool utf8, bool encrypted, bool descriptor) noexcept {
        return uint16_t((descriptor ? 0x08 : 0) | (utf8 ? 0x800 : 0) | (encrypted ? 1 : 0) | (m == zip::method::lzma ? 2 : 0));
    }

    // The state a writer and the writer of its current entry share
    struct WriterState;   // src/compress/zip_state.h (the library's alone)
    struct WriterAccess;  // src/compress/zip_state.h: the library's whole stored entry with its sizes in the local header

    // Counts what goes to out, and keeps its first failure: after it
    // nothing more goes to out, and every write gives that failure
    class Sink final
    : public io::mixin::writer<Sink> {
    public:
        using families = sgcl::families<io::family::writer>;

        SGCL_INLINE_HOT explicit Sink(const tracked_ptr<WriterState>& s) noexcept
        : _s(s) {
        }

        SGCL_API expected<size_t, io::error> write(span<const byte> d);

        // A task's: a waiting local header goes out in the same write, the
        // two staged together, unless the data is large (a stored entry's
        // own bytes, written as they are, after the header)
        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> d) noexcept;

        // A task's write of bytes the writer made (a descriptor, the
        // directory), staged with a waiting local header
        SGCL_API async::task<expected<size_t, io::error>> async_write_made(const std::vector<uint8_t>& made) noexcept;

        // The same of managed bytes (the central directory): written as
        // they are when no local header waits
        SGCL_API async::task<expected<size_t, io::error>> async_write_made(slice<const byte> made) noexcept;

    private:
        static constexpr size_t HeadWithData = size_t(32) << 10;

        // b written; its first `head` bytes were the waiting header, counted
        // in the offset when it was made. A failure kept, as every one.
        SGCL_API async::task<expected<size_t, io::error>> _async_put(slice<const byte> b, size_t head) noexcept;

        tracked_ptr<WriterState> _s;
    };

    // An AES entry's data as it is written: the salt and the password
    // check first, the data encrypted, the authentication code at the end
    // (finish). The bytes go out from a managed block, encrypted there, as
    // a task's write may run on the pool.
    class ZipSealWriter final
    : public io::mixin::writer<ZipSealWriter> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<ZipSealWriter>::write;
        using io::mixin::writer<ZipSealWriter>::async_write;

        SGCL_API ZipSealWriter(const io::writer& out, const ZipPassword& password, uint8_t strength) noexcept;

        ZipSealWriter(const ZipSealWriter&) = delete;
        ZipSealWriter& operator=(const ZipSealWriter&) = delete;

        SGCL_API expected<size_t, io::error> write(span<const byte> d);

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> d) noexcept;

        // The code (and the prefix, when no data came); the keys zeroed
        // once it is made, whatever the write of it gives (RULES 3.17)
        SGCL_API expected<void, io::error> finish();

        SGCL_API async::task<expected<void, io::error>> async_finish() noexcept;

        // The keys zeroed now, the entry ended before its code (a write
        // under it failed): every later call answers closed
        SGCL_INLINE_HOT void let_go() noexcept {
            _aes.reset();
        }

    private:
        static constexpr size_t Chunk = 16384;

        // A write of out failed: the keys zeroed at once (RULES 3.17), the
        // failure kept, which every later call answers
        SGCL_API void _fail(const io::error& e) noexcept;

        // What a call after the keys went answers: the kept failure, or closed
        SGCL_API unexpected<io::error> _closed() const noexcept;

        // The next piece of d after `done`, behind the prefix while it waits, encrypted
        SGCL_API slice<const byte> _chunk(span<const byte> d, size_t& done) noexcept;

        SGCL_API slice<const byte> _tail() noexcept;

        SGCL_INLINE_HOT void _room() noexcept {
            if (_block.empty()) {
                _block = managed_bytes<32768>(32768);
            }
        }

        io::writer _out;
        std::unique_ptr<ZipAes> _aes;   // plain memory, zeroed when it goes
        uint8_t _prefix[18] = {};
        size_t _pending = 0;            // the prefix's bytes not written yet
        slice<byte> _block;
        optional<io::error> _failure;   // out's failure that let the keys go
    };

    // What lzma::writer writes, with zip's LZMA header (APPNOTE 5.8.8: the
    // SDK's version, the properties' size and the five properties) in the
    // place of the 13 bytes of .lzma's (the properties and the size)
    class LzmaZipWriter final
    : public io::mixin::writer<LzmaZipWriter> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<LzmaZipWriter>::write;
        using io::mixin::writer<LzmaZipWriter>::async_write;

        SGCL_INLINE_HOT explicit LzmaZipWriter(const io::writer& out) noexcept
        : _out(out) {
        }

        SGCL_API expected<size_t, io::error> write(span<const byte> d);

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> d) noexcept;

    private:
        static constexpr size_t LzmaHeader = 13;
        static constexpr size_t ZipHeader = 9;

        // The header's bytes kept; once all are there, zip's header and
        // the rest of d, in a managed block
        SGCL_API slice<const byte> _take(span<const byte> d) noexcept;

        io::writer _out;
        uint8_t _lzma[LzmaHeader] = {};
        size_t _seen = 0;
    };

    // The level a method is written at: the options' as its tool's -N,
    // else its own default; 0 and huffman_only are the 1 of the methods
    // that have neither (bzip2, zstd)
    SGCL_INLINE_HOT int zip_tool_level(const optional<compress::level>& l, int fallback) noexcept {
        if (!l) {
            return fallback;
        }
        return l->value() < 1 ? 1 : l->value();
    }

    // The level of lzma and xz, whose levels run 0..9: the options' as it
    // is, huffman_only (which they do not have) their 0, none their 6
    // (audit compress-enc 8)
    SGCL_INLINE_HOT compress::level zip_lzma_level(const optional<compress::level>& l) noexcept {
        if (!l) {
            return compress::level();
        }
        return l->value() < 0 ? compress::level(compress::level::store) : *l;
    }

    // The version needed to extract an entry (APPNOTE 4.4.3): 2.0 for
    // deflate, 4.5 for ZIP64, 4.6 for bzip2, 5.1 for AES, 6.3 for LZMA,
    // zstd and xz
    SGCL_INLINE_HOT uint16_t zip_version_needed(zip::method m, bool zip64, bool aes) noexcept {
        uint16_t v = 20;
        if (zip64) {
            v = 45;
        }
        if (m == method::bzip2) {
            v = std::max<uint16_t>(v, 46);
        }
        if (aes) {
            v = std::max<uint16_t>(v, 51);
        }
        if (m == method::lzma || m == method::zstd || m == method::xz) {
            v = 63;
        }
        return v;
    }

    // The writer of one entry: its data compressed (or stored), encrypted
    // when the archive has a password, to out, counted and checksummed;
    // its end writes the data descriptor and the central record
    class EntryWriter final
    : public io::mixin::writer<EntryWriter> {
    public:
        using families = sgcl::families<io::family::writer>;

        using io::mixin::writer<EntryWriter>::write;
        using io::mixin::writer<EntryWriter>::async_write;

        // Stores what it is given; the coders are bound by bind()
        SGCL_API EntryWriter(const tracked_ptr<WriterState>& s, const entry& e, uint64_t number, uint64_t header_offset, bool utf8, bool descriptor) noexcept;

        // The encryption and the one coder of the entry's method made over
        // the members beside them (the sink, the encryption, the LZMA
        // header writer), each bound by a tracked_ptr to the member, which
        // keeps this whole object (RULES 3.5). Run by writer::_begin once
        // the state's entry_writer holds the object, before any write or close; never in
        // the constructor, which runs while the unique_ptr of make_tracked
        // still owns the object (RULES 3.3: no tracked_ptr to a member of
        // an object a unique_ptr owns — the engine asserts). Nothing for a
        // directory
        SGCL_API void bind() noexcept;

        // Neither copied nor moved, and always a managed object (made by
        // make_tracked): the coders refer to the sink and the encryption
        // beside them
        EntryWriter(const EntryWriter&) = delete;
        EntryWriter& operator=(const EntryWriter&) = delete;

        SGCL_API expected<size_t, io::error> write(span<const byte> d);

        SGCL_API async::task<expected<size_t, io::error>> async_write(slice<const byte> d) noexcept;

        // Ends the entry; optional, as the next create or the writer's
        // close end it. A kept failure of out is the result, a second
        // time too.
        SGCL_INLINE_HOT expected<void, io::error> close() {
            if (_done) {
                return _kept();
            }
            _done = true;
            if (_deflate || _coder) {
                auto r = _deflate ? _deflate->close() : _coder.close();
                _release();
                if (!r) {
                    _let_go_keys();
                    return r;
                }
            }
            if (_crypt) {
                if (auto r = _crypt->finish(); !r) {   // the keys zeroed either way
                    return r;
                }
            }
            return _end();
        }

        SGCL_API async::task<expected<void, io::error>> async_close() noexcept;

    private:
        // The coder's memory (an LZMA or zstd window and its tables) let go
        // when the entry ends, not when the collector frees the entry; the
        // outer writer first, as each refers to the one under it
        SGCL_API void _release() noexcept;

        // The encryption's keys zeroed when the entry ends before its code
        // (RULES 3.17), not when the collector frees the entry
        SGCL_INLINE_HOT void _let_go_keys() noexcept {
            if (_crypt) {
                _crypt->let_go();
            }
        }

        SGCL_API expected<void, io::error> _kept() const noexcept;

        SGCL_API optional<io::error> _check(span<const byte> d) noexcept;

        // the descriptor after the data, and the central record kept
        SGCL_API expected<void, io::error> _end();

        // The CRC-32 the records carry: none under AE-2
        SGCL_INLINE_HOT uint32_t _crc_written() const noexcept {
            return _crypt ? 0 : _crc.value();
        }

        SGCL_API std::vector<uint8_t> _finish() noexcept;

        SGCL_INLINE_HOT uint64_t _data_start() const noexcept {
            return _header + 30 + _entry.name.size() + (_timestamp() ? 9 : 0) + (_crypt ? 11 : 0);
        }

        // the extended timestamp, unsigned as Go reads it: 1970..2106
        SGCL_INLINE_HOT bool _timestamp() const noexcept {
            int64_t t = _entry.modified.unix_seconds();
            return t >= 0 && t <= int64_t(UINT32_MAX);
        }

        SGCL_API void _central(uint64_t csize) noexcept;

        tracked_ptr<WriterState> _s;
        Sink _sink;   // before _crypt and the coders, which write through it
        optional<ZipSealWriter> _crypt;     // holds io::writer(tracked_ptr(&_sink)): a member, as _deflate's
        entry _entry;
        uint64_t _number;
        uint64_t _header;
        bool _utf8;
        bool _descriptor;   // the CRC and the sizes in a descriptor after the data (else 0 in the local header: an empty entry)
        uint8_t _strength = 0;
        optional<flate::writer> _deflate;   // holds io::writer of _sink or of _crypt by a tracked_ptr to the member: it never leaves this object (no copy, no move, never returned)
        optional<bzip2::writer> _bzip2;     // the other coders, the same way
        optional<LzmaZipWriter> _lzma_header;
        optional<lzma::writer> _lzma;
        optional<zstd::writer> _zstd;
        optional<xz::writer> _xz;
        io::writer _coder;                  // the one of them made, referred to
        hash::crc32 _crc;
        uint64_t _size = 0;
        bool _done = false;
    };
}

namespace sgcl::inline v1::compress::zip {
    // An archive written entry after entry, as Go's zip.Writer: create()
    // gives a writer of the entry's data, which the next create() (or an
    // entry writer's close(), or the writer's close()) ends; add() writes
    // a whole entry. close() writes the central directory (ZIP64 when the
    // entries, the sizes or the offsets need it) and leaves out open. The
    // local headers carry no sizes (the data descriptor after the data
    // has them), so out need not seek. The first failure of out is kept:
    // every write, create, add and close after it gives it at once and
    // writes nothing (create still gives an entry writer, whose writes
    // give it), so an archive may be written freely and checked once, at
    // the close; last_error() holds it. A write to an entry that was ended
    // is that write's own io::errc::closed, not kept: the archive goes on.
    // No error of the writer has a place: its message is the words alone.
    // A handle of one word (DESIGN 872): a copy is the same writer (the
    // same archive and its current entry), a moved-from writer the same
    // writer; a default-constructed one is empty: every operation but
    // operator bool and == throws std::logic_error at the call, an async
    // form before a task is made.
    class writer {
    public:
        using families = sgcl::families<family::archive_writer>;

        writer() noexcept = default;

        SGCL_API explicit writer(const io::writer& out);

        // With the options' method (of create(name) and add), level,
        // password and encryption: with a password every entry but a
        // directory is encrypted (WinZip AES, AE-2)
        SGCL_API writer(const io::writer& out, const options& o);

        // An entry named `name`, modified now, of the options' method
        // (deflate unless told)
        SGCL_API expected<io::writer, error> create(const string& name) const;

        // With the method, the time, the mode, the comment of e. An error
        // is the entry's own (a name too long, a method not written) or a
        // create after close (io::errc::closed), and is kept as every error; once an error is
        // kept (of out, or the caller's), create gives an entry writer
        // whose writes give it, so a program that writes freely and checks
        // at the close finds it there
        SGCL_API expected<io::writer, error> create(const entry& e) const;

        SGCL_API async::task<expected<io::writer, error>> async_create(entry e) const;

        // The task's form of create(name)
        SGCL_API async::task<expected<io::writer, error>> async_create(string name) const;

        // A whole entry, of the options' method; an empty one stored (as
        // Info-ZIP and 7-Zip store them: 7-Zip refuses an empty xz stream
        // in a zip)
        SGCL_API expected<void, error> add(const string& name, span<const byte> data) const;

        SGCL_API async::task<expected<void, error>> async_add(string name, slice<const byte> data) const;

        // The file at path as a whole entry, deflated, with its mode and
        // its time, read a block at a time: named by the file's own name
        // (path::base), or by `name`. Before anything is written: a writer
        // that failed or is closed gives its error, and a path that is not
        // a regular file (links followed) or does not open is the error of
        // this call alone, the archive going on. A read that fails once the
        // entry has begun leaves the entry short: kept, as every error of
        // the archive
        SGCL_API expected<void, error> add_file(string_view path) const;

        SGCL_API expected<void, error> add_file(string_view path, const string& name) const;

        // The task's forms: the file's stat, open and close on the blocking
        // pool, its data read by the file's async_read and written by the
        // entry's async_write
        SGCL_API async::task<expected<void, error>> async_add_file(string path) const;

        SGCL_API async::task<expected<void, error>> async_add_file(string path, string name) const;

        SGCL_API expected<void, error> set_comment(const string& comment) const;

        // The current entry ended, the central directory written; out
        // stays open. The kept error is the result, of this close and of
        // every one after it. The central records, the names written and
        // the password are let go of here.
        SGCL_API expected<void, error> close() const;

        SGCL_API async::task<expected<void, error>> async_close() const;

        // Whether close() was called (it ran, whether or not it succeeded)
        SGCL_API bool is_closed() const;

        // The first error the writer gave (a failure of out, or the
        // caller's), kept (as the reader's last_error): what every
        // operation after it gives
        SGCL_API const optional<error>& last_error() const;

        // Whether this handle holds a writer
        SGCL_INLINE_HOT explicit operator bool() const noexcept {
            return bool(_s);
        }

        // The same writer: the same state
        SGCL_INLINE_HOT friend bool operator==(const writer& a, const writer& b) noexcept {
            return a._s == b._s;
        }

    private:
        friend struct detail::WriterAccess;
        friend struct sgcl::detail::HandleWord;

        // The handle's word, for the atomics (core/detail/handle_word.h)
        SGCL_INLINE_HOT writer(sgcl::detail::FromWord, const tracked_ptr<detail::WriterState>& w) noexcept
        : _s(w) {
        }

        SGCL_INLINE_HOT tracked_ptr<detail::WriterState>& _handle_word() noexcept {
            return _s;
        }

        SGCL_INLINE_HOT const tracked_ptr<detail::WriterState>& _handle_word() const noexcept {
            return _s;
        }

        // The state, or the empty handle's logic_error
        SGCL_API detail::WriterState& _held() const;

        // The task's forms: the handle (its word) held by value for the
        // whole of the task, never this (DESIGN 866)
        SGCL_API static async::task<expected<io::writer, error>> _co_create(writer w, entry e) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_add(writer w, string name, slice<const byte> data) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_close(writer w) noexcept;

        SGCL_API static async::task<expected<void, error>> _co_add_file(writer w, string path, string name) noexcept;

        // The entry create(name) makes: of the options' method (a name
        // ending in '/' a directory, stored), modified now
        SGCL_API entry _named(const string& name, bool empty) const;

        SGCL_API expected<void, error> _kept() const noexcept;

        // An entry's writer, or the entry's own error kept
        // (empty: add's entry of no data, whose local header can say so)
        SGCL_API expected<io::writer, error> _create(const entry& e, bool task, bool empty) const;

        SGCL_API expected<void, error> _check(const entry& e) const noexcept;

        // The entry's local header written (or its failure kept) and its writer
        // (a task's: the header waits for the entry's first bytes, its data
        // or its descriptor, and goes out in one write with them; a failure
        // of that write is kept as every one)
        SGCL_API tracked_ptr<detail::EntryWriter> _begin(const entry& e, bool task, bool empty) const;

        // The current entry ended (an error kept)
        SGCL_API expected<void, error> _end_current() const;

        SGCL_API static async::task<expected<void, error>> _co_end_current(tracked_ptr<detail::WriterState> s) noexcept;

        // The end records after the central records, in the state's
        // central bytes
        SGCL_API void _directory() const noexcept;

        tracked_ptr<detail::WriterState> _s;
    };
}

namespace sgcl::inline v1::compress::detail {
    SGCL_API expected<void, error> zip_extract(string_view archive_path, string_view directory, const zip::options& o);

    SGCL_API expected<void, error> zip_create(string_view directory, string_view archive_path, const zip::options& o);
}

namespace sgcl::inline v1::compress::zip {
    namespace detail {
        // The options' password moved at the call, no copy, into plain
        // memory of one owner: the task's frame, then the closure of the
        // job on the pool it is moved into, which zeroes it when the call
        // on the pool returns, whatever it returns (RULES 3.17: the job, a
        // managed object, goes only at the sweep); copied back into the
        // options of that call, on its stack, zeroed when the call returns
        using TakenPassword = std::unique_ptr<compress::detail::ZipPassword>;

        SGCL_INLINE_HOT TakenPassword take_password(options& o) noexcept {
            TakenPassword pw = o.password ? std::make_unique<compress::detail::ZipPassword>(std::move(*o.password)) : nullptr;
            o.password = nullopt;
            return pw;
        }

        SGCL_INLINE_HOT options with_password(options o, const TakenPassword& pw) noexcept {
            if (pw) {
                o.password.emplace(pw->text());
            }
            return o;
        }

        // The call on the pool: extract or create with the password put back
        // into its options, then the password let go (pw reset, its bytes
        // zeroed) on every way out, a result or an exception
        SGCL_API expected<void, error> zip_extract_letting_go(string_view archive_path, string_view directory, const options& o, TakenPassword& pw);

        SGCL_API expected<void, error> zip_create_letting_go(string_view directory, string_view archive_path, const options& o, TakenPassword& pw);

        inline async::task<expected<void, error>> zip_extract_task(string archive_path, string directory, options o, TakenPassword pw) noexcept {
            co_return co_await async::spawn_blocking([archive_path, directory, o, pw = std::move(pw)]() mutable { return zip_extract_letting_go(archive_path, directory, o, pw); });
        }

        inline async::task<expected<void, error>> zip_create_task(string directory, string archive_path, options o, TakenPassword pw) noexcept {
            co_return co_await async::spawn_blocking([directory, archive_path, o, pw = std::move(pw)]() mutable { return zip_create_letting_go(directory, archive_path, o, pw); });
        }
    }

    // The archive unpacked under the directory: zip::extract("site.zip",
    // "site"). Every name and every link's target is checked before
    // anything is written (errc::insecure_path, and nothing written: a name
    // or a target that leaves the directory, or goes through a symbolic
    // link of the archive), and so is the total against options::max_size
    // (errc::too_large; 1 GiB by default, as decompress has it: an archive
    // comes from outside), the number of entries against
    // options::max_entries (errc::too_large; a million by default), and an
    // encrypted entry without options::password (errc::password_required);
    // directories, files with their mode (without setuid and setgid) and
    // time, symbolic links made last, their targets kept inside. Every
    // entry is made with no link followed under the directory: a link there
    // already on the way is errc::insecure_path, and a name longer than the
    // system's PATH_MAX is the system's ENAMETOOLONG when it is reached. A
    // file there already is replaced.
    SGCL_API expected<void, error> extract(string_view archive_path, string_view directory, const options& o = {});

    // The same in a task, on the blocking pool
    SGCL_INLINE_HOT async::task<expected<void, error>> async_extract(string archive_path, string directory, options o = {}) noexcept {
        auto pw = detail::take_password(o);
        return detail::zip_extract_task(std::move(archive_path), std::move(directory), o, std::move(pw));
    }

    // The directory packed into the archive: zip::create("site",
    // "site.zip"), the files stored as options::method says (deflate
    // unless told) at its level, encrypted with WinZip AES when the
    // options have a password. The
    // entries are named from the directory ("index.html", "css/",
    // "css/site.css"), as Go's AddFS names them, in lexical order, with
    // their mode and time; symbolic links as links; a socket, a device or
    // a fifo left out. A failure removes the file.
    SGCL_API expected<void, error> create(string_view directory, string_view archive_path, const options& o = {});

    SGCL_INLINE_HOT async::task<expected<void, error>> async_create(string directory, string archive_path, options o = {}) noexcept {
        auto pw = detail::take_password(o);
        return detail::zip_create_task(std::move(directory), std::move(archive_path), o, std::move(pw));
    }
}

// ABI layout (tools/layout_asserts.py, DESIGN 571): generated
#if defined(SGCL_ABI_LAYOUT)
namespace sgcl::inline v1::detail {
    static_assert(sizeof(sgcl::compress::zip::entry) == 96);
    static_assert(alignof(sgcl::compress::zip::entry) == 8);
    static_assert(sizeof(sgcl::compress::zip::options) == 144);
    static_assert(alignof(sgcl::compress::zip::options) == 8);
    static_assert(sizeof(sgcl::compress::zip::archive) == 8);
    static_assert(alignof(sgcl::compress::zip::archive) == 8);
    static_assert(sizeof(sgcl::compress::zip::writer) == 8);
    static_assert(alignof(sgcl::compress::zip::writer) == 8);
}
#endif
// ABI layout end
