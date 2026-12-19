[sgcl](../../README.md) › [compress](../README.md) › [family](README.md)

# sgcl::compress::family::stream_reader

```cpp
#include <sgcl/compress/family.h>   // or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct stream_reader;  // last_error() const -> optional<error>, reset(const io::reader&);
                           // implies io::family::reader and io::family::closer
}
```

The family of the readers of a compressed stream: whatever reads compressed data from another
[io reader](../../io/reader/README.md), gives what it decompresses to as a stream of io, closes its source at its
close, keeps the whole [error](../error/README.md) of the data, and begins a new stream with the memory it still
holds, and declares the family in one line. Its members are the readers of the eleven formats of one stream:
[flate](../flate-reader/README.md), [zlib](../zlib-reader/README.md), [gzip](../gzip-reader/README.md),
[bzip2](../bzip2-reader/README.md), [lzw](../lzw-reader/README.md), [lzma](../lzma-reader/README.md),
[xz](../xz-reader/README.md), [lz4](../lz4-reader/README.md), [snappy](../snappy-reader/README.md),
[zstd](../zstd-reader/README.md) and [brotli](../brotli-reader/README.md). The family is static: a function over it
takes the full class and calls its operations through its own type.

## Contract

What a function over `req::declares<compress::family::stream_reader> auto&` may call: `reset` on an object it may
change, `last_error` on a `const` one, and, by the implication, io's `read` and `close`.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `last_error()` | `last_error() const`, converting to `optional<compress::error>` | the whole error of the data — its code, the byte of the compressed input where it was found, the source's own error — once a read failed; none before | required | constant |
| `reset(in)` | `reset(const io::reader&)` | a new stream read from `in`, the memory the reader still holds kept, nothing of the old stream carried over, its error cleared; an empty `in` is `std::invalid_argument` | required | the member's: at most the size of its tables |
| `read(buffer)` | `read(span<byte>)`, the caller's memory, converting to `expected<size_t, io::error>`; `async_read` its task's form | io's [reader](../../io/family/reader.md): what the data decompresses to, 0 at its end; a failure of the data is an `io::error` of the [compress category](../compress_category.md) | by the implication, `read` or `async_read`; every member has both | linear in what it gives |
| `close()` | `close()`, converting to `expected<void, io::error>` | io's [closer](../../io/family/closer.md): the source closed | by the implication | the source's |

The contract asks for no `noexcept`.

The forms of io's provider (`read_full`, `read_all`, `copy_to`) and each format's own (gzip's header, zlib's
`dictionary_id`) are each class's, not the family's.

## Implications

`stream_reader` implies [io::family::reader](../../io/family/reader.md) and
[io::family::closer](../../io/family/closer.md): every member is a full reader of io that closes, so a class that
lists the compress tag alone is a member of both and must meet their contracts too. A class that lists io's two
alone is a stream of io and no compressed stream.

## Provider

None. The members share io's provider, [io::mixin::reader](../../io/mixin/reader/README.md), for the
forms of a reader, and each decodes in the way of its format.

