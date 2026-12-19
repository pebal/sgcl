[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::has_async_write

```cpp
bool has_async_write() const;
```

Checks whether [async_write](write.md) is the class's own: the class has an `async_write` method. When it is not,
the class has only `write`, and `async_write` runs it on the [blocking pool](../../async/spawn_blocking.md).

## Parameters

None.

## Return value

`true` when the class has a write for a task of its own; `false` when it has only `write`.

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
    println("{} {}", file.has_async_write(), plain.has_async_write());
    if (auto done = file.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false
```

## See also

- [has_write](has_write.md): whether `write` is the class's own
- [write, async_write](write.md)
- [sgcl::io::stream](README.md)
