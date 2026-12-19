[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [name_server](README.md)

# sgcl::net::dns::name_server::serve, async_serve

```cpp
expected<void, io::error> serve(const string& address = ":53") const;                                // (1)
async::task<expected<void, io::error>> async_serve(const string& address = ":53") const noexcept;    // (2)
expected<void, io::error> serve(const net::udp::socket& u) const;                                    // (3)
async::task<expected<void, io::error>> async_serve(const net::udp::socket& u) const;                 // (4)
expected<void, io::error> serve(const net::listener& l) const;                                       // (5), from net::mixin::server
async::task<expected<void, io::error>> async_serve(const net::listener& l) const;                    // (6)
```

Serves until [shutdown](shutdown.md) or [close](close.md), the fields read now.

- (1–2) UDP and TCP on the address: the UDP socket bound first, the TCP listener on its port (an address of port 0
  gets one port for both).
- (3–4) The queries of a UDP socket the program bound.
- (5–6) The connections of a listener the program made: TCP, or TLS from the first byte (then DNS over TLS, as
  [serve_tls](serve_tls.md)). A connection's queries are answered as they finish, 64 in flight at most (RFC 7766).
- (1), (3), (5) wait on the calling thread, as [task::wait](../../async/task/wait.md) is for a thread; (2), (4), (6)
  are the same for a task.

(5) comes from [net::mixin::server](../mixin/server/serve.md), the form for a thread: (6) waited for. (1) and (3) are
the server's own, (1) with its default address, which hides the mixin's `serve` of an address.

## Parameters

| Parameter | Description |
|---|---|
| `address` | where to listen, `":53"`, `"127.0.0.1:5353"` |
| `u` | a bound UDP socket |
| `l` | a listener |

## Return value

`net::errc::server_closed` after shutdown() or close(); a socket's error; the error of a field that does not read (an
upstream's options, a forward zone's or a policy zone's name), before anything is served: among them `EINVAL` for an
empty handle (a default-constructed [tsig_key](../dns-tsig_key/README.md)) in `update_keys` or `transfer_keys` (`dns
serve an empty tsig key in update_keys: Invalid argument`), never a key skipped.

## Complexity

Each query linear in its answer.

## Exceptions

- (1), (3), (5) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3–6) `std::logic_error` when `u` or `l` is empty (default-constructed), at the call, before a task is made:
  the server keeps nothing of it.
- (2) None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::name_server ns;
    ns.put_zone(net::dns::zone("example.test.", {
        {.name = "www", .type = net::dns::type::a, .ttl = 300, .data = "192.0.2.10"},
    }));
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(ns.async_serve(l));
    net::dns::options o = {.servers = {"tcp://" + l.local_endpoint().to_string()}};
    println("{}", net::dns::lookup("www.example.test.", o).value()[0]);
    ns.close();
}
```

Output:

```text
192.0.2.10
```

## See also

- [serve_tls](serve_tls.md), [serve_https](serve_https.md): the encrypted faces
- [shutdown](shutdown.md)
- [sgcl::net::dns::name_server](README.md)
