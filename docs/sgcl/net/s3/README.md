[sgcl](../../README.md) › [net](../README.md) › s3

# sgcl::net::s3

```cpp
#include <sgcl/net/s3.h>   // namespace sgcl::net::s3
```

S3 both ways: a [client](client/README.md) of Amazon S3's REST API and of everything that speaks it (MinIO,
Cloudflare R2, Backblaze B2, Google Cloud Storage's interoperability, Ceph), and a [server](server/README.md) of the
same API on one node, over a [storage](storage/README.md) of a directory or of memory. Every request is signed and
checked by AWS Signature Version 4 ([sigv4](../sigv4/README.md)). Go and Python reach S3 through an SDK of their own
outside the standard library; here the client is a handle of one word with a one-line call for each operation, and
the server is an HTTP handler a program mounts beside its own routes, or [serves](serve.md) in one line.

The client reads an object whole or as a stream, by range, under conditions; writes bytes, text or a stream — past
a size in parts, several in flight —; copies on the service's side; lists, removes, versions; presigns URLs. The
server keeps versions and delete markers, answers conditional and range requests, encrypts at rest (SSE-S3 under
its master key, SSE-C under the client's), applies lifecycle rules by itself, checks every request against its keys
and the program's hook, and tells the program of each change once it is durable ([event](event.md)).

## The rules

1. Every operation has a form that waits on the calling thread and an `async_` form for a task; an error is the
   service's [error](error/README.md) (its code, message and status) or the transport's.
2. A key travels in the URL's path: 1 to 1024 bytes, no path segment `.` or `..`.
3. The server's directory is written durably: an object's bytes and its description go to temporary names, are
   synced and renamed; the rename of the description is the commit, and an event is sent only after it.
4. A program mounting the server's handler raises its http::server's `max_body_bytes` (zero: no bound); uploads
   are bounded by the server's own `max_object` and `max_part`, a bucket's unfinished multipart uploads by
   `max_uploads` and one access key's of them by `max_uploads_per_key` (503 SlowDown past either).

## Functions

| Function | Header | Description |
|---|---|---|
| [serve, async_serve](serve.md) | `s3/server.h` | a server of a directory on an address, in one line |

## Classes

| Class | Header | Description |
|---|---|---|
| [byte_range](byte_range.md) | `s3/types.h` | a part of an object: its first and last byte |
| [client](client/README.md) | `s3/client.h` | a client of an S3 service: buckets, objects, versions, multipart uploads, presigned URLs |
| [error](error/README.md) | `s3/types.h` | an error of S3: the service's code, message and status, or the transport's |
| [event](event.md) | `s3/server.h` | a change of an object, once it is durable |
| [get_options](get_options.md) | `s3/types.h` | what a read asks: a range, conditions, a version, the SSE-C key |
| [key](key.md) | `s3/server.h` | an access key of the server, its secret and its buckets |
| [lifecycle_rule](lifecycle_rule.md) | `s3/types.h` | a rule of a bucket's lifecycle: expiry, noncurrent expiry, abandoned uploads |
| [list_options](list_options.md) | `s3/types.h` | what a listing asks: a prefix, a delimiter, a marker, a page |
| [listing](listing.md) | `s3/types.h` | the keys or the versions of a bucket, and its common prefixes |
| [object](object/README.md) | `s3/client.h` | an object as a read gives it: what describes it and its body |
| [object_info](object_info.md) | `s3/types.h` | what describes an object: its size, ETag, time, type, version, metadata |
| [options](options.md) | `s3/client.h` | how a client reaches its service: credentials, region, addressing, HTTP client, retries |
| [part_info](part_info.md) | `s3/types.h` | a part of a multipart upload |
| [put_options](put_options.md) | `s3/types.h` | what a write asks: the fields stored, a condition, encryption, parts |
| [request_info](request_info.md) | `s3/server.h` | a request as the server's authorization hook sees it |
| [server](server/README.md) | `s3/server.h` | a server of S3's API over a storage, an HTTP handler |
| [server_options](server_options.md) | `s3/server.h` | how a server works: keys, the hook, the region, limits, SSE, events, lifecycle, CORS |
| [sse_customer_key](sse_customer_key.md) | `s3/types.h` | the program's AES-256 key of SSE-C |
| [storage](storage/README.md) | `s3/server.h` | where a server keeps its buckets: a directory or memory |
| [upload_info](upload_info.md) | `s3/types.h` | a multipart upload in progress |

## Enumerations

| Enumeration | Header | Description |
|---|---|---|
| [access](access.md) | `s3/server.h` | `none`, `read`, `read_write`: what a key may do with a bucket |
| [checksum](checksum.md) | `s3/types.h` | `crc32`, `crc32c`, `crc64nvme`, `sha1`, `sha256`: the flexible checksums of a write, checked and kept |
| [operation](operation.md) | `s3/server.h` | what a request asks, for the authorization hook |
| [sse](sse.md) | `s3/types.h` | `none`, `s3`: the encryption a write asks the server for |

## See also

- [sigv4](../sigv4/README.md): the signatures
- [http::server](../http/server/README.md), [http::client](../http/client/README.md)
- `tests/net/s3/` (the client against the server end to end, SigV4 against a signer written apart in Python)
