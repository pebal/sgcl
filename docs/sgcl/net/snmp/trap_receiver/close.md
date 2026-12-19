[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::close

```cpp
void close() const;
```

Closes the socket at once: the task reading it ends and closes the queue. The notifications already queued are
still received; after them a [receive](receive.md), a waiting one too, ends with `net::errc::server_closed`. A
receiver is a server of notifications, so there is nothing to report. A second call does nothing. The users' keys
(the keys of their passwords, those localized to this receiver's engine and to each sender's engine) are zeroed and
freed at once, or by the read of a datagram running beside it as that read ends; a datagram read after it is dropped.

A receiver dropped without `close()` lets go of its socket too, but later: after the collection that finds it
unreachable, and up to a second after that; the notifications still queued in it are lost with it.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the users and in the senders' engines seen, and in the threads that use keys at once.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0").value();
    rx.close();
    println("{}", rx.receive().has_value());
}
```

Output:

```text
false
```

## See also

- [listen, async_listen](listen.md)
- [trap_receiver](README.md)
