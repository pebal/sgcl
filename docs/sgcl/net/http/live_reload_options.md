[sgcl](../../README.md) › [net](../README.md) › [http](README.md)

# sgcl::net::http::live_reload_options

```cpp
#include <sgcl/net/http/live_reload.h>   // or <sgcl/net/http.h>

namespace sgcl::net::http {
    struct live_reload_options {
        vector<string> watch = {string("templates"), string("static")};
        string endpoint = "/__sgcl/live";
        duration coalesce = std::chrono::milliseconds(100);
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::http::live_reload_options` is what a [live_reload](live_reload/README.md) watches and where its pages
listen: a plain struct, its fields set by name.

## Member objects

| Member | Description |
|---|---|
| `watch` | the directories of the disk watched, each with all below it ([io::watch](../../io/watch.md), recursive); one that is not there is left out. `templates` and `static` by default |
| `endpoint` | the path of the event stream the pages' script listens to; `/__sgcl/live` by default |
| `coalesce` | the changes within this time of the first sent as one, so that an editor's save of several files reloads once; 100 ms by default. On macOS a change woken by a kernel note alone, which names no file, waits up to 1 s past it for FSEvents' records ([How it works](live_reload/README.md#how-it-works)) |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    srv.use(net::http::live_reload({.watch = {}, .endpoint = "/dev/events"}));
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.set_header("Content-Type", "text/html");
        w.write("<body>home</body>");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{}", rec.body().contains("new EventSource(\"/dev/events\")"));
}
```

Output:

```text
true
```

## See also

- [live_reload](live_reload/README.md)
- [sgcl::net::http](README.md)
