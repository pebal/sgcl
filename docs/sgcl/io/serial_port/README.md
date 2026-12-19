[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::serial_port

```cpp
#include <sgcl/io/serial.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class serial_port final
    : public mixin::reader<serial_port>
    , public mixin::writer<serial_port> {
    public:
        using families = sgcl::families<family::closer, family::reader, family::writer>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::serial_port` is a serial device opened for a program: a USB adapter, a board, a modem, a meter on Modbus RTU,
what Qt's `QSerialPort`, pyserial and Go's `go.bug.st/serial` open. [open_serial](../open_serial.md) opens it with its
speed, its frame (data bits, parity, stop bits) and its flow control ([serial_options](../serial_options.md)), in raw
mode: no line discipline, no echo, no byte translated. Then it is a stream: [read](read.md) gives what the device sent,
[write](write.md) sends; the descriptor is non-blocking and served by the [reactor](../../async/readable.md), so a task
waiting for a device's answer holds no worker. The modem lines are read ([modem_status](modem_status.md)) and set
([set_dtr](set_dtr.md), [set_rts](set_rts.md)), a break sent ([send_break](send_break.md)), the output waited out
([drain](drain.md)) and the unread input dropped ([discard_input](discard_input.md)).

## Rules

- Made by [open_serial](../open_serial.md): a handle over one [file](../file/README.md), the copies the same port. A
  port of the default constructor holds none; an operation on it fails with [errc::closed](../errc.md).
- It is a stream handle: `io::stream s = port;` and `io::reader in = port;` bind the state of the file under it,
  the object the copies of the port share, never the port object, so the port may go first; the value's read, write
  and close are the file's, which are the port's own. A port of nothing makes an empty value.
- [close](close.md) closes the device, which an exclusive open then lets another open.
- One thread or task at a time reads, one writes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](serial_port.md) | a port of nothing, or a copy that is the same port |

#### Reading and writing

| Function | Description |
|---|---|
| [read, async_read](read.md) | what the device sent, at least one byte |
| [write, async_write](write.md) | bytes sent to the device |
| [drain, async_drain](drain.md) | waits until every byte written was sent |
| [discard_input](discard_input.md) | drops what the device sent and nobody read |
| [close](close.md) | closes the device |
| [is_closed](is_closed.md) | checks whether the port was closed |

#### Line

| Function | Description |
|---|---|
| [configure](configure.md) | the speed, the frame and the flow control changed |
| [modem_status](modem_status.md) | the modem lines now |
| [set_dtr](set_dtr.md) | sets or clears DTR |
| [set_rts](set_rts.md) | sets or clears RTS |
| [send_break](send_break.md) | holds the line at 0 for a time |

#### Observers

| Function | Description |
|---|---|
| [fd](fd.md) | the descriptor, `-1` for a port of nothing |
| [file](file.md) | the file under the port |
| [operator bool](operator_bool.md) | checks whether the handle holds a port |

#### From io::mixin::reader

| Function | Description |
|---|---|
| [read_full, async_read_full](../mixin/reader/read_full.md) | fills the whole buffer, or says why not |
| [read_all, async_read_all](../mixin/reader/read_all.md) | reads to the end, into a `vector<byte>` |
| [read_all_text, async_read_all_text](../mixin/reader/read_all_text.md) | reads to the end, into a `string` |
| [copy_to, async_copy_to](../mixin/reader/copy_to.md) | copies everything to the end into a writer |

#### From io::mixin::writer

| Function | Description |
|---|---|
| [write, async_write](../mixin/writer/write.md) | writes a text or one byte |
| [copy_from, async_copy_from](../mixin/writer/copy_from.md) | copies everything from a reader into the port |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::pty device = io::open_pty().value();  // a pty's terminal end stands in for a device
    io::serial_port port = io::open_serial(device.name(), {.baud = 115200}).value();
    port.write("AT\r\n").value();
    byte got[16];
    size_t n = device.read(got).value();
    println("the device got {} bytes", n);
    device.write("OK\r\n").value();
    n = port.read(got).value();
    print("{}", string(reinterpret_cast<const char*>(got), n));
}
```

Output:

```text
the device got 4 bytes
OK
```

## See also

- [open_serial](../open_serial.md): what makes one; [serial_ports](../serial_ports.md): the ports of the system
- [serial_options](../serial_options.md), [modem_lines](../modem_lines.md)
- [pty](../pty/README.md): a pseudo-terminal, a terminal without a device
