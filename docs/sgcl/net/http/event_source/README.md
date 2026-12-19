[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::event_source

```cpp
#include <sgcl/net/http/events.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class event_source {
    public:
        using families = sgcl::families<net::family::event_stream_reader>;

        struct options;   // the fields, the reconnection time, the reconnections, the limit, a stop
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::event_source` is a client of a stream of Server-Sent Events that reconnects, as a browser's
`EventSource` does (the WHATWG HTML Standard, §9.2.2-§9.2.3): [next](next.md) gives the next [event](../event.md),
connecting at the first and again whenever the stream ends or the connection fails, after the reconnection time the
stream set, with `Last-Event-ID` the stream's last event id as of the events it gave, so that a server can resume
where it was. It goes through a [client](../client/README.md): one of default settings, or one given, with its proxy
and TLS settings.

A handle of one word: copies are the same source. Nothing is sent before the first next.

## Rules

- **The request**: `GET` with `Accept: text/event-stream`, `Cache-Control: no-cache`, the fields of
  [options](../event_source-options.md), `Last-Event-ID` once the stream set an id: the id without the spaces at its
  ends, and none for an id holding a control byte, which a field cannot carry (every reconnection would fail before
  it is sent).
- **Reconnection**: when the stream ends or its connection fails, after the stream's last `retry` (one in a block
  without data included), or `options::retry` (3 s) while it gave none; the new stream's reader starts from the last
  event id. A reconnection that gives no event counts against `options::max_reconnects` (no end by default); an event
  clears the count.
- **The last event id** a reconnection sends is the stream's as of the events it gave: the last event's id, or after
  a stream's end an `id` in a block without data after it. An event the end cut is sent again by a server that
  resumes after the id (a stream cut inside event 42 reconnects with `Last-Event-ID: 41`); a stream that gives
  nothing keeps it; an `id` without a value clears it, and the reconnection sends none.
- **Giving up**, for good, as `EventSource` fails the connection: a status other than 200 (204 No Content is how a
  server tells it to stop), a `Content-Type` other than `text/event-stream`, the reconnections spent, an event past
  `options::max_event_bytes`, the stop, [close](close.md). Every next after it gives the same error.
- `next` blocks a thread of the program; a task awaits `async_next`.
- A handle of one word: a copy is the same source and equal to it ([operator==](operator_cmp.md)), and a move copies
  the word, so a moved-from handle is still the source. It takes part in the atomics by its word
  ([atomic](../../../core/atomic-handle/README.md)), `atomic<net::http::event_source>`, compared by identity.
- A source without a stream (default-constructed) answers [operator bool](operator_bool.md) with `false` and `==`;
  every other operation throws `std::logic_error` at the call, an async form before its task is made.

## Member types

| Type | Definition |
|---|---|
| [options](../event_source-options.md) | the fields, the reconnection time, the reconnections, the limit, a stop |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](event_source.md) | a source of a URL, through a client of default settings or one given |
| [next, async_next](next.md) | the next event, reconnecting as needed |
| [last_event_id](last_event_id.md) | the stream's last event id, as of the events given |
| [retry](retry.md) | the reconnection time now |
| [close](close.md) | closes the stream, no more reconnections |
| [operator bool](operator_bool.md) | whether there is a source |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same source |

## Example

A server that resumes after `Last-Event-ID`, a stream at a time:

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.route("GET /feed", [](net::http::request req,
                              net::http::response_writer w) -> async::task<> {
        string last = req.header("Last-Event-ID");
        int from = last.empty() ? 1 : parse<int>(last).value() + 1;
        net::http::event_stream events(w);
        net::http::event e;
        e.retry = 20 * millisecond;
        e.id = to_string(from);
        e.data = "item " + to_string(from);
        co_await events.async_send(e);  // one a stream, then the end
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = "http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/feed";

    net::http::event_source feed(url);
    for (int i : range(3)) {
        println("{}", feed.next()->data);
    }
    feed.close();
    srv.close();
}
```

Output:

```text
item 1
item 2
item 3
```

## See also

- [event_reader](../event_reader/README.md): a stream read once
- [event_stream](../event_stream/README.md): the server's side
- [client](../client/README.md): what it goes through
- The WHATWG HTML Standard §9.2.3; `tests/net/http/events.cpp` (reconnection against this module's server and Go's)
- [family::event_stream_reader](../../family/event_stream_reader.md): the family of the readers of events
