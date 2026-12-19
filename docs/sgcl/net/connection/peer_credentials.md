[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::peer_credentials

```cpp
expected<net::peer_credentials, io::error> peer_credentials() const;
```

Who is at the other end of a unix-domain connection: the user and group ids of that process and its id
([peer_credentials](../peer_credentials.md)), as the kernel recorded them when the connection was made — at the
other side's `connect` for an accepted connection, at the listener's `listen` for the connecting side. A process that
changes its user afterwards, or passes the socket on, does not change them. Linux's `SO_PEERCRED`, macOS's
`getpeereid` with `LOCAL_PEERPID`; the other BSDs give no process id. Over TLS, those of the socket under it.

## Parameters

None.

## Return value

The credentials. Or the [io::error](../../io/error/README.md): `EOPNOTSUPP` for TCP, TLS over TCP and a pair in
memory; `io::errc::closed` after [close](close.md); the system's error.

## Complexity

Constant: one call of the system.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

#include <unistd.h>

using namespace sgcl;

int main() {
    net::listener l = net::unix_domain::listen("app.sock");
    net::connection client = net::unix_domain::connect("app.sock");
    net::connection server = l.accept();
    auto who = server.peer_credentials();
    println("same user: {}", who->uid == ::getuid());
    net::listener tcp = net::tcp::listen("127.0.0.1:0");
    net::connection c = net::tcp::connect(tcp.local_endpoint());
    println("tcp: {}", c.peer_credentials().error().code().message());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
same user: true
tcp: Operation not supported on socket
```

## See also

- [peer_credentials](../peer_credentials.md)
- [path](path.md)
- [send_descriptors](send_descriptors.md)
- [sgcl::net::connection](README.md)
