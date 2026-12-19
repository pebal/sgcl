[sgcl](../../README.md) › [io](../README.md) › [shared_memory](README.md)

# sgcl::io::shared_memory::size

```cpp
size_t size() const;
```

Returns the length of the region: the size given to [create](create.md) for the region it made; for one
[open](open.md) mapped, the object's size as the system keeps it, which macOS and Windows round up to a page.

## Parameters

None.

## Return value

The length of the region in bytes; 0 once the region is [closed](close.md).

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::shared_memory::remove("sgcl-example-size");
    io::shared_memory region = io::shared_memory::create("sgcl-example-size", 100);
    println("{}", region.size());
    if (auto done = region.close(); !done) println("{}", done.error().message());
    println("{}", region.size());
    io::shared_memory::remove("sgcl-example-size");
}
```

Output:

```text
100
0
```

## See also

- [data](data.md): the bytes
- [sgcl::io::shared_memory](README.md)
