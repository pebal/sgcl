[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [client](README.md)

# sgcl::net::snmp::client::close

```cpp
expected<void, io::error> close() const;
```

Ends the client: the requests in flight end with `ECANCELED`, the sockets kept are closed, later requests fail at
once. The user's keys localized to the agent's engine are zeroed and freed at once, or, when a request is signing,
encrypting, verifying or decrypting a datagram with them on another thread, by that request as it ends that step;
such a request then ends with `ECANCELED` too. The keys of the passwords themselves (RFC 3414's Ku) are zeroed earlier,
when the discovery that localized them ends.

## Parameters

None.

## Return value

Nothing: the call does not fail.

## Complexity

Linear in the requests in flight and in the threads that use keys at once.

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
    string at = u.local_endpoint().to_string();
    net::snmp::client c = net::snmp::client::connect(at, {.user = ops}).value();
    if (auto done = c.close(); !done) println("{}", done.error().message());
    auto after = c.get(net::snmp::oid("1.3.6.1.2.1.1.5.0"));
    println("{}", after.error().code() == std::errc::operation_canceled);
    a.close();
    serving.wait();
}
```

Output:

```text
true
```

## See also

- [connect, async_connect](connect.md)
- [client](README.md)
