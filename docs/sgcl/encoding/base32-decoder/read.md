[sgcl](../../README.md) › [encoding](../README.md) › [base32](../base32/README.md) › [decoder](README.md)

# sgcl::encoding::base32::decoder::read, async_read

```cpp
expected<size_t, io::error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;    // (2)
```

Reads the next bytes of the decoding into `buffer`: the groups the text read so far holds, decoded straight into
the buffer, and when there are none, more text from the reader under the decoder into its block of 8 KB. A group
cut between two reads of the text waits for the rest, so the text may come in pieces of any size; a buffer
smaller than a group gets the group's bytes through the decoder over the reads that follow. At the end of the
text, the end of the decoding: `0`, after the short group of a codec without padding.

1. Waits on this thread as the reader under it does.
2. The same in a task, `co_await plain.async_read(buffer)`, over the reader's `async_read`.

A text the codec refuses fails the read that reaches the error, after the bytes before it were handed out, and
every read after. The `io::error` has the [errc](../errc.md) code in the `encoding` category, and
[last_error](last_error.md) holds the [error](../error/README.md) with its offset in the text. A failure of the reader
under it is the read's failure too, kept for good.

## How it works

The decoder's block of 8 KB, made with it, is refilled from the reader under it when the text in it is used up: (1) by
the reader's `read` on this thread, into the block; (2) by its `async_read` in the task, given the block with its
owner, so that a read the stream runs on the [blocking pool](../../async/spawn_blocking.md) (a regular
[file](../../io/file/README.md)) goes straight into the block. Over a reader that has `async_read` alone, directly or
through one of io's wrappers, whose `read` would go through io's [bounce](../../io/reader/read.md#how-it-works), a
refill of (1) is that `async_read` into the block itself, run as a task on the
[scheduler](../../async/scheduler/README.md)'s workers and waited for on this thread: no block of the bounce, only the
task's frames (the library's and the source's own `async_read`'s), left to the collector, and the switch to a pool
thread and back. The reads [io::mixin::reader](../../io/mixin/reader/README.md) derives on this thread (`read_full`,
`read_all`, `copy_to`) loop over this `read`, at the same cost.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The number of bytes read, `0` at the end of the decoding or for an empty `buffer`, or the `io::error`.

## Complexity

Linear in the bytes read and the text read for them.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) What the read of the reader under it throws; the readers of the library throw nothing.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer text;
    text.write("NBSWY3DPEE*");
    encoding::base32::decoder plain = encoding::base32::standard.decoder_from(text);
    array<byte, 16> buffer;
    for (;;) {
        auto n = plain.read(buffer);
        if (!n) {
            println("{}", n.error().message());
            println("{}", plain.last_error()->message());
            break;
        }
        println("{} bytes", *n);
    }
}
```

Output:

```text
5 bytes
decode base32: invalid character
offset 10: invalid character '*'
```

## See also

- [last_error](last_error.md): where the text went wrong
- [decode](../mixin/binary_text/decode.md): the bytes at once
- [sgcl::encoding::base32::decoder](README.md)
