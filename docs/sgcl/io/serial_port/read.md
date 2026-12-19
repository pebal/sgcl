[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::read, async_read

```cpp
expected<size_t, error> read(span<byte> buffer) const;                                        // (1)
async::task<expected<size_t, error>> async_read(const slice<byte>& buffer) const noexcept;    // (2)
```

Reads what the device sent: at least one byte, as many as are there up to the buffer's size.

1. Waits on the calling thread for the first byte.
2. The same for a task, waiting on the [reactor](../../async/readable.md): no worker held while the device is silent.

## Parameters

| Parameter | Description |
|---|---|
| `buffer` | where the bytes go: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The bytes read, or the [error](../error/README.md): [errc::closed](../errc.md) for a closed port, the `errno` of the
read (`EIO` for a device unplugged).

## Complexity

Linear in the bytes read.

## Exceptions

- (1) What the reactor's start throws: a thread it cannot make.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<string> answer(io::serial_port port) {
    vector<byte> buffer(32);
    size_t n = (co_await port.async_read(buffer)).value();
    co_return string(reinterpret_cast<const char*>(buffer.data()), n);
}

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    async::task<string> waiting = async::spawn(answer(port));
    device.write("PONG").value();
    println("{}", waiting.wait());
}
```

Output:

```text
PONG
```

## See also

- [write, async_write](write.md)
- [sgcl::io::serial_port](README.md)
