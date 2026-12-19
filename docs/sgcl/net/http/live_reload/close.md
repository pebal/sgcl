[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [live_reload](README.md)

# sgcl::net::http::live_reload::close

```cpp
void close() const;
```

Ends the middleware's work: its watches end, its open event streams end, and from then on it passes every request on
untouched — no script put into a page, the endpoint's path given to the next handler. A second call does nothing.
Without it the watches end only when the last copy of the middleware has gone and the collector frees its state; a
program that stops serving, or turns live reload off while it runs, calls it to give the watches' descriptors back at
once.

## How it works

The call marks the middleware closed, then asks the watches' tasks to stop and closes the cell of changes the event
streams wait on. Each watch's task sees the stop on a free worker at once, ends, and gives its descriptors
back; each event stream's task wakes, ends its response, and the browser's `EventSource` sees the stream end. A request
already past the middleware when it is closed is served as it began.

## Parameters

None.

## Return value

None.

## Complexity

Constant; the watches' tasks and the streams end on the workers.

## Exceptions

`std::system_error` when a wake of a waiting task starts the scheduler's workers and one of them cannot be started.
The middleware is closed all the same: it passes every later request on. The stop of the watches and the end of the
event streams both run whatever the first of them throws, and the first exception is rethrown after both; a stream
whose wake could not start the workers ends once they run.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::live_reload reload({.watch = {}});
    net::http::server srv;
    srv.use(reload);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html; charset=utf-8");
        w.write("<html><body><h1>home</h1></body></html>");
    });
    net::http::response_recorder before;
    before.serve(srv, net::http::test_request("GET", "/"));
    reload.close();
    reload.close();  // again: nothing
    net::http::response_recorder after;
    after.serve(srv, net::http::test_request("GET", "/"));
    println("{} {}", before.body().contains("<script"), after.body().contains("<script"));
}
```

Output:

```text
true false
```

## See also

- [changes](changes.md)
- [live_reload](README.md)
