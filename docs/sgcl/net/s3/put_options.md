[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::put_options

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct put_options {
        string content_type;
        vector<pair<string, string>> metadata;
        string cache_control;
        string content_disposition;
        string content_encoding;
        string if_none_match;
        string if_match;
        s3::sse server_side = s3::sse::none;
        optional<sse_customer_key> sse_customer;
        size_t part_size = size_t(16) << 20;
        size_t concurrency = 4;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::put_options` is what a write ([put](client/put.md), [upload](client/upload.md), [copy](client/copy.md), [create_multipart](client/create_multipart.md)) asks: the fields stored with the object, a condition, the encryption, and how a large body goes.

## Member objects

| Member | Description |
|---|---|
| `content_type` | its Content-Type; empty: by the key's extension, `application/octet-stream` for one not known |
| `metadata` | `x-amz-meta-*`: names without the prefix (2 KB in all) |
| `cache_control` | Cache-Control stored |
| `content_disposition` | Content-Disposition stored |
| `content_encoding` | Content-Encoding stored |
| `if_none_match` | `*`: written only when the key has no object (`PreconditionFailed` otherwise) |
| `if_match` | an ETag: written only over that object |
| `server_side` | SSE-S3 asked ([sse](sse.md)) |
| `sse_customer` | the SSE-C key to encrypt it under, copied in by name: `o.sse_customer = k`, `{.sse_customer = net::s3::sse_customer_key(k)}` ([sse_customer_key](sse_customer_key.md)) |
| `part_size` | a body past it, or of unknown length, goes in parts of this size (at least 5 MB); 16 MB by default |
| `concurrency` | parts in flight at once; 4 by default |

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
    net::s3::put_options o;
    o.metadata.push_back({"owner", "alice"});
    s3.put("photos", "a.txt", "hello", o).value();
    auto again = s3.put("photos", "a.txt", "other", {.if_none_match = "*"});
    println("{} {}", s3.head("photos", "a.txt")->metadata[0].second, again.error().code());
}
```

Output:

```text
alice PreconditionFailed
```

## See also

- [client::put](client/put.md)
- [s3](README.md)
