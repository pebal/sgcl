[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::write, async_write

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

Writes to the stream: [io::writer::write](../writer/write.md) of the writer half, in every form it has. Each is
`const`, as a call through a pointer is.

- (1–2) `data`, all of it, or an error that says how far it got, as Go's `Write`.
- (3–4) A text, from where it lies, no string made: a [string](../../core/string/README.md), a text slice (a line
  of a [buffered_reader](../buffered_reader/README.md), a piece of a string), a literal or a character array up
  to its first NUL and never past its end, a C string, a `std::string_view`, a `std::string`. They take part only
  for text.
- (5–6) One byte.
- (1, 3, 5) Write on the calling thread, from the caller's memory, of which nothing is kept once the call returns;
  for a class that has only `async_write`, the bytes are copied into a managed block of their size, one block and
  one copy a call ([io::writer::write](../writer/write.md#how-it-works)), and its task is spawned on the block and
  waited for here.
- (2, 4, 6) Return a task that writes; for a class that has only `write`, the task runs it on the
  [blocking pool](../../async/spawn_blocking.md), from `data` as it lies. The task keeps what it writes for its
  life: `data`, a string or a text slice by its owner, any other text (4) copied on entry, the byte (6) in the
  frame.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to write: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |
| `text` | the text to write |
| `b` | the byte to write |

## Return value

The number of bytes written, all of them, or the stream's error.

## Complexity

That of the class's write; for a half the value made, a task spawned and waited for, or a job on the blocking
pool; (4) a copy of a text without an owner.

## Exceptions

- (1–6) `std::logic_error` when the value is empty (default-constructed); (2, 4, 6) throw it at the call, before a
  task is made, (4) before its text is copied.
- (1, 3, 5) What the class's own `write` throws; for a class that has only `async_write`, what its task throws,
  rethrown by the wait.
- (4) What the copy of a text without an owner throws.
- (2, 4, 6) The task's own exceptions are the task's: its `co_await` rethrows them.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

async::task<size_t> send(io::stream out) {
    auto a = co_await out.async_write("a literal\n");  // copied on entry: the task keeps it
    auto b = co_await out.async_write(byte('!'));
    co_return *a + *b;
}

int main() {
    io::file f = io::open("write.bin", rw).value();
    io::stream s = f;
    vector<byte> data = {byte('o'), byte('k')};
    s.write(data);
    s.write(string(", a string"));
    s.write(byte('\n'));
    println("{}", async::run(send(s)));
    f.rewind();
    print("{}", s.read_all_text().value());
    println();
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
11
ok, a string
a literal
!
```

## See also

- [io::writer::write](../writer/write.md): the same forms on a writer
- [has_write](has_write.md), [has_async_write](has_async_write.md): which half is the class's own
- [sgcl::io::stream](README.md)
