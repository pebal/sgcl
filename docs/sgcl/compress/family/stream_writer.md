[sgcl](../../README.md) › [compress](../README.md) › [family](README.md)

# sgcl::compress::family::stream_writer

```cpp
#include <sgcl/compress/family.h>   // or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct stream_writer;  // last_error() const -> optional<io::error>, is_closed() const -> bool,
                           // reset(const io::writer&);
                           // implies io::family::writer and io::family::closer
}
```

The family of the writers of a compressed stream: whatever compresses what is written to it into another
[io writer](../../io/writer/README.md), ends the stream at its close and leaves its output open, keeps its first
error, and begins a new stream with the memory it still holds, and declares the family in one line. Its members are
the writers of the eleven formats of one stream: [flate](../flate-writer/README.md), [zlib](../zlib-writer/README.md),
[gzip](../gzip-writer/README.md), [bzip2](../bzip2-writer/README.md), [lzw](../lzw-writer/README.md),
[lzma](../lzma-writer/README.md), [xz](../xz-writer/README.md), [lz4](../lz4-writer/README.md),
[snappy](../snappy-writer/README.md), [zstd](../zstd-writer/README.md) and [brotli](../brotli-writer/README.md). The
family is static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<compress::family::stream_writer> auto&` may call: `reset` on an object it may
change, `last_error` and `is_closed` on a `const` one, and, by the implication, io's `write` and `close`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `last_error()` | `last_error() const`, converting to `optional<io::error>` | the first error the writer gave, kept: what every write and `close` after it gives; none while nothing failed | required | constant |
| `is_closed()` | `is_closed() const`, exactly `bool` | whether the stream was ended | required | constant |
| `reset(out)` | `reset(const io::writer&)` | a new stream into `out`, with the same settings, the memory the writer still holds kept, nothing of the old stream carried over, its error cleared; an empty `out` is `std::invalid_argument` | required | the member's: at most the size of its tables |
| `write(data)` | `write(span<const byte>)`, the caller's memory, converting to `expected<size_t, io::error>`; `async_write` its task's form | io's [writer](../../io/family/writer.md): all of the data compressed into the output as the format's blocks fill | by the implication, `write` or `async_write`; every member has both | linear in the data |
| `close()` | `close()`, converting to `expected<void, io::error>` | io's [closer](../../io/family/closer.md): the stream ended, its trailer written, the output left open | by the implication | the last block's |

The contract asks for no `noexcept`.

`flush`, which lzma, xz and lzw do not have, the forms of io's provider and each format's options are each class's,
not the family's.

## Implications

`stream_writer` implies [io::family::writer](../../io/family/writer.md) and
[io::family::closer](../../io/family/closer.md): every member is a full writer of io that closes, so a class that
lists the compress tag alone is a member of both and must meet their contracts too. A class that lists io's two
alone is a stream of io and no compressed stream.

## Provider

None. The members share io's provider, [io::mixin::writer](../../io/mixin/writer/README.md), for the
forms of a writer, and each encodes in the way of its format.

## Value

None. [io::writer](../../io/writer/README.md) is the erasure of the family. Code that writes a compressed stream whose
format it chose at run time, or keeps one past a call, holds it as an `io::writer`, made of the writer itself, a
handle whose state it binds; nothing in the library asks for `reset` or `last_error` of a stream it does not know.

## The form of a function

- A function over any writer of a compressed stream takes the full class,
  `req::declares<compress::family::stream_writer> auto& w`, where it resets the stream or asks its state, and calls
  `w.write(data)`, `w.close()`, `w.reset(out)`: the class's own members run, and nothing is made at the call. A
  function that only writes takes an [io::writer](../../io/writer/README.md), as it takes any other stream.
- A test checks membership with `static_assert(req::declares<T, compress::family::stream_writer>)`, and its
  negation for a type outside the family: the writers of an archive ([tar::writer](../tar-writer/README.md),
  `zip::writer`), an [io::writer](../../io/writer/README.md), an `io::buffered_writer`, a class of the program with
  io's line alone.

## A class of the program

A class joins by the line, `using families = sgcl::families<compress::family::stream_writer>;`, the three members of
the contract and io's `write` and `close`; every function of the form above takes it then, and so does an
`io::writer` made from a `tracked_ptr` of it.

## Satisfied by

- the writers of the eleven formats above;
- a class with the line, the three members and io's `write` and `close`.

Not by the [writers of an archive](archive_writer.md) ([tar::writer](../tar-writer/README.md), `zip::writer`,
`sevenzip::writer`); nor by an [io::writer](../../io/writer/README.md) or an `io::buffered_writer`; nor by a class
with io's line alone. The writers of the module are `final`.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any compressing writer: one stream into each output, the memory of the first kept
void twice(req::declares<compress::family::stream_writer> auto& w, const io::writer& second) {
    w.write("first");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("closed: {}", w.is_closed());
    w.reset(second);
    w.write("second");
    if (auto done = w.close(); !done) println("{}", done.error().message());
}

int main() {
    io::buffer one;
    io::buffer two;
    compress::brotli::writer w(one);
    twice(w, two);
    println("{} {}", string(slice<const byte>(*compress::brotli::decompress(one.data()))),
            string(slice<const byte>(*compress::brotli::decompress(two.data()))));
    println("{} {}", req::declares<compress::brotli::writer, io::family::closer>,
            req::declares<compress::zip::writer, compress::family::stream_writer>);
}
```

Output:

```text
closed: true
first second
true false
```

## See also

- [The families of compress](README.md)
- [stream_reader](stream_reader.md): the other way
- [io::family::writer](../../io/family/writer.md), [io::family::closer](../../io/family/closer.md): the families
  it implies; [io::writer](../../io/writer/README.md): any writer of io, held
- [req::declares](../../core/req/declares.md)
