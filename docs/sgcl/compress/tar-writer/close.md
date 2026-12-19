[sgcl](../../README.md) › [compress](../README.md) › [tar](../tar.md) › [writer](README.md)

# sgcl::compress::tar::writer::close, async_close

```cpp
expected<void, error> close() const;                       // (1)
async::task<expected<void, error>> async_close() const;    // (2)
```

Ends the archive: pads the last entry's data to its block and writes two blocks of zeros, and leaves `out` open; the
program closes `out` itself (a gzip writer under it, then its file). A close before the last entry's data is whole is
`errc::invalid_argument`. The writer lets go of the names it wrote and its buffer here, as at its first error. A
second close after a close that succeeded does nothing; after an error kept, every close gives it and writes nothing.
The result is the archive's [error](../error/README.md), as zip's and 7z's `close` give it
([the writers of an archive](../family/archive_writer.md)); a failure of `out` is in it as its
[io_error](../error/io_error.md). An [io::writer](../../io/writer/README.md) made of the writer closes the archive in
the same way and gives the error in io's type.

1. Blocks the calling thread for the write of `out`.
2. Returns a task that does the same and gives the worker back while `out` writes.

## Parameters

None.

## Return value

Nothing, or the writer's first [error](../error/README.md): the last entry's data not whole
(`errc::invalid_argument`), a failure of `out` (`errc::io`, the stream's error in `io_error()`), or any error kept
from before.

## Complexity

Constant.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws; the errors of `out` and of the archive are returned.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::tar::writer w(archive);
    w.write_header({.name = "a.txt", .size = 3});
    w.write("ab");
    println("{}", w.close().error().message());  // one byte short
}
```

Output:

```text
tar: entry a.txt: 1 bytes of its data not written
```

## See also

- [last_error](last_error.md)
- [sgcl::compress::tar::writer](README.md)
