[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::copy_from, async_copy_from

```cpp
expected<size_t, error> copy_from(const reader& r) const;                // (1)
async::task<expected<size_t, error>> async_copy_from(reader r) const;    // (2)
```

Writes everything the stream `r` gives, from its position to its end, to this stream: [io::copy(s, r)](../copy.md)
with this stream as the destination, through one block of 32 KB or in one call where one of the two has a way of
its own (an [io::buffer](../buffer/README.md) as `r` hands over what it holds in one write).

1. Copies on the calling thread.
2. The same for a task, which holds the value of `r` and a copy of this value for its life.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the stream to read, to its end, as a value: a handle, a `tracked_ptr`, a temporary, a callable |

## Return value

The number of bytes copied, or the first error of a read or a write, as the stream gave it; what was written before
it stays written.

## Complexity

Linear in the number of bytes copied.

## Exceptions

- (1–2) `std::logic_error` when the value or `r` is empty (default-constructed), the value's first; (2) throws it at
  the call, before a task is made.
- (1) What `r`'s `read` and the class's `write` throw.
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
    io::file f = io::open("from.bin", rw).value();
    io::stream s = f;
    s.copy_from(io::buffer("head, "));
    auto n = s.async_copy_from(io::buffer("tail")).wait();
    f.rewind();
    println("{} {}", *n, s.read_all_text().value());
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
4 head, tail
```

## See also

- [io::copy](../copy.md): the same over any two streams
- [copy_to](copy_to.md): the same from the reader's side
- [sgcl::io::stream](README.md)
