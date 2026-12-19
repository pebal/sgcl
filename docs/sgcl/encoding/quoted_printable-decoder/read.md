[sgcl](../../README.md) › [encoding](../README.md) › [quoted_printable](../quoted_printable/README.md) › [decoder](README.md)

# sgcl::encoding::quoted_printable::decoder::read, async_read

```cpp
expected<size_t, io::error> read(span<byte> buffer) const;                               // (1)
async::task<expected<size_t, io::error>> async_read(const slice<byte>& buffer) const;    // (2)
```

The next bytes the text decodes to, into `buffer`; 0 at the end of the text. The text is read from the reader
under the decoder a block of 8 KB at a time.

1. Waits on this thread as the reader under it does.
2. The same in a task.

## How it works

The decoder keeps one block of 8 KB, made with it: the text is read into the block from the reader under it and
decoded into the decoder's own output, from which `buffer` is filled. The block is refilled when its text is decoded
and handed out: (1) by the reader's `read` on this thread, into the block; (2) by its `async_read` in the task, given
the block with its owner, so that a read the stream runs on the [blocking pool](../../async/spawn_blocking.md) (a
regular [file](../../io/file/README.md)) goes straight into the block. Over a reader that has `async_read` alone,
directly or through one of io's wrappers, whose `read` would go through io's
[bounce](../../io/reader/read.md#how-it-works), a refill of (1) is that `async_read` into the block itself, run as a
task on the [scheduler](../../async/scheduler/README.md)'s workers and waited for on this thread: no block of the
bounce, only the task's frames (the library's and the source's own `async_read`'s), left to the collector, and the
switch to a pool thread and back. The reads [io::mixin::reader](../../io/mixin/reader/README.md) derives on this
thread (`read_full`, `read_all`, `copy_to`) loop over this `read`, at the same cost.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

How many bytes, 0 at the end; or an `io::error`: the reader's own, or one of the encoding category for a text a strict decoding refuses ([last_error](last_error.md) has the offset).

## Complexity

Linear in the bytes given.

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
    io::buffer in;
    in.write("Gr=C3=BC=C3=9Fe");
    auto dec = encoding::quoted_printable::standard.decoder_from(in);
    vector<byte> buf(64);
    size_t n = *dec.read(buf);
    println("{} {}", n, string(buf.as_slice().first(n)));
    println("{}", *dec.read(buf));
}
```

Output:

```text
7 Grüße
0
```

## See also

- [last_error](last_error.md)
- [decode](../quoted_printable/decode.md)
- [decoder](README.md)
