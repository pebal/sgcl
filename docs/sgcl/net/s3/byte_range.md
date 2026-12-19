[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::byte_range

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct byte_range {
        uint64_t first = 0;
        optional<uint64_t> last;
    };
}
```

`sgcl::net::s3::byte_range` is a part of an object: its bytes `first` to `last`, both included; to its end when `last` is none. A read of a range gives those bytes alone ([get_options](get_options.md)).

## Member objects

| Member | Description |
|---|---|
| `first` | the first byte |
| `last` | the last byte; none: to the end |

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
    auto o = s3.get("photos", "a.txt", {.range = net::s3::byte_range{7, 8}}).value();
    println("{} of {}", o.text().value(), o.info().size);
}
```

Output:

```text
S3 of 10
```

## See also

- [get_options](get_options.md), [object::content_range](object/content_range.md)
- [s3](README.md)
