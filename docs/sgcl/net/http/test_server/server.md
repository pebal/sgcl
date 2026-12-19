[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [test_server](README.md)

# sgcl::net::http::test_server::server

```cpp
http::server server() const;
```

Returns the [server](../server/README.md) serving, a copy of its handle: it shows what the test server serves
with, its settings as the [options](../test_server-options.md) made them (`http2`, `h2c`). Its routes are the test
server's, given to the constructor and fixed by the serve that began there: a [route](../server/route.md),
[use](../server/use.md) or [not_found](../server/not_found.md) through it throws `std::logic_error`, as on any server
whose serve began. Its settings were read when the test server started; changed on the copy, they do not reach the
serving.

## Parameters

None.

## Return value

The server.

## Complexity

Constant.

## Exceptions

`invalid_argument` for a moved-from server.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

#include <stdexcept>

using namespace sgcl;

int main() {
    net::http::server routes;
    routes.route("GET /hello", [](net::http::request, net::http::response_writer w) {
        w.write("hello\n");
    });
    net::http::test_server ts(routes, {.http2 = true});
    net::http::server serving = ts.server();
    println("serving: http2 {}, h2c {}", serving.http2, serving.h2c);
    println("the program's: h2c {}", routes.h2c);
    print("{}", ts.client().get(ts.url() + "/hello")->text().value());
    try {
        serving.route("GET /late", [](net::http::request, net::http::response_writer w) {
            w.write("late\n");
        });
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
serving: http2 true, h2c true
the program's: h2c false
hello
sgcl::net::http::server::route: called after a serve began (routes, middleware and not_found are given before serve)
```

## See also

- [server::route](../server/route.md): the routes, given before the serve
- [test_server](test_server.md): the routes given
- [sgcl::net::http::test_server](README.md)
