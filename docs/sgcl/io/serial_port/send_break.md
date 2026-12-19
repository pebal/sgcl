[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::send_break

```cpp
expected<void, error> send_break(duration d = std::chrono::milliseconds(250)) noexcept;
```

Sends a break: the line held at 0 for the time, longer than a character, which a device takes as an attention signal or
a reset (`TIOCSBRK`, the wait, `TIOCCBRK`). Waits that long on the calling thread.

## Parameters

| Parameter | Description |
|---|---|
| `d` | how long the line is held, 250 ms by default |

## Return value

Nothing, or the [error](../error/README.md): [errc::closed](../errc.md), the `errno` of `ioctl`.

## Complexity

The time given.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    port.send_break(10ms);  // a pty has no line to hold: its answer either way
    println("sent");
}
```

Output:

```text
sent
```

## See also

- [set_dtr](set_dtr.md)
- [sgcl::io::serial_port](README.md)
