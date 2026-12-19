[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::read, async_read

```cpp
expected<size_t, error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const;    // (2)
```

Reads bytes of the stream into `buffer`, at most `buffer.size()`: [io::reader::read](../reader/read.md) of the
reader half. Both are `const`, as a call through a pointer is.

1. Reads on the calling thread. For a class that has only `async_read`, its task is spawned and waited for here.
2. Returns a task that reads. For a class that has only `read`, the task runs it on the
   [blocking pool](../../async/spawn_blocking.md), into `buffer` as it lies, which the slice's owner keeps alive.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes read, from 1 to `buffer.size()`; 0 at the end of the stream, which is not an error. Or the
stream's error.

## Complexity

That of the class's read; for a half the value made, a task spawned and waited for (1), or a job on the blocking
pool (2).

## Exceptions

- (1–2) `std::logic_error` when the value is empty (default-constructed); (2) throws it at the call, before a task is
  made.
- (1) What the class's own `read` throws; for a class that has only `async_read`, what its task throws, rethrown by
  the wait.
- (2) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

async::task<size_t> total(io::stream in) {
    vector<byte> block(4);
    size_t sum = 0;
    while (true) {
        auto n = co_await in.async_read(block);
        if (!n || *n == 0) {
            co_return sum;
        }
        sum += *n;
    }
}

int main() {
    io::file f = io::open("read.bin", rw).value();
    f.write("abcdefghij");
    f.rewind();
    io::stream s = f;
    vector<byte> block(4);
    auto n = s.read(block);
    println("{} bytes, the first '{}'", *n, char(block[0]));
    println("{} bytes after them", async::run(total(s)));
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
4 bytes, the first 'a'
6 bytes after them
```

## See also

- [read_full](read_full.md), [read_all](read_all.md): the derived reads
- [has_read](has_read.md), [has_async_read](has_async_read.md): which half is the class's own
- [sgcl::io::stream](README.md)
