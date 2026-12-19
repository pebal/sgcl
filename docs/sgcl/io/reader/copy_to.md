[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::copy_to, async_copy_to

```cpp
expected<size_t, error> copy_to(const writer& w) const;                // (1)
async::task<expected<size_t, error>> async_copy_to(writer w) const;    // (2)
```

Copies the stream from its position to its end into `w`: [io::copy(w, r)](../copy.md) with this reader as the
source, through one block of 32 KB or in one call where one of the two has a way of its own (an
[io::buffer](../buffer/README.md) as the source hands over what it holds in one write). Both are `const`, as a
call through a pointer is.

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

- (1–2) `std::logic_error` when the reader or `w` is empty (default-constructed), the reader's first; (2) throws it
  at the call, before a task is made.
- (1) What the stream's `read` and `w`'s `write` throw.
- (2) What a read or a write throws is the task's: its `co_await` rethrows it.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::reader source = io::buffer("to the standard output\n");
    auto n = source.copy_to(io::stdout);
    println("{} bytes", *n);

    io::buffer out;
    io::reader(io::buffer("into a buffer")).async_copy_to(out).wait();
    println("{}", out.text());
}
```

Output:

```text
to the standard output
23 bytes
into a buffer
```

## See also

- [io::copy](../copy.md): the same over any two streams, and the ways of their own
- [writer::copy_from](../writer/copy_from.md): the same from the writer's side
- [sgcl::io::reader](README.md)
