[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::has_read

```cpp
bool has_read() const;
```

Checks whether [read](read.md) is the class's own: the class has a `read` method. When it is not, the class has
only `async_read`, and `read` waits for its task on the calling thread.

## Parameters

None.

## Return value

`true` when the class has a blocking read of its own; `false` when it has only `async_read`.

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
    println("{} {}", file.has_read(), task.has_read());
    if (auto done = file.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false
```

## See also

- [has_async_read](has_async_read.md): whether `async_read` is the class's own
- [read, async_read](read.md)
- [sgcl::io::stream](README.md)
