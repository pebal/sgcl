[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [server](README.md)

# sgcl::net::ntp::server::serve, async_serve

```cpp
expected<void, io::error> serve(const string& address = ":123") const;                                // (1)
expected<void, io::error> serve(const net::udp::socket& u) const;                                     // (2)
async::task<expected<void, io::error>> async_serve(const string& address = ":123") const noexcept;    // (3)
async::task<expected<void, io::error>> async_serve(const net::udp::socket& u) const;                  // (4)
```

Answers the requests that come until [close](close.md): each datagram read, a client's request answered at once
from the clock, anything else dropped.

1. Binds the UDP address ([udp::bind](../../udp/bind.md): `":123"`, the privileged port, or `"127.0.0.1:0"`) on
   the calling thread.
2. On a socket the program bound.
- (3–4) The same for a task.

## Parameters

| Parameter | Description |
|---|---|
| `address` | `"host:port"` or `":port"` |
| `u` | a bound UDP socket |

## Return value

`net::errc::server_closed` after [close](close.md); the bind's error (`EACCES` for port 123 without the privilege,
`EADDRINUSE`); the socket's error when it is closed by someone else.

## Complexity

A datagram read and one written per request.

## Exceptions

- (1–2) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (2), (4) `std::logic_error` when `u` is empty (default-constructed), at the call, before a task is made: the server
  keeps nothing of it.

A `clock` that throws does not end the serve: that request goes unanswered and the server's `on_error` is told (the
server's rules). The clock is read once a datagram came, never for a receive that failed.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/ntp.h>
#include <sgcl/time.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    net::ntp::server srv;
    srv.clock = [] { return int64_t(1700000000) * 1000000000; };  // a clock of the program's
    net::udp::socket u = net::udp::bind("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(u));
    auto r = net::ntp::query(u.local_endpoint().to_string());
    println("{}", r->time.format("%Y-%m-%d %H:%M"));
    srv.close();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
2023-11-14 22:13
true
```

## See also

- [close](close.md)
- [query, async_query](../query.md)
- [server](README.md)
