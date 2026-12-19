[sgcl](../../README.md) › [io](../README.md) › [library](README.md)

# sgcl::io::library::is_closed

```cpp
bool is_closed() const;
```

Checks whether the library was closed ([close](close.md)), through this handle or a copy of it.

## Parameters

None.

## Return value

`true` after [close](close.md).

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::library z = io::open_library(io::library_file_name("z")).value();
    println("{}", z.is_closed());
    if (auto done = z.close(); !done) println("{}", done.error().message());
    println("{}", z.is_closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md)
- [sgcl::io::library](README.md)
