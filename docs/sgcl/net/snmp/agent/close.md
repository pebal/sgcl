[sgcl](../../../README.md) › [net](../../README.md) › [snmp](../README.md) › [agent](README.md)

# sgcl::net::snmp::agent::close

```cpp
void close() const;
```

Closes every socket the agent serves on; the serves end with `net::errc::server_closed`. The keys each serve
localized for the users are zeroed and freed at once, or by the answer of a datagram running beside it as that answer
ends; a datagram read after it is not answered. A serve that ends by itself (its socket closed) zeroes its keys as it
ends; `users` is the program's field and keeps the passwords.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the sockets and in the serves' users.

## Exceptions

None.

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
    serving.wait();
    println("{}", a.answered());
}
```

Output:

```text
0
```

## See also

- [serve, async_serve](serve.md)
- [agent](README.md)
