[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

1. Seals the bytes that wait as the last chunk (an empty one for an empty file) and writes it out; the stream under it
   stays open. A second close does nothing, through any copy of the writer.
2. The same in a task.

- (1–2) The payload key and the writer's buffer of plaintext (the chunk not yet sealed, and the chunk sealed from it
  last, in the same block) are let go of, zeroed, and the buffer of the bytes sealed and not yet written is freed once
  they are written out. A writer never closed keeps its sealer, the key and that plaintext, until the sweep collects
  its state, which zeroes them then.
- (1–2) On a writer whose stream failed, close writes nothing, returns that first error again and marks the writer
  closed; the key and the plaintext were let go of at the error.

## Parameters

None.

## Return value

Nothing, or the error of the stream under it: the one the last chunk's write meets, or the first one a write met
before, again.

## Complexity

Linear in the bytes that waited.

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
    if (auto done = w.close(); !done) println("{}", done.error().message());  // an empty file
    println("{}", crypto::age::decrypt(file.data(), id).value().size());
}
```

Output:

```text
0
```

## See also

- [write](write.md): bytes in
- [sgcl::crypto::age::writer](README.md)
