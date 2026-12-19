[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [websocket](README.md)

# sgcl::net::http::websocket::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle has a connection: `false` for a default-constructed one, `true` for one made by connect or accept,
closed or not.

## Parameters

None.

## Return value

Whether there is a connection.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("/echo", [](net::http::request req, net::http::response_writer w) -> async::task<> {
        net::http::websocket ws = (co_await net::http::websocket::async_accept(req, w)).value();
        while (auto m = co_await ws.async_receive()) {
            m->binary ? co_await ws.async_send(m->data) : co_await ws.async_send(m->text());
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "ws://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/echo";

    net::http::websocket none;
    net::http::websocket ws = net::http::websocket::connect(url).value();
    println("{} {}", (bool)none, (bool)ws);
    if (auto done = ws.close(); !done) println("{}", done.error().message());
    srv.close();
}
```

Output:

```text
false true
```

## See also

- [(constructor)](websocket.md)
- [sgcl::net::http::websocket](README.md)
