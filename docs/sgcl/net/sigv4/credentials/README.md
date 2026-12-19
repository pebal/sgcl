[sgcl](../../../README.md) › [net](../../README.md) › [sigv4](../README.md)

# sgcl::net::sigv4::credentials

```cpp
#include <sgcl/net/sigv4.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::sigv4 {
    struct credentials {
        string access_key;
        crypto::secret_text secret_key;
        crypto::secret_text session_token;

        static optional<credentials> from_environment();

        friend bool operator==(const credentials&, const credentials&) noexcept = default;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::sigv4::credentials` is an access key and its secret, with the session token of temporary credentials
(STS), sent as `X-Amz-Security-Token`, a secret field of the request.

The secret and the session token are [crypto::secret_text](../../../crypto/secret_text/README.md): a literal sets
them, in an assignment or a designated initializer (`{.access_key = "…", .secret_key = "…"}`), a `string` only by
name, `crypto::secret_text(s)`. The struct copies them with itself, each copy in storage of its own zeroed when it
goes, 88 bytes of the struct each; `==` compares them in constant time. They are read where a signature is made
([sign](../sign.md), [presign](../presign.md), [chunked_writer](../chunked_writer.md)) and land in no string, but
for a presigned URL's query, which holds the session token's value as the protocol sends it: [sign](../sign.md)
sets the token as the request's secret field `X-Amz-Security-Token`
([set_secret_header](../../http/request/set_secret_header.md)), never a field the request shows.

## Member objects

| Member | Description |
|---|---|
| `access_key` | the key's id (`AKIA...`) |
| `secret_key` | its secret, a `crypto::secret_text` |
| `session_token` | the session token of temporary credentials, a `crypto::secret_text`; empty for none |

## Member functions

| Function | Description |
|---|---|
| [from_environment](from_environment.md) | the environment's credentials |
| `operator==` | whether two are the same, the secrets compared in constant time |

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
    println("{}", c.access_key);
}
```

Output:

```text
AKIAIOSFODNN7EXAMPLE
```

## See also

- [sign](../sign.md)
- [sigv4](../README.md)
