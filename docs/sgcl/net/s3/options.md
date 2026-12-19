[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::options

```cpp
#include <sgcl/net/s3/client.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct options {
        sigv4::credentials credentials;
        string region = string("us-east-1");
        optional<bool> path_style;
        net::http::client http;
        int retries = 3;
        s3::checksum checksum = s3::checksum::crc32;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::options` is how a [client](client/README.md) reaches its service.

## Member objects

| Member | Description |
|---|---|
| `credentials` | the access key, its secret, a session token ([sigv4::credentials](../sigv4/credentials/README.md)); empty: the environment's (`AWS_ACCESS_KEY_ID`, `AWS_SECRET_ACCESS_KEY`, `AWS_SESSION_TOKEN`) |
| `region` | the region of the signatures; `us-east-1` by default (R2: `auto`) |
| `path_style` | path style (`https://host/bucket/key`) or virtual-hosted (`https://bucket.host/key`); none by default: path style for an endpoint of a port, an IP address or `localhost`, virtual-hosted otherwise; a bucket whose name cannot be a host's (a legacy name with an upper-case letter or `_`, one past 63 characters) always in the path, as the AWS SDKs have it |
| `http` | the [http::client](../http/client/README.md): TLS roots, proxy, timeouts, pool |
| `retries` | how many times a request that failed for a reason that may pass (a 500, 502, 503 or 504, `SlowDown`, `RequestTimeout`, `InternalError`, the transport, but a URL that does not parse) is sent again, after 100 ms doubling with jitter; a stream body is never sent again; 3 by default. A service's error answered while the body is still being sent (a 403 of a signature, a 503 `SlowDown`) is that error, never a failure of the transport: the 403 is not sent again; the 503 is, by this rule, and each attempt stops its body at the answer within the [http::client](../http/client/README.md#how-it-works)'s bound (against a service that read at full speed after its 503, 0.5 to 1.5 MB of a put of 16 MiB came after the answer in each attempt): no attempt sends the whole body to a service that refused it |
| `checksum` | the [checksum](checksum.md) sent with every write, as the AWS SDKs send one since 2025: of bytes in an `x-amz-checksum-*` field, of a stream in aws-chunked's trailer (unsigned chunks over HTTPS, signed over plain HTTP), a multipart upload's of each part and composite at the end (CRC64NVME: of the whole object); the server checks it (`BadDigest`); `crc32` by default, `none`: none sent (the module's server and S3 keep a CRC64NVME of their own) |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::options o;
    o.region = "eu-central-1";
    o.credentials = {"AKIAIOSFODNN7EXAMPLE", "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY"};
    net::s3::client s3("https://s3.eu-central-1.amazonaws.com", o);
    string url = s3.presign_get("photos", "cat.jpg").value();
    println("{}", url.as_string_view().starts_with("https://photos.s3.eu-central-1.amazonaws.com/cat.jpg?"));
}
```

Output:

```text
true
```

## See also

- [client](client/README.md)
- [s3](README.md)
