[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::has_close

```cpp
bool has_close() const;
```

Checks whether the stream has a close of its own, `close` or `async_close` ([family::closer](../family/closer.md)):
whether [close](close.md) through the reader closes anything.

## Parameters

None.

## Return value

`true` when the stream has `close` or `async_close`; `false` when it has neither.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the reader is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct Source {
    using families = sgcl::families<io::family::reader, io::family::closer>;

    expected<size_t, io::error> read(span<byte>) {
        return 0;
    }

    expected<void, io::error> close() {
        return {};
    }
};

int main() {
    io::reader closable = make_tracked<Source>();
    io::reader memory = io::buffer("nothing to close");
    println("{} {}", closable.has_close(), memory.has_close());
}
```

Output:

```text
true false
```

## See also

- [close, async_close](close.md)
- [sgcl::io::reader](README.md)
