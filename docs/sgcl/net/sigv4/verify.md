[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::verify

```cpp
expected<verified, io::error> verify(const net::http::request& r,
                                     const function<optional<crypto::secret_text>(const string&)>& lookup,
                                     const options& o = {}, duration max_skew = 15 * minute);
```

A request's signature checked, from its `Authorization` field or its presigned query: its scope (its region and service
those of `o` when `o` names them), `X-Amz-Date` within `max_skew` of now (of a presigned URL: not expired), its access
key known to `lookup`, which gives the key's secret (`nullopt` or an empty secret: an unknown access key, since anyone
could sign with an empty one), and the signature over the request as it came — its method, its
path and query as sent, the fields it names. Every field `x-amz-*` the request carries is among the fields it names, as
AWS has it (a presigned request's `X-Amz-Content-Sha256` and CloudFront's `X-Amz-Cf-Id` excepted): a field outside the
signature would change what the request does. The body is not read: [verified](verified.md) says what it declares, and
whoever reads it checks it. A service other than S3 signs its body's hash without sending `X-Amz-Content-Sha256`: the
payload of such a request is `o.payload_hash`, the hash of the body the program read (hex of either case), else the
hash of the body the request holds — a request made in the program; a server's request without a body counts as one
of the empty body, and one that came with a body (`Content-Length` past 0, `Transfer-Encoding`, an HTTP/2 stream
its head did not end, unless it declared a length of 0) is refused. A request that declares its body's hash in
`X-Amz-Content-Sha256`, given `o.payload_hash` too, is refused when the two differ ("the body's hash does not match"):
it was signed for another body.

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request a server got |
| `lookup` | the secret of an access key, a [crypto::secret_text](../../crypto/secret_text/README.md) (a key's own by `clone()`, or a literal); none for one not known, and an empty one is taken as none. Read for the day's key and zeroed as the call ends |
| `o` | the region and the service expected, a verifier's now, the body's hash of a request of another service |
| `max_skew` | how far X-Amz-Date may be from now |

## Return value

What it establishes; `net::errc::sigv4_rejected` with the reason: a malformed signature, an unknown key, a time out of its window ("request time too skewed", "request has expired"), a scope of another region or service, a field `x-amz-*` the signature does not cover (a reason naming HeadersNotSigned), the body's hash unknown (a request of another service without `X-Amz-Content-Sha256` and `o.payload_hash` whose body is a stream or came to a server), the body's hash not the one declared ("the body's hash does not match"), "signature does not match".

## Complexity

Linear in the request's target and fields.

## Exceptions

What `lookup` throws.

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
    auto lookup = [](const string&) -> optional<crypto::secret_text> { return "another secret"; };
    println("{}", net::sigv4::verify(r, lookup, o).error().message());
}
```

Output:

```text
sigv4 signature does not match: AWS Signature Version 4 rejected
```

A request of another service, its body signed by its hash without `X-Amz-Content-Sha256`:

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
    o.service = "sqs";
    o.time = time::datetime::from_unix(1369353600, time::zone::utc());
    net::http::request r("POST", "https://sqs.us-east-1.amazonaws.com/");
    r.set_body("Action=ListQueues");
    net::sigv4::sign(r, c, o);
    auto lookup = [](const string&) -> optional<crypto::secret_text> {
        return "wJalrXUtnFEMI/K7MDENG/bPxRfiCYEXAMPLEKEY";
    };
    println("{}", r.header("X-Amz-Content-Sha256").empty());
    println("{}", net::sigv4::verify(r, lookup, o).has_value());
}
```

Output:

```text
true
true
```

## See also

- [sign](sign.md), [verified](verified.md)
- [sigv4](README.md)
