[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::operation

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    enum class operation : uint8_t {
        list_buckets, create_bucket, remove_bucket, head_bucket, configure_bucket,
        list_objects, get_object, head_object, put_object, copy_object, remove_object, multipart
    };
}
```

What a request asks, as the authorization hook of [server_options](server_options.md) sees it in a
[request_info](request_info.md).

| Value | Description |
|---|---|
| `list_buckets` | ListBuckets: each bucket listed is asked about |
| `create_bucket` | CreateBucket |
| `remove_bucket` | DeleteBucket |
| `head_bucket` | HeadBucket, GetBucketLocation |
| `configure_bucket` | the versioning and the lifecycle, read or set |
| `list_objects` | ListObjects, ListObjectsV2, ListObjectVersions, ListMultipartUploads |
| `get_object` | GetObject, and the source of a copy |
| `head_object` | HeadObject |
| `put_object` | PutObject |
| `copy_object` | CopyObject: a write of the destination |
| `remove_object` | DeleteObject, each key of DeleteObjects |
| `multipart` | CreateMultipartUpload, UploadPart, UploadPartCopy, CompleteMultipartUpload, AbortMultipartUpload, ListParts |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.authorize = [](const net::s3::request_info& r) {
        return r.operation != net::s3::operation::remove_object;   // nothing removed, by anyone
    };
    println("{}", bool(so.authorize));
}
```

Output:

```text
true
```

## See also

- [request_info](request_info.md), [server_options](server_options.md)
- [s3](README.md)