No member tells io that it reads from a stream with `async_read` alone, as io's wrappers do
([io::mixin::reader](../../io/mixin/reader/README.md#how-it-works)): `read_full`, `read_all` and `copy_to` on a member
loop over its `read` on the calling thread, linear in the stream, and the stream underneath is never given
`read_full`'s part of up to 1 MB through them. Over such a stream a member's `read` refills its input by the stream's
`async_read` on the reader's own managed memory, one task waited for on the calling thread a refill and no block a
refill ([gzip::reader::read](../gzip-reader/read.md#how-it-works)), so a stream that is read mostly outside tasks
gives a `read` of its own.

## Value

None. [io::reader](../../io/reader/README.md) is the erasure of the family. Code that reads a compressed stream whose
format it does not know, or keeps one past a call, holds it as an `io::reader`, made of the reader itself, a handle
whose state it binds; nothing in the library asks for `reset` or `last_error` of a stream it does not know.

## The form of a function

- A function over any reader of a compressed stream takes the full class,
  `req::declares<compress::family::stream_reader> auto& r`, where it resets the stream or asks its error, and calls
  `r.read(buffer)`, `r.last_error()`: the class's own members run, and nothing is made at the call. A function
  that only reads takes an [io::reader](../../io/reader/README.md), as it takes any other stream.
- A test checks membership with `static_assert(req::declares<T, compress::family::stream_reader>)`, and its
  negation for a type outside the family: [tar::reader](../tar-reader/README.md), an
  [io::reader](../../io/reader/README.md), an [io::buffered_reader](../../io/buffered_reader/README.md), a class
  of the program with io's line alone.

## A class of the program

A class joins by the line, `using families = sgcl::families<compress::family::stream_reader>;`, the two members of
the contract and io's `read` and `close`; every function of the form above takes it then, and so does an
`io::reader` made from a `tracked_ptr` of it. A class with the line and no `read` is a member of this family and no
reader of io: an `io::reader` is not made from it.

## Satisfied by

- the readers of the eleven formats above;
- a class with the line, the two members and io's `read` and `close`.

Not by [tar::reader](../tar-reader/README.md), a reader of entries; nor by an [io::reader](../../io/reader/README.md)
or an `io::buffered_reader`; nor by a class with io's line alone. The readers of the module are `final`.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any decompressing reader: the bytes it gives, and the error of the data when there is one
void drain(req::declares<compress::family::stream_reader> auto& r) {
    vector<byte> block(4096);
    size_t total = 0;
    for (;;) {
        auto n = r.read(block);
        if (!n) {
            println("{}", r.last_error()->message());
            return;
        }
        if (*n == 0) {
            break;
        }
        total += *n;
    }
    println("{} bytes", total);
}

int main() {
    auto packed = compress::zstd::compress(string("x").repeat(5000));
    io::buffer whole(packed);
    compress::zstd::reader r(whole);
    drain(r);
    packed.pop_back();  // cut short
    r.reset(io::buffer(packed));
    drain(r);
    println("{}", req::declares<compress::tar::reader, compress::family::stream_reader>);
}
```

Output:

```text
5000 bytes
offset 14: zstd: unexpected end at the content checksum
false
```

A class of the program with the compress line alone is a reader of io by the implication:

```cpp
#include <sgcl/compress.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// The program's format: every byte of the source flipped
struct unflip {
    using families = sgcl::families<compress::family::stream_reader>;
    explicit unflip(const io::reader& source) : in(source) {}
    expected<size_t, io::error> read(span<byte> out) {
        auto n = in.read(out);
        if (!n) {
            error = compress::error(n.error(), 0);
            return n;
        }
        for (size_t i : range(*n)) {
            out[i] = ~out[i];
        }
        return n;
    }
    expected<void, io::error> close() { return in.close(); }
    const optional<compress::error>& last_error() const noexcept { return error; }
    void reset(const io::reader& source) {
        in = source;
        error = nullopt;
    }
    io::reader in;
    optional<compress::error> error;
};

int main() {
    slice<const byte> text(string("read through io::reader"));
    vector<byte> flipped(text.begin(), text.end());
    for (byte& b : flipped) {
        b = ~b;
    }
    tracked_ptr r = make_tracked<unflip>(io::reader(io::buffer(flipped)));
    println("{}", *io::read_all_text(r));
    println("{} {}", req::declares<unflip, io::family::reader>,
            req::declares<unflip, io::family::closer>);
}
```

Output:

```text
read through io::reader
true true
```

## See also

- [The families of compress](README.md)
- [stream_writer](stream_writer.md): the other way
- [io::family::reader](../../io/family/reader.md), [io::family::closer](../../io/family/closer.md): the families
  it implies; [io::reader](../../io/reader/README.md): any reader of io, held
- [req::declares](../../core/req/declares.md)
