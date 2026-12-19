[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::object_info

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct object_info {
        string key;
        uint64_t size = 0;
        string etag;
        time::datetime last_modified;
        string content_type;
        string version_id;
        bool delete_marker = false;
        bool is_latest = true;
        vector<pair<string, string>> metadata;
        string cache_control;
        string content_disposition;
        string content_encoding;
        string storage_class;
        s3::checksum checksum_algorithm = s3::checksum::none;
        string checksum;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::object_info` is what describes an object, as a HEAD, a listing, a write or a copy gives it.

## Member objects

| Member | Description |
|---|---|
| `key` | the key |
| `size` | its bytes |
| `etag` | its entity tag without quotes: the MD5 of its bytes in hex, or `<hex>-<parts>` of a multipart upload |
| `last_modified` | when it was written |
| `content_type` | its Content-Type |
| `version_id` | its version; empty in a bucket without versions (`null`) |
| `delete_marker` | a delete marker of a versioned bucket (a listing of versions) |
| `is_latest` | the current version of its key (a listing of versions) |
| `metadata` | `x-amz-meta-*`: the names in lower case without the prefix, and their values |
| `cache_control` | its Cache-Control |
| `content_disposition` | its Content-Disposition |
| `content_encoding` | its Content-Encoding |
| `storage_class` | the service's storage class (`STANDARD`) |
| `checksum_algorithm` | the [checksum](checksum.md) of the object: a write's answer, a read's with [get_options](get_options.md)`::verify_checksum`, a listing's (the algorithm alone) |
| `checksum` | its base64; a multipart upload's composite one `<base64>-<parts>` |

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
    s3.put("photos", "cat.txt", "hello").value();
    auto i = s3.head("photos", "cat.txt").value();
    println("{} {} {} {}", i.key, i.size, i.etag, i.content_type);
}
```

Output:

```text
cat.txt 5 5d41402abc4b2a76b9719d911017c592 text/plain; charset=utf-8
```

## See also

- [client::head](client/head.md), [listing](listing.md)
- [s3](README.md)
