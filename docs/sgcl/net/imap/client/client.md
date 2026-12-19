[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::client

```cpp
client() noexcept;                       // (1)
client(const client& other) noexcept;    // (2)
```

1. Constructs a client of no connection: [operator bool](operator_bool.md) is `false`. `operator bool` and `==` work
   on it, and every other operation throws `std::logic_error` at the call, an async form before its task is made. A
   client comes from [connect](connect.md).
2. The same connection as `other`: a client is a handle, its copies one connection, equal to `other`. A move is the
   copy.

## Parameters

| Parameter | Description |
|---|---|
| `other` | another client |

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
    mail.append("alice", "INBOX", "From: Bob <bob@example.com>\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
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
    net::imap::client none;
    net::imap::client same = session;
    println("{} {}", bool(none), bool(same));
    same.noop();
    srv.close();
}
```

Output:

```text
false true
```

## See also

- [connect](connect.md)
- [operator bool](operator_bool.md)
- [sgcl::net::imap::client](README.md)
