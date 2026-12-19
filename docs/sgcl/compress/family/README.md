[sgcl](../../README.md) › [compress](../README.md) › family

# sgcl::compress::family

```cpp
#include <sgcl/compress/family.h>   // namespace sgcl::compress::family; or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct compressor;       // static compress(bytes), static decompress(bytes)
    struct archive;          // static open(path), static from(bytes), entries(), find, reader, read
    struct archive_writer;   // add(name, data), add_file(path), close(), is_closed(), last_error();
                             // async_add, async_add_file, async_close
    struct stream_reader;    // last_error(), reset(in); implies io's reader and closer
    struct stream_writer;    // last_error(), is_closed(), reset(out);
                             // implies io's writer and closer
}
```

The families of compress say which classes of the module do one thing with one meaning: the formats of one
stream with the whole of the data in memory either way, the archives to read, the writers of an archive, and the
readers and writers of the formats' streams. A **family** is a declaration and a contract, never a base class
([the families of core](../../core/family/README.md)): its tag is an empty type in `sgcl::compress::family`, and a
class says which families it belongs to in one line in its body:

`using families = sgcl::families<compress::family::compressor>;`

Each tag carries its contract, the members the family requires of the full class, and a function that takes any
member asks for the declaration and the contract together, [req::declares](../../core/req/declares.md). Membership
is nominal: a class with the methods and no line is not a member, and one that lists a family without its members
is refused where it is passed, the error saying that the family's contract is not met. None of the five has a value: all
are **static**. A compressor, an archive and an archive writer are called per buffer or per entry, and every member is
the library's or the program's own class, which a function takes whole and calls by name; the class's own method is the
one that runs, a static call, and nothing is made at the call. A compressor is a class of static functions, an empty
aggregate (`compress::zlib{}`), so a function over any of them takes it as a template parameter.

The two families of the formats' streams **imply io's**: a class that lists
[stream_reader](stream_reader.md) is an [io::family::reader](../../io/family/reader.md) and an
[io::family::closer](../../io/family/closer.md) by that line, one that lists [stream_writer](stream_writer.md) an
[io::family::writer](../../io/family/writer.md) and a closer, and each must meet io's contracts too. Code that
keeps a compressed stream whose type it does not know holds it as an [io::reader](../../io/reader/README.md) or an
[io::writer](../../io/writer/README.md), io's values, which are the erasure of these two families; what the tags
add to io's is `reset` and `last_error`.

A **provider**, [mixin::compressor](../mixin/compressor/README.md) ([the mixins of compress](../mixin/README.md)),
is where the compressors' shared code lives: the form of `compress` for text, taken as a `string_view`, over the
class's own compress of bytes. A class derives it and keeps the line that declares its family; the
provider declares nothing. The other four families have no provider: the coding of a stream, the directory of an
archive and how an entry's data is given follow each format.

## The rules

- **One line declares.** A class lists every family of compress it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has the contract's members under the contract's names. The
  line is an alias, not a base: it adds no subobject, changes no size and no layout (a compressor stays an empty
  aggregate, an archive one word), and costs nothing at run time.
- **The static form.** A function over any member takes the full class: a template parameter,
  `template<class C> requires req::declares<C, compress::family::compressor>`, for a compressor;
  `const req::declares<compress::family::archive> auto&` to read an archive;
  `req::declares<compress::family::archive_writer> auto&` to add to an archive or end it, in a thread or a task; and
  `req::declares<compress::family::stream_reader> auto&` (`stream_writer`) where it resets a stream or asks its
  error. A stream read or written as a stream is taken as an [io::reader](../../io/reader/README.md) or an
  [io::writer](../../io/writer/README.md).
- **The cost is the class's.** A call through the family's form is a static call of the class's own method or of
  its provider's, inline where that one is: nothing is made, kept or looked up at the call.
- **No value.** Nothing in the library keeps an archive or a compressor whose type it does not know; a stream it
  keeps so is an `io::reader` or an `io::writer`, whose indirect call, about 2 ns, is noise per buffer.
- **A class of the program.** A class joins a family by the line and the contract's members, with or without the
  provider; every function of the form above takes it then as it takes the library's. A type the program cannot
  change joins through one specialization of `sgcl::family_traits<T>` with its `families` line.
- **A derived class** inherits the line of its base: it is a member where it still meets the contract. A class
  derived from a compressor, from [zip::writer](../zip-writer/README.md) or from
  [sevenzip::writer](../sevenzip-writer/README.md) is one; a class derived from an archive is not, since its
  `open` and `from` give the base's class. The readers and writers of the streams and
  [tar::writer](../tar-writer/README.md) are `final`.
- **A test** checks membership with `static_assert(req::declares<T, compress::family::compressor>)`, and its
  negation for a type outside the family: a class with the methods and no line, a class with the line and a member
  missing.

## Families

The tags of compress, each with its page: the contract as a table, the provider, the members, and the form a
function and a test take.

| Family | Header | Description |
|---|---|---|
| [archive](archive.md) | `family.h` | an archive to read, its directory read when it is opened: `zip::archive`, `sevenzip::archive` |
| [archive_writer](archive_writer.md) | `family.h` | an archive written entry after entry in one shape, `add`, `add_file`, `close` and their task forms, its first error kept: `zip::writer`, `sevenzip::writer`, `tar::writer` |
| [compressor](compressor.md) | `family.h` | a format of one stream with the whole of the data in memory: the ten compressors; the provider `mixin::compressor` |
| [stream_reader](stream_reader.md) | `family.h` | the reader of what a compressed stream decompresses to: the readers of the eleven formats; implies io's `reader` and `closer` |
| [stream_writer](stream_writer.md) | `family.h` | the writer that compresses into another writer: the writers of the eleven formats; implies io's `writer` and `closer` |

## What each class declares

| Class | Declares |
|---|---|
| [brotli](../brotli/README.md), [bzip2](../bzip2/README.md), [flate](../flate/README.md), [gzip](../gzip/README.md), [lz4](../lz4/README.md), [lzma](../lzma/README.md), [snappy](../snappy/README.md), [xz](../xz/README.md), [zlib](../zlib/README.md), [zstd](../zstd/README.md) | `compressor` |
| [sevenzip::archive](../sevenzip-archive/README.md), [zip::archive](../zip-archive/README.md) | `archive` |
| [sevenzip::writer](../sevenzip-writer/README.md), [zip::writer](../zip-writer/README.md) | `archive_writer` |
| [tar::reader](../tar-reader/README.md) | io's `closer` and `reader`: a stream of entries, no archive to read |
| [tar::writer](../tar-writer/README.md) | `archive_writer`, and io's `writer` in its own line (no `closer`: its `close()` is the archive's) |
| the readers of those ten and of [lzw](../lzw-reader/README.md) ([gzip::reader](../gzip-reader/README.md) and the rest) | `stream_reader`, and by it io's `reader` and `closer` |
| the writers of those ten and of [lzw](../lzw-writer/README.md) ([gzip::writer](../gzip-writer/README.md) and the rest) | `stream_writer`, and by it io's `writer` and `closer` |

[error](../error/README.md) declares [sgcl::family::error](../../core/family/error.md), the family of the library's
errors. Of no family of compress, each for its reason: [lzw](../lzw/README.md), whose compress and decompress need
an order of bits and a width of the codes, so it has no form of the data alone; the [levels](../level/README.md),
values of one method.

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [the families of io](../../io/family/README.md): the families the stream tags imply, and io's values
- [the mixins of compress](../mixin/README.md): the provider of the compressors
- [sgcl::compress](../README.md)
- `tests/compress/families.cpp`: every member, the families both ways, every operation through the family's form
