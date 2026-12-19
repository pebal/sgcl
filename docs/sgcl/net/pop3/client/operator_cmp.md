[sgcl](../../../README.md) › [net](../../README.md) › [pop3](../README.md) › [client](README.md)

# sgcl::net::pop3::operator== (sgcl::net::pop3::client)

```cpp
friend bool operator==(const client& a, const client& b) noexcept;
```

Whether the two handles are the same session: one a copy of the other. Two sessions connected apart differ, and two
clients that hold no session are equal. The sessions' state is not compared.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the clients |

## Return value

`true` for the same session, and for two clients that hold none.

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
    mail.append("alice", "INBOX",
                "From: carol@example.com\r\nSubject: Report\r\n\r\nLine 1\r\nLine 2\r\n");
    net::pop3::server srv;
    srv.backend = mail;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::pop3::client::options o;
    o.user = "alice";
    o.password = "secret";
    o.security = net::pop3::security::none;  // the loopback, no TLS
    net::pop3::client c = net::pop3::client::connect(l.local_endpoint().to_string(), o).value();
    net::pop3::client copy = c;
    net::pop3::client none;
    println("{} {} {}", copy == c, c == none, none == net::pop3::client());
    c.quit();
    srv.close();
    serving.wait();
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](client.md)
- [client](README.md)
