[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::fd

```cpp
int fd() const noexcept;
```

Returns the descriptor of the device, `-1` for a port of nothing.

## Parameters

None.

## Return value

The descriptor.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::serial_port().fd());
}
```

Output:

```text
-1
```

## See also

- [file](file.md)
- [sgcl::io::serial_port](README.md)
