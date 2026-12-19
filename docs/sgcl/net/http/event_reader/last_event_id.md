[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_reader](README.md)

# sgcl::net::http::event_reader::last_event_id

```cpp
string last_event_id() const;
```

The stream's last event id as of the events [next](next.md) gave: the last event ID string of the WHATWG HTML
Standard (§9.2.6), which every empty line sets from the last `id` field read, whether the block had data or not. After
next gives an event, that event's id; once next gave the end or a failure, the string there, so a block of an `id`
without data after the last event counts (`id: 41`, `data: a`, an empty line, `id: 50`, an empty line: 41 after the
event, 50 at the end). An `id` without a value clears it; one holding NUL is ignored. It is never the id of an event
next has not given yet, though the reader parses up to 16 KiB of the stream ahead, nor of an event the end cut
(`id: 41` … `id: 42`, `data: cu`, then the end: 41). What a reconnection sends as `Last-Event-ID`.

## Parameters

None.

## Return value

The last event id; empty while the stream has set none.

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

    net::http::event_reader events(web.get(url).value());
    while (auto e = events.next()) {
        if (!*e) {
            break;
        }
    }
    println("{}", events.last_event_id());
    srv.close();
}
```

Output:

```text
2
```

## See also

- [next, async_next](next.md)
- [event_source](../event_source/README.md): the reconnection
- [sgcl::net::http::event_reader](README.md)
