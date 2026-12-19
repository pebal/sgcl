[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::part_info

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct part_info {
        int number = 0;
        string etag;
        uint64_t size = 0;
        time::datetime last_modified;
        string checksum;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::part_info` is a part of a multipart upload as [list_parts](client/list_parts.md) gives it.

## Member objects

| Member | Description |
|---|---|
| `number` | the part's number, 1 to 10000 |
| `etag` | its ETag |
| `size` | its bytes |
| `last_modified` | when it was uploaded |
| `checksum` | the part's [checksum](checksum.md), base64, of the upload's algorithm; empty: none kept |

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
    auto id = s3.create_multipart("photos", "big.bin").value();
    s3.upload_part("photos", "big.bin", id, 1, string("part one")).value();
    auto parts = s3.list_parts("photos", "big.bin", id).value();
    for (auto& p : parts) {
        println("{} {}", p.number, p.size);
    }
}
```

Output:

```text
1 8
```

## See also

- [client::list_parts](client/list_parts.md)
- [s3](README.md)
