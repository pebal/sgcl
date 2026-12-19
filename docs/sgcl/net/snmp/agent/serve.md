[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::serve, async_serve

```cpp
expected<void, io::error> serve(const string& address = ":161") const;                                // (1)
async::task<expected<void, io::error>> async_serve(const string& address = ":161") const noexcept;    // (2)
expected<void, io::error> serve(const udp::socket& u) const;                                          // (3)
async::task<expected<void, io::error>> async_serve(const udp::socket& u) const;                       // (4)
```

Answers the requests that come until [close](close.md), with the fields as they are now: the users and their keys,
`authorize`, the engine id and boots, the message size.

1. Binds the UDP address (`":161"`, a privileged port, or `"127.0.0.1:0"`) on the calling thread.
2. The same for a task.
3. On a socket the program bound.
4. The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"` |
| `u` | a bound UDP socket |

## Return value

`net::errc::server_closed` after [close](close.md); `errc::weak_password` for a user's password of fewer than 8
characters; the bind's error (`EACCES` for port 161 without the privilege).

## Complexity

A datagram read and one written per request.

## Exceptions

- (1, 3) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3–4) `std::logic_error` when `u` is empty (default-constructed), at the call, before a task is made: the agent
  keeps nothing of it.

A hook of the program's that throws (a getter, a [handler](../handler.md)'s `get`, `next`, `check` or `set`,
`authorize`) does not end the serve: that request goes unanswered and the agent's `on_error` is told (the agent's
rules).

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
    a.close();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [close](close.md)
- [agent](README.md)
