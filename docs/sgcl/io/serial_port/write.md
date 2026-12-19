[sgcl](../../README.md) › [io](../README.md) › [serial_port](README.md)

# sgcl::io::serial_port::write, async_write

```cpp
expected<size_t, error> write(span<const byte> data) const;                              // (1)
async::task<expected<size_t, error>> async_write(const slice<const byte>& data) const    // (2)
    noexcept;
```

Writes the bytes to the device, all of them, as a byte of the program's goes: raw, no new line made a carriage return. A
write returns when the system has taken the bytes; [drain](drain.md) waits until they are sent.

1. On the calling thread.
2. The same for a task, on the [reactor](../../async/readable.md).

The [mixin::writer](../mixin/writer/write.md) adds the overloads of a text and of one byte.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes: (1) the caller's memory, any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice), nothing of it kept once the call returns; (2) a slice, which the task holds, and its owner with it, until it ends |

## Return value

The bytes written, all of them, or the [error](../error/README.md): [errc::closed](../errc.md) for a closed port, the
`errno` of the write.

## Complexity

Linear in the bytes.

## Exceptions

- (1) What the reactor's start throws: a thread it cannot make.
- (2) None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name()).value();
    vector<byte> frame = {byte{0x01}, byte{0x03}, byte{0x00}, byte{0x00}};
    println("{}", port.write(frame).value());
}
```

Output:

```text
4
```

## See also

- [read, async_read](read.md)
- [drain, async_drain](drain.md)
- [sgcl::io::serial_port](README.md)
