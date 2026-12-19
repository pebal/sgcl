[sgcl](../../README.md) › [net](../README.md) › sigv4

# sgcl::net::sigv4

```cpp
#include <sgcl/net/sigv4.h>   // namespace sgcl::net::sigv4; or <sgcl/net/s3.h>
```

AWS Signature Version 4: a request signed with a secret key its service knows — HMAC-SHA256 over a canonical form
of the method, the path, the query, the signed fields and the payload's hash, under a key derived for the day, the
region and the service — as every AWS API (S3, DynamoDB, SQS, Lambda's URLs) and the services that speak S3 take
it. Both sides: [sign](sign.md) and [presign](presign.md) for a client, [verify](verify.md) for a server, and a body
signed chunk by chunk (aws-chunked: [chunked_writer](chunked_writer.md), [chunked_reader](chunked_reader.md)).
[s3::client](../s3/client/README.md) and [s3::server](../s3/server/README.md) are made on it; a program calling
another AWS API signs its own [http::request](../http/request/README.md) with [sign](sign.md).

## The rules

1. The time of a signature is its [options](options.md)' or now; a server takes one within its skew (15 minutes by
   default), a presigned URL until it expires (1 second to 7 days; [presign](presign.md) throws
   `std::invalid_argument` for another expiry). A key whose secret is empty is no key: [verify](verify.md) answers it
   as an unknown access key.
2. S3's path is encoded once, every other service's twice, as AWS asks.
3. The payload's hash is the body's SHA-256 for a body in memory; a stream's is `UNSIGNED-PAYLOAD` unless the
   request carries one, or aws-chunked's `STREAMING-AWS4-HMAC-SHA256-PAYLOAD`. S3 sends it as
   `X-Amz-Content-Sha256`; another service signs it without the field, and a server of such a service reads the
   body first and gives [verify](verify.md) its hash in the [options](options.md)' `payload_hash`.

## Functions

| Function | Header | Description |
|---|---|---|
| [chunked_length](chunked_length.md) | `sigv4.h` | the Content-Length of a body's aws-chunked encoding |
| [chunked_reader](chunked_reader.md) | `sigv4.h` | an aws-chunked body read back, each chunk's signature and the trailer's checked |
| [chunked_writer](chunked_writer.md) | `sigv4.h` | a body made aws-chunked, each chunk signed (or not), a trailer after it |
| [presign](presign.md) | `sigv4.h` | a presigned URL |
| [sign](sign.md) | `sigv4.h` | a request signed in place |
| [signature_of](signature_of.md) | `sigv4.h` | the signature a signed request carries |
| [signing_key](signing_key.md) | `sigv4.h` | the key derived for a day, a region and a service |
| [verify](verify.md) | `sigv4.h` | a request's signature checked |

## Classes

| Class | Header | Description |
|---|---|---|
| [credentials](credentials/README.md) | `sigv4.h` | an access key, its secret, a session token |
| [options](options.md) | `sigv4.h` | the region, the service, the time, an unsigned payload, a verifier's payload hash |
| [verified](verified.md) | `sigv4.h` | what a verification establishes of a request |

## Objects and types

| Name | Header | Description |
|---|---|---|
| `unsigned_payload_hash` | `sigv4.h` | `"UNSIGNED-PAYLOAD"`: the payload's hash of a body not signed |
| `streaming_payload_hash` | `sigv4.h` | `"STREAMING-AWS4-HMAC-SHA256-PAYLOAD"`: aws-chunked's |
| `streaming_trailer_payload_hash` | `sigv4.h` | `"STREAMING-AWS4-HMAC-SHA256-PAYLOAD-TRAILER"`: aws-chunked's with a signed trailer |
| `streaming_unsigned_trailer_payload_hash` | `sigv4.h` | `"STREAMING-UNSIGNED-PAYLOAD-TRAILER"`: unsigned chunks and a trailer |

## See also

- [s3](../s3/README.md)
- [crypto::hmac](../../crypto/hmac/README.md)
- AWS General Reference, "Signing AWS API requests"; `tests/net/s3/sigv4.cpp` (the documentation's examples, a
  signer written apart in Python)
