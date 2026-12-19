[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::presign

```cpp
string presign(string_view method, const string& url, const credentials& c, duration expires,
               const options& o = {});
```

A presigned URL (query-string authentication): the URL with `X-Amz-Algorithm`, `X-Amz-Credential`, `X-Amz-Date`,
`X-Amz-Expires` (the whole seconds of `expires`), `X-Amz-Security-Token` for a session token,
`X-Amz-SignedHeaders=host` and `X-Amz-Signature`; the payload `UNSIGNED-PAYLOAD`. Whoever has it makes the request
without credentials until it expires.

## How it works

The URL is the program's and holds the session token as the protocol sends it, in its query; nothing on the way to it
keeps the token. With a token the canonical query of the other parameters is made first, the token's pair put in its
sorted place as the canonical request is written into wiping storage of its exact size (zeroed after its hash), and
the URL is built once at its size, the token escaped straight into it. The URL is then a secret of the program's: a
`string`, which nobody zeroes; it goes where the program sends it.

## Parameters

| Parameter | Description |
|---|---|
| `method` | the request's method, `GET`, `PUT` |
| `url` | the URL |
| `c` | the [credentials](credentials/README.md); their secret is read in the call and kept nowhere |
| `expires` | how long it is good for: 1 second to 7 days (604 800 seconds) |
| `o` | the region, the service, the time |

## Return value

The URL; a URL that does not parse is given back as it is.

## Complexity

Linear in the URL.

## Exceptions

`std::invalid_argument` ("sigv4::presign: expires outside 1 s .. 7 days") when `expires` is under 1 second or over 7
days, before anything is made.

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
    string target = "https://examplebucket.s3.amazonaws.com/test.txt";
    string url = net::sigv4::presign("GET", target, c, 24 * hour, o);
    println("{}", url.as_string_view().substr(url.size() - 64));
}
```

Output:

```text
aeeed9bbccd4d02ee5c0109b86d86835f995330da4c265957d157751f604d404
```

## See also

- [s3::client::presign_get](../s3/client/presign_get.md)
- [sigv4](README.md)
