[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::listen, async_listen

```cpp
static expected<trap_receiver, io::error> listen(const string& address = ":162",                          // (1)
                                                 const receiver_options& o = {});
static async::task<expected<trap_receiver, io::error>> async_listen(string address = ":162",              // (2)
                                                                    receiver_options o = {}) noexcept;
```

A receiver bound to the UDP address, taking the communities and users of `o`; its task starts here.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `":162"` (a privileged port) by default, or `"127.0.0.1:0"` |
| `o` | the communities, the users, the engine id, the queue ([receiver_options](../receiver_options.md)) |

## Return value

The receiver, or the [io::error](../../../io/error/README.md): `errc::weak_password` for a user's password of fewer
than 8 characters, the bind's error (`EACCES` for port 162 without the privilege).

## Complexity

Constant.

## Exceptions

- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0").value();
    println("{}", rx.local_endpoint().port() != 0);
    rx.close();
}
```

Output:

```text
true
```

## See also

- [receive, async_receive](receive.md)
- [trap_receiver](README.md)
