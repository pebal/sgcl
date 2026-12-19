[sgcl](../README.md) › compress

# sgcl::compress

```cpp
#include <sgcl/compress.h>   // namespace sgcl::compress
```

Compression and archives: what Go has in `compress/flate`, `compress/gzip`, `compress/zlib`, `compress/bzip2`,
`compress/lzw`, `archive/zip` and `archive/tar`, XZ Utils' `.lzma` and `.xz` (LZMA, LZMA2 and their filters), LZ4, Snappy,
and 7-Zip's `.7z`. The module depends on [core](../core/README.md), [io](../io/README.md) (the streams, the files),
[async](../async/README.md) (the task forms, through io), [hash](../hash/README.md) (CRC-32, CRC-32C, CRC-64, Adler-32 and XXH32),
[crypto](../crypto/README.md) (SHA-256, the check of xz; AES-256, SHA-256 and random salts and IVs for 7z's
passwords; AES, HMAC-SHA1 and PBKDF2 for zip's) and [time](../time/README.md) (the times in headers and archives); [net](../net/README.md) is to take gzip
from it for HTTP's `Content-Encoding`, [office](../office/README.md) its zip and its codecs for workbooks, Avro
blocks and Arrow bodies, [crypto::openpgp](../crypto/openpgp.md) its decoders of ZIP, ZLIB and BZip2
for compressed messages, and core's [stacktrace](../core/stacktrace/README.md) its zlib and zstd for an ELF's
compressed debug sections: a program that includes `sgcl/compress.h` links them into the OpenPGP reader and into the
stacktrace's. The index of the whole interface is [the modules](../README.md).

A format of one stream ([flate](flate/README.md), [zlib](zlib/README.md), [gzip](gzip/README.md), [bzip2](bzip2/README.md), [lzw](lzw/README.md),
[lzma](lzma/README.md), [xz](xz/README.md), [lz4](lz4/README.md), [snappy](snappy/README.md), [zstd](zstd/README.md), [brotli](brotli/README.md)) is one class with one shape: the whole of the data in memory either way, `compress`
and `decompress`, and a stream each way, a `writer` that compresses what is written to it into another
[io writer](../io/writer/README.md) and a `reader` of what the data read from another io reader decompresses to. The
archives ([zip](zip.md), [tar](tar.md), [sevenzip](sevenzip.md)) are namespaces with an archive to read, a writer,
and `extract` and `create`, what `unzip`, `tar -x` and `7zz x` do to a directory, with every name checked before
anything is written. Data from outside is bounded by [limits](limits.md), and every failure is a
[compress::error](error/README.md) that says what and at which byte.

Every algorithm is written from its specification (RFC 1950, 1951 and 1952, PKWARE's APPNOTE 6.3.10 and WinZip's AE-1/AE-2, POSIX pax, the
LZMA SDK's lzma-specification.txt and 7zFormat.txt, xz-file-format 1.2, the LZ4 block and frame format descriptions, Snappy's format_description.txt and framing_format.txt, RFC 8878, RFC 7932) or, where there is none (PPMd var. H, BCJ2,
7zAES, Deflate64), from the LZMA SDK's Methods.txt and the formats' published descriptions; zlib, libbz2, liblzma,
liblz4, libzstd, libbrotli, 7-Zip (`7zz`), libarchive (`bsdtar`), Python and Go are the oracles of the tests and nothing more.

## The rules

1. **compress never fails, decompress says why.** `compress(data)` takes bytes (a `span<const byte>`, read where
   they lie: a `vector<byte>`, a [slice](../core/slice/README.md)`<const byte>`, an array) or text (a
   [string_view](../core/aliases.md), read where it lies: a [string](../core/string/README.md) or a piece of one, a
   `std::string`, a literal; the [provider's form](mixin/compressor/compress.md)) and returns the compressed bytes;
   an option the format cannot hold is the program's mistake, `std::invalid_argument`.
   `decompress(data)` returns an [expected](../core/expected/README.md)`<vector<byte>, compress::error>`: corrupt data, a
   checksum that does not match, data cut short, output past the [limits](limits.md).
2. **A writer and a reader are io streams.** Both have the blocking forms and the task's forms (`async_write`,
   `async_read`...) and every form of an io stream (`read_all_text`, `copy_to`, an `io::buffered_reader` over a
   reader for lines). A writer's `close()` ends the data and leaves its output open (a zip archive or an HTTP body
   goes on after it); a reader's `close()` closes its source. A writer keeps its first error, so a stream is written
   freely and checked once, at the close; a reader's `last_error()` holds the whole [error](error/README.md) of the
   data. The writers and readers of the formats of one stream, tar's reader and writer and zip's writer are handles
   of one word on a state in managed memory: a copy is the same stream, with one position or one output and one
   error; a moved-from handle is the same handle; a default-constructed one holds none, and every operation on it but
   `operator bool` and `==` throws `std::logic_error` at the call (7-Zip's writer, which owns the archive it writes,
   is moved and not copied: its page). A task's form holds the state, never the handle, so a stream on a thread's
   stack may be driven by `x.async_read(b).wait()` as by `x.read(b)`, in any mix. A stream lets go of its coder's
   memory at once when its work ends — a writer at its close or its first error, a reader at the end of its data, its
   first error or its close — and a stream dropped before then keeps it until the sweep collects its state. The
   coder's memory is plain memory the collector's trigger counts as it counts managed pages (the compressor's tables
   of flate, zlib and gzip are managed: rule 4), so streams dropped early bring the cycle that collects them; a stream
   left early is still closed to give its memory back at once rather than at a cycle. The writers and readers of the
   formats of one stream have `reset(stream)`: a new stream in the same handle, the coder's memory kept while the old
   stream's work goes on and made again after it ended.
3. **Work and waiting.** Compressing is work for the processor, not a wait: the task's forms do it on the worker
   and let it go every 64 KB (a yield), writing and reading alike, so that a large stream does not starve the other
   tasks; only the stream's own reads and writes wait.
4. **Memory.** A stream's state, under a kilobyte, is managed memory, and so is what grows with the stream: a
   reader's input, made by its first read and grown by rungs of 1 KB, 8 KB and the format's largest block (16 KB for
   flate, zlib, gzip and lzw, 32 KB for the others), a rung each time a read fills the room it was given, so that a
   short stream reads into one block of 1 KB and a long one makes three blocks over its life; the windows of the
   readers of flate, zlib, gzip, lzma and xz, from 1 KB, doubling as they decode; lzw's output, 1, 8 and 32 KB; tar's
   input of 32 KB, larger only while a pax record or a GNU long name or link needs it; a writer's output block, 1, 8
   or 32 KB and doubling past that; zip's central directory. A read near the start of a stream may so return fewer
   bytes than it asked for, where a window's decoded bytes end: a read returns at most what it was given room for,
   and `read_full` fills all of it. The other way round, a source that answers more than the room it was given (a
   reader of the program's that breaks [io's contract](../io/family/reader.md#contract)) is taken at the room and
   never read past it, by every reader and archive of the module. The coders' own memory — the encoders' and
   decoders' tables, the windows of the other readers, the records tar reads, the names tar, zip and 7-Zip have
   written, 7-Zip's writer's output and records — is plain memory the collector's trigger counts, let go of when the
   stream's work ends (rule 2), but for the compressor of flate, zlib and gzip, whose window, hash tables
   and symbol lists (about 0.9 MB at level 6) are managed: a thread keeps one for its streams, which they take in
   turn, and one for its one-shots (about 1.8 MB in all where it uses both forms), so their pages are used again,
   where a managed engine of another coder, made anew for each stream, cost a stream of 256 bytes 6 to 86 % of its
   speed. A task's read or write of the stream underneath may run on the
   [blocking pool](../async/spawn_blocking.md) (a stream with no async operation of its own, a file read at an
   offset), so it is given a slice of that managed memory, which holds it, as in [io](../io/README.md): a reader's
   own input, a writer's own output block (lzma's and xz's writers copy their output into a managed block of 32 KB,
   lzw's and zip's into one of 1, 8 or 32 KB, the smallest that holds it). A blocking read of a reader over a stream
   that has `async_read` alone (or one of io's wrappers over one) refills from it in the same managed memory: the
   stream's task on the reader's own input (tar's entry data through tar's own buffer, one copy), waited for on the
   calling thread, never a block a refill ([stream_reader](family/stream_reader.md#provider)).
5. **What follows the data.** `flate` and `zlib` stop at the end of their stream and take nothing after it, as zlib
   and Go do; `gzip`, `bzip2` and `xz` take what follows as the next member or stream, as gunzip, bunzip2 and xz
   do (gzip's unless told `gzip::single_member`). A reader reads its input a block at a time, so it may take bytes
   past the end from its source: a format that keeps other data after the stream gives the reader only its part
   ([io::limit_reader](../io/limit_reader/README.md)).
6. **Data from outside is bounded.** Every `decompress` of data in memory, and `zip::archive::read` and
   `sevenzip::archive::read`, stops at the [limits](limits.md)' `max_size` (1 GiB unless told otherwise) with
   `errc::too_large`; `max_memory` bounds what a header makes a decoder allocate, in memory and in a stream alike. An
   archive keeps the limits it was opened with, and every reader, read and walk of it that is given none reads with
   them. The vector such a call returns keeps a capacity of at most the largest of twice its size, 8 times the input
   and 4 KiB, and up to a sixteenth more for the allocator's size classes: a room past that (an LZ4 block's
   `max_size`, a first guess past a short result) is given back by one copy of the result at the return. A stream has
   no `max_size`: its reader decides how much it reads. The archives' `extract` checks every name before anything is
   written: an entry, or a link's target, that would leave the directory or go through a symbolic link of the same
   archive (a chain such as `a` → `.` and `t` → `a/..`) is `errc::insecure_path`, and nothing is written (a 7z link's target is checked when the
   link is reached); so is a total past the `max_size` of its options, a link's target of more than 4096 bytes
   (`errc::too_large`), for tar and zip more entries than its `max_entries`, and for 7z a folder whose decoders take
   more than its `max_memory`. Every entry is made under the directory with no link followed, without setuid and setgid;
   a name longer than the system's `PATH_MAX` is the system's `ENAMETOOLONG`.
7. **Errors.** [compress::error](error/README.md) is the error of every format, one type under each format's name
   (`gzip::error`, `zip::error`): the code, the byte of the compressed input where it was found, the stream's own error
   when one failed underneath, and `message()`, which writes a name from the data or the caller with its controls
   escaped ([message](error/message.md)); it declares [family::error](../core/family/error.md), the family of the
   library's errors. Read through an `io::reader`, a format's failure is an `io::error` of the
   [compress category](compress_category.md). Out of memory is never an error of the module
   ([collector](../core/collector/README.md#the-memory-limit)).
8. **Files.** What works on files by name (`gzip::compress_file`, `extract`, `create`) has an `async_` form that
   runs the work on the [blocking pool](../async/spawn_blocking.md). `gzip::compress_file`, `decompress_file` and
   the archives' `create` leave nothing half made behind a failure; `extract` keeps what it wrote before one (what
   it refuses before anything is written is in rule 6).
9. **Families by declaration.** The types that do one thing with one meaning — the formats of one stream, the
   archives to read, the writers of an archive, the readers and the writers of the streams — say so in one line in
   their body, `using families = sgcl::families<compress::family::compressor>;`, naming a tag of
   `compress::family` with its contract ([the families of compress](family/README.md)), and a function that takes
   any of them asks for the family by [req::declares](../core/req/declares.md): a template parameter,
   `template<class C> requires req::declares<C, compress::family::compressor>`, for a compressor, and
   `const req::declares<compress::family::archive> auto&` for an archive. Membership is nominal: a type with the
   same members and no line is refused in one line at the call, and a class of the program with the line and the
   contract passes as the library's do. One family has a provider,
   [mixin::compressor](mixin/compressor/README.md), the forms of compress for any text written once; the others
   have none. Every family is static: a call through it is the class's own, and nothing is made at the call.
   `sgcl/compress.h` brings the tags (`sgcl/compress/family.h`) and the provider.
10. **The streams of the formats are io's streams.** [stream_reader](family/stream_reader.md) and
    [stream_writer](family/stream_writer.md) imply [io::family::reader](../io/family/reader.md) (or
    [writer](../io/family/writer.md)) and [io::family::closer](../io/family/closer.md): a writer or a reader of a
    format lists the compress tag alone and is a member of io's families by it, so a function over any stream of io,
    or an [io::reader](../io/reader/README.md) or [io::writer](../io/writer/README.md), takes it with every other
    stream, the program's own included; the compress tag adds `reset` and `last_error`. [tar](tar.md)'s reader lists
    io's `reader` and `closer` in its own line, its writer io's `writer` alone: its `close()` is the archive's (rule
    11).
11. **The writers of an archive have one shape.** [zip::writer](zip-writer/README.md),
    [sevenzip::writer](sevenzip-writer/README.md) and [tar::writer](tar-writer/README.md) each have `add(name, data)`,
    `add_file(path)` and `close()`, each returning `expected<void, compress::error>`, their task forms `async_add`,
    `async_add_file` and `async_close`, `is_closed()` and `last_error()`: the contract of
    [family::archive_writer](family/archive_writer.md), whose page gives their one error discipline. The first error
    is kept and answered by every call after it; after `close()` every operation answers `errc::io` with
    `io::errc::closed` inside, kept; a name ending in `/` given to `add` is a directory in the three, and data for it
    is refused (`errc::invalid_argument`). Where the format streams an entry, `create(name)` gives an
    `expected<io::writer, compress::error>` of its data (zip, 7z); tar's entry needs its size first, so it has
    `write_header` and `write`.

## Functions

| Function | Header | Description |
|---|---|---|
| [compress_category](compress_category.md) | `error.h` | the error category of the module's codes, `"compress"` |
| [make_error_code](make_error_code.md) | `error.h` | a code of the module as an `error_code` |
| [sevenzip::create, async_create](sevenzip-create.md) | `sevenzip.h` | a directory into a `.7z` |
| [sevenzip::extract, async_extract](sevenzip-extract.md) | `sevenzip.h` | a `.7z` into a directory, every name checked first |
| [tar::create, async_create](tar-create.md) | `tar.h` | a directory into a `.tar`, `.tar.gz`, `.tar.xz`, `.tar.bz2`, `.tar.zst` or `.tar.lz4` |
| [tar::extract, async_extract](tar-extract.md) | `tar.h` | a `.tar` (gzip, xz, bzip2, zstd or lz4 around it) into a directory, every name checked first |
| [zip::create, async_create](zip-create.md) | `zip.h` | a directory into a `.zip` |
| [zip::extract, async_extract](zip-extract.md) | `zip.h` | a `.zip` into a directory, every name checked first |

## Classes

| Class | Header | Description |
|---|---|---|
| [brotli](brotli/README.md) | `brotli.h` | Brotli, RFC 7932, both ways: qualities 0 to 11, literals by context, the static dictionary; `.br`, HTTP's `Content-Encoding: br` |
| [bzip2](bzip2/README.md) | `bzip2.h` | bzip2 1.0, both ways: blocks of 100 to 900 KB, the Burrows-Wheeler transform; `.bz2`, `.tar.bz2`; inside 7z |
| [error](error/README.md) | `error.h` | what went wrong in compressed data or an archive, and at which byte |
| [flate](flate/README.md) | `flate.h` | DEFLATE, RFC 1951, both ways: inside zip, PNG and gzip; HTTP's `deflate` as browsers read it |
| [gzip](gzip/README.md) | `gzip.h` | RFC 1952, both ways: DEFLATE, CRC-32, a name, a time, several members; `.gz`, HTTP's `Content-Encoding: gzip` |
| [gzip_header](gzip_header.md) | `gzip.h` | the header of a gzip member: a name, a comment, a time, an extra field |
| [level](level/README.md) | `level.h` | how hard a compressor works: 0 to 9, `huffman_only` |
| [limits](limits.md) | `limits.h` | the bounds on what data from outside makes: the output, a decoder's memory, a 7z header's entries |
| [lz4](lz4/README.md) | `lz4.h` | LZ4, both ways: the frame format (XXH32 checksums, linked or independent blocks, a dictionary) and the block format alone; levels 1 to 12 and acceleration; `.lz4` |
| [lzma](lzma/README.md) | `lzma.h` | LZMA alone, both ways: the range coder, an optimal parser, xz's levels 0 to 9 and `-e`; `.lzma` |
| [lzw](lzw/README.md) | `lzw.h` | LZW, both ways, bits least or most significant first: GIF, TIFF, PDF |
| [snappy](snappy/README.md) | `snappy.h` | Snappy, both ways: the framing format (chunks with a masked CRC-32C) and the block format; `.sz`, LevelDB, Parquet |
| [xz](xz/README.md) | `xz.h` | xz-file-format 1.2, both ways: LZMA2, the branch converters and Delta, CRC-32, CRC-64 or SHA-256; `.xz`, `.tar.xz` |
| [zlib](zlib/README.md) | `zlib.h` | RFC 1950, both ways: DEFLATE, Adler-32, a preset dictionary; PNG's image data, PDF |
| [zstd](zstd/README.md) | `zstd.h` | Zstandard, RFC 8878, both ways: FSE and Huffman, levels 1 to 22 and `--fast`, dictionaries (read and trained), XXH64; `.zst`, HTTP's `Content-Encoding: zstd` |

## Namespaces

| Namespace | Header | Description |
|---|---|---|
| [sevenzip](sevenzip.md) | `sevenzip.h` | 7z, both ways: LZMA, LZMA2, PPMd, BZip2, Deflate, Deflate64 (read), Copy; BCJ, BCJ2 and the other converters, Delta; solid; passwords (7zAES) |
| [tar](tar.md) | `tar.h` | ustar, pax and GNU's long names, both ways: `.tar`, with gzip `.tar.gz`, xz `.tar.xz`, bzip2 `.tar.bz2`, zstd `.tar.zst`, lz4 `.tar.lz4` |
| [zip](zip.md) | `zip.h` | APPNOTE 6.3.10, both ways: stored, deflated, bzip2, LZMA, zstd and xz entries (Deflate64 read), ZIP64, WinZip AES (ZipCrypto read); `.zip`, `.jar`, `.docx` |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [errc](errc.md) | `error.h` | the codes of the module's errors |
| [zip::encryption](zip-encryption.md) | `zip.h` | how a zip entry is encrypted: WinZip AES, ZipCrypto (read) |

## Mixins

The provider of the compressors' shared code, which every compressor of the library derives
([the mixins](mixin/README.md), `namespace sgcl::compress::mixin`).

| Mixin | Header | Description |
|---|---|---|
| [compressor](mixin/compressor/README.md) | `mixin/compressor.h` | `compress` of any text, once for every format of one stream — `flate`, `zlib`, `gzip`, `bzip2`, `lzma`, `xz`, `lz4`, `snappy`, `zstd`, `brotli` |

## Families

What a class of the library declares in its `families` line and what a function asks of it
([the families of compress](family/README.md), `namespace sgcl::compress::family`); a test checks a member with
`req::declares<T, compress::family::x>`.

| Family | Header | Description |
|---|---|---|
| [archive](family/archive.md) | `family.h` | an archive to read, its directory read when it is opened: `open`, `from`, `entries`, `find`, `reader`, `read` |
| [archive_writer](family/archive_writer.md) | `family.h` | an archive written entry after entry: `add`, `add_file`, `close`, their task forms, `is_closed`, `last_error` |
| [compressor](family/compressor.md) | `family.h` | a format of one stream with the whole of the data in memory: `compress`, `decompress` |
| [stream_reader](family/stream_reader.md) | `family.h` | a reader of what a compressed stream decompresses to: `last_error`, `reset`; implies io's `reader` and `closer` |
| [stream_writer](family/stream_writer.md) | `family.h` | a writer that compresses into another writer: `last_error`, `is_closed`, `reset`; implies io's `writer` and `closer` |

## See also

- [Benchmarks](benchmarks.md): DEFLATE against zlib and Go, LZMA and xz against liblzma, bzip2 against libbz2, LZ4
  against liblz4, zstd against libzstd, brotli against libbrotli
- [io](../io/README.md): the streams the readers and writers are; [hash](../hash/README.md): the checksums
- `tests/compress`: every format against its oracle both ways, every archive of Go's test data read as Go reads it;
  `tests/compress/fuzz`: the harnesses (libFuzzer's ABI, with a driver of its own where libFuzzer is missing)
- [The modules](../README.md)
