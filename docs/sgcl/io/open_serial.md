[sgcl](../README.md) › [io](README.md)

# sgcl::io::open_serial

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<serial_port, error> open_serial(const string& path, const serial_options& o = {}) noexcept;
}
```

Opens a serial device and configures it ([serial_port](serial_port/README.md)): `/dev/cu.usbserial-1410` on macOS (the
callout device; the `/dev/tty.*` of the pair waits for a carrier), `/dev/ttyUSB0`, `/dev/ttyACM0` on Linux. The device
is opened with `O_NOCTTY` (it never becomes the program's controlling terminal) and non-blocking (its waits on the
reactor), exclusive unless `o.exclusive` is false (`TIOCEXCL`: a second open is `EBUSY`), in raw mode at the speed, the
frame and the flow control of the [serial_options](serial_options.md). On macOS a rate termios has no constant of
(250000, 1000000) goes through `IOSSIOSPEED`, the driver's way to any rate it can; Linux takes the termios rates.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the device |
| `o` | the speed, the frame, the flow control, the exclusivity |

## Return value

The port, or the [error](error/README.md): of the open (operation `open`: `ENOENT`, `EBUSY` for a device another program
holds exclusively, `EACCES` — on Linux the user not in the `dialout` group), or of the configuration (operation
`configure`: `EINVAL` for a value out of its range or a rate Linux has no constant of, `ENOTSUP` for mark or space
parity on macOS, `ENOTTY` for a path that is no terminal device).

## Complexity

Constant: a few calls to the system.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    auto port = io::open_serial(device.name(), {.baud = 57600, .data_bits = 8, .parity = io::parity::even});
    println("{}", bool(port));
    println("{}", io::open_serial("/dev/no-such-port").error().is_not_found());
}
```

Output:

```text
true
true
```

## See also

- [serial_port](serial_port/README.md)
- [serial_ports](serial_ports.md): the ports there are
- [serial_options](serial_options.md)
