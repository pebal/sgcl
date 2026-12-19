[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::has_async_read

```cpp
bool has_async_read() const;
```

Checks whether [async_read](read.md) is the class's own: the class has an `async_read` method. When it is not, the
class has only `read`, and `async_read` runs it on the [blocking pool](../../async/spawn_blocking.md), a thread of
which it holds for the whole wait.

## Parameters

None.

## Return value

`true` when the class has a read for a task of its own; `false` when it has only `read`.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct blocking_only {  // read, write and close alone
    using families = sgcl::families<io::family::reader, io::family::writer, io::family::closer>;

    expected<size_t, io::error> read(span<byte>) { return 0; }
    expected<size_t, io::error> write(span<const byte> b) { return b.size(); }
    expected<void, io::error> close() { return {}; }
};

int main() {
    io::stream file = io::create("has.bin").value();
    io::stream plain = make_tracked<blocking_only>();
    println("{} {}", file.has_async_read(), plain.has_async_read());
    if (auto done = file.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false
```

## See also

- [has_read](has_read.md): whether `read` is the class's own
- [read, async_read](read.md)
- [sgcl::io::stream](README.md)
