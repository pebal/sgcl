[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::modem_status

```cpp
expected<modem_lines, error> modem_status() const noexcept;
```

Returns the modem lines now ([modem_lines](../modem_lines.md)): the device's CTS, DSR, CD and RI and this end's DTR and
RTS, `TIOCMGET`. A device without them (a pseudo-terminal) refuses.

## Parameters

None.

## Return value

The lines, or the [error](../error/README.md): [errc::closed](../errc.md), the `errno` of `ioctl` (`ENOTTY` where there
are none).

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
    if (auto lines = port.modem_status()) {
        println("carrier: {}", lines->cd);
    } else {
        println("no modem lines: {}", lines.error().message());
    }
}
```

## See also

- [set_dtr](set_dtr.md), [set_rts](set_rts.md)
- [sgcl::io::serial_port](README.md)
