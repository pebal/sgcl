[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::listing

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct listing {
        vector<object_info> objects;
        vector<string> prefixes;
        bool truncated = false;
        string next_token;
        string next_version;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::listing` is a page of a bucket's keys (ListObjectsV2) or of their versions (ListObjectVersions), or all of them: [client::list](client/list.md) and [list_versions](client/list_versions.md) give one.

## Member objects

| Member | Description |
|---|---|
| `objects` | the objects, in the keys' byte order; versions the newest first |
| `prefixes` | CommonPrefixes: the keys grouped at the delimiter, each once |
| `truncated` | more pages follow (a listing of one page) |
| `next_token` | the next page's continuation token (of versions: the key marker) |
| `next_version` | of versions: the next page's version id marker |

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
    for (auto k : {"2026/a.jpg", "2026/b.jpg", "2025/c.jpg", "readme.txt"}) {
        s3.put("photos", k, "x").value();
    }
    auto l = s3.list("photos", {.delimiter = "/"}).value();
    for (auto& p : l.prefixes) {
        println("{}", p);
    }
    for (auto& o : l.objects) {
        println("{}", o.key);
    }
}
```

Output:

```text
2025/
2026/
readme.txt
```

## See also

- [list_options](list_options.md), [client::list](client/list.md)
- [s3](README.md)
