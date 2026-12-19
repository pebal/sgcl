[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::configure

```cpp
expected<void, error> configure(const serial_options& o) noexcept;
```

Sets the speed, the frame and the flow control of the open port, as [open_serial](../open_serial.md) set them: a device
that switches its speed after a command, a probe of the rates one after another. `o.exclusive` is not read here: the
exclusivity is the open's.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the [serial_options](../serial_options.md) |

## Return value

Nothing, or the [error](../error/README.md), its operation `configure`: `EINVAL` for a value out of its range or a rate
Linux has no constant of, `ENOTSUP` for mark or space parity on macOS, [errc::closed](../errc.md), the `errno` of
`tcsetattr`.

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
    io::serial_port port = io::open_serial(device.name(), {.baud = 9600}).value();
    println("{}", bool(port.configure({.baud = 115200, .parity = io::parity::even})));
    println("{}", port.configure({.data_bits = 9}).error().code() == std::errc::invalid_argument);
}
```

Output:

```text
true
true
```

## See also

- [serial_options](../serial_options.md)
- [sgcl::io::serial_port](README.md)
