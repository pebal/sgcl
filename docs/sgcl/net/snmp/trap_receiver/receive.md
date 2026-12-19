[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::receive, async_receive

```cpp
expected<notification, io::error> receive() const;                       // (1)
async::task<expected<notification, io::error>> async_receive() const;    // (2)
```

The next notification taken, in the order they came; an inform was acknowledged when it was taken.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

None.

## Return value

The [notification](../notification.md), or the [io::error](../../../io/error/README.md) `net::errc::server_closed`
after [close](close.md).

## Complexity

Constant.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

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
    println("{}", rx.receive().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [notification](../notification.md)
- [trap_receiver](README.md)
