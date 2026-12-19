[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response](README.md)

# sgcl::net::http::response::close

```cpp
void close() const noexcept;
```

Gives the body up without reading it, and without waiting, Go's `resp.Body.Close()` before the end: when the rest of
the body is already in the connection's buffer it is dropped and the connection goes back to the client's pool;
otherwise the connection is closed. Over HTTP/2 a body not read to its end resets its stream (`CANCEL`), and the
connection goes on carrying the other requests. A body read to its end has given its connection back already, and
the close does nothing more. A response neither read nor closed keeps its connection out of the pool until the
collector finds it.

Over HTTP/2 the reset wakes the connection's task that writes. Where that wake has to start the scheduler's workers
and the system refuses a thread, the close returns all the same: the body is closed, and the reset is sent at the
workers' next start.

Over HTTP/1.1 a connection that goes back to the pool gets its idle expiry (`idle_timeout`), a timer of the library's
timers' thread. Where that thread is not running and the system refuses to start it, the close returns all the same
and the expiry waits for the thread's next start, which the next timer of the program makes; it then closes the
connection at its time, or at once when that time has passed. Until then the client's next request to the same origin
takes the connection, or closes it when it has stood idle longer than `idle_timeout`, and
[close_idle_connections](../client/close_idle_connections.md) closes it.

The close may come from another thread while the body is read: a read running then is stopped and ends with
`io::errc::closed`, and once it has returned the body is given up as above (over HTTP/1.1 the connection closed, a
stopped read's connection never going back to the pool). A read that reached the body's end before the close keeps
what it read, its connection back in the pool; the end is taken once, by whichever side comes first. Every read of
the body after the close, and a `text`, `bytes` or `json` begun after it, ends with `io::errc::closed`, as Go's reads
end with `http: read on closed response body`. A second close does nothing.

## Parameters

None.

## Return value

None.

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
    srv.route("GET /", [](net::http::request req, net::http::response_writer w) {
        w.write(to_string(req.remote_endpoint().port()));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    net::http::response first = web.get(base + "/");
    string port = first.text().value();
    net::http::response unread = web.get(base + "/");  // its body is in the buffer already
    unread.close();
    string again = web.get(base + "/")->text().value();
    println("the connection went back: {}", port == again);
    srv.close();
}
```

Output:

```text
the connection went back: true
```

## See also

- [body](body.md): the body as a stream, with no close of its own
- [sgcl::net::http::response](README.md)
