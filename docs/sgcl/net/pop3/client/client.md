[sgcl](../../../README.md) › [net](../../README.md) › [pop3](../README.md) › [client](README.md)

# sgcl::net::pop3::client::client

```cpp
client() noexcept = default;             // (1)
client(const client& other) noexcept;    // (2), implicitly declared
```

1. No session: `!c` is `true`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; [connect](connect.md) makes a session.
2. The same session: the handle copied, equal to `other`.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the client to share |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/imap.h>
#include <sgcl/net/pop3.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::imap::memory_backend mail;
    mail.add_user("alice", "secret");
    mail.append("alice", "INBOX", "From: bob@example.com\r\nSubject: Lunch\r\n\r\nNoon?\r\n");
    net::pop3::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::pop3::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::pop3::security::none;  // the loopback, no TLS
    net::pop3::client none;
    net::pop3::client c = net::pop3::client::connect(l.local_endpoint().to_string(), o).value();
    net::pop3::client copy = c;
    println("{} {}", bool(none), copy == c);
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
false true
```

## See also

- [connect](connect.md)
- [client](README.md)
