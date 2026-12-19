[sgcl](../README.md) › [io](README.md)

# sgcl::io::modem_lines

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct modem_lines {
        bool cts = false;
        bool dsr = false;
        bool cd = false;
        bool ri = false;
        bool dtr = false;
        bool rts = false;

        friend bool operator==(const modem_lines&, const modem_lines&) noexcept = default;
    };
}
```

The modem lines of a serial port, as [modem_status](serial_port/modem_status.md) reads them: what the device says and
what this end says. Compared field by field.

## Member objects

| Field | Description |
|---|---|
| `cts` | clear to send, the device's |
| `dsr` | data set ready, the device's |
| `cd` | carrier detect, the device's |
| `ri` | ring indicator, the device's |
| `dtr` | data terminal ready, this end's ([set_dtr](serial_port/set_dtr.md)) |
| `rts` | request to send, this end's ([set_rts](serial_port/set_rts.md)) |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::modem_lines up = {.cts = true, .dsr = true, .dtr = true, .rts = true};
    println("{}", up.cts && up.dsr ? "the device is ready" : "waiting");
}
```

Output:

```text
the device is ready
```

## See also

- [modem_status](serial_port/modem_status.md)
