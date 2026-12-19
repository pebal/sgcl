[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [response_writer](README.md)

# sgcl::net::http::response_writer::json

```cpp
template<class T>
expected<void, io::error> json(const T& value, int code = 200);                                // (1)
template<class V, class T>
expected<void, io::error> json(const V& value, const mapper_view<T>& view, int code = 200);    // (2)
```

A value as the response's JSON, Gin's `c.JSON`, FastAPI's return of a model: the status `code`, `Content-Type:
application/json`, and the value's text by [json::stringify](../../../encoding/json/stringify.md) — a type of the
program's through its `describe`, a container, an `encoding::json` — in place of what was buffered. A value JSON has
no text for (NaN, a cycle) answers 500 and is the error. A writer that takes no more writes (one kept past its
response, or one that holds an error) is told first: json returns what [write](write.md) would refuse with, encodes
nothing and leaves the response as it is. Else the text goes through write, whose result json returns.

1. By the default views of the types.
2. Every `T` of the value through a [view](../../../core/mapper_view/README.md) of `T`, by
   [json::stringify](../../../encoding/json/stringify.md)`(value, view)`: a public view leaves out what the response
   must not show, wherever a `T` stands in it.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `code` | the status, 200 to 999; 200 by default |
| `view` | (2) the view the `T`s are written through |

## Return value

Nothing; or, first, what [write](write.md) would refuse with: `io::errc::closed` after the response has ended, the
writer's first error once it holds one (a [flush](flush.md) that failed, a file that could not be read, a field that
cannot be sent), with nothing encoded and nothing of the response changed; else the error of the value's text, its
path where it failed (the response then a 500); else the error of the write of the text.

## Complexity

Linear in the size of the value's text.

## Exceptions

`invalid_argument` when `code` is not 200 to 999, whatever the writer's state; the response is left as it was.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

struct user {
    int id = 0;
    string name;

    void describe(field_list& f) {
        f.add("id", id);
        f.add("name", name);
    }
};

int main() {
    net::http::server srv;
    srv.route("POST /users", [](net::http::request, net::http::response_writer w) {
        w.json(user{7, "ann"}, 201);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::client web;
    auto r = web.post(base + "/users", "application/json", "{}");
    println("{} {}", r->status(), r->header("Content-Type"));
    println("{}", r->text().value());
    srv.close();
}
```

Output:

```text
201 application/json
{"id":7,"name":"ann"}
```

What json returns on a writer kept past its response:

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::server srv;
    async::channel<net::http::response_writer> kept(1);
    srv.route("GET /", [&kept](net::http::request, net::http::response_writer w) {
        println("{}", w.json(vector<int>{1, 2}).has_value());
        kept.try_send(w);
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));

    net::http::client web;
    auto r = web.get("http://127.0.0.1:" + to_string(l.local_endpoint().port()) + "/");
    println("{}", r->text().value());
    net::http::response_writer late = kept.receive().wait().value();
    println("{}", late.json(vector<int>{3}).error().is_closed());
    srv.shutdown();
}
```

Output:

```text
true
[1,2]
true
```

## See also

- [request::json, async_json](../request/json.md)
- [write](write.md)
- [sgcl::net::http::response_writer](README.md)
