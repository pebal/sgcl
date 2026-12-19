[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_source](README.md)

# sgcl::net::http::event_source::last_event_id

```cpp
string last_event_id() const;
```

The stream's last event id as of the events it gave, what a reconnection sends as `Last-Event-ID`: the id of the
last event, or after a stream's end an `id` in a block without data after it (the reader's
[last_event_id](../event_reader/last_event_id.md)). Never the id of an event the end cut, so a server that resumes
after the id sends that event again (a stream cut inside event 42 reconnects with `Last-Event-ID: 41`). A stream that
gives nothing keeps it; an `id` without a value clears it, and the reconnection sends none. Empty while no stream
has set one.

## Parameters

None.

## Return value

The last event id.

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
    source.next();
    println("{}", source.last_event_id());
    source.close();
    srv.close();
}
```

Output:

```text
1
```

## See also

- [next, async_next](next.md)
- [sgcl::net::http::event_source](README.md)
