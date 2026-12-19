[sgcl](../README.md) › [io](README.md)

# sgcl::io::serial_options

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct serial_options {
        unsigned baud = 9600;
        int data_bits = 8;
        io::parity parity = io::parity::none;
        int stop_bits = 1;
        io::flow_control flow = io::flow_control::none;
        bool exclusive = true;
    };
}
```

How [open_serial](open_serial.md) and [configure](serial_port/configure.md) set a serial port: its speed, the frame of a
character and the flow control. The default is 9600 8N1 without flow control, what a device leaves its factory with.

## Member objects

| Field | Description |
|---|---|
| `baud` | bits per second: 9600 by default; on macOS any rate the device takes, on Linux the rates of termios (50 to 4000000) |
| `data_bits` | the bits of a character, 5 to 8; 8 by default |
| `parity` | the parity bit ([parity](parity.md)); none by default |
| `stop_bits` | 1 or 2; 1 by default |
| `flow` | the flow control ([flow_control](flow_control.md)); none by default |
| `exclusive` | no other open of the device while this one lasts (`TIOCEXCL`); `true` by default; read by open_serial only |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::serial_options modbus = {.baud = 19200, .parity = io::parity::even};
    println("{} {}", modbus.baud, modbus.data_bits);
}
```

Output:

```text
19200 8
```

## See also

- [open_serial](open_serial.md)
- [serial_port](serial_port/README.md)
