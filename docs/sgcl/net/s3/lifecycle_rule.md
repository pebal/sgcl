[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::lifecycle_rule

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct lifecycle_rule {
        string id;
        string prefix;
        optional<int> expire_days;
        optional<int> noncurrent_expire_days;
        optional<int> abort_multipart_days;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::lifecycle_rule` is a rule of a bucket's lifecycle: the part of S3's LifecycleConfiguration the [server](server/README.md) applies — expiry of current versions, of noncurrent ones, and of multipart uploads left unfinished. [client::set_lifecycle](client/set_lifecycle.md) sends rules to any service.

## Member objects

| Member | Description |
|---|---|
| `id` | the rule's name |
| `prefix` | the keys it applies to; empty: every key |
| `expire_days` | current versions older than this removed (a delete marker in a versioned bucket) |
| `noncurrent_expire_days` | versions noncurrent longer than this removed |
| `abort_multipart_days` | multipart uploads begun longer ago aborted |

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
    s3.set_lifecycle("photos", {net::s3::lifecycle_rule{"tmp", "tmp/", 7, {}, 1}}).value();
    auto rules = s3.lifecycle("photos").value();
    println("{} {} {}", rules[0].id, rules[0].prefix, *rules[0].expire_days);
}
```

Output:

```text
tmp tmp/ 7
```

## See also

- [client::set_lifecycle](client/set_lifecycle.md), [server::set_lifecycle](server/set_lifecycle.md)
- [s3](README.md)
