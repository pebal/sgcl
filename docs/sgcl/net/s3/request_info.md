[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::request_info

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct request_info {
        string access_key;
        s3::operation operation = s3::operation::get_object;
        string bucket;
        string key;
        string version_id;
        endpoint client;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::request_info` is a request as the authorization hook of [server_options](server_options.md) sees
it, once its signature verified and its key's own permissions passed: whose key, what, of which bucket, key and
version, from where. The hook returns `true` to let it go on, `false` to answer 403 AccessDenied.

## Member objects

| Member | Description |
|---|---|
| `access_key` | the key that signed it; empty for an anonymous one (with `allow_anonymous`) |
| `operation` | what it asks ([operation](operation.md)) |
| `bucket` | its bucket; for ListBuckets, the bucket listed |
| `key` | its key; empty for a request of a bucket |
| `version_id` | the version it names; empty for none |
| `client` | the client's address |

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
    so.authorize = [](const net::s3::request_info& r) {
        bool hidden = r.key.as_string_view().starts_with("private/");
        return !hidden || r.operation == net::s3::operation::put_object;
    };
    net::s3::server store(net::s3::storage::memory(), so);
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    s3.put("photos", "private/a.txt", "x").value();
    println("{}", s3.get("photos", "private/a.txt").error().code());
}
```

Output:

```text
AccessDenied
```

## See also

- [server_options](server_options.md), [operation](operation.md)
- [s3](README.md)
