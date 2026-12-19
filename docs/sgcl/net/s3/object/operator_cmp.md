[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [object](README.md)

# sgcl::net::s3::object::operator==

```cpp
friend bool operator==(const object& a, const object& b) noexcept;
```

Whether two handles are the same object.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles |

## Return value

`true` for the same object.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    s3.put("photos", "a.txt", "hello").value();
    auto o = s3.get("photos", "a.txt").value();
    auto same = o;
    println("{}", same == o);
}
```

Output:

```text
true
```

## See also

- [object](README.md)
