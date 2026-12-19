[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [object](README.md)

# sgcl::net::s3::object::content_range

```cpp
optional<pair<uint64_t, uint64_t>> content_range() const noexcept;
```

The first and the last byte of a range read (Content-Range); none for the whole object.

## Parameters

None.

## Return value

The range, or none.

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
    s3.put("photos", "a.txt", "Hello, S3!").value();
    auto o = s3.get("photos", "a.txt", {.range = net::s3::byte_range{7, {}}}).value();
    println("{}-{} {}", o.content_range()->first, o.content_range()->second, o.text().value());
}
```

Output:

```text
7-9 S3!
```

## See also

- [object](README.md)
