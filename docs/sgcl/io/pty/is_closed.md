[sgcl](../../README.md) › [io](../README.md) › [pty](README.md)

# sgcl::io::pty::is_closed

```cpp
bool is_closed() const;
```

Checks whether the pseudo-terminal was closed ([close](close.md)), through this handle or a copy of it.

## Parameters

None.

## Return value

`true` after [close](close.md), `false` before.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty term = io::open_pty().value();
    println("{}", term.is_closed());
    if (auto done = term.close(); !done) println("{}", done.error().message());
    println("{}", term.is_closed());
}
```

Output:

```text
false
true
```

## See also

- [close](close.md): closes it
- [sgcl::io::pty](README.md)
