[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::last_error

```cpp
const optional<io::error>& last_error() const;
```

Returns the first error of the stream under the writer, kept: every [write](write.md) and [close](close.md) after it
gave that error at once and wrote nothing, and the payload key and the plaintext not yet sealed were let go of at it.
`nullopt` while the stream under it has not failed, a close that succeeded included. One error for every copy of the
writer: its copies are one writer.

## Parameters

None.

## Return value

The first error of the stream under the writer, or `nullopt` while there was none. The reference is to the writer's
state, valid while a handle of it lives.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the writer is empty (default-constructed).

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    int writes = 0;
    // a stream that takes the header, its first write, and refuses the next
    io::writer disk([&](span<const byte> b) -> expected<size_t, io::error> {
        if (writes++ == 0) {
            return b.size();
        }
        return unexpected(io::error(io::errc::closed, "disk"));
    });
    crypto::age::writer w(disk, crypto::age::identity::generate().to_recipient());
    w.write("a line\n");  // the header goes out: the stream's first write
    println("{}", w.last_error().has_value());
    w.write(string(100000, 'x'));  // a chunk sealed: the stream's second write
    println("{}", w.last_error()->message());
    println("{}", w.close().error().message());
}
```

Output:

```text
false
disk: stream closed
disk: stream closed
```

## See also

- [write, async_write](write.md), [close, async_close](close.md): give the same error
- [sgcl::crypto::age::writer](README.md)
