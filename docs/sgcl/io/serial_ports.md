[sgcl](../README.md) › [io](README.md)

# sgcl::io::serial_ports

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<vector<string>, error> serial_ports() noexcept;
}
```

Returns the serial ports of the system, sorted, none of them opened: on macOS the callout devices (`/dev/cu.*`: a USB
adapter, a Bluetooth port), on Linux the `/dev` entry of every `/sys/class/tty` name with a device behind it (`ttyS*`,
`ttyUSB*`, `ttyACM*`, `ttyAMA*`), the virtual consoles left out.

## Parameters

None.

## Return value

The paths, or the [error](error/README.md) of the listing.

## Complexity

Linear in the entries of `/dev` (macOS) or of `/sys/class/tty` (Linux).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<string> ports = io::serial_ports().value();
    for (const string& p : ports) {
        println("{}", p);
    }
}
```

## See also

- [open_serial](open_serial.md)
