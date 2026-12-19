[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::file

```cpp
const io::file& file() const noexcept;
```

Returns the [file](../file/README.md) under the port, for what takes a file: the standard stream of a child that talks
to the device itself.

## Parameters

None.

## Return value

The file, empty for a port of nothing.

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
    println("{}", port.file().fd() == port.fd());
}
```

Output:

```text
true
```

## See also

- [fd](fd.md)
- [command](../command/README.md)
- [sgcl::io::serial_port](README.md)
