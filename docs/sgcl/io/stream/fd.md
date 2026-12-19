[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::fd

```cpp
int fd() const;
```

Returns the descriptor under the stream, for a class that has one: a [file](../file/README.md), a
[pty](../pty/README.md), a socket — a class whose type has `fd()`. A child process takes such a stream as its
descriptor, with no pipe and no task between ([command](../command/README.md)).

## Parameters

None.

## Return value

The descriptor; -1 for a class without one.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct memory_stream {
    using families = sgcl::families<io::family::reader, io::family::writer, io::family::closer>;

    io::buffer held;

    expected<size_t, io::error> read(span<byte> b) { return held.read(b); }
    expected<size_t, io::error> write(span<const byte> b) { return held.write(b); }
    expected<void, io::error> close() { return {}; }
};

int main() {
    io::file f = io::create("fd.bin").value();
    io::stream file = f;
    io::stream memory = make_tracked<memory_stream>();
    println("{} {}", file.fd() == f.fd(), memory.fd());
    if (auto done = file.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true -1
```

## See also

- [file::fd](../file/fd.md): the descriptor of a file
- [sgcl::io::stream](README.md)
