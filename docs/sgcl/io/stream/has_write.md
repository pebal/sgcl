[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::has_write

```cpp
bool has_write() const;
```

Checks whether [write](write.md) is the class's own: the class has a `write` method. When it is not, the class has
only `async_write`, and `write` waits for its task on the calling thread.

## Parameters

None.

## Return value

`true` when the class has a blocking write of its own; `false` when it has only `async_write`.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

struct async_only {  // async_read, async_write and close alone
    using families = sgcl::families<io::family::reader, io::family::writer, io::family::closer>;

    async::task<expected<size_t, io::error>> async_read(slice<byte>) { co_return 0; }
    async::task<expected<size_t, io::error>> async_write(slice<const byte> b) {
        co_return b.size();
    }
    expected<void, io::error> close() { return {}; }
};

int main() {
    io::stream file = io::create("has.bin").value();
    io::stream task = make_tracked<async_only>();
    println("{} {}", file.has_write(), task.has_write());
    if (auto done = file.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false
```

## See also

- [has_async_write](has_async_write.md): whether `async_write` is the class's own
- [write, async_write](write.md)
- [sgcl::io::stream](README.md)
