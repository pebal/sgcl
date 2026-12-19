[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [load_shed](README.md)

# sgcl::net::http::load_shed::shed

```cpp
uint64_t shed() const noexcept;
```

Returns how many requests the middleware has answered 503 so far, of every copy of it: what a program exports as a
metric to see that its servers shed.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::load_shed shedder;
    net::http::server srv;
    srv.use(shedder);
    srv.route("GET /", [](net::http::request, net::http::response_writer w) { w.write("ok"); });
    net::http::response_recorder rec;
    rec.serve(srv, net::http::test_request("GET", "/"));
    println("shed {}", shedder.shed());
}
```

Output:

```text
shed 0
```

## See also

- [load_shed](README.md)
