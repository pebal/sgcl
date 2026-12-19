[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::reader::close, async_close

```cpp
expected<void, io::error> close() const;                       // (1)
async::task<expected<void, io::error>> async_close() const;    // (2)
```

1. Ends the reader's work, before the end of the file or after it: the clone of the identity, the copy of the
   passphrase and the payload key are let go of, zeroed, the plaintext buffer is zeroed whole (what is handed out and
   what is not), and every buffer of the reader is freed, at once. The stream under it stays open: the reader did not open it. Every later read,
   through any copy of the reader, answers `io::errc::closed`; a second close does nothing.
2. The same in a task, the form the writer's [close](../age-writer/close.md) has too; nothing in it waits.

- (1–2) A reader left before its end and not closed keeps its secrets and its buffers until the sweep collects its
  state; a close lets go of them now. A close after the end of the file or after a failure succeeds too.

## Parameters

None.

## Return value

Nothing: a reader's close does not fail.

## Complexity

Linear in the plaintext buffer's room, at most two chunks (the block that holds a chunk is two pages of 64 KB).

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
    io::buffer file(crypto::age::encrypt(string("abcdef").as_span(), id.to_recipient()));
    crypto::age::reader r(file, id);
    vector<byte> three(3);
    println("{}", r.read(three).value());
    // the rest is not wanted
    if (auto done = r.close(); !done) println("{}", done.error().message());
    println("{}", r.read(three).error().message());
    println("{}", r.close().has_value());
}
```

Output:

```text
3
age read: stream closed
true
```

Closed through an `io::reader`, which carries the reader's close, by the task's form on the main thread:

```cpp
#include <sgcl/async.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("abc").as_span(), id.to_recipient()));
    crypto::age::reader r(file, id);
    io::reader in = r;
    println("{}", in.has_close());
    if (auto done = in.async_close().wait(); !done) println("{}", done.error().message());
    array<byte, 4> buffer;
    println("{}", r.read(buffer).error().code() == io::errc::closed);
}
```

Output:

```text
true
true
```

## See also

- [read](read.md): the plaintext
- [age::writer::close](../age-writer/close.md): the writer's
- [sgcl::crypto::age::reader](README.md)
