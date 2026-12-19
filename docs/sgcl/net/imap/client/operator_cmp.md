[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::operator== (sgcl::net::imap::client)

```cpp
friend bool operator==(const client& a, const client& b) noexcept;
```

Whether `a` and `b` are handles of one connection: a copy equals its original, also after a logout, two connections
made apart differ, and two clients that hold no connection are equal. The connections' state is not compared.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the clients |

## Return value

`true` for the same connection, and for two clients that hold none.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    net::imap::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::imap::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::imap::security::none;   // the loopback, no TLS
    string address = "127.0.0.1:" + to_string(l.local_endpoint().port());
    net::imap::client session = net::imap::client::connect(address, o);
    net::imap::client other = net::imap::client::connect(address, o);
    net::imap::client copy = session;
    net::imap::client none;
    println("{} {} {}", copy == session, other == session, none == net::imap::client());
    session.logout();
    other.logout();
    println("{}", copy == session);
    srv.close();
    serving.wait();
}
```

Output:

```text
true false true
true
```

## See also

- [(constructor)](client.md)
- [sgcl::net::imap::client](README.md)
