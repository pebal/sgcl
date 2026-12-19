[sgcl](../../README.md) › [slog](../README.md) › [rotating_file](README.md)

# sgcl::slog::rotating_file::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                              // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const    // (2)
    noexcept;
```

Appends `data` to the file by one `write`, with no lock. A write that would take the file past `max_size` (a file not
empty), or that comes after the cron's next time, rotates the file first; when that rotation fails, `data` goes to the
file the write had and the failure is said once on stderr. The primitive of io's writer: the writes of text and of a
byte of [mixin::writer](../../io/mixin/writer/write.md), brought back beside these, end in (1), their async forms in
(2), and so do a logger's lines.

1. Writes on the calling thread, straight from `data`: any memory (a stack array, a `std::vector`), no owner
   asked, no copy, and nothing of it kept after the call.
2. The same for a task: the write runs on the blocking pool, since it may rotate (a rename, an open). The job holds a
   handle of the file and the data, a slice that keeps its owner (a `string`, a `vector`) alive, so the caller's
   handles may go before the task is done.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes, a line of a log as a rule: (1) a span of any memory, (2) a slice |

## Return value

The bytes written, or the `io::error` of the write; `errc::closed` after [close](close.md). The error of a rotation
is not returned here: the data is written all the same.

## Complexity

One system call; a rotation a rename and an open more. (2) adds a hand-over to the blocking pool and back.

## Exceptions

- (1) None. A rotation whose gzip and removal cannot be started on the blocking pool leaves them to the next rotation
  ([rotating_file](README.md#rules)).
- (2) `std::system_error` when the blocking pool has no thread and cannot start one: the task's `co_await` (or
  `wait()`) rethrows it, and nothing is written.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::rotating_file out = slog::rotating_file::open("app.log", {.max_size = 10, .keep = 0});
    out.write("12345678\n");
    out.write("abc\n");  // would pass 10 bytes: rotated first
    println("{}", out.size());
    out.async_write("de\n").wait();  // on the blocking pool
    println("{}", out.size());
}
```

Output:

```text
4
7
```

## See also

- [mixin::writer::write](../../io/mixin/writer/write.md): text and one byte
- [rotate](rotate.md)
- [sgcl::slog::rotating_file](README.md)
