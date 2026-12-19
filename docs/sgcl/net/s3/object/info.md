[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [object](README.md)

# sgcl::net::s3::object::info

```cpp
const object_info& info() const noexcept;
```

What describes the object, from the response's fields: its size (the whole object's, also for a range), ETag, time, type, version, metadata.

## Parameters

None.

## Return value

The [object_info](../object_info.md).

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
    println("{} {}", o.info().etag, o.info().content_type);
}
```

Output:

```text
5d41402abc4b2a76b9719d911017c592 text/plain; charset=utf-8
```

## See also

- [object](README.md)
