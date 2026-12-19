[sgcl](../../README.md) › [io](../README.md) › [buffered_reader](README.md)

# sgcl::io::buffered_reader::close, async_close

```cpp
expected<void, error> close() const;                       // (1)
async::task<expected<void, error>> async_close() const;    // (2)
```

Drops what the block holds and closes the stream underneath, when it has a close (a [file](../file/README.md), a
connection), as [buffered_writer::close](../buffered_writer/close.md) closes its writer; a stream with none (a
`buffer`) has nothing to close, and the close succeeds. A read after it is the stream's: a closed file answers it
with `errc::closed`.

1. Closes on the calling thread: the stream's `close`, or its `async_close` waited for when it has only that.
2. The same for a task: the stream's `async_close`, or its `close` on the blocking pool when it has only that, as
   [io::reader](../reader/README.md) closes it.

## Parameters

None.

## Return value

Nothing, or the error of the stream's close, as it gave it.

## Complexity

Constant: the close of the stream.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task is made.
- (1–2) What the close of the stream underneath throws: nothing for a stream of the library's, whose close fails
  through the result; for one of the program's, what its own `close` or `async_close` throws, (2) where that
  `async_close` throws it — at the call or in its task. The stream underneath is never empty: the
  [constructor](buffered_reader.md) refuses an empty one.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("close.txt", "first\nsecond\n");
    io::buffered_reader in(*io::open("close.txt"));
    println("{}", **in.read_line());
    println("{}", bool(in.close()));

    auto after = in.read_line();
    println("{}", after.error().message());
}
```

Output:

```text
first
true
read close.txt: stream closed
```

## See also

- [underlying](underlying.md): the stream it closes
- [buffered_writer::close](../buffered_writer/close.md): the writer's, which flushes first
- [sgcl::io::buffered_reader](README.md)
