[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md)

# sgcl::net::s3::server

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    class server;
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::server` is a server of S3's REST API on one node, over a [storage](../storage/README.md): an HTTP
handler for a route of the program's [http::server](../../http/server/README.md), beside its own routes, or
[served](../serve.md) alone. It serves buckets (create, remove, list, location, versioning, lifecycle), objects
(PutObject — Content-MD5, the declared SHA-256 and the flexible [checksum](../checksum.md) checked as the body
comes, aws-chunked verified chunk by chunk, its trailer signed or not —, GetObject and HeadObject with ranges,
conditions, versions and the checksum kept, CopyObject, DeleteObject, DeleteObjects), ListObjects v1 and v2,
ListObjectVersions and the multipart uploads (their checksums composite or of the whole object); versions and
delete markers; SSE-S3 and
SSE-C at rest in blocks of 64 KB, each sealed by AES-256-GCM, so that a range is read without the rest; lifecycle
rules applied by itself; an [event](../event.md) for each change once it is durable. What S3 has beside — ACLs,
bucket policies, IAM, KMS, storage classes, replication, notifications to AWS — is answered 501 NotImplemented;
the [server_options](../server_options.md)' hook takes the place of policies.

## Rules

- A handle of one word whose state is made by the constructor: a copy is the same server.
- A key needs a secret: one with an empty secret, a valid HMAC key anyone could sign with, is refused by the
  [constructor](server.md), [serve and async_serve](../serve.md) with `std::invalid_argument`. After
  [close](close.md) the server knows no key: every signed request is refused 403 InvalidAccessKeyId.
- The program's http::server raises `max_body_bytes` (zero: none); the server bounds uploads itself.
- A signed request carries no field `x-amz-*` its signature does not cover (but `X-Amz-Content-Sha256` of a presigned
  URL and CloudFront's `X-Amz-Cf-Id`): one is refused 403 AccessDenied, as S3 refuses it, so that a presigned PUT given
  `x-amz-copy-source`, an SSE key or metadata does not become another operation.
- Writes of one key are ordered: the last committed is the current version.
- A bucket holds at most `max_uploads` unfinished multipart uploads (10000 by default) and one access key at most
  `max_uploads_per_key` of them (1000), the anonymous callers counted as one client; a CreateMultipartUpload past
  either is answered 503 SlowDown, S3's answer to a client to slow down. An upload gives its place back when it
  completes, is aborted or expires by a lifecycle's `abort_multipart_days`; a directory's uploads read back at a
  start count for the keys that began them. The index of the objects' keys grows with the objects stored and is
  bounded by no option: the server keeps no quota of objects or bytes per key, which is the program's to enforce
  (in `authorize`).
- A key past 1024 bytes is refused 400 KeyTooLongError, one that holds a segment "." or ".." 400 InvalidArgument (a
  path made of it would name another object). DeleteObjects checks each key the same way: a key that is empty, past
  1024 bytes or holds such a segment is that object's `<Error>` InvalidArgument, the other objects removed.
- CompleteMultipartUpload claims its upload: while it runs, a second complete, an upload of a part and an abort of
  that upload are answered 409 OperationAborted, to be tried again, so one upload makes one object; the lifecycle
  does not abort it meanwhile. A complete refused (a part or its ETag wrong, a condition, the storage) gives the
  upload back whole, its parts kept for a retry. While a part's upload is being recorded, a complete or an abort of
  the upload is answered 409 OperationAborted too.
- CopyObject writes the copy as one part: its ETag is that of an object of one part, never `<hex>-<parts>`, and it
  keeps no part's checksum of a multipart source; `?partNumber=1` of the copy is all of it.
- A key of empty segments (`a//b`, `/a`, `a/`) reaches its object as the client sent it: the
  [handler](handler.md)'s route takes the path as it came, without the router's redirect.
- A write that sends no [checksum](../checksum.md) gets a CRC64NVME of the server's own, as S3's since 2025,
  given back with `x-amz-checksum-mode: ENABLED`; a multipart object keeps each part's, given back by a GET or HEAD
  of `?partNumber=`.

## How it works

A request's bucket, key and query, read once from its head, are held by its work until the answer, in unmanaged
memory the collector counts ([collector::statistics](../../../core/collector-statistics.md)' `plain_bytes`): across
the body's read of a PUT or an upload's part they are held twice, the request's copy and its receiver's, each within
the front's `max_header_bytes`. A version's fields are copied out of the store under its lock and let go of before the object's
bytes are sent; a PUT makes its version of the head's fields after the body is read, the metadata's size checked from
the head before it.

Every key of SSE the server holds — the master key, an object's data key, the client's SSE-C key — is a
[crypto::secret\<32\>](../../../crypto/secret/README.md), zeroed when its work ends (a request's when the request ends,
a write's once its last block is sealed or the write is given up, a read's once its last byte is given or a read
fails; one dropped before then when the collector destroys what holds it; the master key at [close](close.md), kept
apart from the wraps and unwraps running beside it by one word of the state, each of them one atomic store on its
thread as it starts and one as it ends); holding a key allocates nothing (wrapping one and sealing a block do) and a copy costs a zeroing of 32 bytes; a data key is stored only wrapped by AES-256-GCM under the master key or the client's
key, and no text form of a key is built (the SSE-C key's base64 stays in the request's field, where the protocol
sends it). For SSE-C a version keeps an HMAC-SHA256 of the client's key under the storage's salt, which is
public (a directory keeps it in its file `salt`), and the key's MD5, never the key. The plaintext of the block an
encrypted write is filling, up to 64 KB, is zeroed once the block is sealed and when the write is given up (a write
dropped before then: when the collector destroys it).

The unfinished uploads of each access key are counted in a table of its bucket, a tree ordered by the key under the
storage's lock (never hashed: the names come from the requests), a row while the key has an upload, dropped with
its last: never more rows than uploads. A row costs 64 bytes (an access key of up to 22 bytes, as AWS's 20, held
inside it; a longer one adds its characters' block), 640 KB at a bucket's 10000 uploads of as many keys. A
CreateMultipartUpload's check and an upload's end each cost O(log rows)
comparisons under the lock the index's change already takes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](server.md) | a server over a storage, or a copy that shares one |
| `operator=` | the handle of another server |
| [async_serve](async_serve.md) | a request served |
| [handler](handler.md) | the server as an HTTP handler |
| [events](events.md) | the events as a channel |
| [events_dropped](events_dropped.md) | the events dropped at a full queue |
| [create_bucket](create_bucket.md) | a bucket made by the program |
| [set_lifecycle](set_lifecycle.md) | a bucket's lifecycle rules set by the program |
| [apply_lifecycle, async_apply_lifecycle](apply_lifecycle.md) | the lifecycle rules applied now |
| [close](close.md) | the timer stopped, the events' queue closed, the keys' secrets and the master key zeroed, signed requests refused |
| [operator==](operator_cmp.md) | whether two handles are the same server |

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
    net::http::server app;
    app.max_body_bytes = 0;
    app.route("/", store.handler());
    net::http::test_server srv(app);
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    s3.put("photos", "a.txt", "hello").value();
    println("{}", s3.get("photos", "a.txt")->text().value());
}
```

Output:

```text
hello
```

## See also

- [storage](../storage/README.md), [server_options](../server_options.md), [serve](../serve.md)
- [client](../client/README.md)
- [s3](../README.md)
