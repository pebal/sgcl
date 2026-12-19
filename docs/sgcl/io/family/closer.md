[sgcl](../../README.md) › [io](../README.md) › [family](README.md)

# sgcl::io::family::closer

```cpp
#include <sgcl/io/family.h>   // or <sgcl/io.h>

namespace sgcl::io::family {
    struct closer;  // close() -> expected<void, error>; async_close() -> task<…> optional
}
```

The family of the streams that close: whatever has `close()`, which releases now what the stream holds and
reports the error a release left to the collector could not ([the rules of io](../README.md#the-rules), rule 3),
and declares the family in one line. It is Go's `io.Closer`. Its members are the streams of the library that hold
something — a descriptor ([file](../file/README.md)), a server's handle ([net::sftp::file](../../net/sftp/file/README.md)),
a trailer still to write (the writers of compress), the last group of an encoder, a stream underneath
([buffered_reader](../buffered_reader/README.md), [io::reader](../reader/README.md)) — and every class of the
program that declares it.

The family has no value of its own: no function of the library takes "any closer" as a value. A stream is closed
through the value that holds it — [io::reader::close](../reader/close.md) and
[io::writer::close](../writer/close.md), as Go's `io.ReadCloser` and `io.WriteCloser` have it, and
[io::stream](../stream/README.md), the conjunction of `reader`, `writer` and `closer` — and a function over any
closer by name takes the full class. The family is dynamic: every operation is called per buffer, record or message,
never per element, and a member may be the program's or kept past the call by code that does not know its type.

## Contract

What a function over `req::declares<io::family::closer> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `close()` | `expected<void, error> close()`; anything convertible to that result; `const` on a handle | what the stream holds released now; nothing, or the error of the release (a write the system deferred, a trailer that could not be written); a second close a no-op or `errc::closed`, as the class says | required | the stream's |
| `async_close()` | `async::task<expected<void, error>> async_close()`, exactly that task type | the same, as a task, for a stream whose close waits (a trailer written to a socket) | optional: the values run `close` on the blocking pool where the class has only `close` | the stream's |

The contract asks for no `noexcept`.

## Implications

`closer` implies nothing: a closer need not read or write (an `io::fs_file` reads at positions), and a reader need
not close. It is implied by [compress::family::stream_reader](../../compress/family/stream_reader.md) and
[compress::family::stream_writer](../../compress/family/stream_writer.md): every reader and writer of a compressed
stream closes.

## Provider

None. No two closes are the same, each is the member's own, and nothing is built over them. Membership is the line
alone.

## Value

None of its own. [io::reader](../reader/README.md) and [io::writer](../writer/README.md) declare `closer` beside
their own family, and close the stream they hold where it is a closer, nothing and success where it is not
([has_close](../reader/has_close.md)); [io::stream](../stream/README.md) is made only of a closer.

## The form of a function

- A function over any closer by name takes the full class, `req::declares<io::family::closer> auto& c`, and
  calls `c.close()`.
- A function that closes a stream it was given as a value calls the value's `close`; `io::reader(f).close()` is
  `f.close()` for a file.
- A test checks membership with `static_assert(req::declares<T, io::family::closer>)`, and its negation for a
  type outside the family: `io::buffer`, `io::follower` (its `close()` returns nothing), a class with `close`
  and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<io::family::closer>;`, beside its other families, and
`close()` returning `expected<void, io::error>`; `async_close()` beside it where the close waits. Only a stream of
bytes whose close gives `io::error` declares it: the archives of zip and 7z, whose close gives `compress::error`,
are members of compress's families, and a mapping, a listener, a session of a client close as themselves.

## Satisfied by

- io: [file](../file/README.md), [fs_file](../fs_file/README.md), [buffered_reader](../buffered_reader/README.md),
  [buffered_writer](../buffered_writer/README.md), [pty](../pty/README.md), [serial_port](../serial_port/README.md),
  [reader](../reader/README.md), [writer](../writer/README.md), [stream](../stream/README.md);
- compress: the writer and the reader of [flate](../../compress/flate-writer/README.md),
  [zlib](../../compress/zlib-writer/README.md), [gzip](../../compress/gzip-writer/README.md),
  [bzip2](../../compress/bzip2-writer/README.md), [lzma](../../compress/lzma-writer/README.md),
  [xz](../../compress/xz-writer/README.md), [lz4](../../compress/lz4-writer/README.md),
  [snappy](../../compress/snappy-writer/README.md), [zstd](../../compress/zstd-writer/README.md),
  [brotli](../../compress/brotli-writer/README.md) and [lzw](../../compress/lzw-writer/README.md), by the
  implication of their families; [tar::reader](../../compress/tar-reader/README.md), by its own line;
- crypto: [age::reader](../../crypto/age-reader/README.md) and [age::writer](../../crypto/age-writer/README.md);
- encoding: the encoders of [base64](../../encoding/base64-encoder/README.md),
  [base32](../../encoding/base32-encoder/README.md), [hex](../../encoding/hex-encoder/README.md),
  [ascii85](../../encoding/ascii85-encoder/README.md) and
  [quoted_printable](../../encoding/quoted_printable-encoder/README.md), and
  [hex::dumper](../../encoding/hex-dumper/README.md);
- net: [connection](../../net/connection/README.md), [sftp::file](../../net/sftp/file/README.md);
- slog: [rotating_file](../../slog/rotating_file/README.md), [audit_file](../../slog/audit_file/README.md);
- a class with the line and `close()` of the contract's shape.

Not by [buffer](../buffer/README.md), [discard_writer](../discard_writer/README.md),
[limit_reader](../limit_reader/README.md), [standard_stream](../standard_stream/README.md) or the decoders of
encoding, which have nothing to close; nor by [follower](../follower/README.md), whose `close()`
returns nothing; nor by [compress::tar::writer](../../compress/tar-writer/README.md), whose `close()` ends the archive
and gives a `compress::error`, as the other writers of an archive do; nor by a class with `close()` and no line.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// Closes any stream that closes, the program's or the library's, and says how it went
void finish(const char* name, req::declares<io::family::closer> auto& stream) {
    if (auto closed = stream.close(); !closed) {
        println("{}: {}", name, closed.error().message());
        return;
    }
    println("{}: closed", name);
}

int main() {
    io::buffer text;
    io::buffered_writer w(text);
    w.write("kept in the block until the close");
    println("{}", text.size());
    finish("buffered_writer", w);
    println("{}", text.size());

    io::buffer gz;
    compress::gzip::writer z(gz);
    z.write("compressed, the trailer written at the close");
    finish("gzip::writer", z);
    println("{}", compress::gzip::decompress(gz.data())->size());

    println("{} {}", req::declares<io::buffered_writer, io::family::closer>,
            req::declares<compress::gzip::writer, io::family::closer>);
    println("{} {}", req::declares<io::buffer, io::family::closer>,
            req::declares<io::follower, io::family::closer>);
}
```

Output:

```text
0
buffered_writer: closed
33
gzip::writer: closed
44
true true
false false
```

## See also

- [The families of io](README.md)
- [io::reader::close](../reader/close.md), [io::writer::close](../writer/close.md),
  [io::stream::close](../stream/close.md): a stream held as a value, closed through it
- [io::file::close](../file/close.md), [compress::gzip::writer::close](../../compress/gzip-writer/close.md): the
  members' own closes
- [reader](reader.md), [writer](writer.md): the families a closer is usually in besides
- [req::declares](../../core/req/declares.md)
