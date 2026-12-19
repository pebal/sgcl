[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::copy_to, async_copy_to

```cpp
expected<size_t, error> copy_to(const writer& w) const;                // (1)
async::task<expected<size_t, error>> async_copy_to(writer w) const;    // (2)
```

Copies the stream from its position to its end into `w`: [io::copy(w, s)](../copy.md) with this stream as the
source, through one block of 32 KB or in one call where one of the two has a way of its own.

1. Copies on the calling thread.
2. The same for a task, which holds the value of `w` and a copy of this value for its life: their owners keep both
   streams.

## Parameters

| Parameter | Description |
|---|---|
| `w` | the stream to write to, as a value: a handle, a `tracked_ptr`, a temporary, a callable, `io::stdout` |

## Return value

The number of bytes copied, or the first error of a read or a write, as the stream gave it; what was written before
it stays written.

## Complexity

Linear in the number of bytes copied.

## Exceptions

- (1–2) `std::logic_error` when the value or `w` is empty (default-constructed), the value's first; (2) throws it at
  the call, before a task is made.
- (1) What the class's `read` and `w`'s `write` throw.
- (2) What a read or a write throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("copy.bin", rw).value();
    f.write("to the standard output\n");
    f.rewind();
    io::stream s = f;
    println("{} bytes", *s.copy_to(io::stdout));
    f.rewind();
    io::buffer out;
    s.async_copy_to(out).wait();
    print("{}", out.text());
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
to the standard output
23 bytes
to the standard output
```

## See also

- [io::copy](../copy.md): the same over any two streams, and the ways of their own
- [copy_from](copy_from.md): the same from the writer's side
- [sgcl::io::stream](README.md)
