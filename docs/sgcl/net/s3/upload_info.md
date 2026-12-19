[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::upload_info

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct upload_info {
        string key;
        string upload_id;
        time::datetime initiated;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::upload_info` is a multipart upload in progress as [list_multipart_uploads](client/list_multipart_uploads.md) gives it.

## Member objects

| Member | Description |
|---|---|
| `key` | the key it writes |
| `upload_id` | its id |
| `initiated` | when it began |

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
    auto ups = s3.list_multipart_uploads("photos").value();
    println("{} {}", ups[0].key, ups[0].upload_id == id);
}
```

Output:

```text
big.bin true
```

## See also

- [client::list_multipart_uploads](client/list_multipart_uploads.md)
- [s3](README.md)
