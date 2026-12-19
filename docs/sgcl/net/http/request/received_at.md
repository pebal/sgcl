[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::received_at

```cpp
time_point received_at() const noexcept;
```

Returns when a server began to read the request's head, on [clock](../../../core/clock/README.md): the moment its
first bytes were there to read (over HTTP/2, when its HEADERS were decoded). The time from it to the handler is what
the request waited in the server, the start of the queue delay a [load_shed](../load_shed/README.md) measures. A
request a program made for a client, and one of [test_request](../test_request.md), gives the clock's epoch,
`time_point()`.

## How it works

The time is the clock read the server makes anyway before it reads a head: keeping it costs no second read.

## Parameters

None.

## Return value

The instant, or `time_point()` for a request no server received.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        bool stamped = req.received_at() != time_point() && req.received_at() <= sgcl::clock::now();
        w.write(stamped ? "stamped\n" : "not stamped\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::http::client web;
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());
    print("{}", web.get(base + "/")->text().value());
    println("{}", net::http::test_request("GET", "/").received_at() == time_point());
    srv.close();
}
```

Output:

```text
stamped
true
```

## See also

- [load_shed](../load_shed/README.md): the queue delay
- [sgcl::net::http::request](README.md)
