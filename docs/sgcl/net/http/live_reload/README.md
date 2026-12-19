[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md)

# sgcl::net::http::live_reload

```cpp
#include <sgcl/net/http/live_reload.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    class live_reload;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

Live reload for development, a [middleware](../middleware.md): a page reloads itself in the browser when a file it was
made from changes — a template, a script, a stylesheet — without a tool beside the program, as browser-sync and Vite's
dev server do. A change of stylesheets alone loads them again in place, keeping the page's state. Never for
production: `if (dev) srv.use(net::http::live_reload());`. Go's standard library has none.

## Rules

- Every HTML response written whole (`text/html`, not flushed, not encoded already, not a 206 or a HEAD, with a body,
  of at most 4 MiB) gets a script of about 300 bytes before its last `</body>` in any case, or at its end when it has
  none, with the request's CSP nonce when a [csp](../csp/README.md) runs before it. Its `Content-Length` and `ETag` go:
  the bytes changed.
- Compression belongs outside it ([compression](../compression/README.md) used before it): a response already encoded
  is left as it is.
- The script listens to the endpoint's Server-Sent Events: `reload` reloads the page, `css` (when every changed file
  was a `.css`) gives each stylesheet link a new `?v=` so that it loads again.
- At most 64 event streams at once (a further one is 503); each is sent a comment every 15 s, which ends a stream
  whose browser has gone.
- A request over an address that is not the loopback's logs a warning once through slog: what serves files to a
  network is no development server.
- A handle of one word: copies share the watches and are equal ([operator==](operator_cmp.md)), two made apart are
  not; it takes part in the atomics by its word ([atomic](../../../core/atomic-handle/README.md)). The watches end at
  [close](close.md), or, without it, when the collector frees the state after the last copy has gone.

## How it works

The middleware starts an [io::watch](../../../io/watch.md) of each directory, recursive, when it is made. A task of each
takes the events within `coalesce` of the first as one change and publishes it to an
[async::watch](../../../async/watch/README.md) cell; each event stream, a task of its request, waits on that cell, a
15-second timer and the request's stop, so an idle page costs one waiting task and no polling. The script is put into a
page as the head is made: the body, in memory already, is copied once with the script inserted. A page served without
changes costs a search for `</body` from the end. [close](close.md) asks the watches' tasks to stop, each giving its
descriptors back as it sees the stop, and closes the cell, which ends every stream. A constructor out of which
`std::system_error` comes part way (a thread it may start, the reactor's or a worker of the scheduler, not to be made
for a later directory) ends at that throw what it started for the directories before, as [close](close.md) does: their
watches' stop is requested and the cell closed. Their tasks give the descriptors back at their next run, the workers'
next start when the throw was theirs. The program holds nothing of a middleware whose constructor threw, and no
descriptor the library opened for it waits for the collector. On macOS each watch's FSEvents stream is released with the
rest, and the framework closes its own descriptors, on the watched directory and the directories above it (about one a
directory of the path while the stream runs), on its queue shortly after the release, not by the time it returns.

On macOS each watch is also woken by the kernel's note on each of its tree's first 256 directories, within
milliseconds of an entry made, removed or renamed in one, whatever FSEvents' daemon does
([io::watch_text_files](../../../io/watch_text_files.md) has the same notes, with their costs and what they miss).
Such a wake names no path, so it decides nothing alone. When no path has come by the end of the `coalesce` window, the
task waits up to 1 s more for the daemon's records, which name the paths, and takes those within `coalesce` of the
first of them; then the change is `css` when every path was a stylesheet, and a reload when another came or none did.
With the daemon on time the result is the one it was without the notes, a single `css` for stylesheets alone; with the
daemon behind, the page reloads about 1 s after the window, and the daemon's records, when they come, are a second
change. A file saved in place, with no entry made or renamed, waits for the daemon.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](live_reload.md) | the middleware: its watches started |
| [changes](changes.md) | the changes sent so far |
| [close](close.md) | the watches and the event streams ended, later requests passed on |
| [wrap](wrap.md) | the middleware around one handler |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same watches |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::live_reload({.watch = {"templates"}}));
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html; charset=utf-8");
        w.write("<html><body><h1>home</h1></BODY></html>");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    string page = rec.body();
    println("{}", page.substr(0, 28));
    println("{}", page.substr(page.find("</BODY>")));
    println("{} bytes added", page.size() - 39);
}
```

Output:

```text
<html><body><h1>home</h1><sc
</BODY></html>
292 bytes added
```

## See also

- [live_reload_options](../live_reload_options.md)
- [event_stream](../event_stream/README.md): the events
- [middleware](../middleware.md)
- [sgcl::net::http](../README.md)
