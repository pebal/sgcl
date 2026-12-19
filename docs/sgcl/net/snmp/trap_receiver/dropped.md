[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [trap_receiver](README.md)

# sgcl::net::snmp::trap_receiver::dropped

```cpp
uint64_t dropped() const;
```

The datagrams dropped so far: those that do not read, of an unknown community or user, that do not authenticate or
decrypt, out of the time window, and the notifications pushed out of a full queue.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/snmp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::snmp::user ops = {.name = "ops",
                           .auth = net::snmp::auth::sha256,
                           .auth_password = "authpass123",
                           .privacy = net::snmp::privacy::aes128,
                           .privacy_password = "privpass123"};
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {ops}}).value();
    net::snmp::user stranger = ops;
    stranger.name = "stranger";
    net::snmp::notify(rx.local_endpoint().to_string(), net::snmp::oid("1.3.6.1.6.3.1.1.5.1"), {},
                      {.user = stranger});
    while (rx.dropped() == 0) {
        this_thread::yield();
    }
    println("{}", rx.dropped());
    rx.close();
}
```

Output:

```text
1
```

## See also

- [receiver_options](../receiver_options.md)
- [trap_receiver](README.md)
