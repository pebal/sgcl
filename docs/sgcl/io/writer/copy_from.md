[sgcl](../../README.md) › [io](../README.md) › [writer](README.md)

# sgcl::io::writer::copy_from, async_copy_from

```cpp
expected<size_t, error> copy_from(const reader& r) const;                // (1)
async::task<expected<size_t, error>> async_copy_from(reader r) const;    // (2)
```

Writes everything the stream `r` gives, from its position to its end, to this stream: [io::copy(w, r)](../copy.md)
with this writer as the destination, through one block of 32 KB or in one call where one of the two has a way of
its own (an [io::buffer](../buffer/README.md) as `r` hands over what it holds in one write; a class with a
`read_from` of its own takes the reader itself). Both are `const`, as a call through a pointer is.

1. Copies on the calling thread.
2. The same for a task, which holds the value of `r` and a copy of this value for its life: their owners keep both
   streams.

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

- (1–2) `std::logic_error` when the writer or `r` is empty (default-constructed), the writer's first; (2) throws it
  at the call, before a task is made.
- (1) What `r`'s `read` and the stream's `write` throw.
- (2) What a read or a write throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer kept;
    io::writer out = kept;
    out.write("head, ");
    out.copy_from(io::buffer("body, "));
    auto n = out.async_copy_from(io::buffer("tail")).wait();
    println("{} {}", *n, kept.text());
}
```

Output:

```text
4 head, body, tail
```

## See also

- [io::copy](../copy.md): the same over any two streams, and the ways of their own
- [reader::copy_to](../reader/copy_to.md): the same from the reader's side
- [sgcl::io::writer](README.md)
