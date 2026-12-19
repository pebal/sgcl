[sgcl](../../README.md) › [net](../README.md) › [snmp](README.md)

# sgcl::net::snmp::notify, async_notify

```cpp
expected<void, io::error> notify(const string& target, const oid& trap,                          // (1)
                                 const vector<variable>& variables, const notify_options& o);
async::task<expected<void, io::error>> async_notify(string target, oid trap,                     // (2)
                                                    vector<variable> variables,
                                                    notify_options o) noexcept;
```

Sends an SNMPv3 notification to `"host[:162]"`: sysUpTime.0 (the process's uptime) and snmpTrapOID.0 first, then
the variables, under the user of `o`. A trap is sent once, from the sender's engine (its engine id authoritative); an
inform (`o.inform`) is sent to the receiver's engine, discovered first, and again after `o.timeout` until it is
acknowledged, `o.retries` times at most. An [agent](agent/README.md) sends its own with
[agent::notify](agent/notify.md).

1. Waits on the calling thread.
2. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `target` | the receiver, `"host[:162]"` |
| `trap` | snmpTrapOID.0, what happened: `1.3.6.1.6.3.1.1.5.3` linkDown |
| `variables` | the bindings after the first two |
| `o` | the user, trap or inform, the engine, the waits ([notify_options](notify_options.md)) |

## Return value

Nothing when a trap was sent or an inform acknowledged, or the [io::error](../../io/error/README.md):
`errc::weak_password`, a user without a name (`EINVAL`), `ETIMEDOUT` for an inform never acknowledged, the reports
of USM, the lookup's and the socket's errors.

## Complexity

A datagram for a trap; for an inform a discovery and a round trip, more on loss.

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
    auto rx = net::snmp::trap_receiver::listen("127.0.0.1:0", {.users = {ops}}).value();
    net::snmp::oid link_down("1.3.6.1.6.3.1.1.5.3");
    net::snmp::variable index = {net::snmp::oid("1.3.6.1.2.1.2.2.1.1.2"),
                                 net::snmp::value::integer(2)};
    string to = rx.local_endpoint().to_string();
    auto sent = net::snmp::notify(to, link_down, {index}, {.user = ops, .inform = true});
    println("{}", sent.has_value());
    net::snmp::notification n = rx.receive().value();
    println("{} {} {}", n.inform, n.trap, n.variables[0].value.to_string());
    rx.close();
}
```

Output:

```text
true
true 1.3.6.1.6.3.1.1.5.3 INTEGER: 2
```

## See also

- [trap_receiver](trap_receiver/README.md)
- [notify_options](notify_options.md)
- [snmp](README.md)
