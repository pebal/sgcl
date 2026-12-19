[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_source](README.md)

# sgcl::net::http::event_source::retry

```cpp
duration retry() const;
```

The reconnection time now: the last `retry` the stream set as of the events given, one in a block without data
included, or `options::retry` (3 s by default) while it set none.

## Parameters

None.

## Return value

The reconnection time.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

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
    srv.route("GET /events", [](net::http::request, net::http::response_writer w) -> async::task<> {
        net::http::event_stream events(w);
        for (int i : range(3)) {
            net::http::event e;
            e.type = "tick";
            e.id = to_string(i);
            e.data = "event " + to_string(i);
            co_await events.async_send(e);
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/events";
    net::http::client web;
    web.proxy = net::http::proxy();

    net::http::event_source source(web, url, net::http::event_source::options());
    source.next();
    println("{}", source.retry().to_string());
    source.close();
    srv.close();
}
```

Output:

```text
3s
```

## See also

- [next, async_next](next.md)
- [options](../event_source-options.md)
- [sgcl::net::http::event_source](README.md)
