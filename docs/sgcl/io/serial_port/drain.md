[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::drain, async_drain

```cpp
expected<void, error> drain() noexcept;                       // (1)
async::task<expected<void, error>> async_drain() noexcept;    // (2)
```

Waits until every byte written to the port has been sent by the device (`tcdrain(3)`): before a change of the speed,
before a close that must not cut the last command off.

1. On the calling thread.
2. The same for a task, on the [blocking pool](../../async/spawn_blocking.md): the system has no readiness for it.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md): [errc::closed](../errc.md), the `errno` of `tcdrain`.

## Complexity

The time the device takes to send what is waiting.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    port.write("RESET\r\n").value();
    byte b[16];
    device.read(b).value();  // a pty sends what its other end reads
    println("{}", bool(port.drain()));
}
```

Output:

```text
true
```

## See also

- [write, async_write](write.md)
- [sgcl::io::serial_port](README.md)
