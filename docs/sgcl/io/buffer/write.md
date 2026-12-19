[sgcl](../../README.md) › [io](../README.md) › [buffer](README.md)

# sgcl::io::buffer::write, async_write

```cpp
expected<size_t, error> write(span<const byte> in) const;                        // (1)
async::task<expected<size_t, error>> async_write(const slice<const byte>& in)    // (2)
    const noexcept;
```

Writes the bytes of `in` at the write position. At the end, where the position is until a [seek](seek.md) moves
it, the bytes are appended. Elsewhere they overwrite what is held from the position on and run on past the end; a
position past the end, which a seek may set, is reached by filling the gap with zeros first, as `pwrite` does. The
position moves past the bytes written. `in` may be bytes of the buffer itself, its [data](data.md) or a part of it:
what is written is those bytes as they were before the write, as `pwrite` writes what it was given.

1. Writes at once.
2. Returns a task that writes at its first step: it never waits.

The class brings in the overloads of [mixin::writer](../mixin/writer/write.md) as well, which write a text (a
string, a text slice, a literal, a C string, a `std::string_view`) or one byte through these.

## How it works

- (1) A write at the end that fits the room the vector has is a copy of the bytes into its tail, with no allocation
  and no byte held moved; one byte is a store. A write at the end that does not fit grows the vector by doubling, or,
  when reads have consumed its front, moves the bytes still held and the new ones into a new vector, the consumed
  front left behind ([buffer](README.md#how-it-works)). A write elsewhere overwrites in place and grows the vector
  only for what runs past the end and for the zeros of a gap; bytes of the buffer's own block given to it (what it
  holds, or what a slice taken before a `clear()` or before reads consumed some or all of the front still views)
  arrive as they were at the call: at the end within the room they are moved (an overlap-safe move, no allocation; a
  source outside the buffer keeps the plain copy), elsewhere they are copied aside first (one allocation of their
  size).
- (2) The same, at the task's first step.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the bytes to write: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`in.size()`. Never an error.

## Complexity

Linear in the bytes written, amortized at the end: the vector grows by doubling. Plus the zeros of a gap.

## Exceptions

- (1) `length_error` when the buffer would pass the largest size of a vector, which only a write after a seek far
  past the end reaches; the buffer is as it was.
- (2) None. What the write throws is the task's, rethrown by the `co_await`.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    out.write(vector<byte>{byte('a'), byte('b'), byte('c')});
    out.write("def");
    out.write(byte('!'));
    println("{}", out.text());

    out.seek(1);
    out.write("XY");
    println("{}", out.text());

    out.seek(9);
    out.write("Z");
    println("{} bytes, the gap zeros: {}", out.size(), out.data()[7] == byte(0));
}
```

Output:

```text
abcdef!
aXYdef!
10 bytes, the gap zeros: true
```

## See also

- [seek](seek.md): the write position
- [mixin::writer::write](../mixin/writer/write.md): a text or one byte
- [sgcl::io::buffer](README.md)
