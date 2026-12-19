[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::list_options

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct list_options {
        string prefix;
        string delimiter;
        string start_after;
        string token;
        string version_marker;
        size_t max_keys = 1000;
        bool all_pages = true;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::list_options` is what a listing asks: the keys under a prefix, grouped at a delimiter (`"/"`, directories), after a key, from a page's token, a page's size, and whether every page is fetched.

## Member objects

| Member | Description |
|---|---|
| `prefix` | only the keys that start with it; all by default |
| `delimiter` | keys with it past the prefix grouped into CommonPrefixes; none by default |
| `start_after` | only the keys after it (ListObjectsV2) |
| `token` | a page's `next_token`: the page after it |
| `version_marker` | a page of versions' `next_version` |
| `max_keys` | a page's size, 1 to 1000; 1000 by default |
| `all_pages` | every page fetched and joined; `true` by default. `false`: one page, `truncated` and `next_token` set |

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
    for (auto k : {"a", "b", "c"}) {
        s3.put("photos", k, "x").value();
    }
    auto page = s3.list("photos", {.max_keys = 2, .all_pages = false}).value();
    println("{} {}", page.objects.size(), page.truncated);
    auto rest = s3.list("photos", {.token = page.next_token}).value();
    println("{}", rest.objects[0].key);
}
```

Output:

```text
2 true
c
```

## See also

- [listing](listing.md), [client::list](client/list.md)
- [s3](README.md)
