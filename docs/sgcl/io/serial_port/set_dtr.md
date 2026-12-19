[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::set_dtr

```cpp
expected<void, error> set_dtr(bool on) noexcept;
```

Sets (`true`) or clears (`false`) DTR (data terminal ready), which many boards take as their reset: `TIOCMBIS` and
`TIOCMBIC`.

## Parameters

| Parameter | Description |
|---|---|
| `on` | the line's state |

## Return value

Nothing, or the [error](../error/README.md): [errc::closed](../errc.md), the `errno` of `ioctl` (`ENOTTY` for a device
without modem lines).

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
    if (auto r = port.set_dtr(false); !r) {
        println("{}", r.error().message());
    }
}
```

## See also

- [modem_status](modem_status.md)
- [sgcl::io::serial_port](README.md)
