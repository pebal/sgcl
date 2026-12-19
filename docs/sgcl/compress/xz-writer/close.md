[sgcl](../../README.md) › [compress](../README.md) › [xz](../xz/README.md) › [writer](README.md)

# sgcl::compress::xz::writer::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

Ends the stream: codes what is left in the window and writes the rest of the data, the block's check, the index and
the footer to `out`, and leaves `out` open; the program closes `out` itself. A writer closed is
[is_closed](is_closed.md), and a write after it is `io::errc::closed`. A second close after a close that succeeded
does nothing and succeeds. The writer lets go of its encoder and its buffers here, as at its first error; a
[reset](reset.md) gives it a new stream. The close gives the first error the writer gave, of any write before it, and
writes nothing then.

1. Blocks the calling thread for the work and the writes of `out`.
2. Returns a task that does the same in portions of 64 KB with a yield between them.

## Parameters

None.

## Return value

Nothing, or the writer's first error: a failure of `out`, options out of range, a write after a close.

## Complexity

Linear in what the window holds.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws; the errors of the stream and of the format are returned.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer sink;
    compress::xz::writer w(sink);
    w.write("hello, hello, hello");
    auto done = w.close();
    println("{} {} {} bytes", done.has_value(), w.is_closed(), sink.size());
    println("{}", w.write("more").error().message());
}
```

Output:

```text
true true 72 bytes
write xz: stream closed
```

## See also

- [last_error](last_error.md): the error the close gives
- [sgcl::compress::xz::writer](README.md)
