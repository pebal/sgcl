[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [live_reload](README.md)

# sgcl::net::http::live_reload::live_reload

```cpp
explicit live_reload(const live_reload_options& o = {});
```

Makes the middleware and starts its watches: an [io::watch](../../../io/watch.md) of each directory of the options,
recursive, and a task of each that sends its changes. A directory that is not there now is left out: it is not watched
when it appears later.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the directories, the endpoint, the coalescing time |

## Complexity

Linear in the directories, plus what the system's watches cost to set up.

## Exceptions

`std::system_error` when a thread the constructor may start cannot be made: the reactor's, at the first watch of the
process, or a worker of the scheduler for a watch's task. What it started for the directories before is ended at that
throw, as [close](close.md) ends it ([How it works](README.md#how-it-works)).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::live_reload reload({.watch = {"no-such-directory"}});
    net::http::server srv;
    srv.use(reload);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) {
        w.write("plain text");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("{} {}", rec.body(), reload.changes());
}
```

Output:

```text
plain text 0
```

## See also

- [live_reload](README.md)
