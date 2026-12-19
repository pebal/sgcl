[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::sign

```cpp
void sign(net::http::request& r, const credentials& c, const options& o = {}) noexcept;
```

The request signed in place: `X-Amz-Date`; `X-Amz-Content-Sha256` for S3 — the body's SHA-256 in memory, a
stream's `UNSIGNED-PAYLOAD` unless the request carries the field already or `o` asks for it —;
`X-Amz-Security-Token` for a session token, set as the request's secret field
([set_secret_header](../http/request/set_secret_header.md)), which [header](../http/request/header.md) and
[headers](../http/request/headers.md) do not show; and `Authorization: AWS4-HMAC-SHA256 Credential=...,
SignedHeaders=..., Signature=...` over every field the request has but the hop-by-hop ones and `User-Agent`, its
secret fields among them (a secret field in place of a plain one of its name, as the send writes it), with `Host`
(the URL's).
Another service's body in memory is signed by its SHA-256 without the field (a stream's, or any under
`o.unsigned_payload`, by `UNSIGNED-PAYLOAD`), as the AWS SDKs sign it. Fields set after the signing are not signed:
a request is signed last. A request whose URL did not parse is left as it is (its send reports `invalid_url`).

## How it works

The secret key is read where it lies, into a signing key in wiping storage. The canonical request is a text the
call builds and hashes: without a session token or a secret field it is built as any text; with one, it is written
once into wiping storage of its exact size, each secret field's value read where it lies, and zeroed after its hash,
so that no grown or freed buffer keeps a byte of it. The token goes into the request as a secret field, zeroed by
whoever sends it once sent ([s3](../s3/client/README.md) does) or when the request is collected. A signature costs
the hash of the body in memory, a few HMAC-SHA256 and, with a secret, one allocation the size of the canonical
request.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request, its URL, fields and body set |
| `c` | the [credentials](credentials/README.md); their secret is read in the call and kept nowhere |
| `o` | the region, the service, the time |

## Return value

None.

## Complexity

Linear in the request's fields and its body in memory.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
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
    r.set_header("Range", "bytes=0-9");
    net::sigv4::sign(r, c, o);
    println("{}", r.header("Authorization"));
}
```

Output:

```text
AWS4-HMAC-SHA256 Credential=AKIAIOSFODNN7EXAMPLE/20130524/us-east-1/s3/aws4_request, SignedHeaders=host;range;x-amz-content-sha256;x-amz-date, Signature=f0e8bdb87c964420e857bd35b5d6ed310bd44f0170aba48dd91039c6036bdb41
```

## See also

- [verify](verify.md), [presign](presign.md)
- [sigv4](README.md)
