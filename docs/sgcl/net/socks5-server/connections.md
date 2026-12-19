[sgcl](../../README.md) › [net](../README.md) › [socks5](../socks5/README.md) › [server](README.md)

# sgcl::net::socks5::server::connections

```cpp
size_t connections() const noexcept;
```

The clients being served: their handshakes and relays. A client closed at its accept (outside `clients`, past
`max_connections` or past `max_connections_per_address`) is not counted once it is closed: its slot of `max_connections`
is taken before the check and given back before the close, so while a refused client is checked the count may read one
higher for each listener of the server.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    // a target: an echo of one line
    net::listener target = net::tcp::listen("127.0.0.1:0");
    auto echoing = async::spawn([](net::listener l) -> async::task<> {
        auto c = co_await l.async_accept();
        if (c) {
            co_await c->async_copy_to(*c);
            if (auto done = co_await c->async_close(); !done) println("{}", done.error().message());
        }
    }(target));
    net::socks5::server proxy;
    proxy.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(proxy.async_serve(l));
    net::connection c = net::socks5::connect(l.local_endpoint().to_string(), target.local_endpoint().to_string()).value();
    println("{}", proxy.connections());
    if (auto done = c.close(); !done) println("{}", done.error().message());
    proxy.close();
    serving.wait();
}
```

Output:

```text
1
```

## See also

- [serve](serve.md)
- [server](README.md)
