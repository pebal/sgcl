[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md)

# sgcl::net::s3::client

```cpp
#include <sgcl/net/s3/client.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    class client;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::client` is a client of an S3 service: Amazon S3, MinIO, Cloudflare R2, Backblaze B2, Google Cloud
Storage's interoperability, Ceph, the module's own [server](../server/README.md). Each operation is one call that
waits on the calling thread, and its `async_` form for a task; each request is signed with
[AWS Signature Version 4](../../sigv4/README.md). Bytes and text go in one request with their
[checksum](../checksum.md) (CRC32 by default, as the AWS SDKs send it); a stream of a known length up to `part_size`
goes in one request too, aws-chunked with the checksum in its trailer — unsigned chunks over HTTPS, signed chunk by
chunk over plain HTTP —, a longer one in parts, several in flight. A request that failed for a reason that may
pass is sent again ([retries](../options.md)). An error the service answers before it has read the body (a 403 of a
signature it does not accept, a 503 `SlowDown`) comes as itself, each attempt's body stopped at the answer within
the bytes already on their way: the 503 is sent again by that rule, the 403 is not.

## Rules

- A handle of one word whose state is made by the constructor: a copy is the same client, sharing its HTTP
  client's pool. It is safe from many tasks and threads.
- The constructor copies the [credentials](../../sigv4/credentials/README.md) once into the client's state (the
  environment's when the options give no access key); they are read where a request is signed.
  [close](close.md) ends the client's work: the bytes of the secret and the session token are zeroed for every copy,
  and every operation after it answers `io::errc::closed` before any request is sent.
- Bytes and text in memory ([put](put.md), [upload_part](upload_part.md)): the synchronous forms read a span or a
  view where it lies and copy it once into a buffer of the call; the task forms hold a slice with its owner and send
  it as it is, with no copy (a view is copied into a string before the task starts); a retry sends what the call
  holds and copies nothing more.
- A key travels in the URL's path: 1 to 1024 bytes, no segment `.` or `..` (`InvalidObjectName`, status 0).
- A bucket travels in the URL's host or path: every call checks it before any request (`InvalidBucketName`,
  status 0): 1 to 255 letters, digits, `.`, `-` and `_`, not `.` or `..` — S3's names, the legacy ones of
  `us-east-1` and the relaxed ones of S3-compatible services. A name of a `/`, `?`, `@` or `:` would send the
  request, signed and with its body, to another host or path. A new bucket ([create_bucket](create_bucket.md)) and
  a presigned URL take S3's rules of a name.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | a client of an endpoint, or a copy that shares one |
| `operator=` | the handle of another client |

#### Buckets

| Function | Description |
|---|---|
| [buckets, async_buckets](buckets.md) | the buckets of the account |
| [create_bucket, async_create_bucket](create_bucket.md) | a new bucket |
| [remove_bucket, async_remove_bucket](remove_bucket.md) | an empty bucket removed |
| [bucket_exists, async_bucket_exists](bucket_exists.md) | whether a bucket is there |
| [set_versioning, async_set_versioning](set_versioning.md) | versioning on, or suspended |
| [set_lifecycle, async_set_lifecycle](set_lifecycle.md) | a bucket's lifecycle rules set |
| [lifecycle, async_lifecycle](lifecycle.md) | a bucket's lifecycle rules |

#### Objects

| Function | Description |
|---|---|
| [get, async_get](get.md) | an object read: what describes it and its body |
| [download, async_download](download.md) | an object saved to a file |
| [head, async_head](head.md) | what describes an object |
| [put, async_put](put.md) | an object written: bytes, text or a stream |
| [upload, async_upload](upload.md) | a file written as an object |
| [remove, async_remove](remove.md) | an object, a version, or many removed |
| [copy, async_copy](copy.md) | an object copied on the service's side |
| [list, async_list](list.md) | the keys of a bucket |
| [list_versions, async_list_versions](list_versions.md) | the versions and the delete markers of a bucket |

#### Multipart uploads

| Function | Description |
|---|---|
| [create_multipart, async_create_multipart](create_multipart.md) | an upload begun |
| [upload_part, async_upload_part](upload_part.md) | a part sent |
| [complete_multipart, async_complete_multipart](complete_multipart.md) | the upload completed of its parts |
| [abort_multipart, async_abort_multipart](abort_multipart.md) | the upload aborted |
| [list_parts, async_list_parts](list_parts.md) | the parts of an upload |
| [list_multipart_uploads, async_list_multipart_uploads](list_multipart_uploads.md) | the uploads in progress |

#### Presigned URLs

| Function | Description |
|---|---|
| [presign_get](presign_get.md) | a URL that reads an object without credentials |
| [presign_put](presign_put.md) | a URL that writes an object without credentials |

#### Observers

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same client |

#### Closing

| Function | Description |
|---|---|
| [close](close.md) | the end of the client's work: its secret zeroed, for every copy |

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
    s3.put("photos", "2026/cat.jpg", "meow").value();
    auto page = s3.list("photos", {.prefix = "2026/"}).value();
    for (auto& o : page.objects) {
        println("{} {}", o.key, o.size);
    }
}
```

Output:

```text
2026/cat.jpg 4
```

## See also

- [options](../options.md), [error](../error/README.md)
- [server](../server/README.md)
- [s3](../README.md)
