[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::verified

```cpp
#include <sgcl/net/sigv4.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::sigv4 {
    struct verified {
        string access_key;
        string region;
        string service;
        string payload_hash;
        time::datetime time;
        bool presigned = false;
        string signature;
        string scope;
        string amz_date;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::sigv4::verified` is what [verify](verify.md) establishes of a request: whose key signed it, for which
region and service, the payload's hash it declares (a hex SHA-256, `UNSIGNED-PAYLOAD`,
`STREAMING-AWS4-HMAC-SHA256-PAYLOAD`), when, whether by a presigned URL, and the signature with its scope, the
seed of [chunked_reader](chunked_reader.md).

## Member objects

| Member | Description |
|---|---|
| `access_key` | the key that signed it |
| `region`, `service` | its scope's |
| `payload_hash` | the payload's hash the signature covers: the one the request declares, else `o.payload_hash` (in lower case) or the hash of the body the request holds; whoever reads the body checks it, unless [verify](verify.md) was given its hash |
| `time` | X-Amz-Date |
| `presigned` | it came as a presigned URL |
| `signature` | its signature, 64 hex digits |
| `scope` | `<day>/<region>/<service>/aws4_request` |
| `amz_date` | X-Amz-Date as it came |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::sigv4::credentials c;
    c.access_key = "AKIAIOSFODNN7EXAMPLE";
    c.secret_key = "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    net::sigv4::options o;
    o.time = time::datetime::from_unix(1369353600, time::zone::utc());
    net::http::request r("GET", "https://examplebucket.s3.amazonaws.com/test.txt");
    net::sigv4::sign(r, c, o);
    auto lookup = [c](const string& ak) -> optional<crypto::secret_text> {
        if (ak != c.access_key) {
            return nullopt;
        }
        return c.secret_key.clone();
    };
    auto v = net::sigv4::verify(r, lookup, o);
    println("{} {}", v->access_key, v->scope);
}
```

Output:

```text
AKIAIOSFODNN7EXAMPLE 20130524/us-east-1/s3/aws4_request
```

## See also

- [verify](verify.md)
- [sigv4](README.md)
