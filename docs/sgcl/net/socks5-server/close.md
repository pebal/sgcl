[sgcl](../../README.md) › [net](../README.md) › [socks5](../socks5/README.md) › [server](README.md)

# sgcl::net::socks5::server::close

```cpp
void close() const;
```

At once: every listener and connection closed, the relays ended. The connections are the clients' and the
connections out the server made for them (a CONNECT's to its target, the peer a BIND took), so a relay ends at once
also when its client is done and it waits on a target that says nothing. A dial in progress is stopped (the stop token
`dial` gets is requested), and a connection out made as `close()` runs is closed as soon as it is made. The server
stays closed: a `serve` after it, or one started just before it, ends at once with `net::errc::server_closed`.

## How it works

The server keeps every connection it holds open, the clients' from their accept and the connections out from their
making to their relay's end, in one list under its lock, each entry with its place in it, so that an end takes it out in
constant work (the last entry moved into its place); `close()` copies the list and closes each, so that both ways of
every tunnel wake, the listeners first and the dials' stop last. A wake of a task (an accept, a read, a dial) that
cannot start the scheduler's worker is queued for the workers' next start rather than thrown, so `close()` throws
nothing. A BIND's name lookup in progress is not stopped: it holds no connection and ends within `timeout`.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the connections.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::socks5::server proxy;
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(proxy.async_serve(l));
    proxy.close();
    println("{}", serving.wait().error().code() == net::errc::server_closed);
}
```

Output:

```text
true
```

## See also

- [shutdown](shutdown.md)
- [server](README.md)
