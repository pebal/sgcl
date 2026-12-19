[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::get_options

```cpp
#include <sgcl/net/s3/types.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct get_options {
        optional<byte_range> range;
        string if_match;
        string if_none_match;
        optional<time::datetime> if_modified_since;
        optional<time::datetime> if_unmodified_since;
        string version_id;
        optional<sse_customer_key> sse_customer;
        bool verify_checksum = false;
        int part_number = 0;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::get_options` is what a read ([get](client/get.md), [head](client/head.md), [download](client/download.md)) asks: a range, the conditions of RFC 9110, a version, the SSE-C key, the checksum.

## Member objects

| Member | Description |
|---|---|
| `range` | a [byte_range](byte_range.md); none: the whole object |
| `if_match` | an ETag (quotes optional): `PreconditionFailed` (412) when the object's differs |
| `if_none_match` | an ETag or `*`: `NotModified` (304) when it matches |
| `if_modified_since` | `NotModified` when the object is not newer |
| `if_unmodified_since` | `PreconditionFailed` when it is newer |
| `version_id` | a version of the object; empty: the current one |
| `sse_customer` | the SSE-C key of an object written with one, copied in by name: `o.sse_customer = k`, `{.sse_customer = net::s3::sse_customer_key(k)}` ([sse_customer_key](sse_customer_key.md)) |
| `verify_checksum` | `x-amz-checksum-mode: ENABLED`: the [checksum](checksum.md) kept with the object given in the info; a read of the whole object checks the body against it at its end (an error of the read, or of [download](client/download.md), which leaves no file, when the bytes differ); a range gets none, a composite multipart checksum checks nothing |
| `part_number` | 1 to 10000: that part of a multipart object (`?partNumber=`; of a single-part object 1 is the whole), its bytes and, with `verify_checksum`, its checksum, checked as the whole object's is; not with `range`; 0: none |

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
    auto w = s3.put("photos", "a.txt", "hello").value();
    auto again = s3.get("photos", "a.txt", {.if_none_match = w.etag});
    println("{}", again.error().code());
}
```

Output:

```text
NotModified
```

## See also

- [client::get](client/get.md)
- [s3](README.md)
