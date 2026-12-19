[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [assets](README.md)

# sgcl::net::http::assets::early_hints

```cpp
http::headers early_hints(string_view entry) const;
```

Returns the module's [preload](preload.md) list as `Link` fields, `<url>; rel=modulepreload`, for a 103 Early Hints
([response_writer::send_informational](../response_writer/send_informational.md)): the browser starts fetching the
modules while the handler still makes the page.

## Parameters

| Parameter | Description |
|---|---|
| `entry` | the module the page loads |

## Return value

The fields, one `Link` for each URL.

## Complexity

Linear in the modules and imports reached.

## Exceptions

`std::out_of_range` for a name the files have not.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    io::fs tree = io::memory_fs();
    tree.write_file("app.js", "import './util.js';\n").value();
    tree.write_file("util.js", "export {};\n").value();
    auto files = net::http::assets::load(tree).value();
    net::http::server srv;
    srv.route("GET /", [files](net::http::request, net::http::response_writer w) -> async::task<> {
        co_await w.async_send_informational(103, files.early_hints("app.js"));
        w.write("page");
    });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    for (auto& [code, fields] : rec.informational()) {
        println("{} Link: {}", code, fields.get("Link"));
    }
}
```

Output:

```text
103 Link: </assets/util.8e609bb71c20.js>; rel=modulepreload
```

## See also

- [preload_links](preload_links.md)
- [assets](README.md)
