[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::set_rts

```cpp
expected<void, error> set_rts(bool on) noexcept;
```

Sets (`true`) or clears (`false`) RTS (request to send), the program's half of hardware flow control when it drives the
line itself: `TIOCMBIS` and `TIOCMBIC`.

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
    if (auto r = port.set_rts(false); !r) {
        println("{}", r.error().message());
    }
}
```

## See also

- [modem_status](modem_status.md)
- [sgcl::io::serial_port](README.md)
