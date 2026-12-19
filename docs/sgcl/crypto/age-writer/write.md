[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                        // (1)
async::task<expected<size_t, io::error>> async_write(slice<const byte> data) const;    // (2)
```

1. Encrypts `data` in: the header and the nonce first if they have not gone out, then every whole chunk of 64 KiB
   that is known not to be the last, sealed and written to the stream under it. Bytes that do not fill a chunk wait
   for more or for [close](close.md).
2. The same in a task, the writes of the stream under it awaited. On a thread, `w.async_write(d).wait()`, of a writer
   on that thread's stack too.

- (1–2) A writer keeps the first error of the stream under it: every later write returns it and writes nothing, and
  [close](close.md) returns it; the payload key and the writer's buffer of plaintext are let go of, zeroed, at it.

## How it works

The whole chunks a write seals are sealed from its bytes where they lie, only the rest copied into the writer, and
go into a managed buffer in the writer's state and out to the stream under it before the write returns. (1) seals and writes in pieces of two chunks: the buffer is reserved exactly for what a piece seals,
one or two sealed chunks (the header with the first), never doubled, emptied after each piece and kept for every
later write, whatever its length, until close or the first error. (2) seals the
write's chunks into the buffer and hands it to the stream under it whole, without a copy, its write's slice holding
it across the wait, and starts a new one; its task holds the writer's state, never the handle, so a writer on a
thread's stack takes no write from the worker that runs it.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to encrypt: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The bytes taken, `data.size()`, or the error of the stream under it, the first one again after it failed;
`io::errc::closed` after close.

## Complexity

Linear in `data.size()`.

## Exceptions

- (1–2) `std::logic_error` when the writer is empty (default-constructed); (2) throws it at the call, before a task
  is made.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file;
    crypto::age::writer w(file, id.to_recipient());
    println("{}", w.write("abc").value());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", w.write("more").error().message());
}
```

Output:

```text
3
age write: stream closed
```

The task's form on the main thread, the writer on its stack:

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file;
    crypto::age::writer w(file, id.to_recipient());
    vector<byte> data = {byte('o'), byte('k')};
    println("{}", w.async_write(data).wait().value());
    if (auto done = w.async_close().wait(); !done) println("{}", done.error().message());
    println("{}", string(crypto::age::decrypt(file.data(), id).value()));
}
```

Output:

```text
2
ok
```

## See also

- [close](close.md): the last chunk
- [sgcl::crypto::age::writer](README.md)
