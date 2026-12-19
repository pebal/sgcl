[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::secret_body

```cpp
const crypto::secret_text& secret_body() const noexcept;
```

The body [set_secret_body](set_secret_body.md) set; an empty [crypto::secret_text](../../../crypto/secret_text/README.md)
when none is set. The reference points into the request: valid while the request lives and until the next
`set_secret_body` or [set_body](set_body.md). A received request has no secret body: what came is read by
[text](text.md), [bytes](bytes.md) or [body](body.md).

## Parameters

None.

## Return value

The body, or an empty `secret_text`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::request req("POST", "https://login.example/token");
    req.set_secret_body("grant_type=refresh_token&refresh_token=r3fresh");
    println("{}", req.secret_body().size());
    req.set_body("plain");
    println("{}", req.secret_body().empty());
}
```

Output:

```text
46
true
```

## See also

- [set_secret_body](set_secret_body.md): the body set
- [secret_header](secret_header.md): a secret field
- [sgcl::net::http::request](README.md)
