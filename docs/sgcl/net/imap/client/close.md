[sgcl](../../../README.md) › [net](../../README.md) › [imap](../README.md) › [client](README.md)

# sgcl::net::imap::client::close

```cpp
expected<void, io::error> close() const;
```

Closes the connection now, without LOGOUT: the commands in progress in other tasks end with io's `errc::closed`, and
so does every command after it.

## Parameters

None.

## Return value

Nothing, or the error of the socket's close.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    if (auto done = session.close(); !done) println("{}", done.error().message());
    println("{}", session.is_closed());
    srv.close();
}
```

Output:

```text
true
```

## See also

- [logout](logout.md)
- [is_closed](is_closed.md)
- [sgcl::net::imap::client](README.md)
