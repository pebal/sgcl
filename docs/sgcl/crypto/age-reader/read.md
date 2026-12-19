[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::reader::read, async_read

```cpp
expected<size_t, io::error> read(span<byte> out) const;                        // (1)
async::task<expected<size_t, io::error>> async_read(slice<byte> out) const;    // (2)
```

1. The next plaintext into `out`: what is decrypted and not yet handed out, else the stream under it read until a chunk
   opens (the header and its key first, at the first read). 0 at the end of the file.
2. The same in a task, the reads of the stream under it awaited. On a thread, `r.async_read(s).wait()`, of a reader
   on that thread's stack too.

- (1–2) A reader keeps its first error, a failure of the file or an error of the stream under it: every later read
  returns it and reads nothing, and the identity, the passphrase and the key are let go of at it. After
  [close](close.md), every read answers `io::errc::closed`.

## How it works

(1) reads the stream under it a chunk at a time, 64 KiB and its tag, into a buffer the thread lends, and makes no
read buffer of its own. (2) reads into a block of 32 KiB, managed, which the first `async_read` of the stream makes and the
stream keeps to its end; the read's slice holds it across the wait. The task holds the reader's state, never the
handle, so a reader on a thread's stack takes no write from the worker that runs it. A chunk's plaintext waits in a
managed buffer of the reader's state until it is handed out, at most a chunk. The buffers are freed at the read that
answers the end (0) or the error, not at the one that hands out the last byte: a program that reads exactly the
plaintext's length keeps them until that read, its [close](close.md) or the sweep. The plaintext buffer's block is
zeroed whole where it is let go of, once a stream; `out` is the program's, and the reader zeroes none of it.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the buffer to fill: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The bytes written to `out`, 0 at the end, or an error: the stream's own, or one whose code is the crypto module's
([errc::authentication](../errc.md), [errc::malformed](../errc.md), [errc::unsupported](../errc.md)); after a
failure, that failure again; `io::errc::closed` after close.

## Complexity

Linear in the bytes read.

## Exceptions

- (1–2) `std::logic_error` when the reader is empty (default-constructed); (2) throws it at the call, before a task
  is made.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    auto sealed = crypto::age::encrypt(string("abc").as_span(), id.to_recipient());
    sealed.pop_back();  // cut short
    io::buffer file(sealed);
    crypto::age::reader r(file, id);
    array<byte, 16> buffer;
    auto n = r.read(buffer);
    auto again = r.read(buffer);
    bool kept = again.error().code() == n.error().code();
    println("{} {}", n.error().code() == crypto::errc::authentication, kept);
}
```

Output:

```text
true true
```

The task's form on the main thread, the reader on its stack:

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("read by a task").as_span(), id.to_recipient()));
    crypto::age::reader r(file, id);
    vector<byte> buffer(64);
    auto n = r.async_read(buffer).wait();
    buffer.resize(*n);
    println("{}", string(buffer));
}
```

Output:

```text
read by a task
```

## See also

- [close](close.md): the reader left before its end
- [io::mixin::reader](../../io/mixin/reader/README.md): read_all and the rest
- [sgcl::crypto::age::reader](README.md)
