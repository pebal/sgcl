[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::options

```cpp
#include <sgcl/net/sigv4.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::sigv4 {
    struct options {
        string region = string("us-east-1");
        string service = string("s3");
        optional<time::datetime> time;
        bool unsigned_payload = false;
        string payload_hash;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::sigv4::options` is what a signature is made for, and what a verification expects.

## Member objects

| Member | Description |
|---|---|
| `region` | the region of the scope; a server's: the region a signature must name (empty: any) |
| `service` | the service of the scope (`s3`, `dynamodb`, `sqs`); a server's: the service it must name (empty: any) |
| `time` | the time of the signature, and a verifier's now; none: now |
| `unsigned_payload` | the payload's hash `UNSIGNED-PAYLOAD` (S3 over HTTPS); `false` by default |
| `payload_hash` | a verifier's: the SHA-256 of the body the program read, in hex of either case: the payload of a request without `X-Amz-Content-Sha256` (a service other than S3 signs its body's hash without sending it), and compared with the hash a request declares in that field (one of a body other than the one read refused; `UNSIGNED-PAYLOAD` and `STREAMING-*` declare none); empty by default: the hash of the body the request holds (a request made in the program; one of a stream refused), a server's request without a body the empty body's, one that came with a body refused (see [verify](verify.md)) |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::sigv4::options o;
    o.region = "eu-west-1";
    o.service = "dynamodb";
    println("{} {}", o.region, o.service);
}
```

Output:

```text
eu-west-1 dynamodb
```

## See also

- [sign](sign.md), [verify](verify.md)
- [sigv4](README.md)
