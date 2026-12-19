[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [event_source](README.md)

# sgcl::net::http::event_source::close

```cpp
void close() const;
```

Closes the stream's connection and stops the reconnections: every next after it gives `io::errc::closed`, and so
does a next that runs, a reconnection waiting for its response included (the response is closed when it comes). A
copy of the source is the same source, closed with it; copies may be closed on several threads at once and beside a
running next. A stream whose body was read to its end has given its connection back to the client's pool already,
where another request may be using it, and the close leaves that connection alone. The room the stream's reader holds for an event it has begun (its
line and its data, up to `options::max_event_bytes` each) is given back at once when no next is running, else when
the last running one returns, not with the source at the collector's sweep.

Over HTTP/2 the close resets the stream, which wakes the connection's task that writes. Where that wake has to start
the scheduler's workers and the system refuses a thread, the close returns all the same: the source is closed, and
the reset is sent at the workers' next start. A source that ends its reading by itself (the stop, giving up) closes
its response the same way, on whichever thread runs its next.

It also ends the source's work with the [credentials](../credentials.md) of its client: their bytes are zeroed and
freed at once, or by a connection's request copying them on another thread as that copy ends, and the protection
spaces the client's pool kept for them after a 401 (each with a copy of the password) are dropped and zeroed. A
client of the program that shares the pool and holds the same credentials answers its next 401 again: one more round
trip.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the protection spaces of the client's pool (256 at most).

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
    println("{}", source.next()->data);
    source.close();
    println("{}", source.next().error().code() == io::errc::closed);
    srv.close();
}
```

Output:

```text
event 0
true
```

## See also

- [next, async_next](next.md)
- [sgcl::net::http::event_source](README.md)
