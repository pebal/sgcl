[sgcl](../README.md) › [io](README.md)

# sgcl::io::flow_control

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    enum class flow_control { none, hardware, software };
}
```

How the two ends of a serial line hold each other back ([serial_options](serial_options.md)).

| Value | Description |
|---|---|
| `none` | not at all |
| `hardware` | by the RTS and CTS lines (`CRTSCTS`) |
| `software` | by the XON and XOFF characters (`IXON`, `IXOFF`), which the data then cannot hold |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::serial_options o = {.baud = 115200, .flow = io::flow_control::hardware};
    println("{}", o.flow == io::flow_control::hardware);
}
```

Output:

```text
true
```

## See also

- [serial_options](serial_options.md)
