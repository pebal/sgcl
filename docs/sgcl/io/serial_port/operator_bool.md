[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the handle holds a port, made by [open_serial](../open_serial.md); a closed port still holds one.

## Parameters

None.

## Return value

`true` for a port of open_serial.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    println("{} {}", bool(port), bool(io::serial_port()));
}
```

Output:

```text
true false
```

## See also

- [is_closed](is_closed.md)
- [sgcl::io::serial_port](README.md)
