[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::is_closed

```cpp
bool is_closed() const noexcept;
```

Checks whether the port was closed, or is a port of nothing.

## Parameters

None.

## Return value

`true` when no device is open through it.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::serial_port().is_closed());
}
```

Output:

```text
true
```

## See also

- [close](close.md)
- [sgcl::io::serial_port](README.md)
