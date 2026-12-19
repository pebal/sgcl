[sgcl](../README.md) › [net](README.md)

# sgcl::net::peer_credentials

```cpp
#include <sgcl/net/connection.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct peer_credentials {
        uint32_t uid = 0;
        uint32_t gid = 0;
        int pid = 0;
    };
}
```

`sgcl::net::peer_credentials` is who is at the other end of a unix-domain connection, as the kernel saw it when the
connection was made: what [connection::peer_credentials](connection/peer_credentials.md) gives, and what a local
daemon decides by who may do what (the Docker socket, polkit, systemd's). A value: nothing allocated. Go's
`unix.Ucred` from `GetsockoptUcred`, which Go has for Linux only.

## Member objects

| Member | Description |
|---|---|
| `uid` | the effective user id of the process at the other end |
| `gid` | its effective group id |
| `pid` | its process id; 0 where the system does not say (it does on macOS and Linux) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

#include <unistd.h>

using namespace sgcl;

int main() {
    net::listener l = net::unix_domain::listen("daemon.sock");
    net::connection client = net::unix_domain::connect("daemon.sock");
    net::connection server = l.accept();
    net::peer_credentials who = server.peer_credentials();
    println("{} {} {}", who.uid == ::getuid(), who.gid == ::getgid(), who.pid == ::getpid());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true true true
```

## See also

- [connection::peer_credentials](connection/peer_credentials.md)
- [unix_domain](unix_domain/README.md)
