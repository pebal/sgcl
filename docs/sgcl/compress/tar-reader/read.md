[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [reader](README.md)

# sgcl::compress::tar::reader::read, async_read

```cpp
expected<size_t, io::error> read(span<byte> out) const;                        // (1)
async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;    // (2)
```

Reads the current entry's data into `out`: exactly the entry's size in all, then 0. Before the first entry and
after the last it gives 0. Data that ends inside the entry is the error of the read that reaches it.

1. Blocks the calling thread for the reads of `in`.
2. Returns a task that does the same and gives the worker back while `in` reads. The bytes go into `out` when the
   task runs: the buffer lives until the task is done.

## How it works

A read hands out what the reader's buffer holds of the entry's data, and past it (1) gives `out` itself to the
`read` of `in`, the data read straight into the caller's memory, at most the rest of the entry. Over a stream that
has `async_read` alone, or one of io's wrappers over such a stream, (1) does not give the caller's memory on, which
would take io's [bounce](../../io/reader/read.md#how-it-works), a managed block of the request for every piece the
stream gives: the reader fills its own buffer, 32 KB of managed memory made once for the archive, by the stream's
`async_read`, waits for the task on the calling thread, and copies the data out of the buffer, one copy, as the
bounce copies, and no block a read. The reader does not tell io that it reads from such a stream, so
[read_full](../../io/mixin/reader/read_full.md), [read_all](../../io/mixin/reader/read_all.md) and
[copy_to](../../io/mixin/reader/copy_to.md) on it loop over this read on the calling thread, linear in the entry.
Either way a read of a span larger than the rest of the entry gives the rest, and the next gives 0; an archive that
ends within the data fails with `errc::unexpected_end`, kept in [last_error](last_error.md).

## Parameters

| Parameter | Description |
|---|---|
| `out` | the buffer the data goes into: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes put into `out`, 0 at the end of the entry, or an error: an `io::error` of the
[compress category](../compress_category.md) naming the entry (the whole [error](../error/README.md) is in
[last_error](last_error.md)), or the error of `in` as it came.

## Complexity

Linear in the bytes read.

## Exceptions

- (1–2) `std::logic_error` when the reader is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `read` of `in` throws; the errors of the stream and of the archive are returned.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    w.write_header({.name = "notes.txt", .size = 19});
    w.write("one\ntwo\nthree\nfour\n");
    if (auto done = w.close(); !done) println("{}", done.error().message());

    compress::tar::reader r(archive);
    r.next();
    io::buffered_reader lines(r);  // the lines of the entry
    for (auto line : lines.lines()) {
        println("[{}]", line);
    }
}
```

Output:

```text
[one]
[two]
[three]
[four]
```

## See also

- [next](next.md)
- [sgcl::compress::tar::reader](README.md)
