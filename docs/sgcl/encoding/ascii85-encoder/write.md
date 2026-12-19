[sgcl](../../README.md) › [encoding](../README.md) › [ascii85](../ascii85/README.md) › [encoder](README.md)

# sgcl::encoding::ascii85::encoder::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                               // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;    // (2)
```

Encodes `data` into the writer under the encoder: the whole groups of four bytes go out at once, through the
encoder's block of 8 KB, and the bytes short of a group wait in the encoder for the next write or for
[close](close.md). What is written so is one text, whatever the pieces: two writes of `"hello, "` and `"world"`
write the text of `"hello, world"`.

1. Waits on this thread as the writer under it does.
2. The same in a task, `co_await a85.async_write(data)`, over the writer's `async_write`.

A failure of the writer under it is kept for good: this write and every later `write` and `close` report it. A
write after `close()` is `io::errc::closed`. The text and the byte of the writers of the library,
`a85.write("text")`, are [io::mixin::writer](../../io/mixin/writer/README.md)'s, through this one.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to encode: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

`data.size()`, or the `io::error` of the writer under it, or `io::errc::closed`.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the write of the writer under it throws; the writers of the library throw nothing.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer out;
    encoding::ascii85::encoder a85 = encoding::ascii85::encoder_to(out);
    println("{}", *a85.write("Hello"));
    println("'{}'", out.text());  // the fifth byte waits for its group
    if (auto done = a85.close(); !done) println("{}", done.error().message());
    println("'{}'", out.text());
    println("{}", a85.write("x").error().message());
}
```

Output:

```text
5
'87cUR'
'87cURDZ'
write ascii85: stream closed
```

## See also

- [close, async_close](close.md): the last group
- [encode](../ascii85/encode.md): the text at once
- [sgcl::encoding::ascii85::encoder](README.md)
