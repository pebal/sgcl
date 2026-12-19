[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::header

```cpp
string header(string_view name) const noexcept;
```

Returns the value of the first field named `name`, found in any ASCII case, Go's `r.Header.Get`: `headers().get(name)`
([get](../headers/get.md)). On the server the fields are those of the head as it came; of a request the program
built, those it set.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the field, in any case |

## Return value

The value, or `""` when there is no field of the name.

## Complexity

Linear in the number of fields.

## Exceptions

None.

## Notes

The `Authorization` a program gives by [set_authorization](set_authorization.md),
[set_bearer_token](set_bearer_token.md) or [set_basic_auth](set_basic_auth.md) is the request's secret, not a field:
`header("Authorization")` does not show it, [authorization](authorization.md) does. A received request's
`Authorization` is a field, as it came. A request the program builds in its own process
([test_request](../test_request.md)) with the secret shows nothing of it here: a handler of the program's own reading
this call sees only a field, where the library's middlewares read the secret first
([authorization](authorization.md#notes)).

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
        w.write("[" + req.header("user-agent") + "] [" + req.header("X-Missing") + "]\n");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string base = "http://127.0.0.1:" + to_string(l.local_endpoint().port());

    net::http::request req("GET", base + "/");
    req.set_header("User-Agent", "notes/1.0");
    net::http::client web;
    print("{}", web.send(req)->text().value());
    srv.close();
}
```

Output:

```text
[notes/1.0] []
```

## See also

- [headers](headers.md): every field
- [authorization](authorization.md): the secret `Authorization`
- [sgcl::net::http::request](README.md)
