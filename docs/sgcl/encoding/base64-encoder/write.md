[sgcl](../../README.md) › [encoding](../README.md) › [base64](../base64/README.md) › [encoder](README.md)

# sgcl::encoding::base64::encoder::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                               // (1)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;    // (2)
```

Encodes `data` into the writer under the encoder: the whole groups of three bytes go out at once, through the
encoder's block of 8 KB, and the bytes short of a group wait in the encoder for the next write or for
[close](close.md). What is written so is one text, whatever the pieces: two writes of `"hello, "` and `"world"`
write the text of `"hello, world"`.

1. Waits on this thread as the writer under it does.
2. The same in a task, `co_await armored.async_write(data)`, over the writer's `async_write`.

A failure of the writer under it is kept for good: this write and every later `write` and `close` report it. A
write after `close()` is `io::errc::closed`. The text and the byte of the writers of the library,
`armored.write("text")`, are [io::mixin::writer](../../io/mixin/writer/README.md)'s, through this one.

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
    encoding::base64::encoder armored = encoding::base64::standard.encoder_to(out);
    vector<byte> header = {byte(0xFF), byte(0xD8), byte(0xFF), byte(0xE0)};
    println("{}", *armored.write(header));
    println("'{}'", out.text());  // the fourth byte waits for its group
    if (auto done = armored.close(); !done) println("{}", done.error().message());
    println("'{}'", out.text());
    println("{}", armored.write("x").error().message());
}
```

Output:

```text
4
'/9j/'
'/9j/4A=='
write base64: stream closed
```

## See also

- [close, async_close](close.md): the last group
- [encode](../mixin/binary_text/encode.md): the text at once
- [sgcl::encoding::base64::encoder](README.md)
