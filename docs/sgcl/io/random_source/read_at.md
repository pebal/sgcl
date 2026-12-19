[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::read_at, async_read_at

```cpp
expected<size_t, error> read_at(span<byte> buffer, uint64_t offset) const;       // (1)
async::task<expected<size_t, error>> async_read_at(const slice<byte>& buffer,    // (2)
                                                   uint64_t offset) const;
```

Reads at most `buffer.size()` bytes of the source from `offset`, counted from its first byte, into `buffer`, the
source's own position untouched: `pread`, Go's `ReadAt`. Both are `const`, as a call through a pointer is.

1. The class's own `read_at`, on the calling thread.
2. Returns a task: the class's own `async_read_at` where it has one; else its `read_at` on the
   [blocking pool](../../async/spawn_blocking.md), the value copied into the job so the source lives while it
   runs, and `buffer` read into as it lies, its owner held by the slice.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `offset` | the position of the first byte read, from the start of the source |

## Return value

The number of bytes read, from 1 to `buffer.size()`; 0 at the end of the source, which is not an error. Or the
source's error.

## Complexity

That of the class's read; (2) of a class without `async_read_at`, a job on the blocking pool.

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) What the class's own `read_at` throws.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("at.bin", rw).value();
    f.write("0123456789");
    io::random_source src = f;
    vector<byte> four(4);
    println("{} {}", *src.read_at(four, 3), string(four));
    println("{} {}", *src.async_read_at(four, 8).wait(), string(four.as_slice(0, 2)));
    println("{} {}", *src.read_at(four, 10), *f.tell());  // the end; the file's position untouched
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
4 3456
2 89
0 10
```

## See also

- [stream_size](stream_size.md): the size, which bounds the offsets
- [has_async_read_at](has_async_read_at.md): whether the task's form is the class's own
- [file::read_at](../file/read_at.md): a file's own
- [sgcl::io::random_source](README.md)
