[sgcl](../../README.md) › [io](../README.md) › [writer](README.md)

# sgcl::io::writer::write, async_write

```cpp
expected<size_t, error> write(span<const byte> data) const;                               // (1)
async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const;    // (2)
template<class D>
expected<size_t, error> write(const D& text) const;                                       // (3)
template<class D>
async::task<expected<size_t, error>> async_write(const D& text) const;                    // (4)
template<std::same_as<byte> B>
expected<size_t, error> write(B b) const;                                                 // (5)
template<std::same_as<byte> B>
async::task<expected<size_t, error>> async_write(B b) const;                              // (6)
```

Writes to the stream: all of it, or an error that says how far it got, as Go's `Write`. The forms are those of
[io::write](../write.md); each is `const`, as a call through a pointer is: the writer is not what a write changes.

- (1–2) `data`, the bytes: the stream's own `write`, called through the table.
- (3–4) A text, from where it lies, no string made: a [string](../../core/string/README.md), a text slice (a line
  of a [buffered_reader](../buffered_reader/README.md), a piece of a string), a literal or a character array up
  to its first NUL and never past its end, a C string (`const char*` or `char*`, to its NUL; a null pointer does
  not compile), a `std::string_view`, a `std::string`. They take part only for text.
- (5–6) One byte; templates that take exactly a `byte`.
- (1, 3, 5) Write on the calling thread, from the caller's memory, of which nothing is kept once the call returns.
  For a stream that has only `async_write`, the bytes are copied into a managed block of their size, its task is
  spawned on the block and waited for here.
- (2, 4, 6) Return a task that writes. For a stream that has only `write`, the task runs it on the
  [blocking pool](../../async/spawn_blocking.md), from `data` as it lies. The task keeps what it writes for its
  life: `data`, a string or a text slice by its owner, any other text (4) copied into a managed object on entry,
  before the task starts, the byte (6) in the frame.

## How it works

A stream's own half is one indirect call through the table, about 2 ns beside the write. The half the writer makes
costs more. A write (1, 3, 5) to a stream with only `async_write` copies the bytes into a managed block of their
size — 8 KB, 32 KB, or a block of their own size past that, never cut, so that a writer of messages sends one
message — spawns the task on it and waits on the calling thread: one block and one copy a call, since the task may
outlive the caller's frame and the caller's memory is never handed to it. A write (2, 4, 6) to a stream with only
`write` holds a thread of the blocking pool for the length of the write.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to write: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `text` | the text to write |
| `b` | the byte to write |

## Return value

The number of bytes written, all of them, or the stream's error.

## Complexity

That of the stream's write; for a half the writer made, a task spawned and waited for, or a job on the blocking
pool; (4) a copy of a text without an owner.

## Exceptions

- (1–6) `std::logic_error` when the writer is empty (default-constructed); (2, 4, 6) throw it at the call, before a
  task is made, (4) before its text is copied.
- (1, 3, 5) What the stream's own `write` throws; for a stream that has only `async_write`, what its task throws,
  rethrown by the wait.
- (4) What the copy of a text without an owner throws.
- (2, 4, 6) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<void> report(io::writer out, vector<byte> data) {
    auto n = co_await out.async_write(data);
    println(" ({} bytes from a task)", *n);
    co_await out.async_write("a literal, copied on entry");  // the task keeps it
    co_await out.async_write(byte('\n'));
}

int main() {
    io::writer out = io::stdout;
    vector<byte> data = {byte('o'), byte('k')};
    auto n = out.write(data);
    println(" ({} bytes)", *n);
    out.write(string("a string, "));
    out.write("a literal\n");

    async::run(report(out, data));

    io::writer blocking = [](span<const byte> d) { print("{} bytes on the pool\n", d.size()); };
    async::run(report(blocking, data));
}
```

Output:

```text
ok (2 bytes)
a string, a literal
ok (2 bytes from a task)
a literal, copied on entry
2 bytes on the pool
 (2 bytes from a task)
26 bytes on the pool
1 bytes on the pool
```

## See also

- [io::write](../write.md): the same forms over any writer by name
- [has_write](has_write.md), [has_async_write](has_async_write.md): which half is the stream's own
- [sgcl::io::writer](README.md)
