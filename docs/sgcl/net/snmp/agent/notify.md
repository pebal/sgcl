[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::notify, async_notify

```cpp
expected<void, io::error> notify(const string& target, const oid& trap,                                // (1)
                                 const vector<variable>& variables, const notify_options& o) const;
async::task<expected<void, io::error>> async_notify(string target, oid trap,                           // (2)
                                                    vector<variable> variables,
                                                    notify_options o) const noexcept;
```

Sends a notification as the free [notify](../notify.md) does, from this agent's engine: a trap under its
[serving_engine_id](serving_engine_id.md) and `engine_boots`.

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `target` | the receiver, `"host[:162]"` |
| `trap` | snmpTrapOID.0 |
| `variables` | the bindings after the first two |
| `o` | the user, trap or inform, the waits ([notify_options](../notify_options.md)) |

## Return value

As [notify](../notify.md)'s.

## Complexity

As [notify](../notify.md)'s.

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
    net::snmp::user ops = {.name = "ops",
                           .auth = net::snmp::auth::sha256,
                           .auth_password = "authpass123",
                           .privacy = net::snmp::privacy::aes128,
                           .privacy_password = "privpass123"};
    net::snmp::agent a;
    a.users = {ops};
    a.set(net::snmp::oid("1.3.6.1.2.1.1.5.0"), net::snmp::value::text("router-7"));
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(a.async_serve(u));
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {ops}}).value();
    net::snmp::oid warm_start("1.3.6.1.6.3.1.1.5.2");
    a.notify(rx.local_endpoint().to_string(), warm_start, {}, {.user = ops});
    println("{}", rx.receive()->engine_id == a.serving_engine_id());
    rx.close();
    a.close();
    serving.wait();
}
```

Output:

```text
true
```

## See also

- [notify, async_notify](../notify.md)
- [agent](README.md)
