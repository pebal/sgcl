[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::close

```cpp
expected<void, error> close() const noexcept;
```

Closes the device now: an exclusive open lets another one in. A port of nothing closes as one that is closed: nothing to
do. Every later operation fails with [errc::closed](../errc.md).

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of the close.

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
    port.close().value();
    println("{}", port.is_closed());
}
```

Output:

```text
true
```

## See also

- [is_closed](is_closed.md)
- [sgcl::io::serial_port](README.md)
