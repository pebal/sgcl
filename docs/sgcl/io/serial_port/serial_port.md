[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::serial_port

```cpp
serial_port() noexcept;                            // (1)
serial_port(const serial_port& other) noexcept;    // (2), implicitly declared
serial_port(serial_port&& other) noexcept;         // (3), implicitly declared
```

1. A port of nothing: every operation fails with [errc::closed](../errc.md), [close](close.md) does nothing.
2. A copy: the same port, the same device.
3. The same, taken from `other`.

A port is made by [open_serial](../open_serial.md).

## Parameters

| Parameter | Description |
|---|---|
| `other` | another port |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::serial_port none;
    println("{} {}", bool(none), none.write("x").error().message());
}
```

Output:

```text
false write: stream closed
```

## See also

- [open_serial](../open_serial.md)
- [sgcl::io::serial_port](README.md)
