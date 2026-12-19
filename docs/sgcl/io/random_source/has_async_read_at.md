[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::has_async_read_at

```cpp
bool has_async_read_at() const;
```

Checks whether [async_read_at](read_at.md) is the class's own: the class has an `async_read_at` method. When it is
not, `async_read_at` runs the class's `read_at` on the [blocking pool](../../async/spawn_blocking.md), a thread of
which it holds for the whole read.

## Parameters

None.

## Return value

`true` when the class has a read at positions for a task of its own; `false` when it has only `read_at`.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct memory_source {  // read_at alone: async_read_at runs it on the pool
    using families = sgcl::families<io::family::reader_at, io::family::seeker>;

    expected<size_t, io::error> read_at(span<byte>, uint64_t) { return 0; }
    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from) { return uint64_t(offset); }
    expected<uint64_t, io::error> stream_size() { return 0; }
};

int main() {
    io::random_source file = io::create("has.bin").value();
    io::random_source memory = make_tracked<memory_source>();
    println("{} {}", file.has_async_read_at(), memory.has_async_read_at());
}
```

Output:

```text
true false
```

## See also

- [read_at, async_read_at](read_at.md)
- [sgcl::io::random_source](README.md)
