[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::discard_input

```cpp
expected<void, error> discard_input() noexcept;
```

Drops what the device sent and nobody read yet (`tcflush(3)` of the input): the noise of a device that was talking
before the program asked it anything.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md): [errc::closed](../errc.md), the `errno` of `tcflush`.

## Complexity

Constant: one call to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    println("{}", bool(port.discard_input()));
}
```

Output:

```text
true
```

## See also

- [read, async_read](read.md)
- [sgcl::io::serial_port](README.md)
